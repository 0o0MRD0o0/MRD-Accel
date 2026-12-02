// ui.hpp - immediate-mode GDI+ interface.
#pragma once

#include "app.hpp"

#include <windows.h>
#include <gdiplus.h>
#include <string>

namespace da {

struct UiIO {
    POINT mouse{ -1, -1 };
    bool down = false;
    bool pressed = false;
    bool released = false;
    bool rpressed = false;
    int wheel = 0;
};

struct UiState {
    int hot = 0;
    int active = 0;
    int dragging_node = -1;
    int selected_node = -1;
    double scroll = 0;
    double scroll_max = 0;
    std::wstring toast;
    double toast_until = 0;
    std::wstring pending_toast;     // raised before the first pump, emitted once `now` is real
};

struct AppState {
    AppConfig cfg;
    Engine engine;
    Calibrator cal;
    CalTask task;
    UiState ui;
    UiIO io;

    bool dirty = false;
    bool quit = false;
    std::wstring pending_toast;     // raised before the first pump, emitted once `now` is real
    bool reload = false;
    bool filter_on = true;
    bool calibrating = false;
    float scale = 1.0f;

    Telemetry live;
    double speed = 0, gain = 1, dir_gain = 1, angle = 0;
    double events_per_sec = 0;
    double now = 0;
    long long last_events = 0;
    double rate_t = 0;

    void toastMsg(const std::wstring& s, double seconds = 3.0);
};

void renderApp(Gdiplus::Graphics& g, int w, int h, AppState& s);

} // namespace da
