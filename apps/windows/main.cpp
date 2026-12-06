// OpenDVS native Windows control panel. No extra GUI dependencies.
#include <windows.h>
#include <commctrl.h>
#include "dvs/net_socket.hpp"
#include "dvs/wasapi_bridge.hpp"
#include <new>
#include <string>
#include <vector>

namespace {
constexpr int IFACE=1001, TX=1002, RX=1003, LAT=1004, TONE=1005, FOLLOW=1006;
constexpr int START=1007, STOP=1008, REFRESH=1009, LOG=1010, WASAPI_IN=1011, WASAPI_OUT=1012;
constexpr int NAME=1013, TONE_CH=1014, PTP_LEADER=1015;
constexpr UINT WM_LOG=WM_APP+1, WM_EXIT=WM_APP+2;
HWND win, ifaceBox, refreshBtn, nameEdit, txEdit, rxEdit, latBox, toneBox, toneChEdit, followBox, ptpLeaderBox;
HWND wasapiInBox, wasapiOutBox, startBtn, stopBtn, logEdit;
PROCESS_INFORMATION child{};
struct WasapiChoice { bool enabled=false; bool loopback=false; std::string id; };
std::vector<dvs::NetworkInterface> interfaces;
std::vector<WasapiChoice> wasapiInChoices;
std::vector<std::string> wasapiOutIds;
std::wstring widen(const std::string& s) {
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0); if(n<=1) return {};
    std::wstring r(static_cast<size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,r.data(),n); r.resize(n-1); return r;
}
std::wstring sibling(const wchar_t* name) {
    wchar_t p[MAX_PATH]{}; DWORD n=GetModuleFileNameW(nullptr,p,MAX_PATH); if(!n||n>=MAX_PATH) return {};
    std::wstring r(p,n); auto slash=r.find_last_of(L"\\/"); r.resize(slash==std::wstring::npos?0:slash+1); return r+name;
}
HWND add(const wchar_t* cls,const wchar_t* text,DWORD style,int id) {
    return CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,0,0,10,10,win,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
}
std::wstring value(HWND h) {
    int n=GetWindowTextLengthW(h); std::wstring s(static_cast<size_t>(n)+1,L'\0');
    GetWindowTextW(h,s.data(),n+1); s.resize(n); return s;
}
void log(const std::wstring& s) {
    int n=GetWindowTextLengthW(logEdit); SendMessageW(logEdit,EM_SETSEL,n,n);
    SendMessageW(logEdit,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(s.c_str())); SendMessageW(logEdit,EM_SCROLLCARET,0,0);
}
void running(bool on) {
    for(HWND h:{ifaceBox,refreshBtn,nameEdit,txEdit,rxEdit,latBox,toneBox,toneChEdit,followBox,ptpLeaderBox,wasapiInBox,wasapiOutBox,startBtn}) {
        EnableWindow(h,!on);
    }
    EnableWindow(stopBtn,on);
}
void refresh() {
    interfaces.clear(); SendMessageW(ifaceBox,CB_RESETCONTENT,0,0);
    for(const auto& i:dvs::NetSocket::list_interfaces()) {
        if(i.is_loopback||i.ipv4.empty()) continue;
        interfaces.push_back(i);
        std::wstring s=widen(i.name)+L" | "+widen(i.ipv4)+(i.is_up?L"":L" (down)");
        SendMessageW(ifaceBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));
    }
    if(!interfaces.empty()) SendMessageW(ifaceBox,CB_SETCURSEL,0,0);

    wasapiInChoices.clear(); SendMessageW(wasapiInBox,CB_RESETCONTENT,0,0);
    wasapiOutIds.clear(); SendMessageW(wasapiOutBox,CB_RESETCONTENT,0,0);
    wasapiInChoices.push_back({false,false,""});
    SendMessageW(wasapiInBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"None (WDM / ASIO only)"));
    wasapiInChoices.push_back({true,true,"default"});
    SendMessageW(wasapiInBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Loopback: Default Playback"));
    wasapiOutIds.push_back("");
    SendMessageW(wasapiOutBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"None (WDM / ASIO only)"));
    wasapiOutIds.push_back("default");
    SendMessageW(wasapiOutBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Default Playback Device"));

    const auto wdevs = dvs::WasapiBridge::list_devices();
    for(const auto& d:wdevs) {
        if(!d.is_capture) continue;
        wasapiInChoices.push_back({true,false,d.id});
        std::wstring s=L"Capture: "+widen(d.name)+(d.is_default?L" [Default]":L"");
        SendMessageW(wasapiInBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));
    }
    for(const auto& d:wdevs) {
        if(d.is_capture) continue;
        wasapiInChoices.push_back({true,true,d.id});
        std::wstring ls=L"Loopback: "+widen(d.name)+(d.is_default?L" [Default]":L"");
        SendMessageW(wasapiInBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(ls.c_str()));
        wasapiOutIds.push_back(d.id);
        std::wstring os=widen(d.name)+(d.is_default?L" [Default]":L"");
        SendMessageW(wasapiOutBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(os.c_str()));
    }
    SendMessageW(wasapiInBox,CB_SETCURSEL,0,0);
    SendMessageW(wasapiOutBox,CB_SETCURSEL,0,0);
    log(L"Interfaces & WASAPI endpoints refreshed.\r\n");
}

