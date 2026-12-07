// OpenDVS native Windows control panel — dark card UI matching the macOS app.
// Zero extra GUI dependencies; pure Win32 + GDI + optional Win10/11 DWM/UxTheme dark hints.
#include <windows.h>
#include <commctrl.h>
#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"
#include "dvs/wasapi_bridge.hpp"
#include <algorithm>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

namespace {

constexpr int IFACE = 1001, TX = 1002, RX = 1003, LAT = 1004, TONE = 1005, FOLLOW = 1006;
constexpr int START = 1007, STOP = 1008, REFRESH = 1009, LOG = 1010, WASAPI_IN = 1011, WASAPI_OUT = 1012;
constexpr int NAME = 1013, TONE_CH = 1014, PTP_LEADER = 1015;
constexpr int ID_FLOW_VAL = 1120, ID_PTP_BADGE = 1121, ID_TELEM = 1122, ID_HDR_STATUS = 1123;
constexpr UINT WM_LOG = WM_APP + 1, WM_EXIT = WM_APP + 2;

// macOS-matched dark palette
constexpr COLORREF kColCanvas = RGB(26, 28, 31);   // #1A1C1F
constexpr COLORREF kColPanel  = RGB(31, 33, 36);   // #1F2124
constexpr COLORREF kColRaised = RGB(46, 48, 51);   // #2E3033
constexpr COLORREF kColInput  = RGB(35, 37, 41);   // #232529
constexpr COLORREF kColBorder = RGB(64, 67, 72);   // #404348
constexpr COLORREF kColLine   = RGB(45, 48, 52);   // #2D3034
constexpr COLORREF kColText   = RGB(240, 242, 245);
constexpr COLORREF kColMuted  = RGB(154, 160, 168);
constexpr COLORREF kColAccent = RGB(46, 140, 209); // #2E8CD1
constexpr COLORREF kColRed    = RGB(205, 58, 58);
constexpr COLORREF kColGreen  = RGB(52, 199, 89);
constexpr COLORREF kColOrange = RGB(255, 159, 10);
constexpr COLORREF kColBlue   = RGB(64, 156, 255);
constexpr COLORREF kColSwitchOff = RGB(74, 78, 86);

constexpr int kHeaderH = 52;
constexpr int kFooterH = 54;

struct CardRect {
    int y = 0;
    int h = 0;
};

HWND win = nullptr;
HWND ifaceBox = nullptr, refreshBtn = nullptr, nameEdit = nullptr, txEdit = nullptr, rxEdit = nullptr;
HWND latBox = nullptr, toneBtn = nullptr, toneChEdit = nullptr, followBtn = nullptr, ptpLeaderBtn = nullptr;
HWND wasapiInBox = nullptr, wasapiOutBox = nullptr, startBtn = nullptr, stopBtn = nullptr, logEdit = nullptr;
HWND flowValLbl = nullptr, ptpBadgeLbl = nullptr, telemLbl = nullptr;

HFONT fTitle = nullptr, fSection = nullptr, fBody = nullptr, fCaption = nullptr, fMono = nullptr, fBold = nullptr;
HBRUSH brCanvas = nullptr, brPanel = nullptr, brRaised = nullptr, brInput = nullptr;
HICON gHdrIcon = nullptr;

PROCESS_INFORMATION child{};
bool isRunning = false;
bool optTone = false;
bool optFollow = true;
bool optPtpLeader = false;
std::wstring ptpState = L"FREE";
std::wstring liveTelem = L"Idle - select interface and press Start";

struct WasapiChoice { bool enabled = false; bool loopback = false; std::string id; };
struct SavedConfig {
    std::string iface_ip;
    std::wstring device_name = L"OpenDVS-Church";
    std::wstring tx = L"16";
    std::wstring rx = L"16";
    int latency_idx = 0;
    bool tone = false;
    std::wstring tone_ch = L"1";
    bool rx_follow = true;
    bool ptp_leader = false;
    bool wasapi_in_enabled = false;
    bool wasapi_in_loopback = false;
    std::string wasapi_in_id;
    std::string wasapi_out_id;
    int win_x = CW_USEDEFAULT, win_y = CW_USEDEFAULT, win_w = 720, win_h = 780;
    bool win_max = false;
};

std::vector<dvs::NetworkInterface> interfaces;
std::vector<WasapiChoice> wasapiInChoices;
std::vector<std::string> wasapiOutIds;
SavedConfig savedCfg;
std::vector<CardRect> cards;
struct RoundedInputBox {
    RECT rc{};
    COLORREF bg{};
};
std::vector<RoundedInputBox> inputBoxes;

void enable_dark_theme_apis(HWND hwnd) {
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        auto fn = reinterpret_cast<DwmSetAttrFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
        if (fn) {
            BOOL dark = TRUE;
            if (FAILED(fn(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark)))) {
                fn(hwnd, 19, &dark, sizeof(dark));
            }
        }
        FreeLibrary(dwm);
    }
}

void set_ctrl_theme(HWND ctrl, const wchar_t* theme) {
    if (HMODULE uxt = LoadLibraryW(L"uxtheme.dll")) {
        using SetThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
        auto fn = reinterpret_cast<SetThemeFn>(GetProcAddress(uxt, "SetWindowTheme"));
        if (fn) fn(ctrl, theme, nullptr);
        FreeLibrary(uxt);
    }
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring r(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, r.data(), n);
    r.resize(n - 1);
    return r;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string r(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, r.data(), n, nullptr, nullptr);
    r.resize(n - 1);
    return r;
}

