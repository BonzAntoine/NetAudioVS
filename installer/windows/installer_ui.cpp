// NetAudioVS Windows Automated Setup UI (also supports /S silent mode).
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
#include <commctrl.h>
#include <shlobj.h>
#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int ID_CHK_CORE = 101;
constexpr int ID_CHK_ASIO = 102;
constexpr int ID_CHK_WDM = 103;
constexpr int ID_CHK_SHORTCUT = 104;
constexpr int ID_PROGRESS = 105;
constexpr int ID_LOG = 106;
constexpr int ID_BTN_INSTALL = 107;
constexpr int ID_BTN_CLOSE = 108;

constexpr UINT WM_SETUP_LOG = WM_APP + 10;
constexpr UINT WM_SETUP_PROGRESS = WM_APP + 11;
constexpr UINT WM_SETUP_DONE = WM_APP + 12;

HWND g_wnd = nullptr;
HWND g_chkCore = nullptr, g_chkAsio = nullptr, g_chkWdm = nullptr, g_chkShortcut = nullptr;
HWND g_progress = nullptr, g_log = nullptr, g_btnInstall = nullptr, g_btnClose = nullptr;
bool g_installing = false;
bool g_silent = false;

struct InstallOptions {
    bool install_core = true;
    bool install_asio = true;
    bool install_wdm = true;
    bool create_shortcuts = true;
};

std::wstring exe_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring s(buf, n);
    auto pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

bool file_exists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

void post_log(const std::wstring& text) {
    if (g_silent || !g_wnd) return;
    auto* msg = new std::wstring(text + L"\r\n");
    if (!PostMessageW(g_wnd, WM_SETUP_LOG, 0, reinterpret_cast<LPARAM>(msg))) {
        delete msg;
    }
}

void post_progress(int pct) {
    if (g_silent || !g_wnd) return;
    PostMessageW(g_wnd, WM_SETUP_PROGRESS, static_cast<WPARAM>(pct), 0);
}

DWORD run_cmd_capture(const std::wstring& cmdline, std::wstring* output = nullptr) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return GetLastError();
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring mut = cmdline;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, mut.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        DWORD err = GetLastError();
        CloseHandle(rd);
        return err;
    }

    std::string raw;
    char buf[1024];
    DWORD read = 0;
    while (ReadFile(rd, buf, sizeof(buf), &read, nullptr) && read > 0) {
        raw.append(buf, read);
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (output && !raw.empty()) {
        int n = MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), static_cast<int>(raw.size()), nullptr, 0);
        if (n > 0) {
            output->resize(static_cast<size_t>(n));
            MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), static_cast<int>(raw.size()), output->data(), n);
        }
    }
    return exitCode;
}

bool create_shortcut(const std::wstring& lnkPath, const std::wstring& target, const std::wstring& workDir) {
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IShellLinkW, reinterpret_cast<void**>(&psl)))) {
        return false;
    }
    psl->SetPath(target.c_str());
    psl->SetWorkingDirectory(workDir.c_str());
    psl->SetDescription(L"NetAudioVS AES67 Virtual Soundcard Control Panel");

    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf)))) {
        ok = SUCCEEDED(ppf->Save(lnkPath.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

void set_reg_sz(HKEY root, const std::wstring& subkey, const std::wstring& name, const std::wstring& val) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, name.empty() ? nullptr : name.c_str(), 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
}

void set_reg_dword(HKEY root, const std::wstring& subkey, const std::wstring& name, DWORD val) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        RegCloseKey(key);
    }
}

bool copy_req(const std::wstring& src, const std::wstring& dst) {
    if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
        post_log(L"ERROR copying " + src + L" -> " + dst + L" (code " + std::to_wstring(GetLastError()) + L")");
        return false;
    }
    return true;
}

std::wstring resolve_wdm_src(const std::wstring& baseDir, const std::wstring& filename) {
    std::wstring nested = baseDir + L"\\wdm\\" + filename;
    if (file_exists(nested)) return nested;
    return baseDir + L"\\" + filename;
}

bool is_testsigning_enabled() {
    std::wstring out;
    run_cmd_capture(L"cmd.exe /c bcdedit /enum {current}", &out);
    auto pos = out.find(L"testsigning");
    if (pos == std::wstring::npos) return false;
    auto eol = out.find(L'\n', pos);
    std::wstring line = out.substr(pos, (eol == std::wstring::npos) ? std::wstring::npos : (eol - pos));
    return line.find(L"Yes") != std::wstring::npos;
}

