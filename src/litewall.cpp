// LiteWall - tiny live-wallpaper engine for Windows 10/11.
// Video decode + render is done by Windows' own Media Foundation Media Engine
// (hardware accelerated, renders straight into our window), so the process
// itself stays idle: ~0% CPU, small RAM, no extra runtimes or DLLs.
//
// License: MIT

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00

#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <new>
#include <shellapi.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include "mfmediaengine.h"

enum {
    WM_TRAY    = WM_APP + 1,
    WM_ENGINE  = WM_APP + 2,
    WM_SHOWUI  = WM_APP + 3,
    WM_QUITREQ = WM_APP + 4,
    WM_THUMB   = WM_APP + 5,
};
enum { ID_OPEN = 1, ID_PAUSE, ID_CHOOSE, ID_AUTOSTART, ID_EXIT };
enum { TIMER_WATCH = 1, TIMER_TRIM = 2, TIMER_RECOVER = 3 };
enum Hit { H_NONE = 0, H_SELECT, H_PAUSE, H_QUIT, H_FIT0, H_FIT1, H_FIT2, H_TOGGLE };
enum Status { S_NONE, S_MISSING, S_ERROR, S_STARTING, S_PLAYING, S_PAUSED, S_AUTOPAUSED, S_RECOVERING };

static const wchar_t* kCtlClass  = L"LiteWallCtl";
static const wchar_t* kWallClass = L"LiteWallWall";
static const wchar_t* kUiClass   = L"LiteWallUi";
static const wchar_t* kRunKey    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunName   = L"LiteWall";
static const wchar_t* kSettings  = L"Software\\LiteWall";
static const wchar_t* kUninstKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LiteWall";
#define LW_VERSION L"1.1.1"

static HINSTANCE        g_inst;
static HWND             g_ctl;
static HWND             g_wall;
static HWND             g_ui;
static IMFMediaEngine*  g_eng;
static bool             g_userPaused;
static bool             g_autoPaused;
static const wchar_t*   g_autoWhy = L"";
static bool             g_error;
static bool             g_fileMissing;
static bool             g_debug;
static int              g_retries;
static DWORD            g_lastRestart;
static Status           g_lastStatus = S_NONE;
static UINT             g_wmTaskbar;
static RECT             g_monRect;
static wchar_t          g_video[2048];
static int              g_fit;                 // 0 = Fill (crop), 1 = Stretch, 2 = Fit (letterbox)
static LONG             g_epoch;               // id of the current media engine (ignores late events of old ones)
static bool             g_everPlayed;          // current engine reached "can play"
static DWORD            g_playingSince;
static int              g_recover;             // consecutive automatic recovery attempts
static bool             g_recovering;
static unsigned         g_errCode;             // MF_MEDIA_ENGINE_ERR_* of the last error
static HRESULT          g_errHr;
static bool             g_packaged;            // running as an MSIX package (Microsoft Store build)
static HBITMAP          g_thumb;
static int              g_thumbState;          // 0 none, 1 loading, 2 ready, 3 failed
static volatile LONG    g_thumbGen;
static void requestThumbnail();

// ---------------------------------------------------------------- helpers

static void trimMemory() {
    // Hand unused pages back to the OS (lowers the working set shown in Task Manager).
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

static void configPath(wchar_t* out, size_t n, bool dirOnly) {
    wchar_t base[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
    wnsprintfW(out, (int)n, dirOnly ? L"%s\\LiteWall" : L"%s\\LiteWall\\video.txt", base);
}

// Writes %APPDATA%\\LiteWall\\debug.log. Errors are always logged (rare), the rest only when debug.flag exists.
static void logEvent(const char* msg, bool force = false) {
    if (!g_debug && !force) return;
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    configPath(dir, MAX_PATH, true);
    CreateDirectoryW(dir, nullptr);
    wnsprintfW(file, MAX_PATH, L"%s\\debug.log", dir);
    HANDLE h = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    if (GetFileSize(h, nullptr) > 200000) {                  // keep the log small
        SetFilePointer(h, 0, nullptr, FILE_BEGIN);
        SetEndOfFile(h);
    } else {
        SetFilePointer(h, 0, nullptr, FILE_END);
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[320];
    int n = wnsprintfA(line, sizeof(line), "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n",
                       t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, msg);
    DWORD w;
    WriteFile(h, line, (DWORD)n, &w, nullptr);
    CloseHandle(h);
}

static void saveVideoPath() {
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    configPath(dir, MAX_PATH, true);
    CreateDirectoryW(dir, nullptr);
    configPath(file, MAX_PATH, false);
    char utf8[4096];
    int n = WideCharToMultiByte(CP_UTF8, 0, g_video, -1, utf8, sizeof(utf8), nullptr, nullptr);
    if (n <= 1) return;
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, utf8, (DWORD)(n - 1), &w, nullptr);
    CloseHandle(h);
}

// Loads the remembered video path. The path is kept even if the file is currently missing
// (e.g. external drive not plugged in yet) so the wallpaper comes back when it reappears.
static bool loadVideoPath() {
    wchar_t file[MAX_PATH];
    configPath(file, MAX_PATH, false);
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD r = 0;
    ReadFile(h, buf, sizeof(buf) - 1, &r, nullptr);
    CloseHandle(h);
    while (r && (buf[r - 1] == '\r' || buf[r - 1] == '\n' || buf[r - 1] == ' ')) r--;
    buf[r] = 0;
    if (!r) return false;
    wchar_t tmp[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, buf, -1, tmp, (int)(sizeof(tmp) / sizeof(wchar_t)))) return false;
    lstrcpynW(g_video, tmp, (int)(sizeof(g_video) / sizeof(wchar_t)));
    return true;
}

static void loadSettings() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettings, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    DWORD v = 0, sz = sizeof(v), t = 0;
    if (RegQueryValueExW(k, L"Fit", nullptr, &t, (LPBYTE)&v, &sz) == ERROR_SUCCESS && t == REG_DWORD && v <= 2)
        g_fit = (int)v;
    RegCloseKey(k);
}