std::wstring config_path() {
    wchar_t appdata[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? (std::wstring(appdata) + L"\\OpenDVS") : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

std::wstring ini_get(const std::wstring& path, const wchar_t* key, const wchar_t* def) {
    wchar_t buf[1024]{};
    GetPrivateProfileStringW(L"OpenDVS", key, def, buf, 1024, path.c_str());
    return buf;
}

int ini_get_int(const std::wstring& path, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(L"OpenDVS", key, def, path.c_str()));
}

void ini_set(const std::wstring& path, const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(L"OpenDVS", key, val.c_str(), path.c_str());
}

void load_config() {
    std::wstring p = config_path();
    savedCfg.iface_ip = narrow(ini_get(p, L"InterfaceIp", L""));
    savedCfg.device_name = ini_get(p, L"DeviceName", L"OpenDVS-Church");
    savedCfg.tx = ini_get(p, L"TxChannels", L"16");
    savedCfg.rx = ini_get(p, L"RxChannels", L"16");
    savedCfg.latency_idx = ini_get_int(p, L"LatencyIndex", 0);
    if (savedCfg.latency_idx < 0 || savedCfg.latency_idx > 2) savedCfg.latency_idx = 0;
    savedCfg.tone = ini_get_int(p, L"Tone", 0) != 0;
    savedCfg.tone_ch = ini_get(p, L"ToneChannel", L"1");
    savedCfg.rx_follow = ini_get_int(p, L"RxFollow", 1) != 0;
    savedCfg.ptp_leader = ini_get_int(p, L"PtpLeader", 0) != 0;
    savedCfg.wasapi_in_enabled = ini_get_int(p, L"WasapiInEnabled", 0) != 0;
    savedCfg.wasapi_in_loopback = ini_get_int(p, L"WasapiInLoopback", 0) != 0;
    savedCfg.wasapi_in_id = narrow(ini_get(p, L"WasapiInId", L""));
    savedCfg.wasapi_out_id = narrow(ini_get(p, L"WasapiOutId", L""));
    savedCfg.win_x = ini_get_int(p, L"WinX", CW_USEDEFAULT);
    savedCfg.win_y = ini_get_int(p, L"WinY", CW_USEDEFAULT);
    savedCfg.win_w = ini_get_int(p, L"WinW", 720);
    savedCfg.win_h = ini_get_int(p, L"WinH", 780);
    savedCfg.win_max = ini_get_int(p, L"WinMax", 0) != 0;

    optTone = savedCfg.tone;
    optFollow = savedCfg.rx_follow;
    optPtpLeader = savedCfg.ptp_leader;
}

std::wstring sibling(const wchar_t* name) {
    wchar_t p[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    std::wstring r(p, n);
    auto slash = r.find_last_of(L"\\/");
    r.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return r + name;
}

HWND add(const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT font) {
    if (lstrcmpW(cls, L"STATIC") == 0) style |= SS_NOPREFIX;
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, win,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleW(nullptr), nullptr);
    if (h && font) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return h;
}

std::wstring value(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}

void save_config() {
    if (!win) return;
    std::wstring p = config_path();
    LRESULT sel = SendMessageW(ifaceBox, CB_GETCURSEL, 0, 0);
    if (sel != CB_ERR && static_cast<size_t>(sel) < interfaces.size()) {
        savedCfg.iface_ip = interfaces[sel].ipv4;
    }
    savedCfg.device_name = value(nameEdit);
    savedCfg.tx = value(txEdit);
    savedCfg.rx = value(rxEdit);
    LRESULT li = SendMessageW(latBox, CB_GETCURSEL, 0, 0);
    if (li != CB_ERR) savedCfg.latency_idx = static_cast<int>(li);
    savedCfg.tone = optTone;
    savedCfg.tone_ch = value(toneChEdit);
    savedCfg.rx_follow = optFollow;
    savedCfg.ptp_leader = optPtpLeader;

    LRESULT wi = SendMessageW(wasapiInBox, CB_GETCURSEL, 0, 0);
    if (wi != CB_ERR && static_cast<size_t>(wi) < wasapiInChoices.size()) {
        savedCfg.wasapi_in_enabled = wasapiInChoices[wi].enabled;
        savedCfg.wasapi_in_loopback = wasapiInChoices[wi].loopback;
        savedCfg.wasapi_in_id = wasapiInChoices[wi].id;
    }
    LRESULT wo = SendMessageW(wasapiOutBox, CB_GETCURSEL, 0, 0);
    if (wo != CB_ERR && static_cast<size_t>(wo) < wasapiOutIds.size()) {
        savedCfg.wasapi_out_id = wasapiOutIds[wo];
    }

    ini_set(p, L"InterfaceIp", widen(savedCfg.iface_ip));
    ini_set(p, L"DeviceName", savedCfg.device_name);
    ini_set(p, L"TxChannels", savedCfg.tx);
    ini_set(p, L"RxChannels", savedCfg.rx);
    ini_set(p, L"LatencyIndex", std::to_wstring(savedCfg.latency_idx));
    ini_set(p, L"Tone", savedCfg.tone ? L"1" : L"0");
    ini_set(p, L"ToneChannel", savedCfg.tone_ch);
    ini_set(p, L"RxFollow", savedCfg.rx_follow ? L"1" : L"0");
    ini_set(p, L"PtpLeader", savedCfg.ptp_leader ? L"1" : L"0");
    ini_set(p, L"WasapiInEnabled", savedCfg.wasapi_in_enabled ? L"1" : L"0");
    ini_set(p, L"WasapiInLoopback", savedCfg.wasapi_in_loopback ? L"1" : L"0");
    ini_set(p, L"WasapiInId", widen(savedCfg.wasapi_in_id));
    ini_set(p, L"WasapiOutId", widen(savedCfg.wasapi_out_id));

    WINDOWPLACEMENT wp{sizeof(wp)};
    if (GetWindowPlacement(win, &wp)) {
        const RECT& r = wp.rcNormalPosition;
        ini_set(p, L"WinX", std::to_wstring(r.left));
        ini_set(p, L"WinY", std::to_wstring(r.top));
        ini_set(p, L"WinW", std::to_wstring(r.right - r.left));
        ini_set(p, L"WinH", std::to_wstring(r.bottom - r.top));
        ini_set(p, L"WinMax", (wp.showCmd == SW_SHOWMAXIMIZED) ? L"1" : L"0");
    }
}

void update_flow_label() {
    if (!flowValLbl) return;
    int tx = std::max(1, _wtoi(value(txEdit).c_str()));
    int flows = (tx + 7) / 8;
    std::wstring txt = std::to_wstring(flows) + L" x 8 ch";
    SetWindowTextW(flowValLbl, txt.c_str());
}

void log_append(const std::wstring& s) {
    int n = GetWindowTextLengthW(logEdit);
    SendMessageW(logEdit, EM_SETSEL, n, n);
    SendMessageW(logEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(s.c_str()));
    SendMessageW(logEdit, EM_SCROLLCARET, 0, 0);

    // Mirror macOS Clock & Status live telemetry
    if (s.find(L"tx=") != std::wstring::npos || s.find(L"ptp=") != std::wstring::npos) {
        std::wstring trimmed = s;
        while (!trimmed.empty() && (trimmed.back() == L'\r' || trimmed.back() == L'\n')) trimmed.pop_back();
        if (!trimmed.empty()) {
            liveTelem = trimmed;
            if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());
        }
        auto p = s.find(L"ptp=");
        if (p != std::wstring::npos) {
            auto rest = s.substr(p + 4);
            auto sp = rest.find_first_of(L" \r\n");
            std::wstring st = rest.substr(0, sp);
            for (auto& ch : st) ch = static_cast<wchar_t>(towupper(ch));
            if (!st.empty() && st != ptpState) {
                ptpState = st;
                if (ptpBadgeLbl) {
                    SetWindowTextW(ptpBadgeLbl, ptpState.c_str());
                    InvalidateRect(ptpBadgeLbl, nullptr, TRUE);
                }
            }
        }
    }
}