void run_installation(InstallOptions opts) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const std::wstring src = exe_dir();
    const std::wstring installDir = L"C:\\Program Files\\NetAudioVS";
    const std::wstring wdmDst = installDir + L"\\wdm";

    post_log(L"Stopping any running NetAudioVS processes...");
    run_cmd_capture(L"taskkill /F /IM NetAudioVSControl.exe");
    run_cmd_capture(L"taskkill /F /IM netaudiovs.exe");
    post_progress(10);

    CreateDirectoryW(installDir.c_str(), nullptr);
    CreateDirectoryW(wdmDst.c_str(), nullptr);

    bool ok = true;
    post_log(L"Copying files to " + installDir + L"...");
    if (opts.install_core) {
        ok &= copy_req(src + L"\\netaudiovs.exe", installDir + L"\\netaudiovs.exe");
        ok &= copy_req(src + L"\\NetAudioVSControl.exe", installDir + L"\\NetAudioVSControl.exe");
    }
    if (opts.install_asio) {
        ok &= copy_req(src + L"\\NetAudioVS_ASIO.dll", installDir + L"\\NetAudioVS_ASIO.dll");
    }
    if (opts.install_wdm) {
        ok &= copy_req(src + L"\\netaudiovs_wdm_setup.exe", installDir + L"\\netaudiovs_wdm_setup.exe");
        ok &= copy_req(src + L"\\install_wdm.cmd", installDir + L"\\install_wdm.cmd");
        ok &= copy_req(resolve_wdm_src(src, L"NetAudioVS_WaveRT.sys"), wdmDst + L"\\NetAudioVS_WaveRT.sys");
        ok &= copy_req(resolve_wdm_src(src, L"NetAudioVS_WaveRT.inf"), wdmDst + L"\\NetAudioVS_WaveRT.inf");
        ok &= copy_req(resolve_wdm_src(src, L"netaudiovs_wavert.cat"), wdmDst + L"\\netaudiovs_wavert.cat");
        ok &= copy_req(resolve_wdm_src(src, L"NetAudioVS_Test.cer"), wdmDst + L"\\NetAudioVS_Test.cer");
    }
    copy_req(src + L"\\uninstall.cmd", installDir + L"\\uninstall.cmd");
    post_progress(35);

    if (!ok) {
        post_log(L"Installation aborted due to file copy error.");
        CoUninitialize();
        if (!g_silent) PostMessageW(g_wnd, WM_SETUP_DONE, 1, 0);
        return;
    }

    if (opts.install_asio) {
        post_log(L"Registering ASIO driver (NetAudioVS_ASIO.dll)...");
        DWORD rc = run_cmd_capture(L"regsvr32 /s \"" + installDir + L"\\NetAudioVS_ASIO.dll\"");
        post_log(rc == 0 ? L"ASIO driver registered." : L"WARNING: regsvr32 returned " + std::to_wstring(rc));
    }
    post_progress(50);

    if (opts.create_shortcuts && opts.install_core) {
        post_log(L"Adding Windows Firewall rule and shortcuts...");
        run_cmd_capture(L"netsh advfirewall firewall delete rule name=\"NetAudioVS AES67 Daemon\"");
        run_cmd_capture(L"netsh advfirewall firewall add rule name=\"NetAudioVS AES67 Daemon\" dir=in action=allow program=\"" +
                        installDir + L"\\netaudiovs.exe\" enable=yes profile=any");

        wchar_t pubDesktop[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, 0, pubDesktop))) {
            create_shortcut(std::wstring(pubDesktop) + L"\\NetAudioVS Control.lnk",
                            installDir + L"\\NetAudioVSControl.exe", installDir);
        }
        wchar_t startMenu[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, startMenu))) {
            std::wstring smDir = std::wstring(startMenu) + L"\\NetAudioVS";
            CreateDirectoryW(smDir.c_str(), nullptr);
            create_shortcut(smDir + L"\\NetAudioVS Control.lnk",
                            installDir + L"\\NetAudioVSControl.exe", installDir);
            create_shortcut(smDir + L"\\Uninstall NetAudioVS.lnk",
                            installDir + L"\\uninstall.cmd", installDir);
        }
    }

    const std::wstring uninstKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\NetAudioVS";
    set_reg_sz(HKEY_LOCAL_MACHINE, uninstKey, L"DisplayName", L"NetAudioVS Virtual Soundcard (ASIO + WDM + WASAPI)");
    set_reg_sz(HKEY_LOCAL_MACHINE, uninstKey, L"Publisher", L"NetAudioVS");
    set_reg_sz(HKEY_LOCAL_MACHINE, uninstKey, L"DisplayVersion", L"0.4.1");
    set_reg_sz(HKEY_LOCAL_MACHINE, uninstKey, L"InstallLocation", installDir);
    set_reg_sz(HKEY_LOCAL_MACHINE, uninstKey, L"UninstallString", L"\"" + installDir + L"\\uninstall.cmd\"");
    set_reg_dword(HKEY_LOCAL_MACHINE, uninstKey, L"NoModify", 1);
    set_reg_dword(HKEY_LOCAL_MACHINE, uninstKey, L"NoRepair", 1);
    post_progress(65);

    int doneCode = 0; // 0 = complete, 2 = reboot required for WDM RunOnce, 1 = warning/error
    if (opts.install_wdm) {
        post_log(L"Importing NetAudioVS Test Signing certificate...");
        run_cmd_capture(L"certutil -addstore -f Root \"" + wdmDst + L"\\NetAudioVS_Test.cer\"");
        run_cmd_capture(L"certutil -addstore -f TrustedPublisher \"" + wdmDst + L"\\NetAudioVS_Test.cer\"");
        post_progress(80);

        if (is_testsigning_enabled()) {
            post_log(L"Test Signing is active. Installing WDM WaveRT virtual audio device...");
            std::wstring wdmOut;
            DWORD wdmRc = run_cmd_capture(
                L"\"" + installDir + L"\\netaudiovs_wdm_setup.exe\" install \"" +
                wdmDst + L"\\NetAudioVS_WaveRT.inf\" ROOT\\NetAudioVS_WaveRT",
                &wdmOut);
            if (!wdmOut.empty()) post_log(wdmOut);
            if (wdmRc == 0 || wdmRc == ERROR_SUCCESS_REBOOT_REQUIRED) {
                post_log(L"WDM WaveRT driver installed successfully!");
                if (wdmRc == ERROR_SUCCESS_REBOOT_REQUIRED) doneCode = 2;
            } else {
                post_log(L"ERROR: netaudiovs_wdm_setup returned " + std::to_wstring(wdmRc));
                doneCode = 1;
            }
        } else {
            post_log(L"Enabling Windows Test Signing Mode for kernel WDM driver...");
            std::wstring bcdOut;
            DWORD bcdRc = run_cmd_capture(L"bcdedit /set testsigning on", &bcdOut);
            if (!bcdOut.empty()) post_log(bcdOut);
            if (bcdRc == 0) {
                set_reg_sz(HKEY_LOCAL_MACHINE,
                           L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                           L"NetAudioVS_FinishWDM",
                           L"\"" + installDir + L"\\install_wdm.cmd\"");
                post_log(L"Test Signing enabled. WDM driver setup is scheduled automatically after reboot.");
                doneCode = 2;
            } else {
                post_log(L"WARNING: Could not enable Test Signing (Secure Boot may be ON in BIOS/UEFI).");
                post_log(L"NetAudioVS Control and ASIO Driver are installed and ready. Disable Secure Boot and run:");
                post_log(L"  \"" + installDir + L"\\install_wdm.cmd\"");
                doneCode = 1;
            }
        }
    }

    post_progress(100);
    post_log(L"Setup finished.");
    CoUninitialize();
    if (!g_silent) PostMessageW(g_wnd, WM_SETUP_DONE, static_cast<WPARAM>(doneCode), 0);
}