static void saveSettings() {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettings, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    DWORD v = (DWORD)g_fit;
    RegSetValueExW(k, L"Fit", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(k);
}

static bool isPackagedApp() {
    typedef LONG (WINAPI *PFN)(UINT32*, PWSTR);
    static PFN fn = (PFN)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentPackageFullName");
    if (!fn) return false;
    UINT32 len = 0;
    return fn(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER;      // APPMODEL_ERROR_NO_PACKAGE otherwise
}

static bool isVideoFile(const wchar_t* path) {
    static const wchar_t* ext[] = {L".mp4", L".m4v", L".mov", L".wmv", L".avi", L".webm", L".mkv", L".mpg", L".mpeg"};
    const wchar_t* e = PathFindExtensionW(path);
    for (const wchar_t* x : ext)
        if (!lstrcmpiW(e, x)) return true;
    return false;
}

static bool pickVideo(HWND owner, wchar_t* out) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW o = {};
    o.lStructSize = sizeof(o);
    o.hwndOwner   = owner;
    o.lpstrFilter = L"Video files\0*.mp4;*.m4v;*.mov;*.wmv;*.avi;*.webm;*.mkv\0All files\0*.*\0";
    o.lpstrFile   = path;
    o.nMaxFile    = MAX_PATH;
    o.lpstrTitle  = L"Select a video for your live wallpaper";
    o.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return false;
    lstrcpynW(out, path, MAX_PATH);
    return true;
}

static bool autostartEnabled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    bool ok = RegQueryValueExW(k, kRunName, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(k);
    return ok;
}

static void setAutostartFor(const wchar_t* exeOverride, bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH], val[MAX_PATH + 16];
        if (exeOverride) lstrcpynW(exe, exeOverride, MAX_PATH);
        else GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wnsprintfW(val, MAX_PATH + 16, L"\"%s\" --startup", exe);
        RegSetValueExW(k, kRunName, 0, REG_SZ, (const BYTE*)val, (lstrlenW(val) + 1) * sizeof(wchar_t));
    } else {
        RegDeleteValueW(k, kRunName);
    }
    RegCloseKey(k);
}
static void setAutostart(bool on) { setAutostartFor(nullptr, on); }

// ----------------------------------------------------- media engine callback

struct Notify final : IMFMediaEngineNotify {
    LONG epoch = 0;
    STDMETHODIMP QueryInterface(REFIID r, void** o) override {
        if (!o) return E_POINTER;
        if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_IMFMediaEngineNotify)) {
            *o = static_cast<IMFMediaEngineNotify*>(this);
            return S_OK;
        }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }       // lifetime is managed by startWallpaper/stopWallpaper
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    // Called from Media Foundation worker threads: only bounce to the UI thread.
    // wParam = event | (engine epoch << 8), lParam = (extended HRESULT << 32) | param1 (error code)
    STDMETHODIMP EventNotify(DWORD ev, DWORD_PTR p1, DWORD p2) override {
        if (ev == MF_MEDIA_ENGINE_EVENT_ERROR || ev == MF_MEDIA_ENGINE_EVENT_CANPLAY ||
            ev == MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA)
            PostMessageW(g_ctl, WM_ENGINE, (WPARAM)(((ULONG_PTR)ev & 0xFF) | ((ULONG_PTR)epoch << 8)),
                         (LPARAM)(((ULONGLONG)p2 << 32) | ((ULONGLONG)p1 & 0xFFFFFFFFull)));
        return S_OK;
    }
};
static Notify* g_nt;       // callback object of the current engine
static Notify* g_ntOld;    // previous one, kept alive one more round so late callbacks never touch freed memory

static void applyPause() {
    if (!g_eng) return;
    if (g_userPaused || g_autoPaused) g_eng->Pause();
    else                              g_eng->Play();
}

// Fill / Stretch / Fit: tell the engine which part of the frame to show and where.
static void applyFit() {
    if (!g_eng || !g_wall) return;
    IMFMediaEngineEx* ex = nullptr;
    if (FAILED(g_eng->QueryInterface(IID_IMFMediaEngineEx, (void**)&ex)) || !ex) return;
    DWORD vw = 0, vh = 0;
    g_eng->GetNativeVideoSize(&vw, &vh);
    RECT cr;
    GetClientRect(g_wall, &cr);
    int sw = cr.right, sh = cr.bottom;
    if (vw && vh && sw > 0 && sh > 0) {
        MFVideoNormalizedRect src = {0.0f, 0.0f, 1.0f, 1.0f};
        RECT dst = {0, 0, sw, sh};
        double va = (double)vw / (double)vh, sa = (double)sw / (double)sh;
        if (g_fit == 0) {                                   // Fill: crop the overflow, no distortion
            if (va > sa)      { float k = (float)(sa / va); src.left = (1.0f - k) / 2; src.right = src.left + k; }
            else if (va < sa) { float k = (float)(va / sa); src.top = (1.0f - k) / 2;  src.bottom = src.top + k; }
        } else if (g_fit == 2) {                            // Fit: whole video, black bars
            if (va > sa) { int hh = (int)(sw / va); dst.top = (sh - hh) / 2; dst.bottom = dst.top + hh; }
            else         { int ww = (int)(sh * va); dst.left = (sw - ww) / 2; dst.right = dst.left + ww; }
        }                                                   // Stretch: full source -> full window
        MFARGB border = {0, 0, 0, 255};
        HRESULT hr = ex->UpdateVideoStream(&src, &dst, &border);
        if (FAILED(hr)) logEvent("UpdateVideoStream failed");
    }
    ex->Release();
}

static Status computeStatus() {
    if (!g_video[0])               return S_NONE;
    if (g_fileMissing && !g_wall)  return S_MISSING;
    if (g_error)                   return g_recovering ? S_RECOVERING : S_ERROR;
    if (!g_eng)                    return S_STARTING;
    if (g_userPaused)              return S_PAUSED;
    if (g_autoPaused)              return S_AUTOPAUSED;
    return S_PLAYING;
}

static void uiRefresh() {
    g_lastStatus = computeStatus();
    if (g_ui) InvalidateRect(g_ui, nullptr, FALSE);
}

// ------------------------------------------------------- desktop attachment

struct Attach { HWND workerw; };

static BOOL CALLBACK enumTop(HWND h, LPARAM lp) {
    // Classic layout (Win10 / early Win11): top-level WorkerW holding SHELLDLL_DefView;
    // the *next* top-level WorkerW is the one that sits behind the icons.
    if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr))
        ((Attach*)lp)->workerw = FindWindowExW(nullptr, h, L"WorkerW", nullptr);
    return TRUE;
}

// Where should the wallpaper window live right now?
static bool findHost(HWND* parent, HWND* defview) {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return false;
    HWND dv = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
    if (dv) {                       // Windows 11 24H2+ layout
        *parent = progman;
        *defview = dv;
        return true;
    }
    Attach at = {nullptr};          // classic layout
    EnumWindows(enumTop, (LPARAM)&at);
    if (!at.workerw) return false;
    *parent = at.workerw;
    *defview = nullptr;
    return true;
}

static void primaryMonitorRect(RECT* r) {
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    POINT o = {0, 0};
    GetMonitorInfoW(MonitorFromPoint(o, MONITOR_DEFAULTTOPRIMARY), &mi);
    *r = mi.rcMonitor;
}

static LRESULT CALLBACK wallProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ERASEBKGND) return 1;               // the video engine paints everything
    return DefWindowProcW(h, m, w, l);
}

static void stopWallpaper() {
    if (g_eng) {
        g_eng->Shutdown();
        g_eng->Release();
        g_eng = nullptr;
    }
    if (g_wall) {
        DestroyWindow(g_wall);
        g_wall = nullptr;
    }
    if (g_nt) {
        if (g_ntOld) LocalFree(g_ntOld);
        g_ntOld = g_nt;
        g_nt = nullptr;
    }
}