void set_running(bool on) {
    isRunning = on;
    for (HWND h : {ifaceBox, refreshBtn, nameEdit, txEdit, rxEdit, latBox,
                   toneBtn, toneChEdit, followBtn, ptpLeaderBtn, wasapiInBox, wasapiOutBox, startBtn}) {
        EnableWindow(h, !on);
    }
    EnableWindow(stopBtn, on);
    if (!on) {
        ptpState = L"FREE";
        if (ptpBadgeLbl) {
            SetWindowTextW(ptpBadgeLbl, L"FREE");
            InvalidateRect(ptpBadgeLbl, nullptr, TRUE);
        }
    }
    InvalidateRect(win, nullptr, FALSE);
    InvalidateRect(startBtn, nullptr, TRUE);
    InvalidateRect(stopBtn, nullptr, TRUE);
    InvalidateRect(toneBtn, nullptr, TRUE);
    InvalidateRect(followBtn, nullptr, TRUE);
    InvalidateRect(ptpLeaderBtn, nullptr, TRUE);
}

void refresh() {
    std::string targetIp = savedCfg.iface_ip;
    LRESULT curIf = SendMessageW(ifaceBox, CB_GETCURSEL, 0, 0);
    if (curIf != CB_ERR && static_cast<size_t>(curIf) < interfaces.size()) targetIp = interfaces[curIf].ipv4;

    WasapiChoice targetIn{savedCfg.wasapi_in_enabled, savedCfg.wasapi_in_loopback, savedCfg.wasapi_in_id};
    LRESULT curIn = SendMessageW(wasapiInBox, CB_GETCURSEL, 0, 0);
    if (curIn != CB_ERR && static_cast<size_t>(curIn) < wasapiInChoices.size()) targetIn = wasapiInChoices[curIn];

    std::string targetOut = savedCfg.wasapi_out_id;
    LRESULT curOut = SendMessageW(wasapiOutBox, CB_GETCURSEL, 0, 0);
    if (curOut != CB_ERR && static_cast<size_t>(curOut) < wasapiOutIds.size()) targetOut = wasapiOutIds[curOut];

    interfaces.clear();
    SendMessageW(ifaceBox, CB_RESETCONTENT, 0, 0);
    int ifSel = 0;
    for (const auto& i : dvs::NetSocket::list_interfaces()) {
        if (i.is_loopback || i.ipv4.empty()) continue;
        if (!targetIp.empty() && i.ipv4 == targetIp) ifSel = static_cast<int>(interfaces.size());
        interfaces.push_back(i);
        std::wstring s = widen(i.name) + L"  \u00B7  " + widen(i.ipv4) + (i.is_up ? L"" : L" (down)");
        SendMessageW(ifaceBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    }
    if (!interfaces.empty()) SendMessageW(ifaceBox, CB_SETCURSEL, ifSel, 0);

    wasapiInChoices.clear(); SendMessageW(wasapiInBox, CB_RESETCONTENT, 0, 0);
    wasapiOutIds.clear(); SendMessageW(wasapiOutBox, CB_RESETCONTENT, 0, 0);
    wasapiInChoices.push_back({false, false, ""});
    SendMessageW(wasapiInBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"None (WDM / ASIO only)"));
    wasapiInChoices.push_back({true, true, "default"});
    SendMessageW(wasapiInBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Loopback: Default Playback"));
    wasapiOutIds.push_back("");
    SendMessageW(wasapiOutBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"None (WDM / ASIO only)"));
    wasapiOutIds.push_back("default");
    SendMessageW(wasapiOutBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Default Playback Device"));

    const auto wdevs = dvs::WasapiBridge::list_devices();
    for (const auto& d : wdevs) {
        if (!d.is_capture) continue;
        wasapiInChoices.push_back({true, false, d.id});
        std::wstring s = L"Capture: " + widen(d.name) + (d.is_default ? L" [Default]" : L"");
        SendMessageW(wasapiInBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    }
    for (const auto& d : wdevs) {
        if (d.is_capture) continue;
        wasapiInChoices.push_back({true, true, d.id});
        std::wstring ls = L"Loopback: " + widen(d.name) + (d.is_default ? L" [Default]" : L"");
        SendMessageW(wasapiInBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ls.c_str()));
        wasapiOutIds.push_back(d.id);
        std::wstring os = widen(d.name) + (d.is_default ? L" [Default]" : L"");
        SendMessageW(wasapiOutBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(os.c_str()));
    }
    int inSel = 0;
    for (size_t k = 0; k < wasapiInChoices.size(); ++k) {
        const auto& c = wasapiInChoices[k];
        if (c.enabled == targetIn.enabled && c.loopback == targetIn.loopback && c.id == targetIn.id) {
            inSel = static_cast<int>(k);
            break;
        }
    }
    int outSel = 0;
    for (size_t k = 0; k < wasapiOutIds.size(); ++k) {
        if (wasapiOutIds[k] == targetOut) { outSel = static_cast<int>(k); break; }
    }
    SendMessageW(wasapiInBox, CB_SETCURSEL, inSel, 0);
    SendMessageW(wasapiOutBox, CB_SETCURSEL, outSel, 0);
    log_append(L"Interfaces & WASAPI endpoints refreshed.\r\n");
}

DWORD WINAPI pipe_reader(void* arg) {
    HANDLE pipe = static_cast<HANDLE>(arg);
    char b[1024];
    DWORD n = 0;
    std::string pending;
    while (ReadFile(pipe, b, sizeof(b), &n, nullptr) && n) {
        pending.append(b, n);
        size_t e;
        while ((e = pending.find('\n')) != std::string::npos) {
            auto* s = new(std::nothrow) std::wstring(widen(pending.substr(0, e + 1)));
            pending.erase(0, e + 1);
            if (!s || !PostMessageW(win, WM_LOG, 0, reinterpret_cast<LPARAM>(s))) delete s;
        }
    }
    CloseHandle(pipe);
    PostMessageW(win, WM_EXIT, 0, 0);
    return 0;
}

void stop_daemon() {
    if (!child.hProcess) return;
    TerminateProcess(child.hProcess, 0);
    WaitForSingleObject(child.hProcess, 3000);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    child = PROCESS_INFORMATION{};
    liveTelem = L"Stopped";
    if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());
    set_running(false);
    log_append(L"Daemon stopped.\r\n");
}

