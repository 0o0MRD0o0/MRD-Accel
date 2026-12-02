// app.cpp - interception filter backend + raw input sink + calibration task.
#include "app.hpp"

#include <cmath>
#include <cstring>
#include <cwchar>

namespace da {

namespace {

// interception_mouse_stroke, from interception.h (layout must match the DLL).
struct MouseStroke {
    unsigned short state;
    unsigned short flags;
    short rolling;
    int x;
    int y;
    unsigned int information;
};
static_assert(sizeof(MouseStroke) == 20, "interception stroke layout mismatch");

constexpr int kFilterMouseMove = 0x1000;   // INTERCEPTION_FILTER_MOUSE_MOVE — NOT 0x0001 (that is left-button-down)
constexpr unsigned short kMouseAbsolute = 0x0001;
constexpr int kMouseFirst = 11;   // interception mouse devices are 11..20
constexpr int kMouseLast = 20;

using CreateCtx = void* (*)();
using DestroyCtx = void (*)(void*);
using SetFilter = int (*)(void*, int (*)(int), int);
using Receive = int (*)(void*, int, void*, unsigned int);
using Send = int (*)(void*, int, const void*, unsigned int);
using IsMouse = int (*)(int);
using Wait = int (*)(void*, unsigned long);   // (ctx, ms) -> device id, 0 on timeout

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
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s + 1);
}

} // namespace

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------
Engine::Engine() = default;

Engine::~Engine() { stop(); }

void Engine::setConfig(const AppConfig& c) {
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        cfg_ = c;
    }
    gen_.fetch_add(1);
    enabled_.store(c.device.enabled);
}

void Engine::reloadProfile() {
    AppConfig copy;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        copy = cfg_;
    }
    setConfig(copy);
}

bool Engine::start() {
    stop();

    AppConfig cfg;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        cfg = cfg_;
    }

    device_names_.clear();
    backend_ = cfg.backend;

    if (backend_ == Backend::Interception) {
        std::wstring path = exeDir() + L"interception.dll";
        HMODULE dll = LoadLibraryW(path.c_str());
        if (!dll) dll = LoadLibraryW(L"interception.dll");
        if (dll) {
            auto fn_create = (CreateCtx)GetProcAddress(dll, "interception_create_context");
            auto fn_destroy = (DestroyCtx)GetProcAddress(dll, "interception_destroy_context");
            auto fn_filter = (SetFilter)GetProcAddress(dll, "interception_set_filter");
            auto fn_recv = (Receive)GetProcAddress(dll, "interception_receive");
            auto fn_send = (Send)GetProcAddress(dll, "interception_send");
            auto fn_mouse = (IsMouse)GetProcAddress(dll, "interception_is_mouse");
            auto fn_wait = (Wait)GetProcAddress(dll, "interception_wait_with_timeout");

            if (fn_create && fn_destroy && fn_filter && fn_recv && fn_send && fn_wait) {
                ctx_ = fn_create();
                if (ctx_) {
                    api_dll_ = dll;
                    fn_create_ = (void*)fn_create;
                    fn_destroy_ = (void*)fn_destroy;
                    fn_set_filter_ = (void*)fn_filter;
                    fn_receive_ = (void*)fn_recv;
                    fn_send_ = (void*)fn_send;
                    fn_is_mouse_ = (void*)fn_mouse;
                    fn_wait_ = (void*)fn_wait;
                    fn_filter(ctx_, fn_mouse, kFilterMouseMove);

                    running_ = true;

                    // One thread, one wait. interception_wait() blocks until ANY filtered
                    // device has a stroke, so empty slots cost nothing, a mouse replugged
                    // into a different slot is picked up automatically, and there is no
                    // per-slot thread to spin when the slot has no hardware.
                    threads_.emplace_back(&Engine::filterLoop, this);

                    status_ = L"Interception \u00B7 filtering";
                    live_.filtering = true;
                    for (int i = 1; i <= 10; i++) device_names_.push_back(L"Interception mouse " + std::to_wstring(i));
                    return true;
                }
            }
            FreeLibrary(dll);
        }
        backend_ = Backend::Preview;
        status_ = L"Preview \u2014 interception.dll not found";
        live_.filtering = false;
    }

    // preview: read raw input only, never inject
    status_ = L"Preview \u2014 no filtering";
    raw_running_ = true;
    raw_thread_ = std::thread(&Engine::rawLoop, this);
    for (int i = 0; i < 100 && !raw_running_; i++) Sleep(2);

    UINT count = 0;
    GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> list(count);
    if (count && GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST)) == count) {
        for (UINT i = 0; i < count; i++) {
            if (list[i].dwType != RIM_TYPEMOUSE) continue;
            UINT sz = 0;
            GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, nullptr, &sz);
            if (!sz) continue;
            std::wstring name(sz, L'\0');
            if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, name.data(), &sz) > 0) {
                name.resize(wcslen(name.c_str()));
                device_names_.push_back(name);
            }
        }
    }
    return true;
}

