// core.cpp - rawaccel 1.7 acceleration math, ported 1:1, plus the angular gain field.
#include "core.hpp"
#include "json.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace da {

namespace {
constexpr double PI = 3.14159265358979323846;

inline double minsd(double a, double b) { return a < b ? a : b; }
inline double maxsd(double a, double b) { return b < a ? a : b; }
inline double clampsd(double v, double lo, double hi) { return minsd(maxsd(v, lo), hi); }

inline double lerp(double a, double b, double t) {
    double x = a + t * (b - a);
    if ((t > 1) == (a < b)) return maxsd(x, b);
    return minsd(x, b);
}

inline int ilogb_(double x) {
    union { double f; unsigned long long i; } u = { x };
    return (int)((u.i >> 52) & 0x7ff) - 0x3ff;
}

inline double scalbn_(double x, int n) {
    union { double f; unsigned long long i; } u;
    u.i = (unsigned long long)(0x3ff + n) << 52;
    return x * u.f;
}

inline double lp_distance(const Vec2& v, double p) {
    return std::pow(std::pow(std::fabs(v.x), p) + std::pow(std::fabs(v.y), p), 1.0 / p);
}

AccelMode parseMode(const std::string& s) {
    if (s == "classic") return AccelMode::Classic;
    if (s == "jump") return AccelMode::Jump;
    if (s == "natural") return AccelMode::Natural;
    if (s == "synchronous") return AccelMode::Synchronous;
    if (s == "power") return AccelMode::Power;
    if (s == "lut" || s == "lookup") return AccelMode::Lookup;
    return AccelMode::NoAccel;
}
CapMode parseCap(const std::string& s) {
    if (s == "in_out" || s == "io") return CapMode::IO;
    if (s == "input" || s == "in") return CapMode::In;
    return CapMode::Out;
}
const char* capModeKey(CapMode m) {
    switch (m) { case CapMode::IO: return "in_out"; case CapMode::In: return "input"; default: return "output"; }
}

void readAccel(const dj::Value& v, AccelArgs& a) {
    a.mode = parseMode(v.str("mode", "noaccel"));
    a.gain = v.boolean("Gain / Velocity", true);
    a.input_offset = v.num("inputOffset", 0);
    a.output_offset = v.num("outputOffset", 0);
    a.acceleration = v.num("acceleration", 0.005);
    a.decay_rate = v.num("decayRate", 0.1);
    a.gamma = v.num("gamma", 1);
    a.motivity = v.num("motivity", 1.5);
    a.exponent_classic = v.num("exponentClassic", 2);
    a.scale = v.num("scale", 1);
    a.exponent_power = v.num("exponentPower", 0.05);
    a.limit = v.num("limit", 1.5);
    a.sync_speed = v.num("syncSpeed", 5);
    a.smooth = v.num("smooth", 0.5);
    if (const dj::Value* cap = v.find("Cap / Jump")) {
        a.cap.x = cap->num("x", 15);
        a.cap.y = cap->num("y", 1.5);
    }
    a.cap_mode = parseCap(v.str("Cap mode", "output"));
    a.lut.clear();
    if (const dj::Value* data = v.find("data")) {
        if (data->isArr()) {
            for (size_t i = 0; i + 1 < data->size(); i += 2) {
                Vec2 p{ data->at(i).n, data->at(i + 1).n };
                if (p.x > 0) a.lut.push_back(p);
            }
        }
    }
}

void writeAccel(dj::Value& v, const AccelArgs& a) {
    v["mode"] = modeName(a.mode);
    v["Gain / Velocity"] = a.gain;
    v["inputOffset"] = a.input_offset;
    v["outputOffset"] = a.output_offset;
    v["acceleration"] = a.acceleration;
    v["decayRate"] = a.decay_rate;
    v["gamma"] = a.gamma;
    v["motivity"] = a.motivity;
    v["exponentClassic"] = a.exponent_classic;
    v["scale"] = a.scale;
    v["exponentPower"] = a.exponent_power;
    v["limit"] = a.limit;
    v["syncSpeed"] = a.sync_speed;
    v["smooth"] = a.smooth;
    dj::Value cap = dj::Value::object();
    cap["x"] = a.cap.x;
    cap["y"] = a.cap.y;
    v["Cap / Jump"] = cap;
    v["Cap mode"] = capModeKey(a.cap_mode);
    dj::Value data = dj::Value::array();
    for (auto& p : a.lut) { data.push(p.x); data.push(p.y); }
    v["data"] = data;
}

std::vector<double> defaultField(int n) { return std::vector<double>(n > 0 ? n : 16, 1.0); }

} // namespace

const char* modeName(AccelMode m) {
    switch (m) {
    case AccelMode::Classic: return "classic";
    case AccelMode::Jump: return "jump";
    case AccelMode::Natural: return "natural";
    case AccelMode::Synchronous: return "synchronous";
    case AccelMode::Power: return "power";
    case AccelMode::Lookup: return "lut";
    default: return "noaccel";
    }
}
const char* capModeName(CapMode m) {
    switch (m) { case CapMode::IO: return "in_out"; case CapMode::In: return "input"; default: return "output"; }
}

