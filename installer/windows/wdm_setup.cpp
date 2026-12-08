// Native Win32 SetupAPI helper for installing and removing the ROOT\NetAudioVS_WaveRT
// virtual audio device node without requiring WDK devcon.exe on target machines.
#ifndef UNICODE
  #define UNICODE
#endif
#ifndef _UNICODE
  #define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <newdev.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

bool matches_hardware_id(HDEVINFO devInfo, PSP_DEVINFO_DATA devData, const wchar_t* targetHwid) {
    DWORD regType = 0;
    DWORD needed = 0;
    SetupDiGetDeviceRegistryPropertyW(devInfo, devData, SPDRP_HARDWAREID, &regType, nullptr, 0, &needed);
    if (needed == 0) return false;
    std::vector<wchar_t> buf(needed / sizeof(wchar_t) + 2, L'\0');
    if (!SetupDiGetDeviceRegistryPropertyW(devInfo, devData, SPDRP_HARDWAREID, &regType,
                                           reinterpret_cast<PBYTE>(buf.data()), needed, nullptr)) {
        return false;
    }
    for (const wchar_t* p = buf.data(); *p != L'\0'; p += wcslen(p) + 1) {
        if (_wcsicmp(p, targetHwid) == 0) return true;
    }
    return false;
}

int remove_matching_devices(const wchar_t* hwid, bool* rebootRequired) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return static_cast<int>(GetLastError());
    }
    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    int removed = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
        if (!matches_hardware_id(devInfo, &devData, hwid)) continue;
        BOOL needReboot = FALSE;
        if (DiUninstallDevice(nullptr, devInfo, &devData, 0, &needReboot)) {
            ++removed;
            if (needReboot && rebootRequired) *rebootRequired = true;
        } else if (SetupDiCallClassInstaller(DIF_REMOVE, devInfo, &devData)) {
            ++removed;
        }
    }
    SetupDiDestroyDeviceInfoList(devInfo);
    std::wprintf(L"Removed %d existing device instance(s) for %ls.\n", removed, hwid);
    return 0;
}

int install_root_device(const wchar_t* infPath, const wchar_t* hwid) {
    wchar_t fullInf[MAX_PATH]{};
    if (GetFullPathNameW(infPath, MAX_PATH, fullInf, nullptr) == 0 ||
        GetFileAttributesW(fullInf) == INVALID_FILE_ATTRIBUTES) {
        std::fwprintf(stderr, L"INF file not found: %ls\n", infPath);
        return ERROR_FILE_NOT_FOUND;
    }

    bool rebootRequired = false;
    remove_matching_devices(hwid, &rebootRequired);

    GUID classGuid{};
    wchar_t className[MAX_CLASS_NAME_LEN]{};
    if (!SetupDiGetINFClassW(fullInf, &classGuid, className, MAX_CLASS_NAME_LEN, nullptr)) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"SetupDiGetINFClassW failed (%lu)\n", err);
        return static_cast<int>(err);
    }

    HDEVINFO devInfo = SetupDiCreateDeviceInfoList(&classGuid, nullptr);
    if (devInfo == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"SetupDiCreateDeviceInfoList failed (%lu)\n", err);
        return static_cast<int>(err);
    }

    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    if (!SetupDiCreateDeviceInfoW(devInfo, className, &classGuid, nullptr, nullptr, DICD_GENERATE_ID, &devData)) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"SetupDiCreateDeviceInfoW failed (%lu)\n", err);
        SetupDiDestroyDeviceInfoList(devInfo);
        return static_cast<int>(err);
    }

    std::wstring multiSz(hwid);
    multiSz.push_back(L'\0');
    multiSz.push_back(L'\0');
    if (!SetupDiSetDeviceRegistryPropertyW(
            devInfo, &devData, SPDRP_HARDWAREID,
            reinterpret_cast<const BYTE*>(multiSz.data()),
            static_cast<DWORD>(multiSz.size() * sizeof(wchar_t)))) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"SetupDiSetDeviceRegistryPropertyW failed (%lu)\n", err);
        SetupDiDestroyDeviceInfoList(devInfo);
        return static_cast<int>(err);
    }

    if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, devInfo, &devData)) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"SetupDiCallClassInstaller(DIF_REGISTERDEVICE) failed (%lu)\n", err);
        SetupDiDestroyDeviceInfoList(devInfo);
        return static_cast<int>(err);
    }

    BOOL updateReboot = FALSE;
    if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, hwid, fullInf, INSTALLFLAG_FORCE, &updateReboot)) {
        const DWORD err = GetLastError();
        std::fwprintf(stderr, L"UpdateDriverForPlugAndPlayDevicesW failed (%lu)\n", err);
        SetupDiCallClassInstaller(DIF_REMOVE, devInfo, &devData);
        SetupDiDestroyDeviceInfoList(devInfo);
        return static_cast<int>(err);
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    if (updateReboot) rebootRequired = true;
    std::wprintf(L"Installed %ls on %ls%ls.\n", fullInf, hwid,
                 rebootRequired ? L" (reboot recommended)" : L"");
    return rebootRequired ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc >= 4 && _wcsicmp(argv[1], L"install") == 0) {
        return install_root_device(argv[2], argv[3]);
    }
    if (argc >= 3 && _wcsicmp(argv[1], L"uninstall") == 0) {
        bool reboot = false;
        const int rc = remove_matching_devices(argv[2], &reboot);
        return (rc == 0 && reboot) ? ERROR_SUCCESS_REBOOT_REQUIRED : rc;
    }
    std::fwprintf(stderr,
                  L"Usage:\n"
                  L"  netaudiovs_wdm_setup install <path-to-inf> <hardware-id>\n"
                  L"  netaudiovs_wdm_setup uninstall <hardware-id>\n");
    return 1;
}