void Engine::stop() {
    // interception threads
    if (ctx_ && fn_send_ && fn_destroy_) {
        running_ = false;   // filterLoop() re-checks this every <=50 ms
        for (auto& t : threads_) if (t.joinable()) t.join();
        threads_.clear();
        auto destroy = (DestroyCtx)fn_destroy_;
        destroy(ctx_);
        ctx_ = nullptr;
    }
    if (api_dll_) {
        FreeLibrary((HMODULE)api_dll_);
        api_dll_ = nullptr;
        fn_create_ = fn_destroy_ = fn_set_filter_ = fn_receive_ = fn_send_ = fn_is_mouse_ = fn_wait_ = nullptr;
    }

    // raw sink thread
    if (raw_thread_.joinable()) {
        DWORD tid = raw_tid_.load();
        if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
        raw_thread_.join();
    }
    raw_running_ = false;
    live_.filtering = false;
}

void Engine::noteRaw(double t, int dx, int dy) {
    ring_.push(t, dx, dy);
    live_.events.fetch_add(1, std::memory_order_relaxed);
}

void Engine::filterLoop() {
    auto wait = (Wait)fn_wait_;
    auto receive = (Receive)fn_receive_;
    auto send = (Send)fn_send_;
    if (!wait || !receive || !send || !ctx_) return;

    Transform tf;
    uint64_t gen = 0;
    bool poll_lock = false;
    double poll_ms = 0.0;

    // A filter driver withholds every matching stroke until this thread hands it
    // back, so being descheduled here is directly visible as mouse latency. Sit
    // above the game's threads instead of sharing normal priority with them.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    constexpr int kSlots = kMouseLast - kMouseFirst + 1;

    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER prev[kSlots];
    for (auto& p : prev) QueryPerformanceCounter(&p);

    while (running_) {
        // Blocks until any filtered mouse device has a stroke, or 50 ms elapses.
        // The timeout is what makes shutdown deterministic: interception_send()
        // travels DOWN the stack and never returns to our own filter, so a dummy
        // stroke cannot wake a plain interception_wait().
        const int dev = wait(ctx_, 50);
        if (dev <= 0) {
            if (!running_) break;
            continue;
        }

        MouseStroke stroke{};
        if (receive(ctx_, dev, &stroke, 1) <= 0) continue;

        const int di = (dev >= kMouseFirst && dev <= kMouseLast) ? dev - kMouseFirst : 0;

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - prev[di].QuadPart) * 1000.0 / (double)freq.QuadPart;
        prev[di] = now;
        if (dt < 0.0625) dt = 0.0625;
        if (dt > 100.0) dt = 100.0;

        const bool absolute = (stroke.flags & kMouseAbsolute) != 0;
        if (!absolute && (stroke.x || stroke.y)) {
            // Copy the config ONLY when the generation moves. Copying AppConfig per
            // packet allocates six vectors and takes a mutex 1000 times a second,
            // and that allocation jitter lands straight in the cursor path.
            const uint64_t g = gen_.load(std::memory_order_relaxed);
            if (gen != g) {
                gen = g;
                std::lock_guard<std::mutex> lk(cfg_mu_);
                tf.configure(cfg_.profile, cfg_.device);
                poll_lock = cfg_.device.poll_lock;
                poll_ms = (cfg_.device.poll_rate > 0) ? 1000.0 / (double)cfg_.device.poll_rate : 0.0;
            }

            const double t = (double)now.QuadPart / (double)freq.QuadPart;
            noteRaw(t, stroke.x, stroke.y);
            live_.device_mask.fetch_or(1 << di);

            if (!bypass_.load(std::memory_order_relaxed) && enabled_.load(std::memory_order_relaxed)) {
                const double dtms = (poll_lock && poll_ms > 0.0) ? poll_ms : dt;
                Vec2 out;
                Telemetry tm = tf.process({ (double)stroke.x, (double)stroke.y }, dtms, out);
                long ix = 0, iy = 0;
                tf.consume(out, ix, iy);
                stroke.x = (int)ix;
                stroke.y = (int)iy;

                live_.speed.store(tm.speed, std::memory_order_relaxed);
                live_.gain.store(tm.gain, std::memory_order_relaxed);
                live_.dir.store(tm.dir_gain, std::memory_order_relaxed);
                live_.angle.store(tm.angle, std::memory_order_relaxed);
                live_.outx.store(tm.out_x, std::memory_order_relaxed);
                live_.outy.store(tm.out_y, std::memory_order_relaxed);
            }
        }
        send(ctx_, dev, &stroke, 1);
    }
}