// ---------------------------------------------------------------------------
// directional field
// ---------------------------------------------------------------------------
void dirEnsure(Profile& p) {
    if (p.dir_count < 2) p.dir_count = 2;
    if (p.dir_count > 128) p.dir_count = 128;
    if ((int)p.dir_gain.size() != p.dir_count) {
        std::vector<double> v((size_t)p.dir_count, 1.0);
        for (int i = 0; i < p.dir_count && i < (int)p.dir_gain.size(); i++) v[(size_t)i] = p.dir_gain[(size_t)i];
        p.dir_gain.swap(v);
    }
    for (double& g : p.dir_gain) if (!(g > 0.01) || !std::isfinite(g)) g = 0.01;
}

double dirFieldAt(const Profile& p, double angle_deg) {
    const int n = (int)p.dir_gain.size();
    if (!p.dir_enabled || n < 2) return 1.0;
    double t = angle_deg * n / 360.0;
    int i = (int)std::floor(t);
    double f = t - i;
    auto g = [&](int k) -> double {
        int m = k % n; if (m < 0) m += n;
        return p.dir_gain[(size_t)m];
    };
    double p0 = g(i - 1), p1 = g(i), p2 = g(i + 1), p3 = g(i + 2);
    double v;
    switch (p.dir_interp) {
    case 0: v = p1 + (p2 - p1) * f; break;
    case 1: { double s = (1.0 - std::cos(f * PI)) * 0.5; v = p1 + (p2 - p1) * s; break; }
    default: {
        double f2 = f * f, f3 = f2 * f;
        v = 0.5 * (2 * p1 + (-p0 + p2) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f2 +
                   (-p0 + 3 * p1 - 3 * p2 + p3) * f3);
        break;
    }
    }
    if (!std::isfinite(v)) v = 1.0;
    return v < p.dir_floor ? p.dir_floor : v;
}

// ---------------------------------------------------------------------------
// calibration
// ---------------------------------------------------------------------------
void Calibrator::reset() {
    ratio.assign((size_t)BINS, 1.0);
    count.assign((size_t)BINS, 0);
}

void Calibrator::addSample(double angle_deg, double measured_ratio) {
    if (!std::isfinite(measured_ratio)) return;
    measured_ratio = clampsd(measured_ratio, 0.4, 2.5);
    int b = (int)std::floor(angle_deg / (360.0 / BINS));
    if (b < 0) b = 0;
    if (b >= BINS) b = BINS - 1;
    double& r = ratio[(size_t)b];
    int& c = count[(size_t)b];
    r += (measured_ratio - r) * (c == 0 ? 1.0 : 0.35);
    c++;
}

bool Calibrator::hasData() const {
    for (int c : count) if (c > 0) return true;
    return false;
}

int Calibrator::totalSamples() const {
    int s = 0;
    for (int c : count) s += c;
    return s;
}

double Calibrator::biasAt(double angle_deg) const {
    int b = (int)std::floor(angle_deg / (360.0 / BINS));
    if (b < 0) b = 0;
    if (b >= BINS) b = BINS - 1;
    // interpolate toward neighbours when they have data, and shrink toward
    // neutral by confidence so one stray flick cannot own a whole sector.
    int bl = (b + BINS - 1) % BINS, br = (b + 1) % BINS;
    double c = (double)count[(size_t)b], cl = (double)count[(size_t)bl], cr = (double)count[(size_t)br];
    double r = 1.0, conf = 0.0;
    if (c > 0) { r = ratio[(size_t)b]; conf = c; }
    else if (cl > 0 && cr > 0) { r = 0.5 * (ratio[(size_t)bl] + ratio[(size_t)br]); conf = std::min(cl, cr); }
    else if (cl > 0) { r = ratio[(size_t)bl]; conf = cl; }
    else if (cr > 0) { r = ratio[(size_t)br]; conf = cr; }
    else return 1.0;
    double w = std::min(1.0, conf / 3.0);   // 3 samples in a bin = full authority
    return 1.0 + (r - 1.0) * w;
}