void start_daemon() {
    if (child.hProcess) return;
    LRESULT sel = SendMessageW(ifaceBox, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR || static_cast<size_t>(sel) >= interfaces.size()) {
        MessageBoxW(win, L"Select a network interface first.", L"OpenDVS", MB_ICONWARNING);
        return;
    }
    auto tx = value(txEdit), rx = value(rxEdit), name = value(nameEdit), toneCh = value(toneChEdit);
    LRESULT li = SendMessageW(latBox, CB_GETCURSEL, 0, 0);
    if (tx.empty() || rx.empty() || li == CB_ERR) {
        MessageBoxW(win, L"Set TX/RX channels and latency.", L"OpenDVS", MB_ICONWARNING);
        return;
    }
    save_config();

    auto exe = sibling(L"opendvs.exe");
    if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(win, L"opendvs.exe missing. Run build_windows.cmd first.", L"OpenDVS", MB_ICONERROR);
        return;
    }

    const wchar_t* lats[] = {L"4", L"6", L"10"};
    std::wstring cmd = L"\"" + exe + L"\" run --iface \"" + widen(interfaces[sel].ipv4) +
        L"\" --tx " + tx + L" --rx " + rx + L" --latency " + lats[li];
    if (!name.empty()) cmd += L" --name \"" + name + L"\"";
    if (optTone) {
        cmd += L" --tone";
        if (!toneCh.empty()) cmd += L" --tone-ch " + toneCh;
    }
    if (optFollow) cmd += L" --rx-follow";
    if (optPtpLeader) cmd += L" --ptp-leader";
    LRESULT wi = SendMessageW(wasapiInBox, CB_GETCURSEL, 0, 0);
    if (wi != CB_ERR && static_cast<size_t>(wi) < wasapiInChoices.size() && wasapiInChoices[wi].enabled) {
        cmd += wasapiInChoices[wi].loopback ? L" --wasapi-loopback \"" : L" --wasapi-in \"";
        cmd += widen(wasapiInChoices[wi].id) + L"\"";
    }
    LRESULT wo = SendMessageW(wasapiOutBox, CB_GETCURSEL, 0, 0);
    if (wo != CB_ERR && static_cast<size_t>(wo) < wasapiOutIds.size() && !wasapiOutIds[wo].empty()) {
        cmd += L" --wasapi-out \"" + widen(wasapiOutIds[wo]) + L"\"";
    }
    cmd.push_back(L'\0');

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { log_append(L"ERROR: cannot create log pipe.\r\n"); return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &child)) {
        CloseHandle(rd);
        CloseHandle(wr);
        log_append(L"ERROR: cannot start daemon.\r\n");
        return;
    }
    CloseHandle(wr);
    liveTelem = L"Starting...";
    if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());
    set_running(true);
    log_append(L"Starting daemon...\r\n");
    HANDLE thread = CreateThread(nullptr, 0, pipe_reader, rd, 0, nullptr);
    if (thread) CloseHandle(thread); else { CloseHandle(rd); stop_daemon(); }
}

void draw_round_rect(HDC hdc, const RECT& rc, int radius, COLORREF fill, COLORREF stroke) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, stroke);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}

