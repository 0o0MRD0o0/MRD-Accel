// core.hpp - profile model, rawaccel-compatible transform, directional gain field.
// Pure C++17, no Windows headers: the same math can be dropped into a driver later.
#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <cmath>

namespace da {

struct Vec2 { double x = 0.0, y = 0.0; };

inline double vlen(const Vec2& v) { return std::sqrt(v.x * v.x + v.y * v.y); }
inline Vec2 vrot(const Vec2& v, const Vec2& dir) {
    return { v.x * dir.x - v.y * dir.y, v.x * dir.y + v.y * dir.x };
}
inline Vec2 vdir(double deg) {
    const double r = deg * 3.14159265358979323846 / 180.0;
    return { std::cos(r), std::sin(r) };
}

// compass angle: 0 deg = up (screen -y), 90 = right, 180 = down, 270 = left.
inline double compassDeg(const Vec2& v) {
    double a = std::atan2(v.x, -v.y) * 180.0 / 3.14159265358979323846;
    if (a < 0) a += 360.0;
    return a;
}

enum class AccelMode { Classic = 0, Jump, Natural, Synchronous, Power, Lookup, NoAccel };
enum class CapMode { IO = 0, In, Out };

struct AccelArgs {
    AccelMode mode = AccelMode::Jump;
    bool gain = true;                  // true = curve returns a gain, false = legacy velocity semantics

    double input_offset = 0.0;
    double output_offset = 0.0;
    double acceleration = 0.005;
    double decay_rate = 0.1;
    double gamma = 1.0;
    double motivity = 1.5;
    double exponent_classic = 2.0;
    double scale = 1.0;
    double exponent_power = 0.05;
    double limit = 1.5;
    double sync_speed = 5.0;
    double smooth = 0.5;

    Vec2 cap{ 15.0, 1.5 };
    CapMode cap_mode = CapMode::Out;
    std::vector<Vec2> lut;             // (input speed, value) points, mode == Lookup
};

struct SpeedArgs {
    bool whole = true;                 // false = by component
    double lp_norm = 2.0;
    double input_halflife = 0.0;
    double scale_halflife = 0.0;
    double output_halflife = 0.0;
};

struct Profile {
    std::string name = "default";

    Vec2 domain_weights{ 1.0, 1.0 };
    Vec2 range_weights{ 1.0, 1.0 };

    AccelArgs accel_x;                 // "whole / horizontal" curve
    AccelArgs accel_y;                 // vertical curve (by-component mode)
    SpeedArgs speed;

    double output_dpi = 1600.0;
    double yx_output_dpi_ratio = 1.0;
    double lr_output_dpi_ratio = 1.0;
    double ud_output_dpi_ratio = 1.0;

    double degrees_rotation = 0.0;
    double degrees_snap = 0.0;

    double speed_min = 0.0;
    double speed_max = 0.0;

    // ---- directional gain field (this app's addition) ----
    bool dir_enabled = true;
    int dir_count = 16;                // nodes around the circle, >= 2
    int dir_interp = 2;                // 0 linear, 1 cosine, 2 catmull-rom (periodic)
    double dir_floor = 0.05;
    std::vector<double> dir_gain;      // size == dir_count, 1.0 = neutral

    // measured bias from calibration, 36 bins, 1.0 = no bias
    std::vector<double> bias;
    std::vector<int> bias_count;
};

struct DeviceCfg {
    bool enabled = true;
    double dpi = 1600.0;
    int poll_rate = 1000;
    bool poll_lock = false;            // fixed dt = 1000/poll_rate instead of measured dt
    std::string match;                 // substring of the device name, empty = first mouse
};

enum class Backend { Preview = 0, Interception = 1 };

struct AppConfig {
    int version = 1;
    Profile profile;
    DeviceCfg device;
    Backend backend = Backend::Interception;
    int interception_device = 0;       // 0 = auto (first device that reports a mouse)
    bool on_top = false;
    int window_w = 1200;
    int window_h = 780;
    // measured flick bias, persisted so the overlay survives a restart
    std::vector<double> cal_ratio;
    std::vector<int> cal_count;
};

// ---- directional field helpers (shared by transform and UI) ----
void dirEnsure(Profile& p);
double dirFieldAt(const Profile& p, double angle_deg);

// ---- calibration ----
struct Calibrator {
    static constexpr int BINS = 36;
    std::vector<double> ratio;         // running mean of settled/expected per bin
    std::vector<int> count;
    bool active = false;