// ---------------------------------------------------------------------------
// curve
// ---------------------------------------------------------------------------
void Transform::Curve::init(const AccelArgs& a) {
    mode = a.mode;
    gain = a.gain;
    p_classic = a.exponent_classic > 1.0001 ? a.exponent_classic : 1.0001;
    in_off = a.input_offset;
    accel = a.acceleration;
    out_off = a.output_offset;
    n_power = a.exponent_power;

    accel_raised = 0; cap_scalar = 1e300; sign = 1;
    cap_x = 1e300; cap_y = 1e300; constant = 0;
    step_x = 0; step_y = 0; smooth_rate = 0; jump_C = 0;
    nat_offset = 0; nat_accel = 0; nat_limit = 0; nat_const = 0;
    pw_off_x = 0; pw_off_y = 0; pw_scale = 1; pw_const = 0; pw_const_b = 0;
    lm = 0; gc = 0; lsync = 0; sync = 1; sharp = 16; sharp_r = 1.0 / 16.0;
    min_sens = 1; max_sens = 1; linear_clamp = true;
    lut_gain.clear(); pts.clear(); velocity = false;

    const double p = p_classic;
    auto base_fn_classic = [&](double x) {
        return accel_raised * std::pow(x - in_off, p) / x;
    };
    auto base_accel = [&](double x, double y) {
        return std::pow(x * y * std::pow(x - in_off, -p), 1.0 / (p - 1.0));
    };
    auto gain_at = [&](double x, double acc, double power, double off) {
        return power * std::pow(acc * (x - off), power - 1.0);
    };
    auto gain_inverse = [&](double y, double acc, double power, double off) {
        return (acc * off + std::pow(y / power, 1.0 / (power - 1.0))) / acc;
    };
    auto gain_accel = [&](double x, double y, double power, double off) {
        return -std::pow(y / power, 1.0 / (power - 1.0)) / (off - x);
    };

    switch (mode) {
    case AccelMode::Classic: {
        accel_raised = std::pow(a.acceleration, p - 1.0);
        if (!a.gain) {
            switch (a.cap_mode) {
            case CapMode::IO: {
                cap_scalar = a.cap.y - 1.0;
                if (cap_scalar < 0) { cap_scalar = -cap_scalar; sign = -1.0; }
                if (a.cap.x > in_off) accel_raised = std::pow(base_accel(a.cap.x, cap_scalar), p - 1.0);
                break;
            }
            case CapMode::In:
                if (a.cap.x > in_off) cap_scalar = base_fn_classic(a.cap.x);
                break;
            default:
                if (a.cap.y > 0) {
                    cap_scalar = a.cap.y - 1.0;
                    if (cap_scalar < 0) { cap_scalar = -cap_scalar; sign = -1.0; }
                }
                break;
            }
        } else {
            switch (a.cap_mode) {
            case CapMode::IO: {
                cap_x = a.cap.x;
                cap_y = a.cap.y - 1.0;
                if (cap_y < 0) { cap_y = -cap_y; sign = -1.0; }
                if (cap_x > in_off && cap_y >= 0) {
                    accel_raised = std::pow(gain_accel(cap_x, cap_y, p, in_off), p - 1.0);
                    constant = (base_fn_classic(cap_x) - cap_y) * cap_x;
                }
                break;
            }
            case CapMode::In:
                if (a.cap.x > in_off) {
                    cap_x = a.cap.x;
                    cap_y = gain_at(cap_x, a.acceleration, p, in_off);
                    constant = (base_fn_classic(cap_x) - cap_y) * cap_x;
                }
                break;
            default:
                if (a.cap.y > 0) {
                    cap_y = a.cap.y - 1.0;
                    if (cap_y == 0) cap_x = 0;
                    else {
                        if (cap_y < 0) { cap_y = -cap_y; sign = -1.0; }
                        cap_x = gain_inverse(cap_y, a.acceleration, p, in_off);
                        constant = (base_fn_classic(cap_x) - cap_y) * cap_x;
                    }
                }
                break;
            }
        }
        break;
    }
    case AccelMode::Jump: {
        step_x = a.cap.x;
        step_y = a.cap.y - 1.0;
        double rate_inverse = a.smooth * step_x;
        smooth_rate = rate_inverse < 1.0 ? 0.0 : 2.0 * PI / rate_inverse;
        if (gain) {
            double d0 = std::exp(smooth_rate * step_x);
            jump_C = -(step_y * (0.0 + std::log(1.0 + d0) / (smooth_rate > 0 ? smooth_rate : 1.0)));
        }
        break;
    }
    case AccelMode::Natural: {
        nat_offset = a.input_offset;
        nat_limit = a.limit - 1.0;
        if (std::fabs(nat_limit) < 1e-6) nat_limit = nat_limit < 0 ? -1e-6 : 1e-6;
        nat_accel = a.decay_rate / std::fabs(nat_limit);
        if (std::fabs(nat_accel) < 1e-9) nat_accel = 1e-9;
        nat_const = -nat_limit / nat_accel;
        break;
    }
    case AccelMode::Power: {
        const double n = n_power;
        pw_scale = a.scale;
        bool io_legacy = false;
        if (a.cap_mode == CapMode::IO) {
            if (a.gain) {
                if (a.cap.x > 0) pw_scale = std::pow(a.cap.y / (n + 1.0), 1.0 / n) / a.cap.x;
            } else {
                pw_off_x = 0; pw_off_y = 0; pw_const = 0;
                if (a.cap.x > 0) pw_scale = std::pow(a.cap.y, 1.0 / n) / a.cap.x;
                io_legacy = true;
            }
        }
        if (!io_legacy) {
            double denom = (n + 1.0) > 0 ? (n + 1.0) : 1.0;
            double base = a.output_offset / denom;
            if (base > 0 && pw_scale > 0) pw_off_x = std::pow(base, 1.0 / n) / pw_scale;
            else pw_off_x = 0;
            pw_off_y = a.output_offset;
            pw_const = pw_off_x * pw_off_y * n / denom;
        }
        break;
    }
    case AccelMode::Synchronous: {
        lm = std::log(a.motivity > 0 ? a.motivity : 1.0001);
        gc = a.gamma / lm;
        sync = a.sync_speed > 0 ? a.sync_speed : 0.0001;
        lsync = std::log(sync);
        sharp = (a.smooth == 0) ? 16.0 : 0.5 / a.smooth;
        sharp_r = 1.0 / sharp;
        linear_clamp = sharp >= 16.0;
        min_sens = 1.0 / (a.motivity > 0 ? a.motivity : 1.0001);
        max_sens = a.motivity > 0 ? a.motivity : 1.0001;

        if (a.gain) {
            const int start = -3, stop = 9, num = 8;
            double sum = 0, aa = 0;
            auto sig = [&](double x) -> double {
                if (linear_clamp) {
                    double ls = gc * (std::log(x) - lsync);
                    if (ls < -1) return min_sens;
                    if (ls > 1) return max_sens;
                    return std::exp(ls * lm);
                }
                if (x == sync) return 1.0;
                double diff = std::log(x) - lsync;
                if (diff > 0) {
                    double ls = gc * diff;
                    double ex = std::pow(std::tanh(std::pow(ls, sharp)), sharp_r);
                    return std::exp(ex * lm);
                }
                double ls = -gc * diff;
                double ex = -std::pow(std::tanh(std::pow(ls, sharp)), sharp_r);
                return std::exp(ex * lm);
            };
            auto add = [&](double b) {
                const int partitions = 2;
                double interval = (b - aa) / partitions;
                for (int i = 1; i <= partitions; i++) sum += sig(aa + i * interval) * interval;
                aa = b;
                lut_gain.push_back(sum);   // velocity == true, so no /x here
            };
            for (int e = 0; e < stop - start; e++) {
                double exp_scale = scalbn_(1, e + start) / num;
                for (int i = 0; i < num; i++) add((i + num) * exp_scale);
            }
            add(scalbn_(1, stop));
        }
        break;
    }
    case AccelMode::Lookup: {
        pts = a.lut;
        std::sort(pts.begin(), pts.end(), [](const Vec2& l, const Vec2& r) { return l.x < r.x; });
        velocity = a.gain;
        break;
    }
    default:
        break;
    }
}

