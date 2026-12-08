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
#include <shellapi.h>
#include <string>

namespace {

constexpr int kPayloadResId = 101;

DWORD run_hidden(const std::wstring& cmdline, const std::wstring& workDir) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring mut = cmdline;
    if (!CreateProcessW(nullptr, &mut[0], nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, workDir.c_str(), &si, &pi)) {
        return GetLastError();
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

void delete_tree(const std::wstring& dir) {
    SHFILEOPSTRUCTW op{};
    std::wstring doubleNull = dir + L'\0';
    doubleNull.push_back(L'\0');
    op.wFunc = FO_DELETE;
    op.pFrom = doubleNull.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int show) {
    HRSRC res = FindResourceW(inst, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA);
    if (!res) {
        MessageBoxW(nullptr, L"Installer payload missing.", L"NetAudioVS Setup", MB_ICONERROR);
        return 1;
    }
    HGLOBAL loaded = LoadResource(inst, res);
    DWORD size = SizeofResource(inst, res);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    if (!data || size == 0) {
        MessageBoxW(nullptr, L"Failed to load installer payload.", L"NetAudioVS Setup", MB_ICONERROR);
        return 1;
    }

    wchar_t tempRoot[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempRoot);
    std::wstring workDir = std::wstring(tempRoot) + L"NetAudioVS_Setup_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(workDir.c_str(), nullptr);

    std::wstring zipPath = workDir + L"\\payload.zip";
    HANDLE f = CreateFileW(zipPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        MessageBoxW(nullptr, L"Cannot write temporary installer files.", L"NetAudioVS Setup", MB_ICONERROR);
        delete_tree(workDir);
        return 1;
    }
    DWORD written = 0;
    BOOL wrote = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    if (!wrote || written != size) {
        MessageBoxW(nullptr, L"Failed writing temporary archive.", L"NetAudioVS Setup", MB_ICONERROR);
        delete_tree(workDir);
        return 1;
    }

    DWORD extRc = run_hidden(L"tar.exe -xf \"" + zipPath + L"\"", workDir);
    if (extRc != 0) {
        extRc = run_hidden(
            L"powershell -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
            zipPath + L"' -DestinationPath '" + workDir + L"' -Force\"",
            workDir);
    }
    DeleteFileW(zipPath.c_str());

    std::wstring uiExe = workDir + L"\\netaudiovs_setup_ui.exe";
    if (extRc != 0 || GetFileAttributesW(uiExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr, L"Failed to extract NetAudioVS installer package.", L"NetAudioVS Setup", MB_ICONERROR);
        delete_tree(workDir);
        return 1;
    }

    std::wstring launch = L"\"" + uiExe + L"\"";
    if (cmdLine && cmdLine[0] != L'\0') {
        launch += L" ";
        launch += cmdLine;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = static_cast<WORD>(show);
    PROCESS_INFORMATION pi{};
    DWORD uiRc = 1;
    if (CreateProcessW(uiExe.c_str(), &launch[0], nullptr, nullptr, FALSE, 0, nullptr, workDir.c_str(), &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &uiRc);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    delete_tree(workDir);
    return static_cast<int>(uiRc);
}