LRESULT CALLBACK dark_combo_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        if (!GetPropW(hwnd, L"OpenDvsHover")) {
            SetPropW(hwnd, L"OpenDvsHover", reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (GetPropW(hwnd, L"OpenDvsHover")) {
            RemovePropW(hwnd, L"OpenDvsHover");
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case CB_SETCURSEL: {
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return res;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);

            HBRUSH pbg = CreateSolidBrush(kColRaised);
            FillRect(mem, &rc, pbg);
            DeleteObject(pbg);

            const bool disabled = !IsWindowEnabled(hwnd);
            const bool hovered = GetPropW(hwnd, L"OpenDvsHover") != nullptr;
            const bool dropped = (SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0);
            const bool focused = (GetFocus() == hwnd);

            const COLORREF fill = disabled
                ? RGB(38, 40, 44)
                : ((hovered || dropped) ? RGB(43, 46, 51) : kColInput);
            const COLORREF stroke = disabled
                ? RGB(54, 57, 62)
                : ((dropped || focused) ? kColAccent : (hovered ? RGB(92, 97, 106) : kColBorder));

            draw_round_rect(mem, rc, 8, fill, stroke);

            // Selected item label
            std::wstring text;
            const LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
            if (sel != CB_ERR) {
                const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                if (len > 0 && len < 4096) {
                    text.assign(static_cast<size_t>(len) + 1, L'\0');
                    SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                                 reinterpret_cast<LPARAM>(text.data()));
                    text.resize(static_cast<size_t>(len));
                }
            }
            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, disabled ? kColMuted : kColText);
            HGDIOBJ oldF = SelectObject(mem, fBody);
            RECT tr{rc.left + 10, rc.top + 1, rc.right - 28, rc.bottom - 1};
            DrawTextW(mem, text.c_str(), -1, &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(mem, oldF);

            // Modern crisp chevron arrow on the right
            const int cx = rc.right - 15;
            const int cy = (rc.top + rc.bottom) / 2 - (dropped ? 1 : 2);
            HPEN chevPen = CreatePen(PS_SOLID, 2, disabled ? kColSwitchOff : (hovered || dropped ? kColText : kColMuted));
            HGDIOBJ oldPen = SelectObject(mem, chevPen);
            if (dropped) {
                MoveToEx(mem, cx - 4, cy + 3, nullptr);
                LineTo(mem, cx, cy - 1);
                LineTo(mem, cx + 4, cy + 3);
            } else {
                MoveToEx(mem, cx - 4, cy, nullptr);
                LineTo(mem, cx, cy + 4);
                LineTo(mem, cx + 4, cy);
            }
            SelectObject(mem, oldPen);
            DeleteObject(chevPen);

            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        RemovePropW(hwnd, L"OpenDvsHover");
        RemoveWindowSubclass(hwnd, dark_combo_proc, 1);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void setup_modern_combo(HWND cb) {
    if (!cb) return;
    set_ctrl_theme(cb, L"DarkMode_CFD");
    SendMessageW(cb, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), 22);
    SendMessageW(cb, CB_SETITEMHEIGHT, 0, 26);
    COMBOBOXINFO cbi{sizeof(cbi)};
    if (GetComboBoxInfo(cb, &cbi) && cbi.hwndList) {
        set_ctrl_theme(cbi.hwndList, L"DarkMode_Explorer");
    }
    SetWindowSubclass(cb, dark_combo_proc, 1, 0);
}

void draw_combo_item(const DRAWITEMSTRUCT* dis) {
    if (!dis || dis->itemID == static_cast<UINT>(-1)) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;

    HBRUSH bg = CreateSolidBrush(selected ? kColAccent : kColInput);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    std::wstring text;
    const LRESULT len = SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0);
    if (len > 0 && len < 4096) {
        text.assign(static_cast<size_t>(len) + 1, L'\0');
        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID, reinterpret_cast<LPARAM>(text.data()));
        text.resize(static_cast<size_t>(len));
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, disabled ? kColMuted : kColText);
    HGDIOBJ oldF = SelectObject(hdc, fBody);
    RECT tr{rc.left + 10, rc.top, rc.right - 10, rc.bottom};
    DrawTextW(hdc, text.c_str(), -1, &tr,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(hdc, oldF);
}

