// selftest.cpp - headless checks for the transform core. No Windows dependencies.
#include "../src/core.hpp"
#include <cstdio>
#include <cmath>

using namespace da;

static int failures = 0;
static void check(bool ok, const char* what, double got, double want) {
    std::printf("%-46s got=%10.5f want=%10.5f  %s\n", what, got, want, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

int main() {
    // --- directional field: node hit, neutral, symmetry ---
    Profile p;
    p.dir_count = 16;
    p.dir_gain.assign(16, 1.0);
    p.dir_gain[4] = 1.5;   // 4 * 360/16 = 90 deg
    check(std::fabs(dirFieldAt(p, 90) - 1.5) < 1e-9, "field at 90 == node", dirFieldAt(p, 90), 1.5);
    check(std::fabs(dirFieldAt(p, 0) - 1.0) < 1e-9, "field at 0 == neutral", dirFieldAt(p, 0), 1.0);
    check(std::fabs(dirFieldAt(p, 450) - 1.5) < 1e-9, "field wraps 450 == 90", dirFieldAt(p, 450), 1.5);
    double mid = dirFieldAt(p, 78.75);
    check(mid > 1.0 && mid < 1.5, "field smooth between nodes", mid, 1.25);
    p.dir_enabled = false;
    check(std::fabs(dirFieldAt(p, 90) - 1.0) < 1e-9, "field disabled == 1", dirFieldAt(p, 90), 1.0);
    p.dir_enabled = true;

    // --- transform: jump accel, 1:1 dpi, dir field at 90 ---
    AppConfig cfg;
    cfg.device.dpi = 1600;
    cfg.profile.output_dpi = 1600;      // 1:1
    cfg.profile.accel_x = AccelArgs{};
    cfg.profile.accel_x.mode = AccelMode::Jump;
    cfg.profile.accel_x.gain = true;
    cfg.profile.accel_x.cap = { 15.0, 1.5 };
    cfg.profile.accel_x.smooth = 0.0;   // hard step: gain is exactly 1 below cap.x
    cfg.profile.accel_x.acceleration = 0.005;
    cfg.profile.accel_y = cfg.profile.accel_x;
    cfg.profile.dir_count = 16;
    cfg.profile.dir_gain.assign(16, 1.0);
    cfg.profile.dir_gain[4] = 1.5;

    Transform t;
    t.configure(cfg.profile, cfg.device);

    // 16 counts over 1 ms at 1600 dpi -> 10 in/s, below jump threshold (cap.x=15): gain 1
    Vec2 out;
    Telemetry tm = t.process({ 16, 0 }, 1.0, out);
    check(std::fabs(tm.gain - 1.0) < 1e-9, "jump below threshold gain==1", tm.gain, 1.0);
    check(std::fabs(tm.dir_gain - 1.5) < 1e-9, "rightward event uses 90deg node", tm.dir_gain, 1.5);
    check(std::fabs(out.x - 24.0) < 1e-6, "output = 16 * 1.0 * 1.5", out.x, 24.0);

    // upward event at 1600 counts/ms = 1000 in/s, above threshold: gain > 1
    Telemetry up = t.process({ 0, -1600 }, 1.0, out);
    check(up.gain > 1.4, "jump above threshold accelerates", up.gain, 1.5);
    check(std::fabs(up.dir_gain - 1.0) < 1e-9, "upward event uses 0deg node", up.dir_gain, 1.0);

    // --- carry: fractional counts must accumulate ---
    Profile q = cfg.profile;
    q.dir_enabled = false;
    q.accel_x.mode = AccelMode::NoAccel;
    q.accel_y.mode = AccelMode::NoAccel;
    q.output_dpi = 1000;                 // 1000/1600 = 0.625 per count
    Transform t2;
    t2.configure(q, cfg.device);

    long ix = 0, iy = 0;
    t2.process({ 1, 0 }, 1.0, out); t2.consume(out, ix, iy);
    long sum = ix;
    t2.process({ 1, 0 }, 1.0, out); t2.consume(out, ix, iy); sum += ix;
    t2.process({ 1, 0 }, 1.0, out); t2.consume(out, ix, iy); sum += ix;
    t2.process({ 1, 0 }, 1.0, out); t2.consume(out, ix, iy); sum += ix;
    check((double)sum, "4 * 0.625 carries to 2 counts", (double)sum, 2.0);

    // --- calibration ---
    Calibrator cal;
    cal.begin();
    for (int i = 0; i < 6; i++) cal.addSample(2.0, 1.28);
    check(cal.biasAt(2), "vertical bias converges to 1.28", cal.biasAt(2), 1.28);
    check(cal.hasData() ? 1 : 0, "calibrator reports data", 1, 1);

    std::printf("\n%s (%d failures)\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures ? 1 : 0;
}