    Calibrator() { reset(); }
    void reset();
    void begin() { reset(); active = true; }
    void end() { active = false; }
    void addSample(double angle_deg, double measured_ratio);
    bool hasData() const;
    int totalSamples() const;
    double biasAt(double angle_deg) const;   // 1.0 = neutral, >1 = overshoot
};

// ---- transform ----
struct Telemetry {
    double speed = 0.0;      // input speed in in/s after domain weights
    double gain = 1.0;       // accel gain applied
    double dir_gain = 1.0;   // directional field gain applied
    double angle = 0.0;      // compass angle of this event
    double out_x = 0.0, out_y = 0.0;
    double carry_x = 0.0, carry_y = 0.0;
};

class Transform {
public:
    void configure(const Profile& p, const DeviceCfg& d);
    // in = raw counts, dt_ms = time since previous packet. Writes the scaled
    // float result and returns telemetry. Integer rounding is done by consume().
    Telemetry process(const Vec2& in, double dt_ms, Vec2& out);
    // adds the fractional carry, returns integer counts to emit.
    void consume(const Vec2& out, long& ix, long& iy);
    void resetCarry() { carry_ = {}; }
    const Profile& profile() const { return prof_; }

    // for the UI: effective gain at a direction for a given speed
    double fieldGain(double angle_deg) const { return dirFieldAt(prof_, angle_deg); }

private:
    Profile prof_;
    DeviceCfg dev_;

    // precomputed acceleration curves
    struct Curve {
        AccelMode mode = AccelMode::NoAccel;
        bool gain = true;

        // shared parameters copied at init
        double p_classic = 2.0, in_off = 0.0, accel = 0.0, out_off = 0.0, n_power = 0.05;

        // classic
        double accel_raised = 0, cap_scalar = 0, sign = 1;
        // classic/power gain caps
        double cap_x = 0, cap_y = 0, constant = 0;
        // jump
        double step_x = 0, step_y = 0, smooth_rate = 0, jump_C = 0;
        // natural
        double nat_offset = 0, nat_accel = 0, nat_limit = 0, nat_const = 0;
        // power
        double pw_off_x = 0, pw_off_y = 0, pw_scale = 1, pw_const = 0, pw_const_b = 0;
        // synchronous
        double lm = 0, gc = 0, lsync = 0, sync = 0, sharp = 0, sharp_r = 0;
        double min_sens = 0, max_sens = 0;
        bool linear_clamp = false;
        std::vector<double> lut_gain;
        // lookup
        std::vector<Vec2> pts;
        bool velocity = false;

        void init(const AccelArgs& a);
        double eval(double x) const;
    };

    struct Ema {
        double window_coef = 0, cutoff_coef = 0;
        double window_total = 0, cutoff_total = 0;
        double trend_coef = 0, cutoff_trend_coef = 0, window_trend = 0, cutoff_trend = 0;
        bool linear = false;
        void init(double half_life, double trend_half_life = 0);
        double smooth(double value, double dt);
    };

    Curve cx_, cy_;
    Ema ema_x_in_, ema_y_in_, ema_x_scale_, ema_y_scale_, ema_x_out_, ema_y_out_;

    bool apply_rotate_ = false;
    Vec2 rot_dir_{ 1, 0 };
    bool apply_snap_ = false;
    double snap_rad_ = 0;
    bool clamp_speed_ = false;
    bool apply_dir_weight_ = false;
    bool dir_mul_x_ = false, dir_mul_y_ = false;
    int dist_mode_ = 0;                 // 0 euclid, 1 separate, 2 max, 3 lp
    bool smooth_in_ = false, smooth_scale_ = false, smooth_out_ = false;
    double out_dpi_factor_ = 1.0;       // output_dpi / dpi

    Vec2 carry_{};
};

// ---- config io ----
bool loadConfig(const std::string& path, AppConfig& cfg);
bool saveConfig(const std::string& path, const AppConfig& cfg);
// reads a rawaccel settings.json and seeds profile + device from its first profile/device
bool importRawAccel(const std::string& path, AppConfig& cfg, std::string& err);

const char* modeName(AccelMode m);
const char* capModeName(CapMode m);

} // namespace da