double Transform::Curve::eval(double x) const {
    switch (mode) {
    case AccelMode::Classic: {
        if (x <= in_off) return 1.0;
        if (!gain) {
            double v = accel_raised * std::pow(x - in_off, p_classic) / x;
            return sign * minsd(v, cap_scalar) + 1.0;
        }
        double v = (x < cap_x) ? (accel_raised * std::pow(x - in_off, p_classic) / x)
                               : (constant / x + cap_y);
        return sign * v + 1.0;
    }
    case AccelMode::Jump: {
        if (gain && x <= 0) return 1.0;
        if (smooth_rate != 0) {
            double d = std::exp(smooth_rate * (step_x - x));
            if (!gain) return step_y / (1.0 + d) + 1.0;
            double ad = step_y * (x + std::log(1.0 + d) / smooth_rate);
            return 1.0 + (ad + jump_C) / x;
        }
        if (x < step_x) return 1.0;
        if (!gain) return 1.0 + step_y;
        return 1.0 + step_y * (x - step_x) / x;
    }
    case AccelMode::Natural: {
        if (x <= nat_offset) return 1.0;
        double ox = nat_offset - x;
        double d = std::exp(nat_accel * ox);
        if (!gain) return nat_limit * (1.0 - (nat_offset - d * ox) / x) + 1.0;
        double out = nat_limit * (d / nat_accel - ox) + nat_const;
        return out / x + 1.0;
    }
    case AccelMode::Power: {
        double v;
        if (x <= pw_off_x) v = pw_off_y;
        else v = std::pow(pw_scale * x, n_power) + pw_const / x;
        if (!gain) return minsd(v, cap_x < 1e299 ? cap_x : 1e300);
        if (x < cap_x) return v;
        return cap_y + pw_const_b / x;
    }
    case AccelMode::Synchronous: {
        if (x <= 0) return 1.0;
        if (!gain) {
            if (linear_clamp) {
                double ls = gc * (std::log(x) - lsync);
                if (ls < -1) return min_sens;
                if (ls > 1) return max_sens;
                return std::exp(ls * lm);
            }
            if (x == sync) return 1.0;
            double diff = std::log(x) - lsync;
            if (diff > 0) {
                double ls = gc * diff;
                return std::exp(std::pow(std::tanh(std::pow(ls, sharp)), sharp_r) * lm);
            }
            double ls = -gc * diff;
            return std::exp(-std::pow(std::tanh(std::pow(ls, sharp)), sharp_r) * lm);
        }
        if (lut_gain.empty()) return 1.0;
        int e = ilogb_(x);
        if (e > 8) e = 8;
        if (e >= -3) {
            int idx_int = e + 3;
            double idx_frac = scalbn_(x, -e) - 1.0;
            double idx_f = 8.0 * (idx_int + idx_frac);
            int idx = (int)idx_f;
            int last = (int)lut_gain.size() - 2;
            if (idx > last) idx = last;
            if (idx < 0) idx = 0;
            double y = lerp(lut_gain[(size_t)idx], lut_gain[(size_t)idx + 1], idx_f - idx);
            return y / x;
        }
        return lut_gain[0] / scalbn_(1, -3);
    }
    case AccelMode::Lookup: {
        if (x <= 0 || pts.empty()) return pts.empty() ? 1.0 : 0.0;
        if (pts.size() == 1) return velocity ? pts[0].y / x : pts[0].y;
        int lo = 0, hi = (int)pts.size() - 2;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (x < pts[(size_t)mid].x) hi = mid - 1;
            else if (x > pts[(size_t)mid].x) lo = mid + 1;
            else return velocity ? pts[(size_t)mid].y / x : pts[(size_t)mid].y;
        }
        if (lo > 0 && lo < (int)pts.size()) {
            const Vec2& aa = pts[(size_t)lo - 1];
            const Vec2& bb = pts[(size_t)lo];
            double t = (x - aa.x) / (bb.x - aa.x);
            double y = lerp(aa.y, bb.y, t);
            return velocity ? y / x : y;
        }
        return velocity ? pts[0].y / pts[0].x : pts[0].y;
    }
    default:
        return 1.0;
    }
}