static bool startWallpaperImpl() {
    stopWallpaper();
    if (!g_video[0]) return false;
    if (!PathFileExistsW(g_video)) { g_fileMissing = true; return false; }
    g_fileMissing = false;

    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return false;
    DWORD_PTR res;
    SendMessageTimeoutW(progman, 0x052C, 0xD, 1, SMTO_NORMAL, 1000, &res);   // spawn WorkerW

    HWND parent = nullptr, defview = nullptr;
    if (!findHost(&parent, &defview)) return false;

    primaryMonitorRect(&g_monRect);
    POINT pt = {g_monRect.left, g_monRect.top};
    ScreenToClient(parent, &pt);
    int w = g_monRect.right - g_monRect.left;
    int h = g_monRect.bottom - g_monRect.top;

    g_wall = CreateWindowExW(0, kWallClass, L"LiteWall", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                             pt.x, pt.y, w, h, parent, nullptr, g_inst, nullptr);
    if (!g_wall) return false;
    if (defview)
        SetWindowPos(g_wall, defview, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    IMFMediaEngineClassFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IMFMediaEngineClassFactory, (void**)&fac)))
        return false;

    IMFAttributes* attr = nullptr;
    MFCreateAttributes(&attr, 2);
    g_nt = new (LocalAlloc(LPTR, sizeof(Notify))) Notify();   // plain Windows heap: no C++ runtime allocator needed
    g_nt->epoch = ++g_epoch;
    g_everPlayed = false;
    g_playingSince = 0;
    attr->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, static_cast<IMFMediaEngineNotify*>(g_nt));
    attr->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, (UINT64)(UINT_PTR)g_wall);
    HRESULT hr = fac->CreateInstance(0, attr, &g_eng);
    attr->Release();
    fac->Release();
    if (FAILED(hr) || !g_eng) return false;

    g_eng->SetLoop(TRUE);
    g_eng->SetMuted(TRUE);

    wchar_t url[2048];
    DWORD n = 2048;
    if (FAILED(UrlCreateFromPathW(g_video, url, &n, 0))) lstrcpynW(url, g_video, 2048);
    BSTR b = SysAllocString(url);
    hr = g_eng->SetSource(b);
    SysFreeString(b);
    if (FAILED(hr)) return false;

    g_error = false;
    g_retries = 0;
    g_lastRestart = GetTickCount();
    applyPause();
    applyFit();
    return true;
}

static bool startWallpaper() {
    bool ok = startWallpaperImpl();
    if (!ok) stopWallpaper();
    uiRefresh();
    return ok;
}

// Use a new video (picked, dropped, passed on the command line...) and remember it.
static void setVideo(const wchar_t* path) {
    lstrcpynW(g_video, path, (int)(sizeof(g_video) / sizeof(wchar_t)));
    saveVideoPath();
    g_error = false;
    g_fileMissing = false;
    g_retries = 0;
    g_recover = 0;
    g_recovering = false;
    if (g_ctl) KillTimer(g_ctl, TIMER_RECOVER);
    startWallpaper();
    if (g_ui) requestThumbnail();
}

// ------------------------------------------------------------------- tray

static void trayAdd() {
    NOTIFYICONDATAW nid = {};
    nid.cbSize           = sizeof(nid);
    nid.hWnd             = g_ctl;
    nid.uID              = 1;
    nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon            = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    if (!nid.hIcon) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpyW(nid.szTip, L"LiteWall");
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void trayRemove() {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd   = g_ctl;
    nid.uID    = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void showMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_OPEN, L"Open LiteWall");
    SetMenuDefaultItem(m, ID_OPEN, FALSE);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_PAUSE, g_userPaused ? L"Resume" : L"Pause");
    AppendMenuW(m, MF_STRING, ID_CHOOSE, L"Select video...");
    if (g_packaged) AppendMenuW(m, MF_STRING, ID_AUTOSTART, L"Startup settings...");
    else AppendMenuW(m, MF_STRING | (autostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_ctl);
    TrackPopupMenu(m, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON, p.x, p.y, 0, g_ctl, nullptr);
    PostMessageW(g_ctl, WM_NULL, 0, 0);
    DestroyMenu(m);
}

// ================================================================= UI window
// Minimal dark-blue / black window, custom drawn with plain GDI (no extra libraries).
// It only exists while it is open: closing it frees everything, the wallpaper keeps playing.

static const int UI_W = 400, UI_H = 496;      // logical size (96 dpi)

static int      g_dpi = 96;
static int      g_hover, g_down;
static bool     g_tracking;
static bool     g_autostartCache;
static HFONT    fTitle, fSub, fLabel, fName, fStatus, fBtn, fBtn2, fSmall;

#define C_BG_TOP   RGB(5, 7, 12)
#define C_BG_BOT   RGB(12, 24, 56)
#define C_CARD     RGB(14, 26, 51)
#define C_BORDER   RGB(30, 48, 88)
#define C_BLUE     RGB(45, 108, 246)
#define C_BLUE_H   RGB(74, 130, 255)
#define C_BLUE_D   RGB(36, 89, 209)
#define C_TEXT     RGB(234, 240, 255)
#define C_MUTED    RGB(127, 141, 176)
#define C_GREEN    RGB(61, 220, 151)
#define C_AMBER    RGB(245, 185, 66)
#define C_RED      RGB(255, 107, 125)

static int S(int v) { return MulDiv(v, g_dpi, 96); }
static RECT SR(int l, int t, int r, int b) { RECT x = {S(l), S(t), S(r), S(b)}; return x; }

static RECT rectOf(int id) {
    switch (id) {
    case H_SELECT: return SR(28, 274, 372, 320);
    case H_PAUSE:  return SR(28, 330, 192, 370);
    case H_QUIT:   return SR(208, 330, 372, 370);
    case H_FIT0:   return SR(186, 382, 248, 412);
    case H_FIT1:   return SR(248, 382, 310, 412);
    case H_FIT2:   return SR(310, 382, 372, 412);
    case H_TOGGLE: return SR(28, 424, 372, 454);
    }
    return SR(0, 0, 0, 0);
}

static int hitTest(int x, int y) {
    POINT p = {x, y};
    for (int id = H_SELECT; id <= H_TOGGLE; id++) {
        RECT r = rectOf(id);
        if (PtInRect(&r, p)) return id;
    }
    return H_NONE;
}

static HFONT mkFont(int px, int weight) {
    return CreateFontW(-MulDiv(px, g_dpi, 96), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

static void freeFonts() {
    HFONT* all[] = {&fTitle, &fSub, &fLabel, &fName, &fStatus, &fBtn, &fBtn2, &fSmall};
    for (HFONT* f : all) {
        if (*f) DeleteObject(*f);
        *f = nullptr;
    }
}

static void makeFonts() {
    freeFonts();
    fTitle  = mkFont(28, FW_SEMIBOLD);
    fSub    = mkFont(13, FW_NORMAL);
    fLabel  = mkFont(11, FW_SEMIBOLD);
    fName   = mkFont(17, FW_SEMIBOLD);
    fStatus = mkFont(13, FW_NORMAL);
    fBtn    = mkFont(16, FW_SEMIBOLD);
    fBtn2   = mkFont(14, FW_SEMIBOLD);
    fSmall  = mkFont(11, FW_NORMAL);
}

static void txt(HDC dc, const wchar_t* t, RECT r, HFONT f, COLORREF c, UINT fl) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, t, -1, &r, fl | DT_NOPREFIX);
}

