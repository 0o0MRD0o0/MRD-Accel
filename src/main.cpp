// main.cpp - window, tray, hotkeys, config bootstrap.
#define _WIN32_WINNT 0x0A00
#define NOMINMAX
#include "ui.hpp"
#include "core.hpp"

#include <windows.h>
#include <windowsx.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

using namespace Gdiplus;
using namespace da;

namespace {

const wchar_t* kClass = L"MrdAccelWindow";
const wchar_t* kTitle = L"MRD-Accel \u2014 directional sensitivity";
const UINT WM_TRAY = WM_APP + 1;

AppState g_app;
double g_save_at = -1;
std::wstring g_dir;

// Same epoch as Engine::noteRaw and CalTask: raw QPC seconds since boot.
// steady_clock-since-start here would make every event timestamp look like it
// came from the future, so the settle test in CalTask::update never fires.
double nowSec() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}

std::wstring exeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path);
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring(L".") : p.substr(0, s);
}

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// A Program Files install is read-only for a standard user and this exe carries no
// admin manifest, so probe the exe folder once: if it refuses a write, keep the
// profile in %LOCALAPPDATA%\MRD-Accel instead of failing to save on every change.
const std::wstring& dataDir() {
    static std::wstring dir = []() -> std::wstring {
        const std::wstring probe = g_dir + L"\\settings.write-probe";
        HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return g_dir;
        }
        wchar_t buf[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring p = std::wstring(buf) + L"\\MRD-Accel";
            CreateDirectoryW(p.c_str(), nullptr);
            return p;
        }
        return g_dir;
    }();
    return dir;
}

std::wstring cfgPath() { return dataDir() + L"\\settings.json"; }

// Calibrator lives in the app state, its bins live in the config; keep them mirrored.
void calFromCfg() {
    g_app.cal.ratio.assign((size_t)Calibrator::BINS, 1.0);
    g_app.cal.count.assign((size_t)Calibrator::BINS, 0);
    size_t n = std::min(g_app.cfg.cal_ratio.size(), (size_t)Calibrator::BINS);
    for (size_t i = 0; i < n; i++) g_app.cal.ratio[i] = g_app.cfg.cal_ratio[i];
    n = std::min(g_app.cfg.cal_count.size(), (size_t)Calibrator::BINS);
    for (size_t i = 0; i < n; i++) g_app.cal.count[i] = g_app.cfg.cal_count[i];
}

void calToCfg() {
    g_app.cfg.cal_ratio = g_app.cal.ratio;
    g_app.cfg.cal_count = g_app.cal.count;
}

void saveNow() {
    calToCfg();
    saveConfig(toUtf8(cfgPath()), g_app.cfg);
    g_save_at = -1;
}

void loadOrImport() {
    const std::wstring path = cfgPath();
    if (loadConfig(toUtf8(path), g_app.cfg)) {
        dirEnsure(g_app.cfg.profile);
        calFromCfg();
        return;
    }

    // The file is there but did not parse. A hand-edit with one bad comma must not
    // be replaced by defaults without a trace, so keep the original beside it.
    if (fileExists(path)) {
        const std::wstring bak = path + L".invalid";
        DeleteFileW(bak.c_str());
        g_app.pending_toast = MoveFileW(path.c_str(), bak.c_str())
            ? L"settings.json unreadable \u2014 kept as settings.json.invalid"
            : L"settings.json unreadable \u2014 running on defaults";
    }

    // first run: pull a neighbouring rawaccel profile so the curve carries over
    const std::wstring candidates[] = {
        g_dir + L"\\..\\RawAccel\\settings.json",
        g_dir + L"\\..\\settings.json",
        g_dir + L"\\..\\..\\settings.json",
    };
    for (const auto& c : candidates) {
        if (!fileExists(c)) continue;
        std::string err;
        AppConfig tmp = g_app.cfg;
        if (importRawAccel(toUtf8(c), tmp, err)) {
            tmp.device.dpi = tmp.device.dpi > 0 ? tmp.device.dpi : 1600;
            if (tmp.profile.output_dpi <= 0) tmp.profile.output_dpi = tmp.device.dpi;
            g_app.cfg = tmp;
            dirEnsure(g_app.cfg.profile);
            calFromCfg();
            saveConfig(toUtf8(cfgPath()), g_app.cfg);
            return;
        }
    }
    dirEnsure(g_app.cfg.profile);
    g_app.cfg.profile.output_dpi = g_app.cfg.device.dpi;
    calFromCfg();
    saveConfig(toUtf8(cfgPath()), g_app.cfg);
}