// ---------------------------------------------------------------------------
// EMA
// ---------------------------------------------------------------------------
void Transform::Ema::init(double half_life, double trend_half_life) {
    window_total = cutoff_total = 0;
    window_trend = cutoff_trend = 0;
    window_coef = half_life > 0 ? std::pow(0.5, 1.0 / half_life) : 0.0;
    cutoff_coef = 1.0 - std::sqrt(1.0 - window_coef);
    linear = trend_half_life > 0;
    if (linear) {
        trend_coef = std::pow(0.5, 1.0 / trend_half_life);
        cutoff_trend_coef = 1.0 - std::sqrt(1.0 - trend_coef);
    }
}

double Transform::Ema::smooth(double value, double dt) {
    double tw = 1.0 - std::pow(window_coef, dt);
    double tc = 1.0 - std::pow(cutoff_coef, dt);
    if (!linear) {
        window_total += tw * (value - window_total);
        cutoff_total += tc * (value - cutoff_total);
        return minsd(window_total, cutoff_total);
    }
    double ttw = 1.0 - std::pow(trend_coef, dt);
    double ttc = 1.0 - std::pow(cutoff_trend_coef, dt);
    double old_window = window_total, old_cutoff = cutoff_total;
    const double damp = 0.75;
    window_trend *= damp;
    cutoff_trend *= damp;
    window_total += window_trend * dt;
    cutoff_total += cutoff_trend * dt;
    window_total += tw * (value - window_total);
    cutoff_total += tc * (value - cutoff_total);
    window_total = maxsd(window_total, 0.0);
    cutoff_total = maxsd(cutoff_total, 0.0);
    double new_window_trend = dt > 0 ? (window_total - old_window) / dt : 0;
    double new_cutoff_trend = dt > 0 ? (cutoff_total - old_cutoff) / dt : 0;
    window_trend += ttw * (new_window_trend - window_trend);
    cutoff_trend += ttc * (new_cutoff_trend - cutoff_trend);
    return minsd(window_total, cutoff_total);
}

// ---------------------------------------------------------------------------
// transform
// ---------------------------------------------------------------------------
void Transform::configure(const Profile& p, const DeviceCfg& d) {
    prof_ = p;
    dev_ = d;
    dirEnsure(prof_);

    cx_.init(p.accel_x);
    cy_.init(p.accel_y);

    apply_rotate_ = p.degrees_rotation != 0.0;
    rot_dir_ = vdir(p.degrees_rotation);
    apply_snap_ = p.degrees_snap != 0.0;
    snap_rad_ = p.degrees_snap * PI / 180.0;
    clamp_speed_ = p.speed_max > 0.0 && p.speed_min <= p.speed_max;
    apply_dir_weight_ = p.speed.whole && p.range_weights.x != p.range_weights.y;
    dir_mul_x_ = p.lr_output_dpi_ratio != 1.0;
    dir_mul_y_ = p.ud_output_dpi_ratio != 1.0;

    if (!p.speed.whole) dist_mode_ = 1;
    else if (p.speed.lp_norm >= 16.0 || p.speed.lp_norm <= 0.0) dist_mode_ = 2;
    else if (p.speed.lp_norm != 2.0) dist_mode_ = 3;
    else dist_mode_ = 0;

    smooth_in_ = p.speed.input_halflife > 0;
    smooth_scale_ = p.speed.scale_halflife > 0;
    smooth_out_ = p.speed.output_halflife > 0;
    if (smooth_in_) {
        ema_x_in_.init(p.speed.input_halflife, 1.25);
        ema_y_in_.init(p.speed.input_halflife, 1.25);
    }
    if (smooth_scale_) {
        ema_x_scale_.init(p.speed.scale_halflife, 0);
        ema_y_scale_.init(p.speed.scale_halflife, 0);
    }
    if (smooth_out_) {
        ema_x_out_.init(p.speed.output_halflife, 0.7);
        ema_y_out_.init(p.speed.output_halflife, 0.7);
    }

    out_dpi_factor_ = p.output_dpi / 1000.0;
    resetCarry();
}