void trigger_reboot() {
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        TOKEN_PRIVILEGES tp{};
        LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
        CloseHandle(tok);
    }
    ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION);
}

void append_log(const std::wstring& line) {
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line.c_str()));
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                                     hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return c;
        };
        mk(L"STATIC", L"NetAudioVS v0.4.1 \u2014 Select components to install automatically:", 0, 16, 14, 500, 20, 0);
        g_chkCore = mk(L"BUTTON", L"NetAudioVS Control Panel, WASAPI Bridge & AES67 Daemon (C:\\Program Files\\NetAudioVS)", BS_AUTOCHECKBOX, 20, 38, 480, 22, ID_CHK_CORE);
        g_chkAsio = mk(L"BUTTON", L"NetAudioVS ASIO Driver (for Reaper, Cubase, Studio One, etc.)", BS_AUTOCHECKBOX, 20, 62, 480, 22, ID_CHK_ASIO);
        g_chkWdm = mk(L"BUTTON", L"NetAudioVS WDM WaveRT Driver (Windows Sound / OBS / Browser)", BS_AUTOCHECKBOX, 20, 86, 480, 22, ID_CHK_WDM);
        g_chkShortcut = mk(L"BUTTON", L"Create Desktop/Start Menu Shortcuts & Allow Firewall", BS_AUTOCHECKBOX, 20, 110, 480, 22, ID_CHK_SHORTCUT);
        for (HWND h : {g_chkCore, g_chkAsio, g_chkWdm, g_chkShortcut}) SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);

        g_progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE,
                                     16, 142, 508, 20, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PROGRESS)),
                                     GetModuleHandleW(nullptr), nullptr);
        SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        g_log = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                   16, 172, 508, 170, ID_LOG);
        g_btnInstall = mk(L"BUTTON", L"Install", BS_DEFPUSHBUTTON, 344, 354, 86, 28, ID_BTN_INSTALL);
        g_btnClose = mk(L"BUTTON", L"Close", 0, 438, 354, 86, 28, ID_BTN_CLOSE);
        append_log(L"Ready to install NetAudioVS v0.4.1.\r\n");
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == ID_BTN_INSTALL && !g_installing) {
            InstallOptions opts;
            opts.install_core = (SendMessageW(g_chkCore, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.install_asio = (SendMessageW(g_chkAsio, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.install_wdm = (SendMessageW(g_chkWdm, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.create_shortcuts = (SendMessageW(g_chkShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED);

            g_installing = true;
            for (HWND h : {g_chkCore, g_chkAsio, g_chkWdm, g_chkShortcut, g_btnInstall, g_btnClose}) {
                EnableWindow(h, FALSE);
            }
            std::thread(run_installation, opts).detach();
        } else if (id == ID_BTN_CLOSE && !g_installing) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_SETUP_LOG: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (s) {
            append_log(*s);
            delete s;
        }
        return 0;
    }
    case WM_SETUP_PROGRESS:
        SendMessageW(g_progress, PBM_SETPOS, wp, 0);
        return 0;
    case WM_SETUP_DONE: {
        g_installing = false;
        EnableWindow(g_btnClose, TRUE);
        if (wp == 2) {
            const int ans = MessageBoxW(
                hwnd,
                L"NetAudioVS Control & ASIO are installed.\n\n"
                L"Test Signing Mode was enabled for the WDM driver, and WDM setup will finish automatically after restart.\n\n"
                L"Restart your computer now?",
                L"NetAudioVS Setup",
                MB_YESNO | MB_ICONQUESTION);
            if (ans == IDYES) {
                trigger_reboot();
                DestroyWindow(hwnd);
            }
        } else if (wp == 0) {
            MessageBoxW(hwnd, L"NetAudioVS installation completed successfully!", L"NetAudioVS Setup", MB_OK | MB_ICONINFORMATION);
        } else {
            MessageBoxW(hwnd, L"Installation finished with warnings/errors. Check the log for details.", L"NetAudioVS Setup", MB_OK | MB_ICONWARNING);
        }
        return 0;
    }
    case WM_CLOSE:
        if (g_installing) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int show) {
    if (cmdLine && wcsstr(cmdLine, L"/S") != nullptr) {
        g_silent = true;
        InstallOptions opts{};
        run_installation(opts);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    HICON bigIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = bigIcon ? bigIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"NetAudioVSSetupWnd";
    RegisterClassW(&wc);

    g_wnd = CreateWindowExW(
        0, wc.lpszClassName, L"NetAudioVS v0.4.1 Setup (x64)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 556, 430,
        nullptr, nullptr, inst, nullptr);
    if (smallIcon) SendMessageW(g_wnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    if (bigIcon) SendMessageW(g_wnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    ShowWindow(g_wnd, show);
    UpdateWindow(g_wnd);

    if (cmdLine && wcsstr(cmdLine, L"/AUTO") != nullptr) {
        PostMessageW(g_wnd, WM_COMMAND, ID_BTN_INSTALL, 0);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