void pump() {
    const double now = nowSec();
    g_app.now = now;

    if (!g_app.pending_toast.empty()) {
        g_app.toastMsg(g_app.pending_toast, 10.0);
        g_app.pending_toast.clear();
    }

    RawEvent e;
    while (g_app.engine.ring().pop(e)) {
        if (g_app.task.active) g_app.task.feed(e);
    }

    Live& live = g_app.engine.live();
    g_app.speed = live.speed.load();
    g_app.gain = live.gain.load();
    g_app.dir_gain = live.dir.load();
    g_app.angle = live.angle.load();

    if (now - g_app.rate_t > 0.5) {
        long long ev = live.events.load();
        g_app.events_per_sec = (double)(ev - g_app.last_events) / std::max(0.001, now - g_app.rate_t);
        g_app.last_events = ev;
        g_app.rate_t = now;
    }

    if (g_app.task.active) {
        g_app.task.update(now, g_app.cal);
        if (!g_app.task.active) {
            g_app.engine.setBypass(false);
            ClipCursor(nullptr);
            g_app.toastMsg(L"Calibration complete \u2014 review the field", 5.0);
        }
    }

    if (g_app.dirty) {
        g_app.engine.setConfig(g_app.cfg);
        g_app.dirty = false;
        g_save_at = now + 0.5;
    }
    if (g_save_at > 0 && now >= g_save_at) saveNow();

    if (g_app.reload) {
        g_app.reload = false;
        AppConfig fresh;
        if (loadConfig(toUtf8(cfgPath()), fresh)) {
            g_app.cfg = fresh;
            dirEnsure(g_app.cfg.profile);
            calFromCfg();
            g_app.engine.setConfig(g_app.cfg);
            g_app.toastMsg(L"settings.json reloaded");
        } else {
            g_app.toastMsg(L"reload failed \u2014 file unreadable");
        }
    }
}

void trayAdd(HWND hwnd) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof nid;
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"MRD-Accel");
    Shell_NotifyIconW(NIM_ADD, &nid);
}

void trayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (g_app.cfg.device.enabled ? MF_CHECKED : 0), 1, L"Filter mouse input");
    AppendMenuW(menu, MF_STRING, 2, L"Show window");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd == 1) {
        g_app.cfg.device.enabled = !g_app.cfg.device.enabled;
        g_app.engine.setEnabled(g_app.cfg.device.enabled);
        g_app.dirty = true;
    } else if (cmd == 2) {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
    } else if (cmd == 3) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 33, nullptr);
        return 0;

    case WM_TIMER: {
        pump();
        // 62 Hz of full-window GDI+ is fine while you are reading it and pure waste
        // while you are in a game. Unfocused drops to 2 Hz (the footer does not need
        // to animate behind a game); hidden or minimised stops completely.
        static int tick = 0;
        ++tick;
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return 0;
        if (GetForegroundWindow() != hwnd && (tick % 15) != 0) return 0;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int pw = rc.right - rc.left, ph = rc.bottom - rc.top;
        if (pw > 0 && ph > 0) {
            // One backing surface, reused. Allocating a 3.5 MB GDI+ bitmap per frame
            // at 62 Hz was ~217 MB/s of allocator churn and most of this app's CPU.
            // renderApp() clears the whole surface, so stale pixels cannot survive.
            static Bitmap* s_bmp = nullptr;
            static Graphics* s_g = nullptr;
            static int s_w = 0, s_h = 0;
            if (!s_bmp || s_w != pw || s_h != ph) {
                delete s_g;  s_g = nullptr;
                delete s_bmp; s_bmp = nullptr;
                s_bmp = new Bitmap(pw, ph, PixelFormat32bppRGB);
                s_g = new Graphics(s_bmp);
                s_g->SetSmoothingMode(SmoothingModeAntiAlias);
                s_g->SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                s_g->SetPixelOffsetMode(PixelOffsetModeHalf);
                s_w = pw; s_h = ph;
            }

            Graphics& g = *s_g;
            g.ResetTransform();
            const float sc = g_app.scale > 0 ? g_app.scale : 1.0f;
            g.ScaleTransform(sc, sc);
            renderApp(g, (int)(pw / sc), (int)(ph / sc), g_app);

            Graphics screen(hdc);
            screen.DrawImage(s_bmp, 0, 0, pw, ph);
        }
        EndPaint(hwnd, &ps);

        g_app.io.pressed = false;
        g_app.io.released = false;
        g_app.io.rpressed = false;
        g_app.io.wheel = 0;
        return 0;
    }

    case WM_MOUSEMOVE:
        g_app.io.mouse.x = GET_X_LPARAM(l);
        g_app.io.mouse.y = GET_Y_LPARAM(l);
        return 0;

    case WM_LBUTTONDOWN:
        g_app.io.mouse.x = GET_X_LPARAM(l);
        g_app.io.mouse.y = GET_Y_LPARAM(l);
        g_app.io.down = true;
        g_app.io.pressed = true;
        SetCapture(hwnd);
        return 0;

    case WM_LBUTTONUP:
        g_app.io.down = false;
        g_app.io.released = true;
        ReleaseCapture();
        return 0;

    case WM_RBUTTONDOWN:
        g_app.io.mouse.x = GET_X_LPARAM(l);
        g_app.io.mouse.y = GET_Y_LPARAM(l);
        g_app.io.rpressed = true;
        return 0;

    case WM_MOUSEWHEEL:
        g_app.io.wheel += GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
        return 0;

    case WM_HOTKEY:
        if (w == 1) {
            g_app.cfg.device.enabled = !g_app.cfg.device.enabled;
            g_app.engine.setEnabled(g_app.cfg.device.enabled);
            g_app.dirty = true;
            g_app.toastMsg(g_app.cfg.device.enabled ? L"Filtering enabled" : L"Filtering disabled");
        } else if (w == 2) {
            ShowWindow(hwnd, IsWindowVisible(hwnd) ? SW_HIDE : SW_SHOW);
            if (IsWindowVisible(hwnd)) SetForegroundWindow(hwnd);
        } else if (w == 3) {
            g_app.reload = true;
        }
        return 0;

    case WM_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP || LOWORD(l) == WM_LBUTTONUP) trayMenu(hwnd);
        return 0;

    case WM_EXITSIZEMOVE: {
        RECT rc;
        if (GetWindowRect(hwnd, &rc)) {
            const float sc = g_app.scale > 0 ? g_app.scale : 1.0f;
            g_app.cfg.window_w = (int)((rc.right - rc.left) / sc);
            g_app.cfg.window_h = (int)((rc.bottom - rc.top) / sc);
            g_app.dirty = true;
        }
        return 0;
    }

    case WM_DPICHANGED: {
        RECT* r = (RECT*)l;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g_app.scale = (float)GetDpiForWindow(hwnd) / 96.0f;
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)l;
        mmi->ptMinTrackSize.x = 960;
        mmi->ptMinTrackSize.y = 620;
        return 0;
    }

    case WM_CLOSE:
        g_app.quit = true;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY: {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof nid;
        nid.hWnd = hwnd;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }

    default:
        return DefWindowProcW(hwnd, msg, w, l);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    if (GdiplusStartup(&token, &gsi, nullptr) != Ok) return 1;

    g_dir = exeDir();
    loadOrImport();

    g_app.scale = 1.0f;
    g_app.engine.setConfig(g_app.cfg);
    g_app.engine.start();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClass;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    RECT wr{ 0, 0, g_app.cfg.window_w, g_app.cfg.window_h };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(0, kClass, kTitle, WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;

    g_app.scale = (float)GetDpiForWindow(hwnd) / 96.0f;
    if (g_app.cfg.on_top) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

    RegisterHotKey(hwnd, 1, 0, VK_F8);
    RegisterHotKey(hwnd, 2, 0, VK_F9);
    RegisterHotKey(hwnd, 3, 0, VK_F10);
    trayAdd(hwnd);

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ClipCursor(nullptr);
    saveNow();
    g_app.engine.stop();

    GdiplusShutdown(token);
    return 0;
}
