// gaintest.cpp - isolates the DPI/output stage from the driver.
// A neutral profile (no accel, field 1.0, snap 0) must pass counts through 1:1.
#include "../src/core.hpp"
#include <cstdio>

using namespace da;

static int fails = 0;
static void check(const char* name, double got, double want, double tol) {
    const bool ok = (got - want <= tol) && (want - got <= tol);
    std::printf("%-42s got=%9.4f want=%9.4f  %s\n", name, got, want, ok ? "ok" : "FAIL");
    if (!ok) ++fails;
}

int main() {
    // neutral profile: no accel, field flat at 1.0
    Profile p;
    p.accel_x.mode = AccelMode::NoAccel;
    p.accel_y.mode = AccelMode::NoAccel;
    p.speed.whole = true;
    p.speed.lp_norm = 2.0;
    p.output_dpi = 800.0;
    p.yx_output_dpi_ratio = 1.0;
    p.lr_output_dpi_ratio = 1.0;
    p.ud_output_dpi_ratio = 1.0;
    p.degrees_snap = 0.0;
    p.degrees_rotation = 0.0;
    p.dir_enabled = true;
    p.dir_count = 16;
    p.dir_interp = 2;
    p.dir_floor = 0.05;
    p.dir_gain.assign(16, 1.0);

    DeviceCfg d;
    d.dpi = 800.0;
    d.poll_rate = 1000;

    Transform t;
    t.configure(p, d);

    Vec2 out;
    t.process({ 100.0, 0.0 }, 1.0, out);
    check("neutral 800/800, 100 counts ->", out.x, 100.0, 1e-6);

    // same, but output_dpi 1600 against device 800 -> 2x
    p.output_dpi = 1600.0;
    t.configure(p, d);
    t.process({ 100.0, 0.0 }, 1.0, out);
    check("output 1600 / device 800 -> 2x", out.x, 200.0, 1e-6);

    // field node at 90 deg = 2.0, everything else 1.0
    p.output_dpi = 800.0;
    p.dir_gain.assign(16, 1.0);
    p.dir_gain[4] = 2.0;
    t.configure(p, d);
    t.process({ 100.0, 0.0 }, 1.0, out);      // right = node 4
    check("field 2.0 at 90 deg, rightward", out.x, 200.0, 1e-6);
    t.process({ 0.0, 100.0 }, 1.0, out);      // down = node 8
    check("field 1.0 at 180 deg, downward", out.y, 100.0, 1e-6);

    std::printf("\n--- jump curve sweep, your profile (cap 15 / 1.705, smooth 0.5, cap mode output) ---\n");
    Profile q;
    q.accel_x.mode = AccelMode::Jump;
    q.accel_x.gain = true;
    q.accel_x.cap = { 15.0, 1.704921904 };
    q.accel_x.cap_mode = CapMode::Out;
    q.accel_x.smooth = 0.5;
    q.accel_y = q.accel_x;
    q.output_dpi = 800.0;
    q.degrees_snap = 0.0;
    q.dir_enabled = false;
    DeviceCfg dq; dq.dpi = 800.0; dq.poll_rate = 1000;

    Transform tq;
    tq.configure(q, dq);
    std::printf("  speed(in/s)   gain     out(from 100 counts)\n");
    for (double v : { 0.5, 1.0, 2.0, 4.0, 6.25, 10.0, 15.0, 25.0, 50.0, 100.0 }) {
        // counts/packet that produce this speed at 800 dpi and 1 ms
        const double counts = v * 800.0 / 1000.0;
        Vec2 o;
        Telemetry tm = tq.process({ counts, 0.0 }, 1.0, o);
        std::printf("  %8.2f   %6.3f   %8.2f\n", v, tm.gain, o.x);
    }

    std::printf("\n%s (%d failures)\n", fails ? "GAIN TEST FAILED" : "GAIN TEST PASSED", fails);
    return fails ? 1 : 0;
}