static void rrect(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN   p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(radius) * 2, S(radius) * 2);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void circle(HDC dc, int cx, int cy, int rad, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    HPEN   p = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

struct ThumbReq {
    wchar_t path[2048];
    LONG    gen;
    int     w, h;
};

static DWORD WINAPI thumbThread(LPVOID p) {
    ThumbReq* rq = (ThumbReq*)p;
    HBITMAP hbm = nullptr;
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellItemImageFactory* f = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(rq->path, nullptr, IID_IShellItemImageFactory, (void**)&f)) && f) {
        SIZE sz = {rq->w, rq->h};
        if (FAILED(f->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbm))) hbm = nullptr;
        f->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    PostMessageW(g_ctl, WM_THUMB, (WPARAM)rq->gen, (LPARAM)hbm);
    LocalFree(rq);
    return 0;
}

static void freeThumb() {
    if (g_thumb) DeleteObject(g_thumb);
    g_thumb = nullptr;
    g_thumbState = 0;
    InterlockedIncrement(&g_thumbGen);            // anything still loading is now stale
}

// Asks Windows for the video's thumbnail on a worker thread (never blocks the UI).
static void requestThumbnail() {
    freeThumb();
    if (!g_video[0] || !g_ui) return;
    ThumbReq* rq = (ThumbReq*)LocalAlloc(LPTR, sizeof(ThumbReq));
    if (!rq) return;
    lstrcpynW(rq->path, g_video, 2048);
    rq->gen = g_thumbGen;
    rq->w = S(344);
    rq->h = S(172);
    HANDLE t = CreateThread(nullptr, 0, thumbThread, rq, 0, nullptr);
    if (!t) { LocalFree(rq); g_thumbState = 3; return; }
    CloseHandle(t);
    g_thumbState = 1;
}

static void shade(HDC dc, RECT r, BYTE alpha) {
    HDC t = CreateCompatibleDC(dc);
    HBITMAP b = CreateCompatibleBitmap(dc, 1, 1);
    HGDIOBJ ob = SelectObject(t, b);
    SetPixel(t, 0, 0, RGB(3, 6, 14));
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, alpha, 0};
    AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, t, 0, 0, 1, 1, bf);
    SelectObject(t, ob);
    DeleteObject(b);
    DeleteDC(t);
}