Telemetry Transform::process(const Vec2& in0, double dt_ms, Vec2& out) {
    Telemetry tm;
    if (!(dt_ms > 0.0)) dt_ms = 1.0;

    Vec2 in = in0;
    const double dpi_factor = dev_.dpi > 0 ? (1000.0 / dev_.dpi) : 1.0;
    const double ips_factor = dpi_factor / dt_ms;

    if (apply_rotate_) in = vrot(in, rot_dir_);

    double ref_angle = 0.0;
    if ((apply_snap_ || apply_dir_weight_) && in.y != 0.0) {
        if (in.x == 0.0) {
            ref_angle = PI / 2;
        } else {
            ref_angle = std::atan(std::fabs(in.y / in.x));
            if (apply_snap_) {
                if (ref_angle > PI / 2 - snap_rad_) {
                    ref_angle = PI / 2;
                    in = { 0.0, std::copysign(vlen(in), in.y) };
                } else if (ref_angle < snap_rad_) {
                    ref_angle = 0;
                    in = { std::copysign(vlen(in), in.x), 0.0 };
                }
            }
        }
    }

    tm.angle = compassDeg(in);

    if (clamp_speed_) {
        double speed = vlen(in) * ips_factor;
        if (speed > 0) {
            double ratio = clampsd(speed, prof_.speed_min, prof_.speed_max) / speed;
            in.x *= ratio;
            in.y *= ratio;
        }
    }

    Vec2 abs_w{
        std::fabs(in.x * ips_factor * prof_.domain_weights.x),
        std::fabs(in.y * ips_factor * prof_.domain_weights.y)
    };

    double gain = 1.0;

    if (dist_mode_ == 1) {
        double sx = abs_w.x, sy = abs_w.y;
        if (smooth_in_) {
            sx = ema_x_in_.smooth(sx, dt_ms);
            sy = ema_y_in_.smooth(sy, dt_ms);
        }
        double gx = cx_.eval(sx);
        double gy = cy_.eval(sy);
        gx = 1.0 + (gx - 1.0) * prof_.range_weights.x;
        gy = 1.0 + (gy - 1.0) * prof_.range_weights.y;
        if (smooth_scale_) {
            gx = ema_x_scale_.smooth(gx, dt_ms);
            gy = ema_y_scale_.smooth(gy, dt_ms);
        }
        in.x *= gx;
        in.y *= gy;
        if (smooth_out_) {
            in.x = std::copysign(ema_x_out_.smooth(std::fabs(in.x), dt_ms), in.x);
            in.y = std::copysign(ema_y_out_.smooth(std::fabs(in.y), dt_ms), in.y);
        }
        gain = 0.5 * (gx + gy);
        tm.speed = std::sqrt(sx * sx + sy * sy);
    } else {
        double speed;
        if (dist_mode_ == 2) speed = maxsd(abs_w.x, abs_w.y);
        else if (dist_mode_ == 3) speed = lp_distance(abs_w, prof_.speed.lp_norm);
        else speed = std::sqrt(abs_w.x * abs_w.x + abs_w.y * abs_w.y);

        if (smooth_in_) speed = ema_x_in_.smooth(speed, dt_ms);

        double weight = prof_.range_weights.x;
        if (apply_dir_weight_) weight += 2.0 / PI * ref_angle * (prof_.range_weights.y - prof_.range_weights.x);

        gain = cx_.eval(speed);
        gain = 1.0 + (gain - 1.0) * weight;
        if (smooth_scale_) gain = ema_x_scale_.smooth(gain, dt_ms);

        in.x *= gain;
        in.y *= gain;

        if (smooth_out_) {
            double mag = vlen(in);
            if (mag > 0) {
                double sm = ema_x_out_.smooth(mag, dt_ms);
                in.x *= sm / mag;
                in.y *= sm / mag;
            }
        }
        tm.speed = speed;
    }
    tm.gain = gain;

    const double dirg = prof_.dir_enabled ? dirFieldAt(prof_, tm.angle) : 1.0;
    in.x *= dirg;
    in.y *= dirg;
    tm.dir_gain = dirg;

    const double dpi_adjust = out_dpi_factor_ * dpi_factor;
    in.x *= dpi_adjust;
    in.y *= dpi_adjust * prof_.yx_output_dpi_ratio;
    if (dir_mul_x_ && in.x < 0) in.x *= prof_.lr_output_dpi_ratio;
    if (dir_mul_y_ && in.y < 0) in.y *= prof_.ud_output_dpi_ratio;

    tm.out_x = in.x;
    tm.out_y = in.y;
    out = in;
    return tm;
}

void Transform::consume(const Vec2& out, long& ix, long& iy) {
    double rx = out.x + carry_.x;
    double ry = out.y + carry_.y;
    long ox = (long)rx;
    long oy = (long)ry;
    double cx = rx - (double)ox;
    double cy = ry - (double)oy;
    if (std::isfinite(cx) && std::isfinite(cy) && std::fabs(cx) < 1.0 && std::fabs(cy) < 1.0) {
        carry_.x = cx;
        carry_.y = cy;
    } else {
        carry_ = {};
    }
    ix = ox;
    iy = oy;
}