void draw_toggle(const DRAWITEMSTRUCT* dis, bool checked, const wchar_t* title, const wchar_t* subtitle) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    HBRUSH bg = CreateSolidBrush(kColRaised);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    // Text left
    SetBkMode(hdc, TRANSPARENT);
    RECT tr{rc.left, rc.top, rc.right - 52, rc.top + 20};
    HGDIOBJ oldF = SelectObject(hdc, fBody);
    SetTextColor(hdc, disabled ? kColMuted : kColText);
    DrawTextW(hdc, title, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    if (subtitle && subtitle[0]) {
        RECT sr{rc.left, rc.top + 20, rc.right - 52, rc.bottom};
        SelectObject(hdc, fCaption);
        SetTextColor(hdc, kColMuted);
        DrawTextW(hdc, subtitle, -1, &sr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(hdc, oldF);

    // Pill switch on the right (38 x 20)
    int swW = 38, swH = 20;
    int sx = rc.right - swW - 2;
    int sy = rc.top + ((rc.bottom - rc.top - swH) / 2);
    RECT pill{sx, sy, sx + swW, sy + swH};
    COLORREF track = checked ? kColAccent : kColSwitchOff;
    if (disabled && checked) track = RGB(36, 92, 134);
    draw_round_rect(hdc, pill, swH, track, track);

    int knobD = 16;
    int kx = checked ? (sx + swW - knobD - 2) : (sx + 2);
    int ky = sy + 2;
    HBRUSH kbr = CreateSolidBrush(disabled ? RGB(190, 195, 200) : RGB(255, 255, 255));
    HPEN kpen = CreatePen(PS_SOLID, 1, disabled ? RGB(190, 195, 200) : RGB(255, 255, 255));
    HGDIOBJ ob = SelectObject(hdc, kbr);
    HGDIOBJ op = SelectObject(hdc, kpen);
    Ellipse(hdc, kx, ky, kx + knobD, ky + knobD);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(kbr);
    DeleteObject(kpen);
}

void draw_button(const DRAWITEMSTRUCT* dis, COLORREF parentBg, COLORREF fill, COLORREF border, const wchar_t* text) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    HBRUSH bg = CreateSolidBrush(parentBg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    COLORREF f = disabled ? RGB(44, 47, 52) : (pressed ? RGB(GetRValue(fill) * 4 / 5, GetGValue(fill) * 4 / 5, GetBValue(fill) * 4 / 5) : fill);
    COLORREF b = disabled ? kColBorder : border;
    draw_round_rect(hdc, rc, 8, f, b);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, disabled ? kColMuted : kColText);
    HGDIOBJ of = SelectObject(hdc, fBold);
    DrawTextW(hdc, text, -1, const_cast<RECT*>(&rc), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, of);
}

void layout(int w, int h) {
    const int m = 20;
    const int pad = 12;
    const int cardW = std::max(300, w - 2 * m);
    cards.clear();
    inputBoxes.clear();

    int y = kHeaderH + 14;

    // 1. DEVICE
    MoveWindow(GetDlgItem(win, 1100), m, y, cardW, 18, TRUE);
    y += 22;
    int cy = y;
    MoveWindow(GetDlgItem(win, 1101), m + pad, y + 12, 120, 22, TRUE);
    RECT nameBox{m + cardW - pad - 246, y + 8, m + cardW - pad, y + 36};
    MoveWindow(nameEdit, nameBox.left + 8, nameBox.top + 5, 230, 18, TRUE);
    inputBoxes.push_back({nameBox, kColInput});
    cards.push_back({cy, 44});
    y += 44 + 12;

    // 2. NETWORK
    MoveWindow(GetDlgItem(win, 1102), m, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(ifaceBox, m + pad, y + 8, cardW - 2 * pad - 88, 220, TRUE);
    MoveWindow(refreshBtn, m + cardW - pad - 80, y + 8, 80, 28, TRUE);
    cards.push_back({cy, 44});
    y += 44 + 12;

    // 3. AUDIO & WASAPI
    MoveWindow(GetDlgItem(win, 1103), m, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    int thirdW = (cardW - 2 * pad - 24) / 3;
    MoveWindow(GetDlgItem(win, 1104), m + pad, y + 8, thirdW, 16, TRUE);
    MoveWindow(GetDlgItem(win, 1105), m + pad + thirdW + 12, y + 8, thirdW, 16, TRUE);
    MoveWindow(GetDlgItem(win, 1106), m + pad + 2 * (thirdW + 12), y + 8, thirdW, 16, TRUE);
    RECT txBox{m + pad, y + 26, m + pad + thirdW, y + 54};
    RECT rxBox{m + pad + thirdW + 12, y + 26, m + pad + 2 * thirdW + 12, y + 54};
    MoveWindow(txEdit, txBox.left + 6, txBox.top + 5, thirdW - 12, 18, TRUE);
    MoveWindow(rxEdit, rxBox.left + 6, rxBox.top + 5, thirdW - 12, 18, TRUE);
    inputBoxes.push_back({txBox, kColInput});
    inputBoxes.push_back({rxBox, kColInput});
    MoveWindow(latBox, m + pad + 2 * (thirdW + 12), y + 26, thirdW, 180, TRUE);

    MoveWindow(GetDlgItem(win, 1107), m + pad, y + 66, 120, 22, TRUE);
    MoveWindow(wasapiInBox, m + pad + 124, y + 62, cardW - 2 * pad - 124, 220, TRUE);
    MoveWindow(GetDlgItem(win, 1108), m + pad, y + 100, 120, 22, TRUE);
    MoveWindow(wasapiOutBox, m + pad + 124, y + 96, cardW - 2 * pad - 124, 220, TRUE);
    MoveWindow(GetDlgItem(win, 1109), m + pad, y + 132, 130, 20, TRUE);
    MoveWindow(GetDlgItem(win, 1110), m + cardW - pad - 120, y + 132, 120, 20, TRUE);
    cards.push_back({cy, 160});
    y += 160 + 12;

    // 4. TEST SIGNAL
    MoveWindow(GetDlgItem(win, 1111), m, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(toneBtn, m + pad, y + 7, cardW - 2 * pad - 96, 36, TRUE);
    MoveWindow(GetDlgItem(win, 1112), m + cardW - pad - 88, y + 15, 24, 20, TRUE);
    RECT toneBox{m + cardW - pad - 58, y + 11, m + cardW - pad, y + 39};
    MoveWindow(toneChEdit, toneBox.left + 6, toneBox.top + 5, 46, 18, TRUE);
    inputBoxes.push_back({toneBox, kColInput});
    cards.push_back({cy, 50});
    y += 50 + 12;

    // 5. FLOWS
    MoveWindow(GetDlgItem(win, 1113), m, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(GetDlgItem(win, 1114), m + pad, y + 9, 170, 20, TRUE);
    MoveWindow(flowValLbl, m + cardW - pad - 110, y + 9, 110, 20, TRUE);
    MoveWindow(followBtn, m + pad, y + 34, cardW - 2 * pad, 36, TRUE);
    cards.push_back({cy, 76});
    y += 76 + 12;

    // 6. CLOCK & STATUS
    MoveWindow(GetDlgItem(win, 1115), m, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(GetDlgItem(win, 1116), m + pad, y + 9, 200, 20, TRUE);
    MoveWindow(ptpBadgeLbl, m + cardW - pad - 90, y + 9, 90, 20, TRUE);
    MoveWindow(ptpLeaderBtn, m + pad, y + 34, cardW - 2 * pad, 36, TRUE);
    MoveWindow(telemLbl, m + pad, y + 74, cardW - 2 * pad, 18, TRUE);
    cards.push_back({cy, 98});
    y += 98 + 10;

    // Console log fills remaining space above footer
    int logH = std::max(60, h - kFooterH - 12 - y);
    RECT logBox{m, y, m + cardW, y + logH};
    inputBoxes.push_back({logBox, kColInput});
    MoveWindow(logEdit, logBox.left + 8, logBox.top + 6, cardW - 16, logH - 12, TRUE);

    // Footer button (Start/Stop right-aligned like macOS)
    int btnY = h - kFooterH + 11;
    MoveWindow(stopBtn, w - m - 210, btnY, 98, 32, TRUE);
    MoveWindow(startBtn, w - m - 104, btnY, 104, 32, TRUE);

    InvalidateRect(win, nullptr, FALSE);
}

void paint_chrome(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT cl{};
    GetClientRect(hwnd, &cl);
    int w = cl.right - cl.left;
    int h = cl.bottom - cl.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    // Canvas background
    FillRect(mem, &cl, brCanvas);

    // Header bar
    RECT hdr{0, 0, w, kHeaderH};
    FillRect(mem, &hdr, brPanel);
    HPEN linePen = CreatePen(PS_SOLID, 1, kColLine);
    HGDIOBJ oldPen = SelectObject(mem, linePen);
    MoveToEx(mem, 0, kHeaderH - 1, nullptr);
    LineTo(mem, w, kHeaderH - 1);

    // Header accent icon & title
    SetBkMode(mem, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(mem, fBold);
    SetTextColor(mem, kColText);
    if (gHdrIcon) {
        DrawIconEx(mem, 18, 12, gHdrIcon, 28, 28, 0, nullptr, DI_NORMAL);
    } else {
        RECT iconRc{20, 15, 42, 37};
        draw_round_rect(mem, iconRc, 6, kColAccent, kColAccent);
        DrawTextW(mem, L"~", -1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(mem, fTitle);
    const int titleX = gHdrIcon ? 54 : 52;
    RECT titleRc{titleX, 10, 240, 42};
    DrawTextW(mem, L"OpenDVS", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SIZE titleSz{};
    GetTextExtentPoint32W(mem, L"OpenDVS", 7, &titleSz);
    const std::wstring verStr = L"v" + widen(dvs::kVersionString);
    SelectObject(mem, fMono);
    SetTextColor(mem, kColMuted);
    RECT verRc{titleX + titleSz.cx + 10, 14, titleX + titleSz.cx + 120, 42};
    DrawTextW(mem, verStr.c_str(), -1, &verRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Running status pill on right of header
    COLORREF dotCol = isRunning ? kColGreen : kColMuted;
    HBRUSH dbr = CreateSolidBrush(dotCol);
    HPEN dpen = CreatePen(PS_SOLID, 1, dotCol);
    HGDIOBJ od = SelectObject(mem, dbr);
    HGDIOBJ op = SelectObject(mem, dpen);
    Ellipse(mem, w - 102, 21, w - 92, 31);
    SelectObject(mem, od);
    SelectObject(mem, op);
    DeleteObject(dbr);
    DeleteObject(dpen);

    SelectObject(mem, fMono);
    SetTextColor(mem, isRunning ? kColGreen : kColMuted);
    RECT stRc{w - 86, 15, w - 18, 37};
    DrawTextW(mem, isRunning ? L"RUNNING" : L"STOPPED", -1, &stRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // Raised rounded cards
    const int m = 20;
    for (const auto& c : cards) {
        RECT crc{m, c.y, w - m, c.y + c.h};
        draw_round_rect(mem, crc, 10, kColRaised, kColBorder);
    }

    // Modern rounded dark containers around borderless edit & log controls
    for (const auto& box : inputBoxes) {
        draw_round_rect(mem, box.rc, 8, box.bg, kColBorder);
    }

    // Footer bar
    RECT ftr{0, h - kFooterH, w, h};
    FillRect(mem, &ftr, brPanel);
    SelectObject(mem, linePen);
    MoveToEx(mem, 0, h - kFooterH, nullptr);
    LineTo(mem, w, h - kFooterH);

    SelectObject(mem, fMono);
    SetTextColor(mem, kColMuted);
    RECT fTxt{20, h - kFooterH + 14, w - 230, h - 12};
    DrawTextW(mem, L"AES67  \u00B7  RTP  \u00B7  SAP/SDP  \u00B7  PTPv2  \u00B7  WASAPI / WDM / ASIO", -1, &fTxt,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(mem, oldF);
    SelectObject(mem, oldPen);
    DeleteObject(linePen);

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        win = hwnd;
        enable_dark_theme_apis(hwnd);

        brCanvas = CreateSolidBrush(kColCanvas);
        brPanel = CreateSolidBrush(kColPanel);
        brRaised = CreateSolidBrush(kColRaised);
        brInput = CreateSolidBrush(kColInput);

        fTitle = CreateFontW(-20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fSection = CreateFontW(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fBody = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fCaption = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fMono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

        // Section headers (painted on kColCanvas)
        add(L"STATIC", L"DEVICE", 0, 1100, fSection);
        add(L"STATIC", L"NETWORK", 0, 1102, fSection);
        add(L"STATIC", L"AUDIO & WINDOWS BRIDGES", 0, 1103, fSection);
        add(L"STATIC", L"TEST SIGNAL", 0, 1111, fSection);
        add(L"STATIC", L"FLOWS", 0, 1113, fSection);
        add(L"STATIC", L"CLOCK & STATUS", 0, 1115, fSection);

        // Card labels (painted on kColRaised)
        add(L"STATIC", L"Device name", 0, 1101, fBody);
        add(L"STATIC", L"TX channels", 0, 1104, fCaption);
        add(L"STATIC", L"RX channels", 0, 1105, fCaption);
        add(L"STATIC", L"Latency", 0, 1106, fCaption);
        add(L"STATIC", L"WASAPI In (TX)", 0, 1107, fBody);
        add(L"STATIC", L"WASAPI Out (RX)", 0, 1108, fBody);
        add(L"STATIC", L"Sample rate", 0, 1109, fBody);
        add(L"STATIC", L"48,000 Hz", SS_RIGHT, 1110, fMono);
        add(L"STATIC", L"Ch", 0, 1112, fCaption);
        add(L"STATIC", L"TX flow (8 ch each)", 0, 1114, fBody);
        flowValLbl = add(L"STATIC", L"2 x 8 ch", SS_RIGHT, ID_FLOW_VAL, fMono);
        add(L"STATIC", L"PTPv2 (IEEE 1588-2008)", 0, 1116, fBody);
        ptpBadgeLbl = add(L"STATIC", L"FREE", SS_RIGHT, ID_PTP_BADGE, fMono);
        telemLbl = add(L"STATIC", liveTelem.c_str(), SS_LEFTNOWORDWRAP, ID_TELEM, fMono);

        // Interactive controls
        nameEdit = add(WC_EDITW, savedCfg.device_name.c_str(), ES_AUTOHSCROLL | ES_RIGHT, NAME, fBody);
        ifaceBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IFACE, fBody);
        refreshBtn = add(WC_BUTTON, L"Refresh", BS_OWNERDRAW, REFRESH, fBold);

        txEdit = add(WC_EDITW, savedCfg.tx.c_str(), ES_NUMBER | ES_CENTER, TX, fBody);
        rxEdit = add(WC_EDITW, savedCfg.rx.c_str(), ES_NUMBER | ES_CENTER, RX, fBody);
        latBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP, LAT, fBody);
        for (auto s : {L"4 ms", L"6 ms", L"10 ms"}) SendMessageW(latBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        SendMessageW(latBox, CB_SETCURSEL, savedCfg.latency_idx, 0);

        wasapiInBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, WASAPI_IN, fBody);
        wasapiOutBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, WASAPI_OUT, fBody);

        toneBtn = add(WC_BUTTON, L"", BS_OWNERDRAW, TONE, fBody);
        toneChEdit = add(WC_EDITW, savedCfg.tone_ch.c_str(), ES_NUMBER | ES_CENTER, TONE_CH, fBody);
        followBtn = add(WC_BUTTON, L"", BS_OWNERDRAW, FOLLOW, fBody);
        ptpLeaderBtn = add(WC_BUTTON, L"", BS_OWNERDRAW, PTP_LEADER, fBody);

        startBtn = add(WC_BUTTON, L"Start", BS_OWNERDRAW, START, fBold);
        stopBtn = add(WC_BUTTON, L"Stop", BS_OWNERDRAW, STOP, fBold);

        logEdit = add(WC_EDITW, L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
                      LOG, fMono);

        for (HWND c : {ifaceBox, latBox, wasapiInBox, wasapiOutBox}) setup_modern_combo(c);
        for (HWND e : {nameEdit, txEdit, rxEdit, toneChEdit, logEdit}) set_ctrl_theme(e, L"DarkMode_Explorer");

        update_flow_label();
        refresh();
        set_running(false);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 620;
        mmi->ptMinTrackSize.y = 660;
        return 0;
    }
    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_chrome(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        int id = GetDlgCtrlID(ctrl);
        SetBkMode(hdc, TRANSPARENT);
        // Section headers & log edit
        if (ctrl == logEdit) {
            SetBkColor(hdc, kColInput);
            SetTextColor(hdc, kColText);
            return reinterpret_cast<INT_PTR>(brInput);
        }
        if (id == 1100 || id == 1102 || id == 1103 || id == 1111 || id == 1113 || id == 1115) {
            SetTextColor(hdc, kColAccent);
            return reinterpret_cast<INT_PTR>(brCanvas);
        }
        if (id == ID_PTP_BADGE) {
            if (ptpState == L"LOCKED") SetTextColor(hdc, kColGreen);
            else if (ptpState == L"LEADER") SetTextColor(hdc, kColBlue);
            else SetTextColor(hdc, kColOrange);
            return reinterpret_cast<INT_PTR>(brRaised);
        }
        if (id == 1104 || id == 1105 || id == 1106 || id == 1112 || id == ID_TELEM) {
            SetTextColor(hdc, kColMuted);
            return reinterpret_cast<INT_PTR>(brRaised);
        }
        SetTextColor(hdc, kColText);
        return reinterpret_cast<INT_PTR>(brRaised);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, kColInput);
        SetTextColor(hdc, kColText);
        return reinterpret_cast<INT_PTR>(brInput);
    }
    case WM_MEASUREITEM: {
        auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (mis && mis->CtlType == ODT_COMBOBOX) {
            mis->itemHeight = 26;
            return TRUE;
        }
        return FALSE;
    }
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (!dis) return FALSE;
        switch (dis->CtlID) {
        case IFACE:
        case LAT:
        case WASAPI_IN:
        case WASAPI_OUT:
            draw_combo_item(dis);
            return TRUE;
        case REFRESH:
            draw_button(dis, kColRaised, kColInput, kColBorder, L"Refresh");
            return TRUE;
        case START:
            draw_button(dis, kColPanel, kColAccent, kColAccent, L"Start");
            return TRUE;
        case STOP:
            draw_button(dis, kColPanel, kColRed, kColRed, L"Stop");
            return TRUE;
        case TONE:
            draw_toggle(dis, optTone, L"Send 1 kHz test tone", L"Replaces virtual device output while running.");
            return TRUE;
        case FOLLOW:
            draw_toggle(dis, optFollow, L"Auto-follow discovered AES67 RX flows", L"Subscribe matching LAN streams to free RX channels.");
            return TRUE;
        case PTP_LEADER:
            draw_toggle(dis, optPtpLeader, L"PTP Leader fallback", L"Act as PTPv2 Grandmaster when no Dante clock exists.");
            return TRUE;
        }
        return FALSE;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if ((id == IFACE || id == LAT || id == WASAPI_IN || id == WASAPI_OUT) &&
            (code == CBN_DROPDOWN || code == CBN_CLOSEUP || code == CBN_SELCHANGE)) {
            if (lp) InvalidateRect(reinterpret_cast<HWND>(lp), nullptr, FALSE);
        }
        if (id == TX && code == EN_CHANGE) {
            update_flow_label();
        } else if (id == REFRESH) {
            refresh();
        } else if (id == TONE) {
            optTone = !optTone;
            InvalidateRect(toneBtn, nullptr, FALSE);
        } else if (id == FOLLOW) {
            optFollow = !optFollow;
            InvalidateRect(followBtn, nullptr, FALSE);
        } else if (id == PTP_LEADER) {
            optPtpLeader = !optPtpLeader;
            InvalidateRect(ptpLeaderBtn, nullptr, FALSE);
        } else if (id == START) {
            start_daemon();
        } else if (id == STOP) {
            stop_daemon();
        }
        return 0;
    }
    case WM_LOG: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (s) { log_append(*s); delete s; }
        return 0;
    }
    case WM_EXIT:
        if (child.hProcess && WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(child.hProcess, &code);
            log_append(L"Daemon exited (code " + std::to_wstring(code) + L").\r\n");
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
            child = PROCESS_INFORMATION{};
            liveTelem = L"Exited (code " + std::to_wstring(code) + L")";
            if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());
            set_running(false);
        }
        return 0;
    case WM_CLOSE:
        save_config();
        stop_daemon();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        for (HFONT f : {fTitle, fSection, fBody, fBold, fCaption, fMono}) if (f) DeleteObject(f);
        for (HBRUSH b : {brCanvas, brPanel, brRaised, brInput}) if (b) DeleteObject(b);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    load_config();
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);

    HICON bigIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    gHdrIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 28, 28, LR_DEFAULTCOLOR));

    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = bigIcon ? bigIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"OpenDVSControlPanel";
    if (!RegisterClassW(&wc)) return 1;

    int w = (savedCfg.win_w >= 620) ? savedCfg.win_w : 720;
    int h = (savedCfg.win_h >= 660) ? savedCfg.win_h : 780;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (savedCfg.win_x != CW_USEDEFAULT && savedCfg.win_y != CW_USEDEFAULT) {
        RECT rc{savedCfg.win_x, savedCfg.win_y, savedCfg.win_x + w, savedCfg.win_y + h};
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL) != nullptr) {
            x = savedCfg.win_x;
            y = savedCfg.win_y;
        }
    }

    const std::wstring winTitle = L"OpenDVS v" + widen(dvs::kVersionString) + L" - AES67 Control Panel";
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, winTitle.c_str(),
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                x, y, w, h, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    ShowWindow(hwnd, savedCfg.win_max ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(hwnd);

    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return static_cast<int>(m.wParam);
}
