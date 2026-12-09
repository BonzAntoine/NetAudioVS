// NetAudioVS native Windows control panel — dark card UI matching the macOS app.
// Zero extra GUI dependencies; pure Win32 + GDI + optional Win10/11 DWM/UxTheme dark hints.
#include <windows.h>
#include <commctrl.h>
#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"
#include "dvs/wasapi_bridge.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr int IFACE = 1001, TX = 1002, RX = 1003, LAT = 1004, TONE = 1005, FOLLOW = 1006;
constexpr int START = 1007, STOP = 1008, REFRESH = 1009, WASAPI_IN = 1011, WASAPI_OUT = 1012;
constexpr int NAME = 1013, TONE_CH = 1014, PTP_LEADER = 1015;
constexpr int ID_FLOW_VAL = 1120, ID_PTP_BADGE = 1121, ID_TELEM = 1122, ID_HDR_STATUS = 1123;
constexpr UINT WM_LOG = WM_APP + 1, WM_EXIT = WM_APP + 2, WM_MATRIX_SYNC = WM_APP + 3, WM_METER = WM_APP + 4;
constexpr int ID_LEVELS_HDR = 1117, ID_MTX_HDR = 1118;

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
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

HWND win = nullptr, matrixWin = nullptr;
HWND ifaceBox = nullptr, refreshBtn = nullptr, nameEdit = nullptr, chModeBox = nullptr;
constexpr int kChPresets[] = {2, 4, 8, 16, 32, 48, 64};
HWND latBox = nullptr, toneBtn = nullptr, toneChEdit = nullptr, followBtn = nullptr, ptpLeaderBtn = nullptr;
HWND wasapiInBox = nullptr, wasapiOutBox = nullptr, startBtn = nullptr, stopBtn = nullptr;
HWND flowValLbl = nullptr, ptpBadgeLbl = nullptr, telemLbl = nullptr;

HFONT fTitle = nullptr, fSection = nullptr, fBody = nullptr, fCaption = nullptr, fMono = nullptr, fBold = nullptr;
HBRUSH brCanvas = nullptr, brPanel = nullptr, brRaised = nullptr, brInput = nullptr;
HICON gHdrIcon = nullptr;

PROCESS_INFORMATION child{};
HANDLE childStdin = nullptr;
bool isRunning = false;
bool optTone = false;
bool optFollow = true;
bool optPtpLeader = false;
std::wstring ptpState = L"FREE";
std::wstring liveTelem = L"Idle - select interface and press Start";

struct DiscoveredStream {
    std::string id;
    std::string session_name;
    std::string origin_ip;
    std::string multicast_ip;
    uint16_t rtp_port = 5004;
    uint16_t channels = 8;
    uint32_t sample_rate = 48000;
    uint16_t bit_depth = 24;
    bool is_local = false;
    std::vector<std::string> labels;
};

struct MatrixPatch {
    uint16_t local_rx_ch = 0; // 0-based
    std::string mcast_ip;
    uint16_t port = 5004;
    uint16_t stream_ch = 8;
    uint16_t src_ch = 0; // 0-based
    std::string src_device;
    uint32_t sample_rate = 48000;
    uint16_t bit_depth = 24;
};

struct TxColItem {
    std::string group_key;
    std::string group_title;
    std::string label;
    std::string mcast_ip;
    uint16_t port = 5004;
    uint16_t stream_ch = 8;
    uint16_t ch = 0;
    uint32_t sample_rate = 48000;
    uint16_t bit_depth = 24;
    int x = 0;
    int w = 30;
    bool is_phantom = false;
};

struct TxGroupSpan {
    std::string title;
    std::string mcast_ip;
    uint16_t port = 5004;
    uint16_t stream_ch = 8;
    uint32_t sample_rate = 48000;
    uint16_t bit_depth = 24;
    int start_col = 0;
    int col_count = 0;
    int x = 0;
    int w = 240;
    bool is_phantom = false;
};

std::mutex protoMu;
std::vector<DiscoveredStream> stagedStreams;
std::vector<MatrixPatch> stagedPatches;
bool hasStagedPatches = false;
uint64_t stagedTxSig = 0;
uint64_t stagedRxSig = 0;
uint64_t stagedLateTicks = 0;
std::string stagedPtpGm;
std::vector<uint8_t> stagedTxLvl;
std::vector<uint8_t> stagedRxLvl;

// Display meter levels (0 = silent, 1..254 = -60..0 dBFS, 255 = clip), decayed on the UI thread.
std::vector<uint8_t> liveTxLvl;
std::vector<uint8_t> liveRxLvl;
RECT meterCardRc{};

std::vector<DiscoveredStream> remoteStreams;
std::vector<MatrixPatch> savedPatches;
std::vector<TxColItem> mtxCols;
std::vector<TxGroupSpan> mtxGroups;
uint64_t liveTxSigMask = 0;
uint64_t liveRxSigMask = 0;
uint64_t liveLateTicks = 0;
std::string livePtpGm;
int mtxScrollX = 0, mtxScrollY = 0;
int mtxHoverCol = -1, mtxHoverRow = -1;