LRESULT CALLBACK Engine::rawProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    Engine* self = (Engine*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)l;
        self = (Engine*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
    }
    if (msg == WM_INPUT && self) {
        UINT size = 0;
        GetRawInputData((HRAWINPUT)l, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
        if (size && size < 256) {
            BYTE buf[256];
            if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == size) {
                auto* ri = (RAWINPUT*)buf;
                if (ri->header.dwType == RIM_TYPEMOUSE && !(ri->data.mouse.usFlags & kMouseAbsolute)) {
                    LONG dx = ri->data.mouse.lLastX;
                    LONG dy = ri->data.mouse.lLastY;
                    if (dx || dy) self->noteRaw(nowSec(), (int)dx, (int)dy);
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

void Engine::rawLoop() {
    raw_tid_.store(GetCurrentThreadId());

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &Engine::rawProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MrdAccelRawSink";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, L"MrdAccelRawSink", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                wc.hInstance, this);

    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = hwnd;
    RegisterRawInputDevices(&rid, 1, sizeof rid);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (hwnd) DestroyWindow(hwnd);
    UnregisterClassW(L"MrdAccelRawSink", wc.hInstance);
}

// ---------------------------------------------------------------------------
// calibration task
// ---------------------------------------------------------------------------
void CalTask::start() {
    active = true;
    session = 1;
    index = 0;
    hits = 0;
    cursor = {};
    moved = false;
    last_move_time = 0;
    last_event_time = nowSec();
    spawn();
}

void CalTask::spawn() {
    // deterministic-ish spread: golden angle walk keeps every direction covered
    static const double golden = 137.507764;
    target_angle = std::fmod((double)(index + (session - 1) * per_session) * golden, 360.0);
    cursor = {};
    moved = false;
    last_move_time = 0;
}

void CalTask::feed(const RawEvent& e) {
    if (!active) return;
    double dx = (double)e.dx, dy = (double)e.dy;
    cursor.x += dx;
    cursor.y += dy;
    moved = true;
    last_move_time = e.t;
    last_event_time = e.t;
}

bool CalTask::update(double now, Calibrator& cal) {
    if (!active || !moved) return false;
    if (now - last_move_time < 0.140) return false;

    Vec2 u = vdir(target_angle);
    double proj = cursor.x * u.x + cursor.y * u.y;
    // A flick that never travelled toward the ring is a miss, not a 0.2x sample:
    // sampling those poisons the bias for that whole sector.
    if (proj > radius * 0.35) {
        double ratio = proj / radius;
        cal.addSample(target_angle, ratio);
        hits++;
    }

    index++;
    if (index >= per_session) {
        index = 0;
        session++;
        if (session > sessions) {
            active = false;
            return true;
        }
    }
    spawn();
    return true;
}

} // namespace da