static void drawThumbCover(HDC dc, RECT card) {
    BITMAP bm;
    if (!GetObjectW(g_thumb, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return;
    HDC s2 = CreateCompatibleDC(dc);
    HGDIOBJ ob = SelectObject(s2, g_thumb);
    int cw = card.right - card.left, ch = card.bottom - card.top;
    double ca = (double)cw / ch, ba = (double)bm.bmWidth / bm.bmHeight;
    int sx = 0, sy = 0, sw = bm.bmWidth, sh = bm.bmHeight;
    if (ba > ca) { sw = (int)(bm.bmHeight * ca); sx = (bm.bmWidth - sw) / 2; }
    else         { sh = (int)(bm.bmWidth / ca);  sy = (bm.bmHeight - sh) / 2; }
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, card.left, card.top, cw, ch, s2, sx, sy, sw, sh, SRCCOPY);
    SelectObject(s2, ob);
    DeleteDC(s2);
}

static void paintUi(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC m = CreateCompatibleDC(dc);
    HBITMAP bm = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ oldBm = SelectObject(m, bm);

    // background: black -> deep navy
    TRIVERTEX v[2] = {
        {0, 0, 0x0500, 0x0700, 0x0C00, 0},
        {rc.right, rc.bottom, 0x0C00, 0x1800, 0x3800, 0},
    };
    GRADIENT_RECT gr = {0, 1};
    GradientFill(m, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);

    // header
    txt(m, L"LiteWall", SR(28, 16, 372, 54), fTitle, C_TEXT, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    txt(m, L"Lightweight live wallpaper - developed by Praveen", SR(28, 54, 372, 74), fSub, C_MUTED, DT_LEFT | DT_SINGLELINE);

    // ---- video preview card (thumbnail of the selected video)
    Status st = computeStatus();
    RECT card = SR(28, 86, 372, 258);
    int rad = S(14);
    if (g_thumb) {
        HRGN rg = CreateRoundRectRgn(card.left, card.top, card.right + 1, card.bottom + 1, rad * 2, rad * 2);
        SelectClipRgn(m, rg);
        drawThumbCover(m, card);
        SelectClipRgn(m, nullptr);
        DeleteObject(rg);
    } else {
        rrect(m, card, 14, C_CARD, C_BORDER);
        int cx = (card.left + card.right) / 2, cy = (card.top + card.bottom) / 2 - S(10);
        int r = S(24);
        HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), C_BORDER);
        HGDIOBJ op = SelectObject(m, pen), ob = SelectObject(m, GetStockObject(NULL_BRUSH));
        Ellipse(m, cx - r, cy - r, cx + r, cy + r);
        SelectObject(m, ob);
        SelectObject(m, op);
        DeleteObject(pen);
        POINT tri[3] = {{cx - S(7), cy - S(11)}, {cx - S(7), cy + S(11)}, {cx + S(12), cy}};
        HBRUSH tb = CreateSolidBrush(C_MUTED);
        HPEN tp = CreatePen(PS_SOLID, 1, C_MUTED);
        HGDIOBJ ob2 = SelectObject(m, tb), op2 = SelectObject(m, tp);
        Polygon(m, tri, 3);
        SelectObject(m, ob2);
        SelectObject(m, op2);
        DeleteObject(tb);
        DeleteObject(tp);
        RECT lab = card;
        lab.top = cy + r + S(8);
        lab.bottom = lab.top + S(22);
        txt(m, g_video[0] ? (g_thumbState == 1 ? L"Loading preview..." : L"No preview available")
                          : L"No video selected",
            lab, fStatus, C_MUTED, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
    // bottom overlay: status dot + file name, short status on the right
    if (g_video[0]) {
        RECT bar = card;
        bar.top = card.bottom - S(36);
        HRGN rg = CreateRoundRectRgn(card.left, card.top, card.right + 1, card.bottom + 1, rad * 2, rad * 2);
        SelectClipRgn(m, rg);
        shade(m, bar, g_thumb ? 170 : 0);
        SelectClipRgn(m, nullptr);
        DeleteObject(rg);

        COLORREF sc = C_MUTED;
        const wchar_t* word = L"";
        switch (st) {
        case S_NONE:       break;
        case S_MISSING:    word = L"File missing";  sc = C_AMBER; break;
        case S_ERROR:      word = L"Can't play";    sc = C_RED;   break;
        case S_STARTING:   word = L"Starting";                    break;
        case S_PLAYING:    word = L"Playing";       sc = C_GREEN; break;
        case S_PAUSED:     word = L"Paused";        sc = C_AMBER; break;
        case S_AUTOPAUSED: word = L"Paused (auto)"; sc = C_AMBER; break;
        case S_RECOVERING: word = L"Recovering..."; sc = C_AMBER; break;
        }
        wchar_t errWord[40];
        if (st == S_ERROR) {
            wnsprintfW(errWord, 40, L"Can't play (%u)", g_errCode);
            word = errWord;
        }
        int midy = (bar.top + bar.bottom) / 2;
        circle(m, card.left + S(18), midy, S(4), sc);
        RECT nr = {card.left + S(30), bar.top, card.right - S(104), bar.bottom};
        txt(m, PathFindFileNameW(g_video), nr, fStatus, C_TEXT, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        RECT wr = {card.right - S(104), bar.top, card.right - S(14), bar.bottom};
        txt(m, word, wr, fSmall, sc == C_MUTED ? C_MUTED : sc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    }
    // card outline (on top of the picture)
    {
        HPEN pen = CreatePen(PS_SOLID, 1, C_BORDER);
        HGDIOBJ op = SelectObject(m, pen), ob = SelectObject(m, GetStockObject(NULL_BRUSH));
        RoundRect(m, card.left, card.top, card.right, card.bottom, rad * 2, rad * 2);
        SelectObject(m, ob);
        SelectObject(m, op);
        DeleteObject(pen);
    }

    // ---- primary button
    {
        COLORREF f = g_down == H_SELECT && g_hover == H_SELECT ? C_BLUE_D : (g_hover == H_SELECT ? C_BLUE_H : C_BLUE);
        rrect(m, rectOf(H_SELECT), 14, f, f);
        txt(m, g_video[0] ? L"Change video" : L"Select video", rectOf(H_SELECT), fBtn, RGB(255, 255, 255),
            DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
    // ---- secondary buttons
    {
        bool can = g_video[0] != 0;
        COLORREF f = g_hover == H_PAUSE && can ? RGB(20, 38, 74) : C_CARD;
        rrect(m, rectOf(H_PAUSE), 12, f, C_BORDER);
        txt(m, g_userPaused ? L"Resume" : L"Pause", rectOf(H_PAUSE), fBtn2, can ? C_TEXT : C_MUTED,
            DT_CENTER | DT_SINGLELINE | DT_VCENTER);

        bool hq = g_hover == H_QUIT;
        rrect(m, rectOf(H_QUIT), 12, hq ? RGB(40, 18, 30) : C_CARD, hq ? RGB(110, 40, 60) : C_BORDER);
        txt(m, L"Quit", rectOf(H_QUIT), fBtn2, hq ? C_RED : C_TEXT, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
    // ---- scaling selector (segmented control)
    {
        RECT lab = SR(28, 382, 180, 412);
        txt(m, L"Video scaling", lab, fStatus, RGB(200, 210, 235), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        RECT all = SR(186, 382, 372, 412);
        rrect(m, all, 10, C_CARD, C_BORDER);
        static const wchar_t* names[3] = {L"Fill", L"Stretch", L"Fit"};
        for (int i = 0; i < 3; i++) {
            RECT r = rectOf(H_FIT0 + i);
            if (g_fit == i) {
                RECT in = r;
                InflateRect(&in, -S(3), -S(3));
                rrect(m, in, 8, C_BLUE, C_BLUE);
            }
            txt(m, names[i], r, fSmall, g_fit == i ? RGB(255, 255, 255) : (g_hover == H_FIT0 + i ? C_TEXT : C_MUTED),
                DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
    }
    // ---- start-with-windows switch (Store build: link to Windows startup settings)
    {
        RECT row = rectOf(H_TOGGLE);
        RECT lab = row;
        lab.right = row.right - S(60);
        txt(m, g_packaged ? L"Startup settings" : L"Start with Windows", lab, fStatus,
            g_hover == H_TOGGLE ? C_TEXT : RGB(200, 210, 235), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        if (g_packaged) {
            RECT chev = row;
            chev.left = row.right - S(30);
            txt(m, L">", chev, fBtn, C_MUTED, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        } else {
            int tw = S(44), th = S(24);
            RECT tr = {row.right - tw, row.top + (row.bottom - row.top - th) / 2, row.right, 0};
            tr.bottom = tr.top + th;
            rrect(m, tr, 12, g_autostartCache ? C_BLUE : RGB(30, 48, 88), g_autostartCache ? C_BLUE : RGB(44, 66, 112));
            int kr = S(9);
            int kx = g_autostartCache ? tr.right - S(12) : tr.left + S(12);
            circle(m, kx, (tr.top + tr.bottom) / 2, kr, RGB(255, 255, 255));
        }
    }
    // footer
    txt(m, L"Closing this window keeps the wallpaper running.", SR(28, 468, 372, 486), fSmall, C_MUTED,
        DT_LEFT | DT_SINGLELINE);

    BitBlt(dc, 0, 0, rc.right, rc.bottom, m, 0, 0, SRCCOPY);
    SelectObject(m, oldBm);
    DeleteObject(bm);
    DeleteDC(m);
    EndPaint(h, &ps);
}

typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
typedef BOOL (WINAPI *PFN_AdjustWindowRectExForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);

static void layoutUiWindow(HWND h, bool center) {
    static auto pAdj = (PFN_AdjustWindowRectExForDpi)GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi");
    RECT r = {0, 0, S(UI_W), S(UI_H)};
    DWORD style = (DWORD)GetWindowLongPtrW(h, GWL_STYLE);
    if (pAdj) pAdj(&r, style, FALSE, 0, (UINT)g_dpi);
    else      AdjustWindowRectEx(&r, style, FALSE, 0);
    int w = r.right - r.left, hh = r.bottom - r.top;
    int x = 0, y = 0;
    UINT fl = SWP_NOZORDER | SWP_NOACTIVATE;
    if (center) {
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
        x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
        y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - hh) / 2;
    } else {
        fl |= SWP_NOMOVE;
    }
    SetWindowPos(h, nullptr, x, y, w, hh, fl);
}

static void doSelectVideo(HWND owner) {
    wchar_t p[MAX_PATH];
    if (pickVideo(owner, p)) setVideo(p);
}

static void togglePause() {
    if (!g_video[0]) return;
    g_userPaused = !g_userPaused;
    applyPause();
    if (g_userPaused) trimMemory();
    uiRefresh();
}

static void uiActivate(int id) {
    switch (id) {
    case H_SELECT: doSelectVideo(g_ui); break;
    case H_PAUSE:  togglePause(); break;
    case H_QUIT:   PostMessageW(g_ctl, WM_QUITREQ, 0, 0); break;
    case H_FIT0: case H_FIT1: case H_FIT2:
        g_fit = id - H_FIT0;
        saveSettings();
        applyFit();
        InvalidateRect(g_ui, nullptr, FALSE);
        break;
    case H_TOGGLE:
        if (g_packaged) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            setAutostart(!autostartEnabled());
            g_autostartCache = autostartEnabled();
            InvalidateRect(g_ui, nullptr, FALSE);
        }
        break;
    }
}

static LRESULT CALLBACK uiProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT:
        paintUi(h);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        int id = hitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        if (!g_tracking) {
            TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            g_tracking = true;
        }
        if (id != g_hover) {
            g_hover = id;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = false;
        g_hover = H_NONE;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, g_hover ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        g_down = g_hover;
        SetCapture(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int id = hitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        int d = g_down;
        g_down = H_NONE;
        InvalidateRect(h, nullptr, FALSE);
        if (d && d == id) uiActivate(id);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) DestroyWindow(h);
        return 0;
    case WM_DROPFILES: {
        wchar_t p[MAX_PATH];
        if (DragQueryFileW((HDROP)w, 0, p, MAX_PATH) && isVideoFile(p)) setVideo(p);
        DragFinish((HDROP)w);
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(w);
        makeFonts();
        RECT* nr = (RECT*)l;
        SetWindowPos(h, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_DESTROY:
        DragAcceptFiles(h, FALSE);
        freeFonts();
        freeThumb();
        g_ui = nullptr;
        g_hover = g_down = H_NONE;
        g_tracking = false;
        PostMessageW(g_ctl, WM_TIMER, TIMER_TRIM, 0);      // give the memory back
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void showUi() {
    if (g_ui) {
        if (IsIconic(g_ui)) ShowWindow(g_ui, SW_RESTORE);
        SetForegroundWindow(g_ui);
        return;
    }
    g_autostartCache = autostartEnabled();
    g_ui = CreateWindowExW(0, kUiClass, L"LiteWall", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, UI_W, UI_H, nullptr, nullptr, g_inst, nullptr);
    if (!g_ui) return;

    static auto pDpi = (PFN_GetDpiForWindow)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    g_dpi = pDpi ? (int)pDpi(g_ui) : 96;
    if (g_dpi < 96) g_dpi = 96;
    makeFonts();

    // dark title bar (Win10 1809+/Win11), matching caption colour on Win11
    BOOL on = TRUE;
    DwmSetWindowAttribute(g_ui, 20, &on, sizeof(on));
    DwmSetWindowAttribute(g_ui, 19, &on, sizeof(on));
    COLORREF cap = C_BG_TOP, txtc = C_TEXT, brd = C_BORDER;
    DwmSetWindowAttribute(g_ui, 35, &cap, sizeof(cap));
    DwmSetWindowAttribute(g_ui, 36, &txtc, sizeof(txtc));
    DwmSetWindowAttribute(g_ui, 34, &brd, sizeof(brd));

    DragAcceptFiles(g_ui, TRUE);
    layoutUiWindow(g_ui, true);
    ShowWindow(g_ui, SW_SHOW);
    SetForegroundWindow(g_ui);
    requestThumbnail();
    uiRefresh();
}

// ---------------------------------------------------------- control window

static bool foregroundIsShell() {
    HWND f = GetForegroundWindow();
    if (!f) return true;
    wchar_t c[64] = L"";
    GetClassNameW(f, c, 64);
    return !lstrcmpW(c, L"Progman") || !lstrcmpW(c, L"WorkerW") ||
           !lstrcmpW(c, L"Shell_TrayWnd") || !lstrcmpW(c, L"Shell_SecondaryTrayWnd");
}

static void watchTick() {
    static int badTicks = 0, busyTicks = 0, tick = 0;
    static ULONGLONG lastTick = 0;
    tick++;

    // Woke up from sleep / hibernate (or the PC was frozen for a while): the GPU device may have been
    // reset, so rebuild playback proactively instead of waiting for an error.
    ULONGLONG now = GetTickCount64();
    if (lastTick && now - lastTick > 5000 && g_wall && g_video[0]) {
        logEvent("resume after long gap: restarting playback", true);
        startWallpaper();
        g_lastRestart = GetTickCount();
        badTicks = 0;
    }
    lastTick = now;
    if (g_eng && !g_error && g_playingSince && GetTickCount() - g_playingSince > 60000) g_recover = 0;   // stable again

    // 1) Keep the wallpaper attached (Show Desktop / Explorer restart / early boot can detach it).
    //    A problem must last 2+ ticks before we rebuild, so short Explorer hiccups
    //    (desktop Refresh, icon redraws) never interrupt the video.
    if (g_video[0]) {
        if (!g_wall) {
            bool missing = false;
            if (tick % 3 == 0 || !g_fileMissing) missing = !PathFileExistsW(g_video);
            else missing = true;
            if (missing) {
                g_fileMissing = true;                  // e.g. USB drive not plugged in: keep waiting
            } else if (g_retries < 120) {
                g_retries++;
                startWallpaper();
            }
        } else {
            HWND p = nullptr, dv = nullptr;
            bool ok = findHost(&p, &dv);
            RECT r;
            primaryMonitorRect(&r);
            bool bad = !IsWindow(g_wall) || !IsWindowVisible(g_wall) ||
                       (ok && GetParent(g_wall) != p) || !EqualRect(&r, &g_monRect);
            badTicks = bad ? badTicks + 1 : 0;
            if (badTicks >= 2 && GetTickCount() - g_lastRestart > 3000) {
                logEvent("restart: wallpaper detached");
                startWallpaper();
                g_lastRestart = GetTickCount();
                badTicks = 0;
            }
        }
    }

    // 2) Auto-pause: real fullscreen app / game / presentation, locked PC, or battery saver.
    //    Pausing needs 3 busy ticks in a row (so a blip never pauses); resuming is instant.
    const wchar_t* why = L"";
    bool busy = false;
    QUERY_USER_NOTIFICATION_STATE s;
    if (SUCCEEDED(SHQueryUserNotificationState(&s))) {
        if (s == QUNS_NOT_PRESENT) {
            busy = true;
            why = L"screen locked";
        } else if (!foregroundIsShell() &&
                   (s == QUNS_BUSY || s == QUNS_RUNNING_D3D_FULL_SCREEN || s == QUNS_PRESENTATION_MODE)) {
            busy = true;
            why = L"fullscreen app active";
        }
    }
    SYSTEM_POWER_STATUS sp;
    if (!busy && GetSystemPowerStatus(&sp) && (sp.SystemStatusFlag & 1)) {
        busy = true;
        why = L"battery saver on";
    }
    busyTicks = busy ? busyTicks + 1 : 0;
    bool want = g_autoPaused ? busy : (busyTicks >= 3);
    if (want != g_autoPaused) {
        g_autoPaused = want;
        g_autoWhy = why;
        logEvent(want ? "auto-pause" : "auto-resume");
        applyPause();
        if (want) trimMemory();
    } else if (want) {
        g_autoWhy = why;
    }

    if (computeStatus() != g_lastStatus) uiRefresh();
}

static LRESULT CALLBACK ctlProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_TRAY:
        if (LOWORD(l) == WM_LBUTTONUP || LOWORD(l) == WM_LBUTTONDBLCLK) showUi();
        else if (LOWORD(l) == WM_RBUTTONUP) showMenu();
        return 0;

    case WM_SHOWUI:
        showUi();
        return 0;

    case WM_QUITREQ:
        DestroyWindow(h);
        return 0;

    case WM_COPYDATA: {                    // a second launch handing us a video path
        COPYDATASTRUCT* cd = (COPYDATASTRUCT*)l;
        if (cd && cd->dwData == 1 && cd->lpData && cd->cbData >= sizeof(wchar_t) && cd->cbData <= 2000 * sizeof(wchar_t)) {
            wchar_t p[2048];
            int n = (int)(cd->cbData / sizeof(wchar_t));
            memcpy(p, cd->lpData, cd->cbData);
            p[n - 1] = 0;
            if (PathFileExistsW(p)) setVideo(p);
        }
        return TRUE;
    }

    case WM_ENGINE: {
        DWORD ev = (DWORD)(w & 0xFF);
        LONG ep = (LONG)(w >> 8);
        if (!g_eng || ep != g_epoch) return 0;        // late event from an engine we already replaced
        if (ev == MF_MEDIA_ENGINE_EVENT_ERROR) {
            g_errCode = (unsigned)((ULONGLONG)l & 0xFFFFFFFFull);
            g_errHr   = (HRESULT)(((ULONGLONG)l >> 32) & 0xFFFFFFFFull);
            g_error = true;
            char msg[160];
            wnsprintfA(msg, sizeof(msg), "ENGINE ERROR code=%u hr=0x%08X playedBefore=%d attempt=%d",
                       g_errCode, (unsigned)g_errHr, g_everPlayed ? 1 : 0, g_recover);
            logEvent(msg, true);
            // code 4 = "source not supported": retrying will not help unless it worked before.
            bool permanent = (!g_everPlayed && g_errCode == 4);
            if (!permanent) {
                static const UINT delays[] = {1500, 5000, 15000, 60000};
                UINT d = delays[g_recover < 3 ? g_recover : 3];       // keep trying, slowly, forever
                g_recover++;
                g_recovering = true;
                SetTimer(g_ctl, TIMER_RECOVER, d, nullptr);
            }
        } else {
            g_error = false;
            g_recovering = false;
            applyFit();
            if (ev == MF_MEDIA_ENGINE_EVENT_CANPLAY) {
                g_everPlayed = true;
                g_playingSince = GetTickCount() | 1;
                applyPause();
            }
        }
        uiRefresh();
        return 0;
    }

    case WM_THUMB:
        if (g_ui && (LONG)w == g_thumbGen) {
            if (g_thumb) DeleteObject(g_thumb);
            g_thumb = (HBITMAP)l;
            g_thumbState = l ? 2 : 3;
            InvalidateRect(g_ui, nullptr, FALSE);
        } else if (l) {
            DeleteObject((HGDIOBJ)l);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_OPEN:      showUi(); break;
        case ID_PAUSE:     togglePause(); break;
        case ID_CHOOSE:    doSelectVideo(nullptr); break;
        case ID_AUTOSTART:
            if (g_packaged) {
                ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                setAutostart(!autostartEnabled());
                g_autostartCache = autostartEnabled();
                if (g_ui) InvalidateRect(g_ui, nullptr, FALSE);
            }
            break;
        case ID_EXIT:      DestroyWindow(h); break;
        }
        return 0;

    case WM_TIMER:
        if (w == TIMER_WATCH) {
            watchTick();
        } else if (w == TIMER_TRIM) {
            KillTimer(h, TIMER_TRIM);
            trimMemory();
        } else if (w == TIMER_RECOVER) {
            KillTimer(h, TIMER_RECOVER);
            logEvent("auto-recover: restarting playback", true);
            g_recovering = false;
            startWallpaper();
        }
        return 0;

    case WM_DESTROY:
        KillTimer(h, TIMER_WATCH);
        if (g_ui) DestroyWindow(g_ui);
        trayRemove();
        stopWallpaper();
        PostQuitMessage(0);
        return 0;
    }
    if (m == g_wmTaskbar && m != 0) {      // Explorer restarted: tray icon + desktop host are gone
        trayAdd();
        g_retries = 0;
        startWallpaper();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ----------------------------------------------------------- self install

static void installedExePath(wchar_t* out) {
    wchar_t base[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base);
    wnsprintfW(out, MAX_PATH, L"%s\\LiteWall\\LiteWall.exe", base);
}

static bool isInstalledCopy() {
    wchar_t inst[MAX_PATH], self[MAX_PATH];
    installedExePath(inst);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return lstrcmpiW(self, inst) == 0;
}

static void createStartMenuShortcut(const wchar_t* exe) {
    wchar_t dir[MAX_PATH] = L"", lnk[MAX_PATH];
    SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, dir);      // per-user Start Menu\Programs
    wnsprintfW(lnk, MAX_PATH, L"%s\\LiteWall.lnk", dir);
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return;
    sl->SetPath(exe);
    sl->SetDescription(L"LiteWall - lightweight live wallpaper");
    sl->SetIconLocation(exe, 0);
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        pf->Save(lnk, TRUE);
        pf->Release();
    }
    sl->Release();
}

static void regStr(HKEY k, const wchar_t* name, const wchar_t* val) {
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val, (DWORD)((lstrlenW(val) + 1) * sizeof(wchar_t)));
}

// Makes LiteWall show up in Settings > Apps > Installed apps with a working "Uninstall".
static void registerUninstall(const wchar_t* inst, const wchar_t* dir) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    wchar_t un[MAX_PATH + 32];
    wnsprintfW(un, MAX_PATH + 32, L"\"%s\" --uninstall", inst);
    regStr(k, L"DisplayName", L"LiteWall");
    regStr(k, L"DisplayVersion", LW_VERSION);
    regStr(k, L"Publisher", L"Praveen");
    regStr(k, L"DisplayIcon", inst);
    regStr(k, L"InstallLocation", dir);
    regStr(k, L"UninstallString", un);
    DWORD one = 1;
    RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegCloseKey(k);
}

static HWND findRunning();

static void runUninstall() {
    if (MessageBoxW(nullptr, L"Remove LiteWall from this PC?\n\nThis deletes the app, its Start Menu shortcut, "
                    L"the startup entry and your saved settings. Your video files are not touched.",
                    L"LiteWall", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    if (HWND other = findRunning()) {
        PostMessageW(other, WM_QUITREQ, 0, 0);
        for (int i = 0; i < 25 && findRunning(); i++) Sleep(200);
    }
    setAutostartFor(nullptr, false);
    wchar_t dir[MAX_PATH] = L"", lnk[MAX_PATH];
    SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, dir);
    wnsprintfW(lnk, MAX_PATH, L"%s\\LiteWall.lnk", dir);
    DeleteFileW(lnk);
    SHDeleteKeyW(HKEY_CURRENT_USER, kUninstKey);
    SHDeleteKeyW(HKEY_CURRENT_USER, kSettings);

    wchar_t cfg[MAX_PATH + 2] = L"";
    configPath(cfg, MAX_PATH, true);
    cfg[lstrlenW(cfg) + 1] = 0;                                   // double-NUL for SHFileOperation
    SHFILEOPSTRUCTW fo = {};
    fo.wFunc  = FO_DELETE;
    fo.pFrom  = cfg;
    fo.fFlags = FOF_NO_UI | FOF_NOCONFIRMATION | FOF_SILENT;
    SHFileOperationW(&fo);

    MessageBoxW(nullptr, L"LiteWall has been removed.", L"LiteWall", MB_OK | MB_ICONINFORMATION);

    wchar_t inst[MAX_PATH], idir[MAX_PATH], cmd[2 * MAX_PATH + 80];
    installedExePath(inst);
    lstrcpyW(idir, inst);
    PathRemoveFileSpecW(idir);
    wnsprintfW(cmd, 2 * MAX_PATH + 80, L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"%s\"", idir);
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// First run from anywhere (Downloads, zip...): copy to %LOCALAPPDATA%\LiteWall, add Start-menu
// entry, enable start-with-Windows, relaunch the installed copy. Returns true if we handed over.
// Running a newer LiteWall.exe later simply upgrades the installed copy.
static bool selfInstall(const wchar_t* videoArg, HANDLE mutex) {
    wchar_t inst[MAX_PATH], self[MAX_PATH], dir[MAX_PATH];
    installedExePath(inst);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!lstrcmpiW(self, inst)) return false;                         // already the installed copy
    lstrcpyW(dir, inst);
    PathRemoveFileSpecW(dir);
    CreateDirectoryW(dir, nullptr);
    bool firstTime = !PathFileExistsW(inst);
    bool copied = false;
    for (int i = 0; i < 15 && !copied; i++) {                         // old copy may still be shutting down
        copied = CopyFileW(self, inst, FALSE) != 0;
        if (!copied) Sleep(200);
    }
    if (!copied) return false;                                        // can't install -> just run in place
    createStartMenuShortcut(inst);
    registerUninstall(inst, dir);
    if (firstTime || autostartEnabled()) setAutostartFor(inst, true); // first install: start with Windows; upgrade: keep user's choice
    wchar_t params[2200] = L"";
    if (videoArg && videoArg[0]) wnsprintfW(params, 2200, L"\"%s\"", videoArg);
    if (mutex) CloseHandle(mutex);                                    // let the installed copy take it
    ShellExecuteW(nullptr, L"open", inst, params[0] ? params : nullptr, dir, SW_SHOWNORMAL);
    return true;
}

// -------------------------------------------------------------------- main

static HWND findRunning() {
    return FindWindowExW(HWND_MESSAGE, nullptr, kCtlClass, nullptr);
}

static void signalRunning(const wchar_t* videoArg, bool showUiToo) {
    HWND other = findRunning();
    if (!other) return;
    DWORD_PTR res;
    if (videoArg && videoArg[0]) {
        COPYDATASTRUCT cd = {};
        cd.dwData = 1;
        cd.cbData = (DWORD)((lstrlenW(videoArg) + 1) * sizeof(wchar_t));
        cd.lpData = (PVOID)videoArg;
        SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 3000, &res);
    }
    if (showUiToo) PostMessageW(other, WM_SHOWUI, 0, 0);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = inst;

    // Only ever load system DLLs from System32 (the app folder is user-writable).
    typedef BOOL (WINAPI *PFN_SDDD)(DWORD);
    if (auto sddd = (PFN_SDDD)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetDefaultDllDirectories"))
        sddd(0x00000800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);

    g_packaged = isPackagedApp();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!g_packaged && argv && argc > 1 && !lstrcmpiW(argv[1], L"--uninstall")) {
        runUninstall();
        LocalFree(argv);
        return 0;
    }
    // Started by Windows at sign-in? (classic build: "--startup" argument; Store build: the
    // startup task launches the copy of the exe that is named "...Startup.exe")
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    bool startup = (argv && argc > 1 && !lstrcmpiW(argv[1], L"--startup")) ||
                   StrStrIW(PathFindFileNameW(self), L"Startup") != nullptr;
    wchar_t argVideo[2048] = L"";
    if (argv && argc > 1 && !startup && PathFileExistsW(argv[1])) lstrcpynW(argVideo, argv[1], 2048);
    if (argv) LocalFree(argv);

    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\LiteWall.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mtx) CloseHandle(mtx);
        mtx = nullptr;
        if (startup || g_packaged || isInstalledCopy()) {                 // already running: just show its window
            if (!startup) signalRunning(argVideo, true);
            return 0;
        }
        // A different copy was launched (new version / unzipped folder): replace the running one.
        HWND other = findRunning();
        if (other) PostMessageW(other, WM_QUITREQ, 0, 0);
        for (int i = 0; i < 25 && !mtx; i++) {
            HANDLE t = CreateMutexW(nullptr, TRUE, L"Local\\LiteWall.SingleInstance");
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                if (t) CloseHandle(t);
                Sleep(200);
            } else {
                mtx = t;
            }
        }
        if (!mtx) {                                          // old one refuses to quit
            signalRunning(argVideo, true);
            return 0;
        }
    }

    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    {
        wchar_t dir[MAX_PATH], flag[MAX_PATH];
        configPath(dir, MAX_PATH, true);
        wnsprintfW(flag, MAX_PATH, L"%s\\debug.flag", dir);
        g_debug = PathFileExistsW(flag) != 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION);

    if (!startup && !g_packaged && selfInstall(argVideo, mtx)) {
        CoUninitialize();
        return 0;
    }

    if (argVideo[0]) {
        lstrcpynW(g_video, argVideo, (int)(sizeof(g_video) / sizeof(wchar_t)));
        saveVideoPath();
    } else {
        loadVideoPath();
    }
    loadSettings();

    WNDCLASSW wc = {};
    wc.hInstance     = inst;
    wc.lpfnWndProc   = ctlProc;
    wc.lpszClassName = kCtlClass;
    RegisterClassW(&wc);

    WNDCLASSW ww = {};
    ww.hInstance     = inst;
    ww.lpfnWndProc   = wallProc;
    ww.lpszClassName = kWallClass;
    ww.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&ww);

    WNDCLASSW uc = {};
    uc.hInstance     = inst;
    uc.lpfnWndProc   = uiProc;
    uc.lpszClassName = kUiClass;
    uc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    uc.hIcon         = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&uc);

    g_ctl = CreateWindowExW(0, kCtlClass, L"LiteWallCtl", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    g_wmTaskbar = RegisterWindowMessageW(L"TaskbarCreated");

    trayAdd();
    startWallpaper();       // silent: if Explorer isn't ready yet (boot), the watcher retries every second

    SetCoalescableTimer(g_ctl, TIMER_WATCH, 1000, nullptr, 250);   // lets Windows batch wake-ups (battery friendly)
    SetTimer(g_ctl, TIMER_TRIM, 4000, nullptr);

    if (!startup) showUi(); // opened by hand: show the window. Started with Windows: stay in the tray.

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    MFShutdown();
    CoUninitialize();
    if (mtx) CloseHandle(mtx);
    return 0;
}
