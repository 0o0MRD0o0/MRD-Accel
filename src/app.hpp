// app.hpp - engine: input capture, interception filter, shared config.
#pragma once

#include "core.hpp"

#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace da {

struct RawEvent { double t; int dx; int dy; };

// single-producer single-consumer ring; drops instead of blocking.
class EventRing {
public:
    static constexpr unsigned CAP = 32768;

    void push(double t, int dx, int dy) {
        unsigned h = head_.load(std::memory_order_relaxed);
        unsigned n = (h + 1) % CAP;
        if (n == tail_.load(std::memory_order_acquire)) return;
        buf_[h] = RawEvent{ t, dx, dy };
        head_.store(n, std::memory_order_release);
    }
    bool pop(RawEvent& e) {
        unsigned t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        e = buf_[t];
        tail_.store((t + 1) % CAP, std::memory_order_release);
        return true;
    }
    void clear() { tail_.store(head_.load(std::memory_order_relaxed)); }

private:
    RawEvent buf_[CAP]{};
    std::atomic<unsigned> head_{ 0 }, tail_{ 0 };
};

struct Live {
    std::atomic<double> speed{ 0 }, gain{ 1 }, dir{ 1 }, angle{ 0 };
    std::atomic<double> outx{ 0 }, outy{ 0 };
    std::atomic<long long> events{ 0 };
    std::atomic<int> device_mask{ 0 };
    std::atomic<bool> filtering{ false };
};

class Engine {
public:
    Engine();
    ~Engine();

    bool start();
    void stop();
    void setConfig(const AppConfig& c);
    void setBypass(bool b) { bypass_.store(b); }
    void setEnabled(bool e) { enabled_.store(e); }
    void reloadProfile();

    Backend backend() const { return backend_; }
    bool interceptionLoaded() const { return api_dll_ != nullptr; }
    const std::wstring& status() const { return status_; }
    std::vector<std::wstring> deviceNames() const { return device_names_; }

    EventRing& ring() { return ring_; }
    Live& live() { return live_; }

private:
    struct Api;
    void filterLoop();
    void rawLoop();
    static LRESULT CALLBACK rawProc(HWND, UINT, WPARAM, LPARAM);
    void noteRaw(double t, int dx, int dy);

    EventRing ring_;
    Live live_;

    std::mutex cfg_mu_;
    AppConfig cfg_;
    std::atomic<uint64_t> gen_{ 1 };
    std::atomic<bool> bypass_{ false };
    std::atomic<bool> enabled_{ true };
    std::atomic<bool> running_{ false };

    Backend backend_ = Backend::Preview;
    std::wstring status_ = L"Preview";
    std::vector<std::wstring> device_names_;

    void* ctx_ = nullptr;
    void* api_dll_ = nullptr;
    void* fn_create_ = nullptr;
    void* fn_destroy_ = nullptr;
    void* fn_set_filter_ = nullptr;
    void* fn_receive_ = nullptr;
    void* fn_send_ = nullptr;
    void* fn_wait_ = nullptr;
    void* fn_is_mouse_ = nullptr;

    std::vector<std::thread> threads_;
    std::thread raw_thread_;
    std::atomic<DWORD> raw_tid_{ 0 };
    std::atomic<bool> raw_running_{ false };
};

// ---- calibration task (in-app flick test) ----
struct CalTask {
    bool active = false;
    int session = 1, sessions = 3;
    int index = 0, per_session = 12;
    int hits = 0;

    Vec2 cursor{};
    double target_angle = 0;
    double radius = 420.0;      // counts from center
    bool moved = false;
    double last_move_time = 0;
    double last_event_time = 0;

    void start();
    void stop() { active = false; }
    void spawn();
    // returns true when a target was settled this call
    bool update(double now, Calibrator& cal);
    void feed(const RawEvent& e);
};

} // namespace da