// ---------------------------------------------------------------------------
// config io
// ---------------------------------------------------------------------------
namespace {

void profileToJson(const Profile& p, dj::Value& v) {
    v = dj::Value::object();
    v["name"] = p.name;

    dj::Value dw = dj::Value::object(); dw["x"] = p.domain_weights.x; dw["y"] = p.domain_weights.y;
    v["domain_weights"] = dw;
    dj::Value rw = dj::Value::object(); rw["x"] = p.range_weights.x; rw["y"] = p.range_weights.y;
    v["range_weights"] = rw;

    dj::Value ax = dj::Value::object(); writeAccel(ax, p.accel_x); v["accel_x"] = ax;
    dj::Value ay = dj::Value::object(); writeAccel(ay, p.accel_y); v["accel_y"] = ay;

    dj::Value sp = dj::Value::object();
    sp["whole"] = p.speed.whole;
    sp["lp_norm"] = p.speed.lp_norm;
    sp["input_halflife"] = p.speed.input_halflife;
    sp["scale_halflife"] = p.speed.scale_halflife;
    sp["output_halflife"] = p.speed.output_halflife;
    v["speed"] = sp;

    v["output_dpi"] = p.output_dpi;
    v["yx_ratio"] = p.yx_output_dpi_ratio;
    v["lr_ratio"] = p.lr_output_dpi_ratio;
    v["ud_ratio"] = p.ud_output_dpi_ratio;
    v["rotation_deg"] = p.degrees_rotation;
    v["snap_deg"] = p.degrees_snap;
    v["speed_min"] = p.speed_min;
    v["speed_max"] = p.speed_max;

    v["dir_enabled"] = p.dir_enabled;
    v["dir_count"] = p.dir_count;
    v["dir_interp"] = p.dir_interp;
    v["dir_floor"] = p.dir_floor;
    dj::Value gains = dj::Value::array();
    for (double g : p.dir_gain) gains.push(g);
    v["dir_gain"] = gains;

    dj::Value bias = dj::Value::array();
    for (double b : p.bias) bias.push(b);
    v["bias"] = bias;
    dj::Value bc = dj::Value::array();
    for (int c : p.bias_count) bc.push((double)c);
    v["bias_count"] = bc;
}

void profileFromJson(const dj::Value& v, Profile& p) {
    p.name = v.str("name", "default");
    if (const dj::Value* dw = v.find("domain_weights")) { p.domain_weights.x = dw->num("x", 1); p.domain_weights.y = dw->num("y", 1); }
    if (const dj::Value* rw = v.find("range_weights")) { p.range_weights.x = rw->num("x", 1); p.range_weights.y = rw->num("y", 1); }
    if (const dj::Value* ax = v.find("accel_x")) readAccel(*ax, p.accel_x);
    if (const dj::Value* ay = v.find("accel_y")) readAccel(*ay, p.accel_y);
    if (const dj::Value* sp = v.find("speed")) {
        p.speed.whole = sp->boolean("whole", true);
        p.speed.lp_norm = sp->num("lp_norm", 2);
        p.speed.input_halflife = sp->num("input_halflife", 0);
        p.speed.scale_halflife = sp->num("scale_halflife", 0);
        p.speed.output_halflife = sp->num("output_halflife", 0);
    }
    p.output_dpi = v.num("output_dpi", p.output_dpi);
    p.yx_output_dpi_ratio = v.num("yx_ratio", 1);
    p.lr_output_dpi_ratio = v.num("lr_ratio", 1);
    p.ud_output_dpi_ratio = v.num("ud_ratio", 1);
    p.degrees_rotation = v.num("rotation_deg", 0);
    p.degrees_snap = v.num("snap_deg", 0);
    p.speed_min = v.num("speed_min", 0);
    p.speed_max = v.num("speed_max", 0);

    p.dir_enabled = v.boolean("dir_enabled", true);
    p.dir_count = (int)v.num("dir_count", 16);
    p.dir_interp = (int)v.num("dir_interp", 2);
    p.dir_floor = v.num("dir_floor", 0.05);
    p.dir_gain.clear();
    if (const dj::Value* gains = v.find("dir_gain")) {
        if (gains->isArr()) for (size_t i = 0; i < gains->size(); i++) p.dir_gain.push_back(gains->at(i).n);
    }
    p.bias.clear();
    if (const dj::Value* b = v.find("bias")) {
        if (b->isArr()) for (size_t i = 0; i < b->size(); i++) p.bias.push_back(b->at(i).n);
    }
    p.bias_count.clear();
    if (const dj::Value* b = v.find("bias_count")) {
        if (b->isArr()) for (size_t i = 0; i < b->size(); i++) p.bias_count.push_back((int)b->at(i).n);
    }
    dirEnsure(p);
}

} // namespace

bool loadConfig(const std::string& path, AppConfig& cfg) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    dj::Value root;
    std::string err;
    if (!dj::Value::parse(ss.str(), root, &err)) return false;

    cfg.version = (int)root.num("version", 1);
    if (const dj::Value* p = root.find("profile")) profileFromJson(*p, cfg.profile);
    if (const dj::Value* d = root.find("device")) {
        cfg.device.enabled = d->boolean("enabled", true);
        cfg.device.dpi = d->num("dpi", 1600);
        cfg.device.poll_rate = (int)d->num("poll_rate", 1000);
        cfg.device.poll_lock = d->boolean("poll_lock", false);
        cfg.device.match = d->str("match", "");
    }
    cfg.backend = root.str("backend", "interception") == "preview" ? Backend::Preview : Backend::Interception;
    cfg.interception_device = (int)root.num("interception_device", 0);
    cfg.on_top = root.boolean("on_top", false);
    cfg.window_w = (int)root.num("window_w", 1200);
    cfg.window_h = (int)root.num("window_h", 780);
    if (const dj::Value* cal = root.find("calibration")) {
        if (const dj::Value* r = cal->find("ratio"))
            for (size_t i = 0; i < r->size(); i++) cfg.cal_ratio.push_back(r->at(i).n);
        if (const dj::Value* c = cal->find("count"))
            for (size_t i = 0; i < c->size(); i++) cfg.cal_count.push_back((int)c->at(i).n);
    }
    dirEnsure(cfg.profile);
    return true;
}