DWORD WINAPI pipe_reader(void* arg) {
    HANDLE pipe=static_cast<HANDLE>(arg); char b[1024]; DWORD n=0; std::string pending;
    while(ReadFile(pipe,b,sizeof(b),&n,nullptr)&&n) {
        pending.append(b,n); size_t e;
        while((e=pending.find('\n'))!=std::string::npos) {
            auto* s=new(std::nothrow) std::wstring(widen(pending.substr(0,e+1))); pending.erase(0,e+1);
            if(!s||!PostMessageW(win,WM_LOG,0,reinterpret_cast<LPARAM>(s))) delete s;
        }
    }
    CloseHandle(pipe); PostMessageW(win,WM_EXIT,0,0); return 0;
}
void stop_daemon() {
    if(!child.hProcess) return;
    TerminateProcess(child.hProcess,0); WaitForSingleObject(child.hProcess,3000);
    CloseHandle(child.hThread); CloseHandle(child.hProcess); child=PROCESS_INFORMATION{};
    running(false); log(L"Daemon stopped.\r\n");
}
void start_daemon() {
    if(child.hProcess) return;
    LRESULT sel=SendMessageW(ifaceBox,CB_GETCURSEL,0,0);
    if(sel==CB_ERR||static_cast<size_t>(sel)>=interfaces.size()) {
        MessageBoxW(win,L"Select network interface first.",L"OpenDVS",MB_ICONWARNING); return;
    }
    auto tx=value(txEdit), rx=value(rxEdit), name=value(nameEdit), toneCh=value(toneChEdit);
    LRESULT li=SendMessageW(latBox,CB_GETCURSEL,0,0);
    if(tx.empty()||rx.empty()||li==CB_ERR) {
        MessageBoxW(win,L"Set TX/RX channels and latency.",L"OpenDVS",MB_ICONWARNING); return;
    }
    auto exe=sibling(L"opendvs.exe");
    if(exe.empty()||GetFileAttributesW(exe.c_str())==INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(win,L"opendvs.exe missing. Run build_windows.cmd first.",L"OpenDVS",MB_ICONERROR); return;
    }
    const wchar_t* lats[]={L"4",L"6",L"10"};
    std::wstring cmd=L"\""+exe+L"\" run --iface \""+widen(interfaces[sel].ipv4)+
        L"\" --tx "+tx+L" --rx "+rx+L" --latency "+lats[li];
    if(!name.empty()) cmd+=L" --name \""+name+L"\"";
    if(SendMessageW(toneBox,BM_GETCHECK,0,0)==BST_CHECKED) {
        cmd+=L" --tone";
        if(!toneCh.empty()) cmd+=L" --tone-ch "+toneCh;
    }
    if(SendMessageW(followBox,BM_GETCHECK,0,0)==BST_CHECKED) cmd+=L" --rx-follow";
    if(SendMessageW(ptpLeaderBox,BM_GETCHECK,0,0)==BST_CHECKED) cmd+=L" --ptp-leader";
    LRESULT wi=SendMessageW(wasapiInBox,CB_GETCURSEL,0,0);
    if(wi!=CB_ERR && static_cast<size_t>(wi)<wasapiInChoices.size() && wasapiInChoices[wi].enabled) {
        cmd+=wasapiInChoices[wi].loopback ? L" --wasapi-loopback \"" : L" --wasapi-in \"";
        cmd+=widen(wasapiInChoices[wi].id)+L"\"";
    }
    LRESULT wo=SendMessageW(wasapiOutBox,CB_GETCURSEL,0,0);
    if(wo!=CB_ERR && static_cast<size_t>(wo)<wasapiOutIds.size() && !wasapiOutIds[wo].empty()) {
        cmd+=L" --wasapi-out \""+widen(wasapiOutIds[wo])+L"\"";
    }
    cmd.push_back(L'\0');
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE}; HANDLE rd=nullptr,wr=nullptr;
    if(!CreatePipe(&rd,&wr,&sa,0)) { log(L"ERROR: cannot create log pipe.\r\n"); return; }
    SetHandleInformation(rd,HANDLE_FLAG_INHERIT,0);
    STARTUPINFOW si{}; si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdOutput=wr; si.hStdError=wr; si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&child)) {
        CloseHandle(rd); CloseHandle(wr); log(L"ERROR: cannot start daemon.\r\n"); return;
    }
    CloseHandle(wr); running(true); log(L"Starting daemon...\r\n");
    HANDLE thread=CreateThread(nullptr,0,pipe_reader,rd,0,nullptr);
    if(thread) CloseHandle(thread); else { CloseHandle(rd); stop_daemon(); }
}