struct WasapiChoice { bool enabled = false; bool loopback = false; std::string id; };
struct SavedConfig {
    std::string iface_ip;
    std::wstring device_name = L"NetAudioVS";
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

std::wstring routing_path() {
    wchar_t appdata[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? (std::wstring(appdata) + L"\\NetAudioVS") : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\routing.txt";
}

std::vector<std::string> split_char(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (true) {
        size_t next = s.find(sep, pos);
        out.push_back(s.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return out;
}

std::string clean_tab(std::string s) {
    for (char& c : s) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    return s;
}

void save_routing() {
    std::ofstream out(narrow(routing_path()), std::ios::binary | std::ios::trunc);
    if (!out) return;
    for (const auto& p : savedPatches) {
        out << (p.local_rx_ch + 1) << '\t' << clean_tab(p.mcast_ip) << '\t' << p.port << '\t'
            << p.stream_ch << '\t' << (p.src_ch + 1) << '\t' << clean_tab(p.src_device) << '\t'
            << p.sample_rate << '\t' << p.bit_depth << '\n';
    }
}

void load_routing() {
    savedPatches.clear();
    std::ifstream in(narrow(routing_path()), std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty()) continue;
        const auto f = split_char(line, '\t');
        if (f.size() < 5) continue;
        const int local = std::atoi(f[0].c_str());
        const int port = std::atoi(f[2].c_str());
        const int sch = std::atoi(f[3].c_str());
        const int src = std::atoi(f[4].c_str());
        if (local <= 0 || local > 64 || f[1].empty() || port <= 0 || sch <= 0 || src <= 0 || src > sch) continue;
        MatrixPatch p;
        p.local_rx_ch = static_cast<uint16_t>(local - 1);
        p.mcast_ip = f[1];
        p.port = static_cast<uint16_t>(port);
        p.stream_ch = static_cast<uint16_t>(sch);
        p.src_ch = static_cast<uint16_t>(src - 1);
        if (f.size() >= 6) p.src_device = f[5];
        if (f.size() >= 7 && std::atoi(f[6].c_str()) > 0) p.sample_rate = static_cast<uint32_t>(std::atoi(f[6].c_str()));
        if (f.size() >= 8 && std::atoi(f[7].c_str()) > 0) p.bit_depth = static_cast<uint16_t>(std::atoi(f[7].c_str()));
        savedPatches.push_back(std::move(p));
    }
}

void send_daemon_cmd(const std::string& cmd) {
    if (!isRunning || !childStdin) return;
    std::string payload = cmd + "\n";
    DWORD written = 0;
    WriteFile(childStdin, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
}

std::wstring value(HWND h);

int channel_preset_index(int ch) {
    constexpr int count = static_cast<int>(sizeof(kChPresets) / sizeof(kChPresets[0]));
    for (int i = 0; i < count; ++i) {
        if (ch <= kChPresets[i]) return i;
    }
    return count - 1;
}

int selected_channel_count() {
    if (!chModeBox) return 16;
    constexpr int count = static_cast<int>(sizeof(kChPresets) / sizeof(kChPresets[0]));
    const LRESULT sel = SendMessageW(chModeBox, CB_GETCURSEL, 0, 0);
    if (sel >= 0 && sel < count) return kChPresets[sel];
    return 16;
}

int matrix_rx_count() {
    return selected_channel_count();
}

void rebuild_matrix_columns() {
    mtxCols.clear();
    mtxGroups.clear();

    int curX = 0;
    auto append_group = [&](const std::string& title, const std::string& mcast, uint16_t port,
                            uint16_t chs, uint32_t rate, uint16_t depth,
                            const std::vector<std::string>& labels, bool phantom) {
        const int count = std::max<int>(1, chs);
        const int colW = std::max(30, (216 + count - 1) / count);
        TxGroupSpan g;
        g.title = title;
        g.mcast_ip = mcast;
        g.port = port;
        g.stream_ch = chs;
        g.sample_rate = rate;
        g.bit_depth = depth;
        g.start_col = static_cast<int>(mtxCols.size());
        g.col_count = count;
        g.x = curX;
        g.w = count * colW;
        g.is_phantom = phantom;
        for (uint16_t c = 0; c < chs; ++c) {
            TxColItem item;
            item.group_key = mcast + ":" + std::to_string(port);
            item.group_title = title;
            item.label = (c < labels.size()) ? labels[c] : std::string{};
            item.mcast_ip = mcast;
            item.port = port;
            item.stream_ch = chs;
            item.ch = c;
            item.sample_rate = rate;
            item.bit_depth = depth;
            item.x = curX + static_cast<int>(c) * colW;
            item.w = colW;
            item.is_phantom = phantom;
            mtxCols.push_back(std::move(item));
        }
        curX += g.w;
        mtxGroups.push_back(std::move(g));
    };

    for (const auto& s : remoteStreams) {
        if (s.is_local) continue;
        append_group(s.session_name.empty() ? s.multicast_ip : s.session_name,
                     s.multicast_ip, s.rtp_port, s.channels, s.sample_rate, s.bit_depth, s.labels, false);
    }
    for (const auto& p : savedPatches) {
        bool exists = false;
        for (const auto& g : mtxGroups) {
            if (g.mcast_ip == p.mcast_ip && g.port == p.port) { exists = true; break; }
        }
        if (!exists) {
            std::string title = p.src_device.empty() ? (p.mcast_ip + " (offline)") : (p.src_device + " (offline)");
            append_group(title, p.mcast_ip, p.port, p.stream_ch, p.sample_rate, p.bit_depth, {}, true);
        }
    }
}

std::wstring config_path() {
    wchar_t appdata[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? (std::wstring(appdata) + L"\\NetAudioVS") : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

std::wstring ini_get(const std::wstring& path, const wchar_t* key, const wchar_t* def) {
    wchar_t buf[1024]{};
    GetPrivateProfileStringW(L"NetAudioVS", key, def, buf, 1024, path.c_str());
    return buf;
}

int ini_get_int(const std::wstring& path, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(L"NetAudioVS", key, def, path.c_str()));
}

void ini_set(const std::wstring& path, const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(L"NetAudioVS", key, val.c_str(), path.c_str());
}

void load_config() {
    std::wstring p = config_path();
    savedCfg.iface_ip = narrow(ini_get(p, L"InterfaceIp", L""));
    savedCfg.device_name = ini_get(p, L"DeviceName", L"NetAudioVS");
    if (savedCfg.device_name == L"NetAudioVS-Church") savedCfg.device_name = L"NetAudioVS";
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
    const std::wstring chStr = std::to_wstring(selected_channel_count());
    savedCfg.tx = chStr;
    savedCfg.rx = chStr;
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
    int tx = selected_channel_count();
    int flows = (tx + 7) / 8;
    std::wstring txt = std::to_wstring(flows) + L" x 8 ch";
    SetWindowTextW(flowValLbl, txt.c_str());
}

void update_ptp_badge() {
    if (!ptpBadgeLbl) return;
    std::wstring txt = ptpState;
    if (!livePtpGm.empty() && (ptpState == L"LOCKED" || ptpState == L"LEADER")) {
        txt += L" \u00B7 " + widen(livePtpGm);
    }
    SetWindowTextW(ptpBadgeLbl, txt.c_str());
    InvalidateRect(ptpBadgeLbl, nullptr, TRUE);
}

void log_append(const std::wstring& s) {
    std::wstring trimmed = s;
    while (!trimmed.empty() && (trimmed.back() == L'\r' || trimmed.back() == L'\n')) trimmed.pop_back();
    if (trimmed.empty()) return;

    liveTelem = trimmed;
    if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());

    auto p = trimmed.find(L"ptp=");
    if (p != std::wstring::npos) {
        auto rest = trimmed.substr(p + 4);
        auto sp = rest.find_first_of(L" \r\n");
        std::wstring st = rest.substr(0, sp);
        for (auto& ch : st) ch = static_cast<wchar_t>(towupper(ch));
        if (!st.empty() && st != ptpState) {
            ptpState = st;
            update_ptp_badge();
        }
    }
}

void set_running(bool on) {
    isRunning = on;
    for (HWND h : {ifaceBox, refreshBtn, nameEdit, chModeBox, latBox,
                   toneBtn, toneChEdit, ptpLeaderBtn, wasapiInBox, wasapiOutBox, startBtn}) {
        EnableWindow(h, !on);
    }
    EnableWindow(stopBtn, on);
    if (!on) {
        ptpState = L"FREE";
        livePtpGm.clear();
        update_ptp_badge();
        liveTxSigMask = 0;
        liveRxSigMask = 0;
        liveLateTicks = 0;
        liveTxLvl.clear();
        liveRxLvl.clear();
    }
    InvalidateRect(win, nullptr, FALSE);
    InvalidateRect(startBtn, nullptr, TRUE);
    InvalidateRect(stopBtn, nullptr, TRUE);
    InvalidateRect(toneBtn, nullptr, TRUE);
    InvalidateRect(followBtn, nullptr, TRUE);
    InvalidateRect(ptpLeaderBtn, nullptr, TRUE);
    if (matrixWin) InvalidateRect(matrixWin, nullptr, FALSE);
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

void handle_proto_line(const std::string& raw,
                       std::vector<DiscoveredStream>& curStreams,
                       std::vector<MatrixPatch>& curPatches) {
    std::string line = raw;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) return;
    if (line == "@STREAMS_BEGIN") {
        curStreams.clear();
    } else if (line.rfind("@STREAM\t", 0) == 0) {
        const auto f = split_char(line, '\t');
        if (f.size() >= 10) {
            DiscoveredStream s;
            s.id = f[1];
            s.session_name = f[2];
            s.origin_ip = f[3];
            s.multicast_ip = f[4];
            s.rtp_port = static_cast<uint16_t>(std::atoi(f[5].c_str()));
            s.channels = static_cast<uint16_t>(std::atoi(f[6].c_str()));
            s.sample_rate = static_cast<uint32_t>(std::atoi(f[7].c_str()));
            s.bit_depth = static_cast<uint16_t>(std::atoi(f[8].c_str()));
            s.is_local = (std::atoi(f[9].c_str()) != 0);
            if (f.size() >= 11 && !f[10].empty()) s.labels = split_char(f[10], ',');
            curStreams.push_back(std::move(s));
        }
    } else if (line == "@STREAMS_END") {
        {
            std::lock_guard<std::mutex> lk(protoMu);
            stagedStreams = curStreams;
        }
        PostMessageW(win, WM_MATRIX_SYNC, 0, 0);
    } else if (line == "@PATCH_BEGIN") {
        curPatches.clear();
    } else if (line.rfind("@PATCH\t", 0) == 0) {
        const auto f = split_char(line, '\t');
        if (f.size() >= 6) {
            const int local = std::atoi(f[1].c_str());
            const int port = std::atoi(f[3].c_str());
            const int src = std::atoi(f[4].c_str());
            const int sch = std::atoi(f[5].c_str());
            if (local > 0 && src > 0 && sch > 0) {
                MatrixPatch p;
                p.local_rx_ch = static_cast<uint16_t>(local - 1);
                p.mcast_ip = f[2];
                p.port = static_cast<uint16_t>(port);
                p.src_ch = static_cast<uint16_t>(src - 1);
                p.stream_ch = static_cast<uint16_t>(sch);
                if (f.size() >= 7) p.src_device = f[6];
                curPatches.push_back(std::move(p));
            }
        }
    } else if (line == "@PATCH_END") {
        {
            std::lock_guard<std::mutex> lk(protoMu);
            stagedPatches = curPatches;
            hasStagedPatches = true;
        }
        PostMessageW(win, WM_MATRIX_SYNC, 0, 0);
    } else if (line.rfind("@SIG\t", 0) == 0) {
        const auto f = split_char(line, '\t');
        if (f.size() >= 4) {
            std::lock_guard<std::mutex> lk(protoMu);
            stagedTxSig = _strtoui64(f[1].c_str(), nullptr, 16);
            stagedRxSig = _strtoui64(f[2].c_str(), nullptr, 16);
            stagedLateTicks = _strtoui64(f[3].c_str(), nullptr, 10);
            if (f.size() >= 5) stagedPtpGm = f[4];
        }
    } else if (line.rfind("@MTR\t", 0) == 0) {
        const auto f = split_char(line, '\t');
        if (f.size() >= 5) {
            auto decode = [](const std::string& hex, int n) {
                n = std::clamp(n, 0, static_cast<int>(dvs::kMaxChannels));
                std::vector<uint8_t> v(static_cast<size_t>(n), 0);
                for (int i = 0; i < n && static_cast<size_t>(i * 2 + 1) < hex.size(); ++i) {
                    v[static_cast<size_t>(i)] = static_cast<uint8_t>(
                        std::strtoul(hex.substr(static_cast<size_t>(i) * 2, 2).c_str(), nullptr, 16));
                }
                return v;
            };
            {
                std::lock_guard<std::mutex> lk(protoMu);
                stagedTxLvl = decode(f[3], std::atoi(f[1].c_str()));
                stagedRxLvl = decode(f[4], std::atoi(f[2].c_str()));
            }
            PostMessageW(win, WM_METER, 0, 0);
        }
    }
}

DWORD WINAPI pipe_reader(void* arg) {
    HANDLE pipe = static_cast<HANDLE>(arg);
    char b[2048];
    DWORD n = 0;
    std::string pending;
    std::vector<DiscoveredStream> curStreams;
    std::vector<MatrixPatch> curPatches;
    while (ReadFile(pipe, b, sizeof(b), &n, nullptr) && n) {
        pending.append(b, n);
        size_t e;
        while ((e = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, e + 1);
            pending.erase(0, e + 1);
            if (!line.empty() && line[0] == '@') {
                handle_proto_line(line, curStreams, curPatches);
            } else {
                auto* s = new(std::nothrow) std::wstring(widen(line));
                if (!s || !PostMessageW(win, WM_LOG, 0, reinterpret_cast<LPARAM>(s))) delete s;
            }
        }
    }
    CloseHandle(pipe);
    PostMessageW(win, WM_EXIT, 0, 0);
    return 0;
}

void sync_matrix_scrollbars();

void stop_daemon() {
    if (childStdin) {
        const char quitCmd[] = "QUIT\n";
        DWORD wr = 0;
        WriteFile(childStdin, quitCmd, sizeof(quitCmd) - 1, &wr, nullptr);
        CloseHandle(childStdin);
        childStdin = nullptr;
    }
    if (!child.hProcess) return;
    if (WaitForSingleObject(child.hProcess, 800) == WAIT_TIMEOUT) {
        TerminateProcess(child.hProcess, 0);
        WaitForSingleObject(child.hProcess, 2000);
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    child = PROCESS_INFORMATION{};
    liveTelem = L"Stopped";
    if (telemLbl) SetWindowTextW(telemLbl, liveTelem.c_str());
    set_running(false);
    if (optFollow) {
        load_routing();
        rebuild_matrix_columns();
        if (matrixWin) { sync_matrix_scrollbars(); InvalidateRect(matrixWin, nullptr, FALSE); }
    }
    log_append(L"Daemon stopped.\r\n");
}

void start_daemon() {
    if (child.hProcess) return;
    LRESULT sel = SendMessageW(ifaceBox, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR || static_cast<size_t>(sel) >= interfaces.size()) {
        MessageBoxW(win, L"Select a network interface first.", L"NetAudioVS", MB_ICONWARNING);
        return;
    }
    const std::wstring chStr = std::to_wstring(selected_channel_count());
    auto tx = chStr, rx = chStr, name = value(nameEdit), toneCh = value(toneChEdit);
    LRESULT li = SendMessageW(latBox, CB_GETCURSEL, 0, 0);
    if (tx.empty() || rx.empty() || li == CB_ERR) {
        MessageBoxW(win, L"Set TX/RX channels and latency.", L"NetAudioVS", MB_ICONWARNING);
        return;
    }
    save_config();
    save_routing();

    auto exe = sibling(L"netaudiovs.exe");
    if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(win, L"netaudiovs.exe missing. Run build_windows.cmd first.", L"NetAudioVS", MB_ICONERROR);
        return;
    }

    const wchar_t* lats[] = {L"4", L"6", L"10"};
    std::wstring cmd = L"\"" + exe + L"\" run --control --iface \"" + widen(interfaces[sel].ipv4) +
        L"\" --tx " + tx + L" --rx " + rx + L" --latency " + lats[li];
    if (!name.empty()) cmd += L" --name \"" + name + L"\"";
    if (optTone) {
        cmd += L" --tone";
        if (!toneCh.empty()) cmd += L" --tone-ch " + toneCh;
    }
    if (optFollow) {
        cmd += L" --rx-follow";
    } else {
        const int rxCap = std::max(1, _wtoi(rx.c_str()));
        for (const auto& p : savedPatches) {
            if (p.local_rx_ch >= rxCap) continue;
            cmd += L" --rx-patch \"" + widen(p.mcast_ip) + L":" + std::to_wstring(p.port) + L":" +
                   std::to_wstring(p.stream_ch) + L":" + std::to_wstring(p.src_ch + 1) + L":" +
                   std::to_wstring(p.local_rx_ch + 1) + L":" + std::to_wstring(p.sample_rate) + L":" +
                   std::to_wstring(p.bit_depth) + L"\"";
        }
    }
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
    HANDLE rd = nullptr, wr = nullptr, inRd = nullptr, inWr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { log_append(L"ERROR: cannot create log pipe.\r\n"); return; }
    if (!CreatePipe(&inRd, &inWr, &sa, 0)) { CloseHandle(rd); CloseHandle(wr); log_append(L"ERROR: cannot create control pipe.\r\n"); return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWr, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = inRd;

    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &child)) {
        CloseHandle(rd); CloseHandle(wr);
        CloseHandle(inRd); CloseHandle(inWr);
        log_append(L"ERROR: cannot start daemon.\r\n");
        return;
    }
    CloseHandle(wr);
    CloseHandle(inRd);
    childStdin = inWr;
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
        if (!GetPropW(hwnd, L"NetAudioVSHover")) {
            SetPropW(hwnd, L"NetAudioVSHover", reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (GetPropW(hwnd, L"NetAudioVSHover")) {
            RemovePropW(hwnd, L"NetAudioVSHover");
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
            const bool hovered = GetPropW(hwnd, L"NetAudioVSHover") != nullptr;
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
        RemovePropW(hwnd, L"NetAudioVSHover");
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
    const int gap = 16;
    const int pad = 12;
    const int chN = selected_channel_count();
    const int rightW = (chN > 32) ? 300 : 250;
    const int centerW = 440;
    const int topY = kHeaderH + 14;
    const int botY = h - kFooterH - 12;
    const int bodyH = std::max(300, botY - topY);

    const int rightX = std::max(400, w - gap - rightW);
    const int centerX = std::max(320, rightX - gap - centerW);
    const int leftX = gap;
    const int leftW = std::max(280, centerX - gap - leftX);
    const int cardW = centerW;
    cards.clear();
    inputBoxes.clear();

    // Left Pane: Embedded Routing Matrix (TX x RX)
    MoveWindow(GetDlgItem(win, ID_MTX_HDR), leftX, topY, leftW, 18, TRUE);
    if (matrixWin) {
        MoveWindow(matrixWin, leftX, topY + 22, leftW, std::max(200, bodyH - 22), TRUE);
    }

    // Center Pane: Control Panel Cards (x = centerX, w = cardW)
    int y = topY;

    // 1. DEVICE
    MoveWindow(GetDlgItem(win, 1100), centerX, y, cardW, 18, TRUE);
    y += 22;
    int cy = y;
    MoveWindow(GetDlgItem(win, 1101), centerX + pad, y + 12, 120, 22, TRUE);
    RECT nameBox{centerX + cardW - pad - 246, y + 8, centerX + cardW - pad, y + 36};
    MoveWindow(nameEdit, nameBox.left + 8, nameBox.top + 5, 230, 18, TRUE);
    inputBoxes.push_back({nameBox, kColInput});
    cards.push_back({centerX, cy, cardW, 44});
    y += 44 + 12;

    // 2. NETWORK
    MoveWindow(GetDlgItem(win, 1102), centerX, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(ifaceBox, centerX + pad, y + 8, cardW - 2 * pad - 88, 220, TRUE);
    MoveWindow(refreshBtn, centerX + cardW - pad - 80, y + 8, 80, 28, TRUE);
    cards.push_back({centerX, cy, cardW, 44});
    y += 44 + 12;

    // 3. AUDIO & WASAPI
    MoveWindow(GetDlgItem(win, 1103), centerX, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    int halfW = (cardW - 2 * pad - 12) / 2;
    MoveWindow(GetDlgItem(win, 1104), centerX + pad, y + 8, halfW, 16, TRUE);
    MoveWindow(GetDlgItem(win, 1106), centerX + pad + halfW + 12, y + 8, halfW, 16, TRUE);
    MoveWindow(chModeBox, centerX + pad, y + 26, halfW, 260, TRUE);
    MoveWindow(latBox, centerX + pad + halfW + 12, y + 26, halfW, 180, TRUE);

    MoveWindow(GetDlgItem(win, 1107), centerX + pad, y + 66, 120, 22, TRUE);
    MoveWindow(wasapiInBox, centerX + pad + 124, y + 62, cardW - 2 * pad - 124, 220, TRUE);
    MoveWindow(GetDlgItem(win, 1108), centerX + pad, y + 100, 120, 22, TRUE);
    MoveWindow(wasapiOutBox, centerX + pad + 124, y + 96, cardW - 2 * pad - 124, 220, TRUE);
    MoveWindow(GetDlgItem(win, 1109), centerX + pad, y + 132, 130, 20, TRUE);
    MoveWindow(GetDlgItem(win, 1110), centerX + cardW - pad - 120, y + 132, 120, 20, TRUE);
    cards.push_back({centerX, cy, cardW, 160});
    y += 160 + 12;

    // 4. TEST SIGNAL
    MoveWindow(GetDlgItem(win, 1111), centerX, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(toneBtn, centerX + pad, y + 7, cardW - 2 * pad - 96, 36, TRUE);
    MoveWindow(GetDlgItem(win, 1112), centerX + cardW - pad - 88, y + 15, 24, 20, TRUE);
    RECT toneBox{centerX + cardW - pad - 58, y + 11, centerX + cardW - pad, y + 39};
    MoveWindow(toneChEdit, toneBox.left + 6, toneBox.top + 5, 46, 18, TRUE);
    inputBoxes.push_back({toneBox, kColInput});
    cards.push_back({centerX, cy, cardW, 50});
    y += 50 + 12;

    // 5. FLOWS
    MoveWindow(GetDlgItem(win, 1113), centerX, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(GetDlgItem(win, 1114), centerX + pad, y + 9, 170, 20, TRUE);
    MoveWindow(flowValLbl, centerX + cardW - pad - 110, y + 9, 110, 20, TRUE);
    MoveWindow(followBtn, centerX + pad, y + 34, cardW - 2 * pad, 36, TRUE);
    cards.push_back({centerX, cy, cardW, 76});
    y += 76 + 12;

    // 6. CLOCK & STATUS (single-row latest status, matching macOS)
    MoveWindow(GetDlgItem(win, 1115), centerX, y, cardW, 18, TRUE);
    y += 22;
    cy = y;
    MoveWindow(GetDlgItem(win, 1116), centerX + pad, y + 9, 170, 20, TRUE);
    MoveWindow(ptpBadgeLbl, centerX + cardW - pad - 240, y + 9, 240, 20, TRUE);
    MoveWindow(ptpLeaderBtn, centerX + pad, y + 34, cardW - 2 * pad, 36, TRUE);
    MoveWindow(telemLbl, centerX + pad, y + 74, cardW - 2 * pad, 34, TRUE);
    cards.push_back({centerX, cy, cardW, 114});

    // Right Pane: Level Meters
    MoveWindow(GetDlgItem(win, ID_LEVELS_HDR), rightX, topY, rightW, 18, TRUE);
    const int meterTop = topY + 22;
    const int meterH = std::max(200, botY - meterTop);
    meterCardRc = RECT{rightX, meterTop, rightX + rightW, meterTop + meterH};
    cards.push_back({rightX, meterTop, rightW, meterH});

    // Footer buttons (Start/Stop right-aligned)
    int btnY = h - kFooterH + 11;
    MoveWindow(stopBtn, w - gap - 210, btnY, 98, 32, TRUE);
    MoveWindow(startBtn, w - gap - 104, btnY, 104, 32, TRUE);

    InvalidateRect(win, nullptr, FALSE);
}

// Segmented peak meter: green below -18 dBFS, yellow to -6 dBFS, red above (solid red on clip).
void draw_meter_bar(HDC hdc, const RECT& rc, uint8_t code, bool vertical) {
    HBRUSH bg = CreateSolidBrush(RGB(18, 20, 23));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    if (code == 0) return;
    const int len = vertical ? static_cast<int>(rc.bottom - rc.top) : static_cast<int>(rc.right - rc.left);
    if (len <= 0) return;
    const int fill = std::clamp(static_cast<int>(std::lround(len * (code / 255.0))), 1, len);
    const int gEnd = static_cast<int>(len * 0.698);
    const int yEnd = static_cast<int>(len * 0.897);
    struct Zone { int a; int b; COLORREF c; };
    const Zone zones[3] = {{0, gEnd, kColGreen}, {gEnd, yEnd, RGB(240, 200, 40)}, {yEnd, len, kColRed}};
    for (const auto& z : zones) {
        const int a = z.a;
        const int b = std::min(z.b, fill);
        if (b <= a) continue;
        RECT zr = vertical ? RECT{rc.left, rc.bottom - b, rc.right, rc.bottom - a}
                           : RECT{rc.left + a, rc.top, rc.left + b, rc.bottom};
        HBRUSH zb = CreateSolidBrush(code >= 255 ? kColRed : z.c);
        FillRect(hdc, &zr, zb);
        DeleteObject(zb);
    }
}

void paint_level_meters(HDC mem) {
    if (meterCardRc.right <= meterCardRc.left) return;
    const int pad = 10;
    const int x0 = meterCardRc.left + pad;
    const int x1 = meterCardRc.right - pad;
    const int y0 = meterCardRc.top + 8;
    const int y1 = meterCardRc.bottom - 8;
    const int n = selected_channel_count();
    if (n <= 0 || x1 <= x0 + 40 || y1 <= y0 + 24) return;

    const int cols = (n > 32) ? 2 : 1;
    const int rowsPerCol = (n + cols - 1) / cols;
    const int colGap = 10;
    const int colW = (x1 - x0 - (cols - 1) * colGap) / cols;
    const int headerH = 18;
    const int rowH = std::clamp((y1 - y0 - headerH) / std::max(1, rowsPerCol), 9, 22);
    const int barH = std::clamp(rowH - 4, 5, 13);

    for (int col = 0; col < cols; ++col) {
        const int cx0 = x0 + col * (colW + colGap);
        const int numW = 20;
        const int barGap = 6;
        const int barW = std::max(16, (colW - numW - barGap) / 2);
        const int txX = cx0 + numW;
        const int rxX = txX + barW + barGap;

        SelectObject(mem, fCaption);
        SetTextColor(mem, kColMuted);
        RECT hCh{cx0, y0, cx0 + numW, y0 + headerH};
        RECT hTx{txX, y0, txX + barW, y0 + headerH};
        RECT hRx{rxX, y0, rxX + barW, y0 + headerH};
        DrawTextW(mem, L"CH", -1, &hCh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(mem, L"TX", -1, &hTx, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(mem, L"RX", -1, &hRx, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(mem, fCaption);
        for (int r = 0; r < rowsPerCol; ++r) {
            const int chIdx = col * rowsPerCol + r;
            if (chIdx >= n) break;
            const int ry = y0 + headerH + r * rowH;
            const int by = ry + (rowH - barH) / 2;
            RECT nr{cx0, ry, cx0 + numW - 2, ry + rowH};
            SetTextColor(mem, kColMuted);
            const std::wstring num = std::to_wstring(chIdx + 1);
            DrawTextW(mem, num.c_str(), -1, &nr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            const uint8_t txCode = (chIdx < static_cast<int>(liveTxLvl.size())) ? liveTxLvl[static_cast<size_t>(chIdx)] : 0;
            const uint8_t rxCode = (chIdx < static_cast<int>(liveRxLvl.size())) ? liveRxLvl[static_cast<size_t>(chIdx)] : 0;
            RECT txRc{txX, by, txX + barW, by + barH};
            RECT rxRc{rxX, by, rxX + barW, by + barH};
            draw_meter_bar(mem, txRc, txCode, false);
            draw_meter_bar(mem, rxRc, rxCode, false);
        }
    }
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
    constexpr wchar_t kHeaderTitle[] = L"NetAudioVS";
    const int titleX = gHdrIcon ? 54 : 52;
    RECT titleRc{titleX, 10, titleX + 260, 42};
    DrawTextW(mem, kHeaderTitle, -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SIZE titleSz{};
    GetTextExtentPoint32W(mem, kHeaderTitle, static_cast<int>(wcslen(kHeaderTitle)), &titleSz);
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
    for (const auto& c : cards) {
        RECT crc{c.x, c.y, c.x + c.w, c.y + c.h};
        draw_round_rect(mem, crc, 10, kColRaised, kColBorder);
    }

    // Modern rounded dark containers around borderless edit & log controls
    for (const auto& box : inputBoxes) {
        draw_round_rect(mem, box.rc, 8, box.bg, kColBorder);
    }

    SetBkMode(mem, TRANSPARENT);
    paint_level_meters(mem);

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

constexpr int kMtxToolH = 48;
constexpr int kMtxBotH = 26;
constexpr int kMtxLeftW = 228;
constexpr int kMtxTopH = 68;
constexpr int kMtxCellW = 30;
constexpr int kMtxCellH = 26;

int matrix_content_width() {
    return mtxCols.empty() ? 0 : (mtxCols.back().x + mtxCols.back().w);
}

int matrix_hit_col(int gridRelX) {
    for (size_t c = 0; c < mtxCols.size(); ++c) {
        if (gridRelX >= mtxCols[c].x && gridRelX < mtxCols[c].x + mtxCols[c].w) return static_cast<int>(c);
    }
    return -1;
}

const MatrixPatch* find_rx_patch(uint16_t rxCh) {
    for (const auto& p : savedPatches) {
        if (p.local_rx_ch == rxCh) return &p;
    }
    return nullptr;
}

bool stream_is_online(const std::string& mcast, uint16_t port) {
    for (const auto& s : remoteStreams) {
        if (!s.is_local && s.multicast_ip == mcast && s.rtp_port == port) return true;
    }
    return false;
}

void sync_matrix_scrollbars() {
    if (!matrixWin) return;
    RECT cl{};
    GetClientRect(matrixWin, &cl);
    const int vw = std::max(1, static_cast<int>(cl.right - cl.left) - kMtxLeftW);
    const int vh = std::max(1, static_cast<int>(cl.bottom - cl.top) - kMtxToolH - kMtxTopH - kMtxBotH);
    const int contentW = std::max(vw, matrix_content_width());
    const int contentH = std::max(vh, matrix_rx_count() * kMtxCellH);
    mtxScrollX = std::clamp(mtxScrollX, 0, std::max(0, contentW - vw));
    mtxScrollY = std::clamp(mtxScrollY, 0, std::max(0, contentH - vh));

    SCROLLINFO sih{sizeof(sih), SIF_RANGE | SIF_PAGE | SIF_POS, 0, contentW - 1, static_cast<UINT>(vw), mtxScrollX, 0};
    SetScrollInfo(matrixWin, SB_HORZ, &sih, TRUE);
    SCROLLINFO siv{sizeof(siv), SIF_RANGE | SIF_PAGE | SIF_POS, 0, contentH - 1, static_cast<UINT>(vh), mtxScrollY, 0};
    SetScrollInfo(matrixWin, SB_VERT, &siv, TRUE);
}

void patch_set_channel(uint16_t rxCh, const TxColItem& col) {
    savedPatches.erase(
        std::remove_if(savedPatches.begin(), savedPatches.end(),
                       [rxCh](const MatrixPatch& p) { return p.local_rx_ch == rxCh; }),
        savedPatches.end());
    MatrixPatch p;
    p.local_rx_ch = rxCh;
    p.mcast_ip = col.mcast_ip;
    p.port = col.port;
    p.stream_ch = col.stream_ch;
    p.src_ch = col.ch;
    p.src_device = col.group_title;
    p.sample_rate = col.sample_rate;
    p.bit_depth = col.bit_depth;
    savedPatches.push_back(p);
    save_routing();
    if (isRunning) {
        send_daemon_cmd("PATCH\t" + std::to_string(rxCh + 1) + "\t" + p.mcast_ip + "\t" +
                        std::to_string(p.port) + "\t" + std::to_string(p.stream_ch) + "\t" +
                        std::to_string(p.src_ch + 1) + "\t" + std::to_string(p.sample_rate) + "\t" +
                        std::to_string(p.bit_depth) + "\t" + clean_tab(p.src_device));
    }
}

void patch_clear_channel(uint16_t rxCh) {
    savedPatches.erase(
        std::remove_if(savedPatches.begin(), savedPatches.end(),
                       [rxCh](const MatrixPatch& p) { return p.local_rx_ch == rxCh; }),
        savedPatches.end());
    save_routing();
    if (isRunning) {
        send_daemon_cmd("UNPATCH\t" + std::to_string(rxCh + 1));
    }
}

void patch_clear_all() {
    savedPatches.clear();
    save_routing();
    if (isRunning) send_daemon_cmd("CLEAR_PATCHES");
}

void patch_group_1to1(const TxGroupSpan& grp, uint16_t baseRx) {
    const int rxMax = matrix_rx_count();
    for (int i = 0; i < grp.col_count && static_cast<int>(baseRx) + i < rxMax; ++i) {
        const size_t colIdx = static_cast<size_t>(grp.start_col + i);
        if (colIdx < mtxCols.size()) {
            patch_set_channel(static_cast<uint16_t>(baseRx + i), mtxCols[colIdx]);
        }
    }
}

void patch_all_1to1() {
    const int rxMax = matrix_rx_count();
    uint16_t nextRx = 0;
    for (const auto& g : mtxGroups) {
        if (g.is_phantom) continue;
        for (int i = 0; i < g.col_count && nextRx < rxMax; ++i) {
            const size_t colIdx = static_cast<size_t>(g.start_col + i);
            if (colIdx < mtxCols.size()) {
                patch_set_channel(nextRx++, mtxCols[colIdx]);
            }
        }
    }
}

void draw_check_circle(HDC hdc, int cx, int cy, COLORREF col) {
    const int r = 8;
    HBRUSH br = CreateSolidBrush(col);
    HPEN pen = CreatePen(PS_SOLID, 1, col);
    HGDIOBJ ob = SelectObject(hdc, br);
    HGDIOBJ op = SelectObject(hdc, pen);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(br);
    DeleteObject(pen);

    HPEN ck = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
    op = SelectObject(hdc, ck);
    MoveToEx(hdc, cx - 4, cy, nullptr);
    LineTo(hdc, cx - 1, cy + 3);
    LineTo(hdc, cx + 4, cy - 3);
    SelectObject(hdc, op);
    DeleteObject(ck);
}

void matrix_toolbar_rects(int w, RECT& followRc, RECT& allRc, RECT& clearRc) {
    constexpr int clearW = 82, allW = 76, followW = 136, gap = 8, margin = 10;
    clearRc = RECT{w - margin - clearW, 10, w - margin, 38};
    allRc = RECT{clearRc.left - gap - allW, 10, clearRc.left - gap, 38};
    followRc = RECT{allRc.left - gap - followW, 10, allRc.left - gap, 38};
}

void draw_toolbar_pill(HDC hdc, const RECT& rc, COLORREF fill, COLORREF border, const wchar_t* text) {
    draw_round_rect(hdc, rc, 8, fill, border);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, kColText);
    HGDIOBJ of = SelectObject(hdc, fBold);
    DrawTextW(hdc, text, -1, const_cast<RECT*>(&rc), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, of);
}

void paint_matrix(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT cl{};
    GetClientRect(hwnd, &cl);
    const int w = cl.right - cl.left;
    const int h = cl.bottom - cl.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    FillRect(mem, &cl, brCanvas);

    // Toolbar strip
    RECT tb{0, 0, w, kMtxToolH};
    FillRect(mem, &tb, brPanel);
    HPEN linePen = CreatePen(PS_SOLID, 1, kColLine);
    HPEN groupPen = CreatePen(PS_SOLID, 1, RGB(78, 84, 94));
    HGDIOBJ oldPen = SelectObject(mem, linePen);
    MoveToEx(mem, 0, kMtxToolH - 1, nullptr);
    LineTo(mem, w, kMtxToolH - 1);

    RECT followRc{}, allRc{}, clearRc{};
    matrix_toolbar_rects(w, followRc, allRc, clearRc);

    SetBkMode(mem, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(mem, fBold);
    SetTextColor(mem, kColText);
    const int rxCount = matrix_rx_count();
    std::wstring summary = L"Matrix  \u00B7  " +
        std::to_wstring(mtxGroups.size()) + (mtxGroups.size() == 1 ? L" flow (" : L" flows (") +
        std::to_wstring(mtxCols.size()) + L" TX)  \u00B7  " +
        std::to_wstring(rxCount) + L" RX  \u00B7  " +
        std::to_wstring(savedPatches.size()) + L" patched";
    RECT sumRc{14, 8, std::max(14, static_cast<int>(followRc.left) - 10), 40};
    DrawTextW(mem, summary.c_str(), -1, &sumRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    draw_toolbar_pill(mem, followRc,
                      optFollow ? RGB(36, 132, 68) : kColInput,
                      optFollow ? RGB(46, 194, 88) : kColBorder,
                      optFollow ? L"Auto-follow: ON" : L"Auto-follow: OFF");
    draw_toolbar_pill(mem, allRc, kColAccent, kColAccent, L"1:1 All");
    draw_toolbar_pill(mem, clearRc, kColInput, kColBorder, L"Clear All");

    const int gridX0 = kMtxLeftW;
    const int gridY0 = kMtxToolH + kMtxTopH;
    const int gridY1 = std::max(gridY0, h - kMtxBotH);

    // 1. Grid Cells
    SaveDC(mem);
    IntersectClipRect(mem, gridX0, gridY0, w, gridY1);
    for (int r = 0; r < rxCount; ++r) {
        const int y = gridY0 + r * kMtxCellH - mtxScrollY;
        if (y + kMtxCellH <= gridY0 || y >= gridY1) continue;
        const bool rowHover = (r == mtxHoverRow);
        const MatrixPatch* activePatch = find_rx_patch(static_cast<uint16_t>(r));

        RECT rowBand{gridX0, y, w, y + kMtxCellH};
        COLORREF rowBg = rowHover ? RGB(38, 44, 54) : ((r % 2 == 0) ? kColCanvas : RGB(30, 32, 36));
        HBRUSH rbr = CreateSolidBrush(rowBg);
        FillRect(mem, &rowBand, rbr);
        DeleteObject(rbr);

        for (size_t c = 0; c < mtxCols.size(); ++c) {
            const auto& col = mtxCols[c];
            const int x = gridX0 + col.x - mtxScrollX;
            if (x + col.w <= gridX0 || x >= w) continue;
            if (static_cast<int>(c) == mtxHoverCol && !rowHover) {
                RECT cr{x, y, x + col.w, y + kMtxCellH};
                HBRUSH cbr = CreateSolidBrush(RGB(36, 41, 50));
                FillRect(mem, &cr, cbr);
                DeleteObject(cbr);
            }
            if (activePatch && activePatch->mcast_ip == col.mcast_ip &&
                activePatch->port == col.port && activePatch->src_ch == col.ch) {
                const bool online = stream_is_online(col.mcast_ip, col.port);
                draw_check_circle(mem, x + col.w / 2, y + kMtxCellH / 2,
                                  online ? RGB(46, 194, 88) : kColOrange);
            }
            SelectObject(mem, linePen);
            MoveToEx(mem, x + col.w - 1, y, nullptr);
            LineTo(mem, x + col.w - 1, y + kMtxCellH);
        }
        SelectObject(mem, ((r + 1) % 8 == 0) ? groupPen : linePen);
        MoveToEx(mem, gridX0, y + kMtxCellH - 1, nullptr);
        LineTo(mem, w, y + kMtxCellH - 1);
    }
    for (const auto& g : mtxGroups) {
        const int gxEnd = gridX0 + g.x + g.w - mtxScrollX - 1;
        if (gxEnd >= gridX0 && gxEnd < w) {
            SelectObject(mem, groupPen);
            MoveToEx(mem, gxEnd, gridY0, nullptr);
            LineTo(mem, gxEnd, gridY1);
        }
    }
    if (mtxCols.empty()) {
        SelectObject(mem, fBody);
        SetTextColor(mem, kColMuted);
        RECT emptyRc{gridX0 + 24, gridY0 + 24, w - 24, std::max(gridY0 + 24, gridY1 - 12)};
        DrawTextW(mem,
                  isRunning
                      ? L"Listening for AES67 transmitters via SAP (239.255.255.255:9875)... Start NetAudioVS on another Mac/PC or enable AES67 on Dante."
                      : L"Press Start to discover AES67 transmitters on the LAN, then click TX \u00D7 RX intersections to patch.",
                  -1, &emptyRc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    }
    RestoreDC(mem, -1);

    // 2. Sticky Column Headers (Transmitters TX)
    SaveDC(mem);
    IntersectClipRect(mem, gridX0, kMtxToolH, w, gridY0);
    RECT hdrBand{gridX0, kMtxToolH, w, gridY0};
    FillRect(mem, &hdrBand, brPanel);
    for (const auto& g : mtxGroups) {
        const int gx = gridX0 + g.x - mtxScrollX;
        const int gw = g.w;
        if (gx + gw <= gridX0 || gx >= w) continue;

        RECT grpRc{gx, kMtxToolH, gx + gw - 1, kMtxToolH + 40};
        HBRUSH gbr = CreateSolidBrush(g.is_phantom ? RGB(48, 40, 28) : kColRaised);
        FillRect(mem, &grpRc, gbr);
        DeleteObject(gbr);

        SelectObject(mem, fCaption);
        SetTextColor(mem, g.is_phantom ? kColOrange : kColAccent);
        RECT gTxt{gx + 8, kMtxToolH + 4, gx + gw - (gw >= 88 ? 44 : 6), kMtxToolH + 38};
        DrawTextW(mem, widen(g.title).c_str(), -1, &gTxt,
                  DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);

        if (gw >= 88 && !g.is_phantom) {
            RECT pill{gx + gw - 38, kMtxToolH + 10, gx + gw - 6, kMtxToolH + 30};
            draw_round_rect(mem, pill, 5, kColInput, kColBorder);
            SetTextColor(mem, kColText);
            DrawTextW(mem, L"1:1", -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        SelectObject(mem, groupPen);
        MoveToEx(mem, gx + gw - 1, kMtxToolH, nullptr);
        LineTo(mem, gx + gw - 1, gridY0);
    }
    SelectObject(mem, linePen);
    MoveToEx(mem, gridX0, kMtxToolH + 40, nullptr);
    LineTo(mem, w, kMtxToolH + 40);
    for (size_t c = 0; c < mtxCols.size(); ++c) {
        const auto& col = mtxCols[c];
        const int x = gridX0 + col.x - mtxScrollX;
        if (x + col.w <= gridX0 || x >= w) continue;
        RECT chRc{x, kMtxToolH + 41, x + col.w - 1, gridY0 - 1};
        if (static_cast<int>(c) == mtxHoverCol) {
            HBRUSH hbr = CreateSolidBrush(RGB(44, 56, 70));
            FillRect(mem, &chRc, hbr);
            DeleteObject(hbr);
        }
        SelectObject(mem, fMono);
        SetTextColor(mem, static_cast<int>(c) == mtxHoverCol ? kColText : kColMuted);
        std::wstring colTxt = (col.w >= 54 && !col.label.empty()) ? widen(col.label) : std::to_wstring(col.ch + 1);
        DrawTextW(mem, colTxt.c_str(), -1, &chRc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(mem, linePen);
        MoveToEx(mem, x + col.w - 1, kMtxToolH + 41, nullptr);
        LineTo(mem, x + col.w - 1, gridY0);
    }
    SelectObject(mem, groupPen);
    MoveToEx(mem, gridX0, gridY0 - 1, nullptr);
    LineTo(mem, w, gridY0 - 1);
    RestoreDC(mem, -1);

    // 3. Sticky Left Row Headers (Local Receivers RX)
    SaveDC(mem);
    IntersectClipRect(mem, 0, gridY0, gridX0, gridY1);
    RECT leftBand{0, gridY0, gridX0, gridY1};
    FillRect(mem, &leftBand, brPanel);
    for (int r = 0; r < rxCount; ++r) {
        const int y = gridY0 + r * kMtxCellH - mtxScrollY;
        if (y + kMtxCellH <= gridY0 || y >= gridY1) continue;
        if (r == mtxHoverRow) {
            RECT rrc{0, y, gridX0 - 1, y + kMtxCellH};
            HBRUSH hbr = CreateSolidBrush(RGB(44, 52, 64));
            FillRect(mem, &rrc, hbr);
            DeleteObject(hbr);
        }
        const uint8_t rxLvl = (r < static_cast<int>(liveRxLvl.size())) ? liveRxLvl[static_cast<size_t>(r)] : 0;
        RECT mbar{9, y + 4, 17, y + kMtxCellH - 4};
        draw_meter_bar(mem, mbar, rxLvl, true);

        SelectObject(mem, fMono);
        SetTextColor(mem, (r == mtxHoverRow) ? kColText : kColMuted);
        std::wstring chLbl = L"RX " + std::to_wstring(r + 1);
        RECT lr{24, y, 76, y + kMtxCellH};
        DrawTextW(mem, chLbl.c_str(), -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        if (const MatrixPatch* p = find_rx_patch(static_cast<uint16_t>(r))) {
            SelectObject(mem, fCaption);
            const bool online = stream_is_online(p->mcast_ip, p->port);
            SetTextColor(mem, online ? kColGreen : kColOrange);
            std::string dev = p->src_device.empty() ? p->mcast_ip : p->src_device;
            auto colon = dev.find(" : ");
            if (colon != std::string::npos) dev = dev.substr(0, colon);
            std::wstring mapTxt = widen(dev) + L":" + std::to_wstring(p->src_ch + 1);
            RECT mr{78, y, gridX0 - 8, y + kMtxCellH};
            DrawTextW(mem, mapTxt.c_str(), -1, &mr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        SelectObject(mem, ((r + 1) % 8 == 0) ? groupPen : linePen);
        MoveToEx(mem, 0, y + kMtxCellH - 1, nullptr);
        LineTo(mem, gridX0, y + kMtxCellH - 1);
    }
    SelectObject(mem, groupPen);
    MoveToEx(mem, gridX0 - 1, gridY0, nullptr);
    LineTo(mem, gridX0 - 1, gridY1);
    RestoreDC(mem, -1);

    // 4. Bottom Status / Hover Detail Bar
    RECT bot{0, gridY1, w, h};
    FillRect(mem, &bot, brPanel);
    SelectObject(mem, linePen);
    MoveToEx(mem, 0, gridY1, nullptr);
    LineTo(mem, w, gridY1);
    std::wstring infoTxt = L"Hover a cell to inspect stream details · Click to patch / unpatch · Shift+Wheel to scroll horizontally";
    if (mtxHoverCol >= 0 && mtxHoverCol < static_cast<int>(mtxCols.size())) {
        const auto& hc = mtxCols[static_cast<size_t>(mtxHoverCol)];
        infoTxt = widen(hc.group_title) + L"  ·  TX Ch " + std::to_wstring(hc.ch + 1) +
            (hc.label.empty() ? L"" : (L" (" + widen(hc.label) + L")")) +
            L" (" + widen(hc.mcast_ip) + L":" + std::to_wstring(hc.port) + L")";
        if (mtxHoverRow >= 0 && mtxHoverRow < rxCount) {
            const MatrixPatch* cur = find_rx_patch(static_cast<uint16_t>(mtxHoverRow));
            const bool isPatched = cur && cur->mcast_ip == hc.mcast_ip && cur->port == hc.port && cur->src_ch == hc.ch;
            infoTxt += L"  ->  RX " + std::to_wstring(mtxHoverRow + 1) + (isPatched ? L"  [CONNECTED]" : L"  [Click to connect]");
        }
    }
    SelectObject(mem, fCaption);
    SetTextColor(mem, kColMuted);
    RECT botRc{12, gridY1 + 2, w - 12, h - 2};
    DrawTextW(mem, infoTxt.c_str(), -1, &botRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // 5. Top-Left Corner Box
    RECT corner{0, kMtxToolH, gridX0, gridY0};
    FillRect(mem, &corner, brRaised);
    SelectObject(mem, fSection);
    SetTextColor(mem, kColAccent);
    RECT c1{12, kMtxToolH + 10, gridX0 - 8, kMtxToolH + 28};
    DrawTextW(mem, L"LOCAL RX  \\  REMOTE TX", -1, &c1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(mem, fCaption);
    SetTextColor(mem, kColText);
    RECT c2{12, kMtxToolH + 32, gridX0 - 8, gridY0 - 6};
    DrawTextW(mem, value(nameEdit).c_str(), -1, &c2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem, groupPen);
    MoveToEx(mem, gridX0 - 1, kMtxToolH, nullptr);
    LineTo(mem, gridX0 - 1, gridY0);
    MoveToEx(mem, 0, gridY0 - 1, nullptr);
    LineTo(mem, gridX0, gridY0 - 1);

    SelectObject(mem, oldF);
    SelectObject(mem, oldPen);
    DeleteObject(linePen);
    DeleteObject(groupPen);

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK matrix_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        matrixWin = hwnd;
        enable_dark_theme_apis(hwnd);
        rebuild_matrix_columns();
        sync_matrix_scrollbars();
        return 0;
    case WM_SIZE:
        sync_matrix_scrollbars();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_matrix(hwnd);
        return 0;
    case WM_HSCROLL:
    case WM_VSCROLL: {
        const bool isH = (msg == WM_HSCROLL);
        SCROLLINFO si{sizeof(si), SIF_ALL};
        GetScrollInfo(hwnd, isH ? SB_HORZ : SB_VERT, &si);
        int pos = si.nPos;
        switch (LOWORD(wp)) {
        case SB_LINELEFT: pos -= (isH ? kMtxCellW : kMtxCellH); break;
        case SB_LINERIGHT: pos += (isH ? kMtxCellW : kMtxCellH); break;
        case SB_PAGELEFT: pos -= static_cast<int>(si.nPage); break;
        case SB_PAGERIGHT: pos += static_cast<int>(si.nPage); break;
        case SB_THUMBTRACK: pos = si.nTrackPos; break;
        }
        pos = std::clamp(pos, 0, std::max(0, si.nMax - static_cast<int>(si.nPage) + 1));
        if (isH) mtxScrollX = pos; else mtxScrollY = pos;
        sync_matrix_scrollbars();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const bool horiz = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (horiz) {
            mtxScrollX -= (delta / WHEEL_DELTA) * (kMtxCellW * 2);
        } else {
            mtxScrollY -= (delta / WHEEL_DELTA) * (kMtxCellH * 3);
        }
        sync_matrix_scrollbars();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        mtxScrollX += (delta / WHEEL_DELTA) * (kMtxCellW * 2);
        sync_matrix_scrollbars();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        RECT cl{}; GetClientRect(hwnd, &cl);
        const int gridY1 = std::max(kMtxToolH + kMtxTopH, static_cast<int>(cl.bottom) - kMtxBotH);
        const int mx = static_cast<int>(static_cast<short>(LOWORD(lp)));
        const int my = static_cast<int>(static_cast<short>(HIWORD(lp)));
        // Check click on toolbar buttons (Auto-follow / 1:1 All / Clear All)
        if (my >= 0 && my < kMtxToolH) {
            const int w = static_cast<int>(cl.right - cl.left);
            RECT followRc{}, allRc{}, clearRc{};
            matrix_toolbar_rects(w, followRc, allRc, clearRc);
            POINT pt{mx, my};
            if (PtInRect(&followRc, pt)) {
                optFollow = !optFollow;
                if (followBtn) InvalidateRect(followBtn, nullptr, TRUE);
                if (isRunning) send_daemon_cmd(optFollow ? "RX_FOLLOW\t1" : "RX_FOLLOW\t0");
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&allRc, pt)) {
                patch_all_1to1();
                rebuild_matrix_columns();
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&clearRc, pt)) {
                patch_clear_all();
                rebuild_matrix_columns();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        int newC = -1, newR = -1;
        if (mx >= kMtxLeftW && my >= kMtxToolH + kMtxTopH && my < gridY1) {
            newC = matrix_hit_col(mx - kMtxLeftW + mtxScrollX);
            const int r = (my - (kMtxToolH + kMtxTopH) + mtxScrollY) / kMtxCellH;
            if (r >= 0 && r < matrix_rx_count()) newR = r;
        } else if (mx >= kMtxLeftW && my >= kMtxToolH + 40 && my < kMtxToolH + kMtxTopH) {
            newC = matrix_hit_col(mx - kMtxLeftW + mtxScrollX);
        }
        if (newC != mtxHoverCol || newR != mtxHoverRow) {
            mtxHoverCol = newC;
            mtxHoverRow = newR;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (mtxHoverCol != -1 || mtxHoverRow != -1) {
            mtxHoverCol = -1;
            mtxHoverRow = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        RECT cl{}; GetClientRect(hwnd, &cl);
        const int gridY1 = std::max(kMtxToolH + kMtxTopH, static_cast<int>(cl.bottom) - kMtxBotH);
        const int mx = static_cast<int>(static_cast<short>(LOWORD(lp)));
        const int my = static_cast<int>(static_cast<short>(HIWORD(lp)));
        // Check click on toolbar buttons (Auto-follow / 1:1 All / Clear All)
        if (my >= 0 && my < kMtxToolH) {
            const int w = static_cast<int>(cl.right - cl.left);
            RECT followRc{}, allRc{}, clearRc{};
            matrix_toolbar_rects(w, followRc, allRc, clearRc);
            POINT pt{mx, my};
            if (PtInRect(&followRc, pt)) {
                optFollow = !optFollow;
                if (followBtn) InvalidateRect(followBtn, nullptr, TRUE);
                if (isRunning) send_daemon_cmd(optFollow ? "RX_FOLLOW\t1" : "RX_FOLLOW\t0");
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&allRc, pt)) {
                patch_all_1to1();
                rebuild_matrix_columns();
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&clearRc, pt)) {
                patch_clear_all();
                rebuild_matrix_columns();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        // Check click on a group banner [1:1] button
        if (mx >= kMtxLeftW && my >= kMtxToolH && my < kMtxToolH + 40) {
            const int rx = mx - kMtxLeftW + mtxScrollX;
            for (const auto& g : mtxGroups) {
                if (rx >= g.x && rx < g.x + g.w && !g.is_phantom) {
                    const int gx = kMtxLeftW + g.x - mtxScrollX;
                    const int gw = g.w;
                    if (gw >= 88 && mx >= gx + gw - 40 && mx <= gx + gw - 4) {
                        patch_group_1to1(g, 0);
                        rebuild_matrix_columns();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    break;
                }
            }
            return 0;
        }
        // Check click on TX x RX grid cell
        if (mx >= kMtxLeftW && my >= kMtxToolH + kMtxTopH && my < gridY1) {
            const int c = matrix_hit_col(mx - kMtxLeftW + mtxScrollX);
            const int r = (my - (kMtxToolH + kMtxTopH) + mtxScrollY) / kMtxCellH;
            if (c >= 0 && c < static_cast<int>(mtxCols.size()) && r >= 0 && r < matrix_rx_count()) {
                const auto& col = mtxCols[static_cast<size_t>(c)];
                const MatrixPatch* cur = find_rx_patch(static_cast<uint16_t>(r));
                if (cur && cur->mcast_ip == col.mcast_ip && cur->port == col.port && cur->src_ch == col.ch) {
                    patch_clear_channel(static_cast<uint16_t>(r));
                } else {
                    patch_set_channel(static_cast<uint16_t>(r), col);
                }
                rebuild_matrix_columns();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        matrixWin = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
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
        add(L"STATIC", L"ROUTING MATRIX  (TX \u00D7 RX)", 0, ID_MTX_HDR, fSection);
        add(L"STATIC", L"DEVICE", 0, 1100, fSection);
        add(L"STATIC", L"NETWORK", 0, 1102, fSection);
        add(L"STATIC", L"AUDIO & WINDOWS BRIDGES", 0, 1103, fSection);
        add(L"STATIC", L"TEST SIGNAL", 0, 1111, fSection);
        add(L"STATIC", L"FLOWS", 0, 1113, fSection);
        add(L"STATIC", L"CLOCK & STATUS", 0, 1115, fSection);
        add(L"STATIC", L"LEVEL METERS", 0, ID_LEVELS_HDR, fSection);

        // Card labels (painted on kColRaised)
        add(L"STATIC", L"Device name", 0, 1101, fBody);
        add(L"STATIC", L"Channels (TX \u00D7 RX)", 0, 1104, fCaption);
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
        telemLbl = add(L"STATIC", liveTelem.c_str(), 0, ID_TELEM, fMono);

        // Interactive controls
        nameEdit = add(WC_EDITW, savedCfg.device_name.c_str(), ES_AUTOHSCROLL | ES_RIGHT, NAME, fBody);
        ifaceBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, IFACE, fBody);
        refreshBtn = add(WC_BUTTON, L"Refresh", BS_OWNERDRAW, REFRESH, fBold);

        chModeBox = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, TX, fBody);
        for (auto s : {L"2x2", L"4x4", L"8x8", L"16x16", L"32x32", L"48x48", L"64x64"}) {
            SendMessageW(chModeBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        }
        const int savedCh = std::max(_wtoi(savedCfg.tx.c_str()), _wtoi(savedCfg.rx.c_str()));
        SendMessageW(chModeBox, CB_SETCURSEL, channel_preset_index(savedCh > 0 ? savedCh : 16), 0);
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

        matrixWin = CreateWindowExW(0, L"NetAudioVSRoutingMatrix", L"",
                                    WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_HSCROLL | WS_VSCROLL | WS_BORDER,
                                    0, 0, 100, 100, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);

        for (HWND c : {ifaceBox, chModeBox, latBox, wasapiInBox, wasapiOutBox}) setup_modern_combo(c);
        for (HWND e : {nameEdit, toneChEdit}) set_ctrl_theme(e, L"DarkMode_Explorer");

        update_flow_label();
        refresh();
        set_running(false);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 1040;
        mmi->ptMinTrackSize.y = 650;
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
        if (id == 1100 || id == 1102 || id == 1103 || id == 1111 || id == 1113 || id == 1115 || id == ID_LEVELS_HDR || id == ID_MTX_HDR) {
            SetTextColor(hdc, kColAccent);
            return reinterpret_cast<INT_PTR>(brCanvas);
        }
        if (id == ID_PTP_BADGE) {
            if (ptpState == L"LOCKED") SetTextColor(hdc, kColGreen);
            else if (ptpState == L"LEADER") SetTextColor(hdc, kColBlue);
            else SetTextColor(hdc, kColOrange);
            return reinterpret_cast<INT_PTR>(brRaised);
        }
        if (id == 1104 || id == 1106 || id == 1112 || id == ID_TELEM) {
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
        case TX:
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
        if ((id == IFACE || id == TX || id == LAT || id == WASAPI_IN || id == WASAPI_OUT) &&
            (code == CBN_DROPDOWN || code == CBN_CLOSEUP || code == CBN_SELCHANGE)) {
            if (lp) InvalidateRect(reinterpret_cast<HWND>(lp), nullptr, FALSE);
        }
        if (id == TX && code == CBN_SELCHANGE) {
            update_flow_label();
            RECT cl{};
            GetClientRect(win, &cl);
            layout(cl.right - cl.left, cl.bottom - cl.top);
            if (matrixWin) { sync_matrix_scrollbars(); InvalidateRect(matrixWin, nullptr, FALSE); }
        } else if (id == REFRESH) {
            refresh();
        } else if (id == TONE) {
            optTone = !optTone;
            InvalidateRect(toneBtn, nullptr, FALSE);
        } else if (id == FOLLOW) {
            optFollow = !optFollow;
            InvalidateRect(followBtn, nullptr, FALSE);
            if (matrixWin) InvalidateRect(matrixWin, nullptr, FALSE);
            if (isRunning) send_daemon_cmd(optFollow ? "RX_FOLLOW\t1" : "RX_FOLLOW\t0");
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
    case WM_MATRIX_SYNC: {
        bool patchChanged = false;
        {
            std::lock_guard<std::mutex> lk(protoMu);
            remoteStreams = stagedStreams;
            if (hasStagedPatches) {
                savedPatches = stagedPatches;
                hasStagedPatches = false;
                patchChanged = true;
            }
            liveTxSigMask = stagedTxSig;
            liveRxSigMask = stagedRxSig;
            liveLateTicks = stagedLateTicks;
            if (stagedPtpGm != livePtpGm) {
                livePtpGm = stagedPtpGm;
                update_ptp_badge();
            }
        }
        if (patchChanged && !optFollow) save_routing();
        rebuild_matrix_columns();
        if (matrixWin) {
            sync_matrix_scrollbars();
            InvalidateRect(matrixWin, nullptr, FALSE);
        }
        return 0;
    }
    case WM_METER: {
        std::vector<uint8_t> tx, rx;
        {
            std::lock_guard<std::mutex> lk(protoMu);
            tx = stagedTxLvl;
            rx = stagedRxLvl;
        }
        if (!isRunning) return 0;
        auto blend = [](std::vector<uint8_t>& disp, const std::vector<uint8_t>& in) {
            if (disp.size() != in.size()) disp.assign(in.size(), 0);
            for (size_t i = 0; i < in.size(); ++i) {
                const int decayed = std::max(0, static_cast<int>(disp[i]) - 14);
                disp[i] = static_cast<uint8_t>(std::max<int>(in[i], decayed));
            }
        };
        blend(liveTxLvl, tx);
        blend(liveRxLvl, rx);
        InvalidateRect(win, &meterCardRc, FALSE);
        if (matrixWin) {
            RECT mc{};
            GetClientRect(matrixWin, &mc);
            RECT band{0, kMtxToolH + kMtxTopH, kMtxLeftW, mc.bottom};
            InvalidateRect(matrixWin, &band, FALSE);
        }
        return 0;
    }
    case WM_LOG: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (s) { log_append(*s); delete s; }
        return 0;
    }
    case WM_EXIT:
        if (childStdin) { CloseHandle(childStdin); childStdin = nullptr; }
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
            if (optFollow) {
                load_routing();
                rebuild_matrix_columns();
                if (matrixWin) { sync_matrix_scrollbars(); InvalidateRect(matrixWin, nullptr, FALSE); }
            }
        }
        return 0;
    case WM_CLOSE:
        save_config();
        if (!optFollow) save_routing();
        stop_daemon();
        if (matrixWin && IsWindow(matrixWin)) DestroyWindow(matrixWin);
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
    load_routing();
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);

    HICON bigIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    gHdrIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 28, 28, LR_DEFAULTCOLOR));

    WNDCLASSW mwc{};
    mwc.lpfnWndProc = matrix_proc;
    mwc.hInstance = instance;
    mwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    mwc.hIcon = bigIcon ? bigIcon : LoadIconW(nullptr, IDI_APPLICATION);
    mwc.hbrBackground = nullptr;
    mwc.lpszClassName = L"NetAudioVSRoutingMatrix";
    RegisterClassW(&mwc);

    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = bigIcon ? bigIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"NetAudioVSControlPanel";
    if (!RegisterClassW(&wc)) return 1;

    int w = (savedCfg.win_w >= 1040) ? savedCfg.win_w : 1240;
    int h = (savedCfg.win_h >= 650) ? savedCfg.win_h : 720;
    {
        RECT wa{};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0) && wa.right > wa.left && wa.bottom > wa.top) {
            w = std::min(w, static_cast<int>(wa.right - wa.left));
            h = std::min(h, static_cast<int>(wa.bottom - wa.top));
        }
    }
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (savedCfg.win_x != CW_USEDEFAULT && savedCfg.win_y != CW_USEDEFAULT) {
        RECT rc{savedCfg.win_x, savedCfg.win_y, savedCfg.win_x + w, savedCfg.win_y + h};
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL) != nullptr) {
            x = savedCfg.win_x;
            y = savedCfg.win_y;
        }
    }

    const std::wstring winTitle = L"NetAudioVS v" + widen(dvs::kVersionString) + L" - AES67 Control Panel";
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