bool saveConfig(const std::string& path, const AppConfig& cfg) {
    dj::Value root = dj::Value::object();
    root["version"] = cfg.version;
    dj::Value p = dj::Value::object();
    profileToJson(cfg.profile, p);
    root["profile"] = p;
    dj::Value d = dj::Value::object();
    d["enabled"] = cfg.device.enabled;
    d["dpi"] = cfg.device.dpi;
    d["poll_rate"] = (double)cfg.device.poll_rate;
    d["poll_lock"] = cfg.device.poll_lock;
    d["match"] = cfg.device.match;
    root["device"] = d;
    root["backend"] = cfg.backend == Backend::Preview ? "preview" : "interception";
    root["interception_device"] = cfg.interception_device;
    root["on_top"] = cfg.on_top;
    root["window_w"] = cfg.window_w;
    root["window_h"] = cfg.window_h;
    if (!cfg.cal_ratio.empty()) {
        dj::Value cal = dj::Value::object();
        dj::Value r = dj::Value::array();
        for (double v : cfg.cal_ratio) r.push(dj::Value(v));
        dj::Value c = dj::Value::array();
        for (int v : cfg.cal_count) c.push(dj::Value((double)v));
        cal["ratio"] = r;
        cal["count"] = c;
        root["calibration"] = cal;
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << root.dump(2);
    return (bool)f;
}

bool importRawAccel(const std::string& path, AppConfig& cfg, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open file"; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    dj::Value root;
    if (!dj::Value::parse(ss.str(), root, &err)) return false;

    const dj::Value* profiles = root.find("profiles");
    if (!profiles || !profiles->isArr() || profiles->size() == 0) { err = "no profiles[] in file"; return false; }
    const dj::Value& prof = profiles->at(0);

    Profile p;
    p.name = prof.str("name", "imported");
    if (const dj::Value* v = prof.find("Stretches domain for horizontal vs vertical inputs")) {
        p.domain_weights.x = v->num("x", 1); p.domain_weights.y = v->num("y", 1);
    }
    if (const dj::Value* v = prof.find("Stretches accel range for horizontal vs vertical inputs")) {
        p.range_weights.x = v->num("x", 1); p.range_weights.y = v->num("y", 1);
    }
    if (const dj::Value* v = prof.find("Whole or horizontal accel parameters")) readAccel(*v, p.accel_x);
    if (const dj::Value* v = prof.find("Vertical accel parameters")) readAccel(*v, p.accel_y);
    if (const dj::Value* v = prof.find("Input speed calculation parameters")) {
        p.speed.whole = v->boolean("Whole/combined accel (set false for 'by component' mode)", true);
        p.speed.lp_norm = v->num("lpNorm", 2);
        p.speed.input_halflife = v->num("Time in ms after which an input is weighted at half its original value.", 0);
        p.speed.scale_halflife = v->num("Time in ms after which scale is weighted at half its original value.", 0);
        p.speed.output_halflife = v->num("Time in ms after which an output is weighted at half its original value.", 0);
    }
    p.output_dpi = prof.num("Output DPI", 1000);
    p.yx_output_dpi_ratio = prof.num("Y/X output DPI ratio (vertical sens multiplier)", 1);
    p.lr_output_dpi_ratio = prof.num("L/R output DPI ratio (left sens multiplier)", 1);
    p.ud_output_dpi_ratio = prof.num("U/D output DPI ratio (up sens multiplier)", 1);
    p.degrees_rotation = prof.num("Degrees of rotation", 0);
    p.degrees_snap = prof.num("Degrees of angle snapping", 0);
    p.speed_max = prof.num("Input Speed Cap", 0);

    p.dir_count = 16;
    p.dir_gain.assign(16, 1.0);
    p.dir_enabled = true;

    cfg.profile = p;

    if (const dj::Value* devs = root.find("devices")) {
        if (devs->isArr() && devs->size() > 0) {
            const dj::Value& d = devs->at(0);
            cfg.device.match = d.str("name", "");
            if (const dj::Value* c = d.find("config")) {
                double dpi = c->num("DPI (normalizes input speed unit: counts/ms -> in/s)", 0);
                if (dpi > 0) cfg.device.dpi = dpi;
                int rate = (int)c->num("Polling rate Hz (keep at 0 for automatic adjustment)", 0);
                if (rate > 0) cfg.device.poll_rate = rate;
                cfg.device.poll_lock = c->boolean("Use constant time interval based on polling rate", false);
            }
        }
    }
    if (cfg.profile.output_dpi <= 0) cfg.profile.output_dpi = cfg.device.dpi;
    dirEnsure(cfg.profile);
    return true;
}

} // namespace da