void layout(int w,int h) {
    int m=16,l=110;
    MoveWindow(GetDlgItem(win,1100),m,18,l,22,TRUE); MoveWindow(ifaceBox,m+l,14,w-2*m-l-96,240,TRUE);
    MoveWindow(refreshBtn,w-m-88,14,88,26,TRUE);
    MoveWindow(GetDlgItem(win,1106),m,54,l,22,TRUE); MoveWindow(nameEdit,m+l,50,220,25,TRUE);
    MoveWindow(GetDlgItem(win,1101),m+l+236,54,30,22,TRUE); MoveWindow(txEdit,m+l+268,50,60,25,TRUE);
    MoveWindow(GetDlgItem(win,1102),m+l+342,54,30,22,TRUE); MoveWindow(rxEdit,m+l+374,50,60,25,TRUE);
    MoveWindow(GetDlgItem(win,1103),m,90,l,22,TRUE); MoveWindow(latBox,m+l,86,80,180,TRUE);
    MoveWindow(toneBox,m+l+96,88,132,22,TRUE);
    MoveWindow(GetDlgItem(win,1107),m+l+232,90,24,22,TRUE); MoveWindow(toneChEdit,m+l+258,86,42,25,TRUE);
    MoveWindow(followBox,m+l+316,88,170,22,TRUE);
    MoveWindow(ptpLeaderBox,m+l,120,380,22,TRUE);
    MoveWindow(GetDlgItem(win,1104),m,156,l,22,TRUE); MoveWindow(wasapiInBox,m+l,152,w-2*m-l,240,TRUE);
    MoveWindow(GetDlgItem(win,1105),m,192,l,22,TRUE); MoveWindow(wasapiOutBox,m+l,188,w-2*m-l,240,TRUE);
    MoveWindow(startBtn,m,228,100,30,TRUE); MoveWindow(stopBtn,m+110,228,100,30,TRUE);
    MoveWindow(logEdit,m,272,w-2*m,h-288,TRUE);
}
LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: {
        win=hwnd; HFONT font=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        auto setf=[&](HWND x){ SendMessageW(x,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE); };
        auto label=[&](const wchar_t* s,int id){ HWND x=add(L"STATIC",s,0,id); setf(x); };
        label(L"Network interface",1100); label(L"Device name",1106); label(L"TX",1101); label(L"RX",1102);
        label(L"Latency",1103); label(L"Ch",1107); label(L"WASAPI In (TX)",1104); label(L"WASAPI Out (RX)",1105);
        ifaceBox=add(WC_COMBOBOXW,L"",CBS_DROPDOWNLIST|WS_VSCROLL,IFACE); setf(ifaceBox);
        refreshBtn=add(WC_BUTTON,L"Refresh",BS_PUSHBUTTON,REFRESH); setf(refreshBtn);
        nameEdit=add(WC_EDITW,L"OpenDVS-Church",WS_BORDER|ES_AUTOHSCROLL,NAME); setf(nameEdit);
        txEdit=add(WC_EDITW,L"16",WS_BORDER|ES_NUMBER|ES_CENTER,TX); setf(txEdit);
        rxEdit=add(WC_EDITW,L"16",WS_BORDER|ES_NUMBER|ES_CENTER,RX); setf(rxEdit);
        latBox=add(WC_COMBOBOXW,L"",CBS_DROPDOWNLIST,LAT); setf(latBox);
        for(auto s:{L"4 ms",L"6 ms",L"10 ms"}) SendMessageW(latBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendMessageW(latBox,CB_SETCURSEL,0,0);
        toneBox=add(WC_BUTTON,L"1 kHz test tone",BS_AUTOCHECKBOX,TONE); setf(toneBox);
        toneChEdit=add(WC_EDITW,L"1",WS_BORDER|ES_NUMBER|ES_CENTER,TONE_CH); setf(toneChEdit);
        followBox=add(WC_BUTTON,L"Auto-subscribe AES67",BS_AUTOCHECKBOX,FOLLOW); setf(followBox);
        SendMessageW(followBox,BM_SETCHECK,BST_CHECKED,0);
        ptpLeaderBox=add(WC_BUTTON,L"PTP Leader fallback (act as Grandmaster if no Dante clock)",BS_AUTOCHECKBOX,PTP_LEADER); setf(ptpLeaderBox);
        wasapiInBox=add(WC_COMBOBOXW,L"",CBS_DROPDOWNLIST|WS_VSCROLL,WASAPI_IN); setf(wasapiInBox);
        wasapiOutBox=add(WC_COMBOBOXW,L"",CBS_DROPDOWNLIST|WS_VSCROLL,WASAPI_OUT); setf(wasapiOutBox);
        startBtn=add(WC_BUTTON,L"Start",BS_PUSHBUTTON,START); setf(startBtn);
        stopBtn=add(WC_BUTTON,L"Stop",BS_PUSHBUTTON,STOP); setf(stopBtn);
        logEdit=add(WC_EDITW,L"",ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|WS_VSCROLL|WS_HSCROLL|WS_BORDER,LOG);
        setf(logEdit); refresh(); running(false); return 0;
    }
    case WM_SIZE: layout(LOWORD(lp),HIWORD(lp)); return 0;
    case WM_COMMAND:
        if(LOWORD(wp)==REFRESH) refresh(); else if(LOWORD(wp)==START) start_daemon(); else if(LOWORD(wp)==STOP) stop_daemon();
        return 0;
    case WM_LOG: { auto* s=reinterpret_cast<std::wstring*>(lp); if(s){log(*s);delete s;} return 0; }
    case WM_EXIT:
        if(child.hProcess&&WaitForSingleObject(child.hProcess,0)==WAIT_OBJECT_0) {
            DWORD code=0; GetExitCodeProcess(child.hProcess,&code);
            log(L"Daemon exited (code "+std::to_wstring(code)+L").\r\n");
            CloseHandle(child.hThread);CloseHandle(child.hProcess);child=PROCESS_INFORMATION{};running(false);
        } return 0;
    case WM_CLOSE: stop_daemon(); DestroyWindow(hwnd); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_STANDARD_CLASSES}; InitCommonControlsEx(&cc);
    WNDCLASSW wc{}; wc.lpfnWndProc=proc; wc.hInstance=instance; wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION); wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    wc.lpszClassName=L"OpenDVSControlPanel"; if(!RegisterClassW(&wc)) return 1;
    HWND hwnd=CreateWindowExW(0,wc.lpszClassName,L"OpenDVS - AES67 Control Panel",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,780,610,nullptr,nullptr,instance,nullptr);
    if(!hwnd) return 1; ShowWindow(hwnd,show); UpdateWindow(hwnd);
    MSG m{}; while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}
    return static_cast<int>(m.wParam);
}
