// ui.cpp - dark immediate-mode interface: radar field editor, cards, calibration task.
#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cwchar>

using namespace Gdiplus;

namespace da {
namespace {

const Color kBg(255, 9, 10, 12);
const Color kPanel(255, 17, 19, 23);
const Color kPanel2(255, 22, 25, 30);
const Color kBorder(255, 33, 37, 45);
const Color kBorderHi(255, 48, 54, 64);
const Color kText(255, 231, 234, 239);
const Color kDim(255, 128, 137, 150);
const Color kFaint(255, 88, 95, 106);
const Color kAccent(255, 228, 255, 63);
const Color kAccentDim(255, 150, 168, 44);
const Color kCyan(255, 79, 216, 196);
const Color kRed(255, 255, 92, 108);
const Color kGreen(255, 108, 226, 150);
const Color kTrack(255, 34, 38, 47);

std::wstring fmt(const wchar_t* f, ...) {
    wchar_t buf[512];
    va_list ap;
    va_start(ap, f);
    vswprintf(buf, 512, f, ap);
    va_end(ap);
    return std::wstring(buf);
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

bool ptIn(const RectF& r, POINT p) {
    return (REAL)p.x >= r.X && (REAL)p.x <= r.X + r.Width && (REAL)p.y >= r.Y && (REAL)p.y <= r.Y + r.Height;
}

void roundPath(GraphicsPath& p, RectF r, REAL rad) {
    REAL d = rad * 2;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    p.Reset();
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

void fillRound(Graphics& g, RectF r, REAL rad, const Color& c) {
    GraphicsPath p;
    roundPath(p, r, rad);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void strokeRound(Graphics& g, RectF r, REAL rad, const Color& c, REAL w) {
    GraphicsPath p;
    roundPath(p, r, rad);
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

void drawText(Graphics& g, Font* f, const Color& c, const std::wstring& s, RectF r,
              StringAlignment ha = StringAlignmentNear, StringAlignment va = StringAlignmentNear,
              bool wrap = false) {
    SolidBrush b(c);
    StringFormat sf;
    sf.SetAlignment(ha);
    sf.SetLineAlignment(va);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(s.c_str(), (INT)s.size(), f, r, &sf, &b);
}

float measure(Graphics& g, Font* f, const std::wstring& s) {
    RectF layout(0, 0, 4000, 1000);
    RectF out;
    g.MeasureString(s.c_str(), (INT)s.size(), f, layout, nullptr, &out);
    return out.Width;
}

struct Fonts {
    Font *h1 = nullptr, *h2 = nullptr, *body = nullptr, *label = nullptr, *micro = nullptr;
    Font *mono = nullptr, *big = nullptr;

    explicit Fonts(float sc) {
        FontFamily ui(L"Segoe UI");
        FontFamily monoFam(L"Consolas");
        h1 = new Font(&ui, 17.0f * sc, FontStyleBold, UnitPixel);
        h2 = new Font(&ui, 12.5f * sc, FontStyleBold, UnitPixel);
        body = new Font(&ui, 11.5f * sc, FontStyleRegular, UnitPixel);
        label = new Font(&ui, 10.0f * sc, FontStyleRegular, UnitPixel);
        micro = new Font(&ui, 8.8f * sc, FontStyleRegular, UnitPixel);
        mono = new Font(&monoFam, 10.5f * sc, FontStyleRegular, UnitPixel);
        big = new Font(&ui, 26.0f * sc, FontStyleBold, UnitPixel);
    }
    ~Fonts() {
        delete h1; delete h2; delete body; delete label; delete micro; delete mono; delete big;
    }
};

struct Ctx {
    Graphics* g = nullptr;
    AppState* s = nullptr;
    UiIO* io = nullptr;
    Fonts* f = nullptr;
    RectF clip;
    bool hasClip = false;
};

bool hovered(Ctx& c, const RectF& r) {
    if (c.hasClip && !ptIn(c.clip, c.io->mouse)) return false;
    return ptIn(r, c.io->mouse);
}

bool clicked(Ctx& c, int id, const RectF& r, bool enabled = true) {
    if (!enabled) return false;
    bool h = hovered(c, r);
    if (h) c.s->ui.hot = id;
    if (h && c.io->pressed) c.s->ui.active = id;
    bool done = false;
    if (c.s->ui.active == id && c.io->released) {
        done = h;
        c.s->ui.active = 0;
    }
    return done;
}

bool button(Ctx& c, int id, RectF r, const wchar_t* label, bool primary = false, bool enabled = true) {
    bool h = enabled && hovered(c, r);
    if (h) c.s->ui.hot = id;
    bool down = h && c.s->ui.active == id && c.io->down;
    bool hit = clicked(c, id, r, enabled);

    Color fill = primary ? Color(255, 44, 50, 20) : kPanel2;
    Color border = primary ? Color(255, 92, 104, 36) : kBorder;
    if (!enabled) { fill = Color(255, 20, 22, 26); border = Color(255, 28, 31, 37); }
    else if (down) { fill = primary ? Color(255, 70, 78, 26) : Color(255, 30, 34, 41); }
    else if (h) { fill = primary ? Color(255, 56, 62, 24) : Color(255, 27, 31, 38); border = kBorderHi; }

    fillRound(*c.g, r, 7, fill);
    strokeRound(*c.g, r, 7, border, 1);
    drawText(*c.g, c.f->label, enabled ? (primary ? kAccent : kText) : kFaint, label, r,
             StringAlignmentCenter, StringAlignmentCenter);
    return hit;
}

bool toggle(Ctx& c, int id, RectF r, const wchar_t* label, bool& v) {
    bool changed = false;
    if (clicked(c, id, r)) { v = !v; changed = true; }
    bool h = hovered(c, r);

    RectF sw(r.X + r.Width - 40, r.Y + r.Height / 2 - 10, 40, 20);
    fillRound(*c.g, sw, 10, v ? Color(255, 52, 62, 20) : Color(255, 30, 34, 41));
    strokeRound(*c.g, sw, 10, v ? Color(255, 104, 116, 40) : kBorder, 1);
    REAL kx = v ? sw.X + sw.Width - 10 : sw.X + 10;
    SolidBrush kb(v ? kAccent : kFaint);
    c.g->FillEllipse(&kb, RectF(kx - 7, sw.Y + 3, 14, 14));

    drawText(*c.g, c.f->body, h ? kText : Color(255, 205, 210, 219), label,
             RectF(r.X, r.Y, r.Width - 50, r.Height), StringAlignmentNear, StringAlignmentCenter);
    return changed;
}

bool slider(Ctx& c, int id, RectF r, const wchar_t* label, double& v, double lo, double hi,
            bool log_scale, const std::wstring& value, double step = 0.0) {
    bool h = hovered(c, r);
    if (h) c.s->ui.hot = id;
    bool changed = false;

    RectF track(r.X, r.Y + 24, r.Width, 4);
    if (h && c.io->pressed) c.s->ui.active = id;
    if (c.s->ui.active == id && c.io->down) {
        double t = (double)(c.io->mouse.x - track.X) / (double)track.Width;
        t = std::max(0.0, std::min(1.0, t));
        double nv = log_scale ? lo * std::pow(hi / lo, t) : lo + (hi - lo) * t;
        if (step > 0) nv = std::floor(nv / step + 0.5) * step;
        if (nv != v) { v = nv; changed = true; }
    }
    if (c.s->ui.active == id && c.io->released) c.s->ui.active = 0;

    drawText(*c.g, c.f->label, h ? kText : kDim, label, RectF(r.X, r.Y, r.Width - 90, 18),
             StringAlignmentNear, StringAlignmentCenter);
    drawText(*c.g, c.f->mono, kText, value, RectF(r.X + r.Width - 120, r.Y, 120, 18),
             StringAlignmentFar, StringAlignmentCenter);

    fillRound(*c.g, track, 2, kTrack);
    double t = log_scale ? std::log(std::max(v, lo) / lo) / std::log(hi / lo) : (v - lo) / (hi - lo);
    t = std::max(0.0, std::min(1.0, t));
    RectF fill(track.X, track.Y, (REAL)(track.Width * t), track.Height);
    if (fill.Width > 0) fillRound(*c.g, fill, 2, h ? kAccent : kAccentDim);

    SolidBrush knob(h ? kAccent : Color(255, 210, 230, 70));
    c.g->FillEllipse(&knob, RectF(track.X + (REAL)(track.Width * t) - 5, track.Y - 3, 10, 10));
    return changed;
}

bool selector(Ctx& c, int id, RectF r, const wchar_t* label, const wchar_t* const* items, int n, int& idx) {
    RectF box(r.X + r.Width - 190, r.Y, 190, 26);
    bool changed = false;
    RectF left(box.X, box.Y, 26, box.Height);
    RectF right(box.X + box.Width - 26, box.Y, 26, box.Height);

    if (button(c, id * 4 + 1, left, L"\u2039")) { idx = (idx + n - 1) % n; changed = true; }
    if (button(c, id * 4 + 2, right, L"\u203A")) { idx = (idx + 1) % n; changed = true; }

    fillRound(*c.g, RectF(box.X + 28, box.Y, box.Width - 56, box.Height), 6, kPanel2);
    strokeRound(*c.g, RectF(box.X + 28, box.Y, box.Width - 56, box.Height), 6, kBorder, 1);
    drawText(*c.g, c.f->label, kText, items[idx], RectF(box.X + 28, box.Y, box.Width - 56, box.Height),
             StringAlignmentCenter, StringAlignmentCenter);

    drawText(*c.g, c.f->label, kDim, label, RectF(r.X, r.Y, r.Width - 200, r.Height),
             StringAlignmentNear, StringAlignmentCenter);
    return changed;
}

RectF card(Ctx& c, RectF r) {
    fillRound(*c.g, r, 12, kPanel);
    strokeRound(*c.g, r, 12, kBorder, 1);
    return RectF(r.X + 14, r.Y + 12, r.Width - 28, r.Height - 24);
}

void cardTitle(Ctx& c, RectF inner, const wchar_t* title, const std::wstring& right = L"") {
    drawText(*c.g, c.f->micro, kFaint, title, RectF(inner.X, inner.Y, inner.Width - 120, 14),
             StringAlignmentNear, StringAlignmentCenter);
    if (!right.empty())
        drawText(*c.g, c.f->mono, kDim, right, RectF(inner.X + inner.Width - 160, inner.Y, 160, 14),
                 StringAlignmentFar, StringAlignmentCenter);
}

int popcount(unsigned v) {
    int n = 0;
    while (v) { n += (int)(v & 1u); v >>= 1; }
    return n;
}

// ---------------------------------------------------------------------------
// radar
// ---------------------------------------------------------------------------
void drawRadar(Ctx& c, RectF panel, AppState& s) {
    Graphics& g = *c.g;
    Profile& p = s.cfg.profile;
    dirEnsure(p);

    RectF inner(panel.X + 18, panel.Y + 46, panel.Width - 36, panel.Height - 92);
    REAL cx = inner.X + inner.Width / 2;
    REAL cy = inner.Y + inner.Height / 2 + 4;
    REAL R = std::min(inner.Width, inner.Height) / 2 - 26;

    double maxG = 1.6;
    for (double v : p.dir_gain) if (v * 1.15 > maxG) maxG = v * 1.15;
    maxG = std::ceil(maxG * 5.0) / 5.0;   // 0.2 steps, always headroom outside the field

    auto pos = [&](double angleDeg, double gain, double scaleR) -> PointF {
        double a = angleDeg * 3.14159265358979323846 / 180.0;
        double rad = scaleR * gain / maxG;
        return PointF((REAL)(cx + std::sin(a) * rad), (REAL)(cy - std::cos(a) * rad));
    };

    // rings + spokes
    Pen ring(Color(255, 30, 34, 41), 1);
    for (double gval = 0.5; gval <= maxG + 0.001; gval += 0.5) {
        double rad = R * gval / maxG;
        g.DrawEllipse(&ring, cx - (REAL)rad, cy - (REAL)rad, (REAL)(rad * 2), (REAL)(rad * 2));
    }
    Pen spoke(Color(255, 26, 30, 37), 1);
    for (int i = 0; i < 8; i++) {
        PointF a = pos(i * 45.0, maxG, R);
        g.DrawLine(&spoke, cx, cy, a.X, a.Y);
    }

    // degree labels
    for (int i = 0; i < 8; i++) {
        double ang = i * 45.0;
        double a = ang * 3.14159265358979323846 / 180.0;
        REAL lx = cx + (REAL)(std::sin(a) * (R + 18)) - 16;
        REAL ly = cy - (REAL)(std::cos(a) * (R + 18)) - 7;
        drawText(g, c.f->micro, kFaint, fmt(L"%d\u00B0", (int)ang), RectF(lx, ly, 32, 14),
                 StringAlignmentCenter, StringAlignmentCenter);
    }



    // field polygon
    GraphicsPath field;
    PointF prev{};
    for (int a = 0; a <= 360; a += 2) {
        double gv = dirFieldAt(p, (double)a);
        PointF pt = pos((double)a, gv, R);
        if (a == 0) { field.StartFigure(); field.AddLine(pt, pt); }
        else field.AddLine(prev, pt);
        prev = pt;
    }
    field.CloseFigure();

    SolidBrush fill(Color(38, 228, 255, 63));
    g.FillPath(&fill, &field);

    Pen glow(Color(22, 228, 255, 63), 9.0f);
    g.DrawPath(&glow, &field);
    Pen outline(Color(255, 228, 255, 63), 2.2f);
    g.DrawPath(&outline, &field);

    // neutral circle sits above the fill so it stays readable at 1.00x
    Pen neutral(Color(190, 240, 245, 250), 1.3f);
    neutral.SetDashStyle(DashStyleDash);
    double nr = R * 1.0 / maxG;
    g.DrawEllipse(&neutral, cx - (REAL)nr, cy - (REAL)nr, (REAL)(nr * 2), (REAL)(nr * 2));
    // measured bias polygon
    if (s.cal.hasData()) {
        GraphicsPath bias;
        PointF prev{};
        for (int a = 0; a <= 360; a += 3) {
            double bv = std::min(s.cal.biasAt((double)a), maxG);
            PointF pt = pos((double)a, bv, R);
            if (a == 0) { bias.StartFigure(); bias.AddLine(pt, pt); }
            else bias.AddLine(prev, pt);
            prev = pt;
        }
        bias.CloseFigure();
        Pen bp(Color(200, 79, 216, 196), 1.2f);
        bp.SetDashStyle(DashStyleDot);
        g.DrawPath(&bp, &bias);
    }


    // live direction needle
    if (s.speed > 0.5) {
        PointF tip = pos(s.angle, std::min(s.dir_gain, maxG), R);
        Pen needle(Color(170, 79, 216, 196), 1.6f);
        g.DrawLine(&needle, cx, cy, tip.X, tip.Y);
        SolidBrush dot(Color(255, 79, 216, 196));
        g.FillEllipse(&dot, RectF(tip.X - 3, tip.Y - 3, 6, 6));
    }

    // node handles
    int n = p.dir_count;
    PointF mousePt((REAL)c.io->mouse.x, (REAL)c.io->mouse.y);
    int hoverNode = -1;
    for (int i = 0; i < n; i++) {
        PointF np = pos(i * 360.0 / n, p.dir_gain[(size_t)i], R);
        REAL dx = mousePt.X - np.X, dy = mousePt.Y - np.Y;
        if (dx * dx + dy * dy <= 144) hoverNode = i;
    }
    if (hoverNode >= 0) s.ui.selected_node = hoverNode;

    // drag
    if (c.io->pressed && hoverNode >= 0 && ptIn(panel, c.io->mouse)) {
        s.ui.dragging_node = hoverNode;
        s.ui.active = 8000 + hoverNode;
    }
    if (s.ui.dragging_node >= 0 && c.io->down) {
        int i = s.ui.dragging_node;
        double a = (double)i * 360.0 / n;
        double rad = a * 3.14159265358979323846 / 180.0;
        double mx = (double)c.io->mouse.x - cx;
        double my = -(double)c.io->mouse.y + cy;
        double proj = mx * std::sin(rad) + my * std::cos(rad);
        double nv = proj / (double)R * maxG;
        nv = std::max(0.05, std::min(4.0, nv));
        if (GetKeyState(VK_SHIFT) < 0) nv = std::floor(nv / 0.05 + 0.5) * 0.05;
        if (std::fabs(nv - p.dir_gain[(size_t)i]) > 1e-9) {
            p.dir_gain[(size_t)i] = nv;
            s.dirty = true;
        }
    }
    if (c.io->released && s.ui.dragging_node >= 0) {
        s.ui.dragging_node = -1;
        s.ui.active = 0;
    }

    // right click resets the field
    if (c.io->rpressed && ptIn(inner, c.io->mouse)) {
        for (double& v : p.dir_gain) v = 1.0;
        s.dirty = true;
        s.toastMsg(L"Field reset to 1.00\u00D7");
    }

    for (int i = 0; i < n; i++) {
        PointF np = pos(i * 360.0 / n, p.dir_gain[(size_t)i], R);
        bool hl = (i == hoverNode) || (i == s.ui.dragging_node);
        SolidBrush innerBrush(hl ? kAccent : Color(255, 19, 22, 27));
        g.FillEllipse(&innerBrush, RectF(np.X - 4.5f, np.Y - 4.5f, 9, 9));
        Pen ringPen(hl ? kAccent : Color(255, 160, 180, 50), hl ? 2.0f : 1.2f);
        g.DrawEllipse(&ringPen, RectF(np.X - 4.5f, np.Y - 4.5f, 9, 9));
    }

    // center readout
    double liveGain = s.dir_gain > 0 ? s.dir_gain : 1.0;
    drawText(g, c.f->big, kText, fmt(L"%.2f\u00D7", liveGain),
             RectF(cx - 80, cy - 26, 160, 34), StringAlignmentCenter, StringAlignmentCenter);
    drawText(g, c.f->micro, kFaint, L"direction gain", RectF(cx - 80, cy + 6, 160, 14),
             StringAlignmentCenter, StringAlignmentCenter);

    // hover tooltip
    if (hoverNode >= 0 && s.ui.dragging_node < 0) {
        PointF np = pos(hoverNode * 360.0 / n, p.dir_gain[(size_t)hoverNode], R);
        std::wstring tip = fmt(L"%.0f\u00B0   %.2f\u00D7", hoverNode * 360.0 / n,
                               p.dir_gain[(size_t)hoverNode]);
        REAL tw = measure(g, c.f->mono, tip) + 16;
        RectF box(np.X + 12, np.Y - 24, tw, 22);
        if (box.X + box.Width > panel.X + panel.Width - 6) box.X = np.X - tw - 12;
        fillRound(g, box, 5, Color(240, 26, 29, 35));
        strokeRound(g, box, 5, kBorderHi, 1);
        drawText(g, c.f->mono, kText, tip, box, StringAlignmentCenter, StringAlignmentCenter);
    }

    // legend
    REAL ly = panel.Y + panel.Height - 30;
    REAL lx = panel.X + 20;
    Pen l1(kAccent, 2.4f);
    g.DrawLine(&l1, lx, ly + 7, lx + 22, ly + 7);
    drawText(g, c.f->micro, kDim, L"your field", RectF(lx + 28, ly, 100, 14),
             StringAlignmentNear, StringAlignmentCenter);
    lx += 120;
    Pen l2(Color(190, 240, 245, 250), 1.3f);
    l2.SetDashStyle(DashStyleDash);
    g.DrawLine(&l2, lx, ly + 7, lx + 22, ly + 7);
    drawText(g, c.f->micro, kDim, L"neutral 1.00\u00D7", RectF(lx + 28, ly, 110, 14),
             StringAlignmentNear, StringAlignmentCenter);
    if (s.cal.hasData()) {
        lx += 130;
        Pen l3(Color(200, 79, 216, 196), 1.4f);
        l3.SetDashStyle(DashStyleDot);
        g.DrawLine(&l3, lx, ly + 7, lx + 22, ly + 7);
        drawText(g, c.f->micro, kDim, L"measured bias", RectF(lx + 28, ly, 120, 14),
                 StringAlignmentNear, StringAlignmentCenter);
    }
}

// ---------------------------------------------------------------------------
// calibration task view
// ---------------------------------------------------------------------------
void drawCalibration(Ctx& c, RectF panel, AppState& s) {
    Graphics& g = *c.g;

    RectF inner(panel.X + 18, panel.Y + 46, panel.Width - 36, panel.Height - 64);
    REAL cx = inner.X + inner.Width / 2;
    REAL cy = inner.Y + inner.Height / 2;
    REAL R = std::min(inner.Width, inner.Height) / 2 - 34;

    // grid
    Pen grid(Color(255, 24, 27, 33), 1);
    for (REAL x = inner.X; x < inner.X + inner.Width; x += 36)
        g.DrawLine(&grid, x, inner.Y, x, inner.Y + inner.Height);
    for (REAL y = inner.Y; y < inner.Y + inner.Height; y += 36)
        g.DrawLine(&grid, inner.X, y, inner.X + inner.Width, y);

    Pen cross(Color(255, 40, 45, 54), 1);
    g.DrawLine(&cross, cx - R - 10, cy, cx + R + 10, cy);
    g.DrawLine(&cross, cx, cy - R - 10, cx, cy + R + 10);

    double scale = R / s.task.radius;

    // target
    double ta = s.task.target_angle * 3.14159265358979323846 / 180.0;
    REAL tx = cx + (REAL)(std::sin(ta) * R);
    REAL ty = cy - (REAL)(std::cos(ta) * R);

    Pen tglow(Color(36, 79, 216, 196), 12);
    g.DrawEllipse(&tglow, RectF(tx - 22, ty - 22, 44, 44));
    Pen tpen(kCyan, 2.0f);
    g.DrawEllipse(&tpen, RectF(tx - 18, ty - 18, 36, 36));
    SolidBrush tdot(kCyan);
    g.FillEllipse(&tdot, RectF(tx - 4, ty - 4, 8, 8));

    // cursor
    REAL mx = cx + (REAL)(s.task.cursor.x * scale);
    REAL my = cy + (REAL)(s.task.cursor.y * scale);
    REAL dx = mx - cx, dy = my - cy;
    REAL dl = std::sqrt(dx * dx + dy * dy);
    if (dl > R) { mx = cx + dx / dl * R; my = cy + dy / dl * R; }
    Pen cpen(Color(220, 231, 234, 239), 1.4f);
    g.DrawLine(&cpen, PointF(mx - 8, my), PointF(mx + 8, my));
    g.DrawLine(&cpen, PointF(mx, my - 8), PointF(mx, my + 8));

    // HUD
    drawText(g, c.f->micro, kFaint, L"flick toward the ring, then stop \u00B7 move count is sampled on settle",
             RectF(panel.X + 20, panel.Y + panel.Height - 48, panel.Width - 40, 16),
             StringAlignmentNear, StringAlignmentCenter);
    drawText(g, c.f->mono, kDim,
             fmt(L"session %d/%d   target %d/%d   samples %d", s.task.session, s.task.sessions,
                 s.task.index + 1, s.task.per_session, s.cal.totalSamples()),
             RectF(panel.X + 20, panel.Y + panel.Height - 30, panel.Width - 40, 16),
             StringAlignmentNear, StringAlignmentCenter);
}

// ---------------------------------------------------------------------------
// right panel
// ---------------------------------------------------------------------------
void drawRightPanel(Ctx& c, RectF panel, AppState& s) {
    Graphics& g = *c.g;
    Profile& p = s.cfg.profile;

    GraphicsState gs = g.Save();
    g.SetClip(panel);

    double scroll = s.ui.scroll;
    REAL y = panel.Y + 4 - (REAL)scroll;
    const REAL pad = 12;
    REAL w = panel.Width - pad * 2;

    auto nextCard = [&](REAL h) {
        RectF r(panel.X + pad, y, w, h);
        y += h + 10;
        return r;
    };

    // ---------------- engine card ----------------
    {
        RectF r = nextCard(132);
        RectF in = card(c, r);
        cardTitle(c, in, L"ENGINE", s.engine.backend() == Backend::Interception ? std::wstring(L"driver") : std::wstring(L"read-only"));

        bool filtering = s.engine.backend() == Backend::Interception;
        SolidBrush dot(filtering ? kGreen : Color(255, 240, 176, 64));
        g.FillEllipse(&dot, RectF(in.X, in.Y + 22, 8, 8));
        drawText(g, c.f->label, kText, s.engine.status(), RectF(in.X + 14, in.Y + 16, in.Width - 14, 18),
                 StringAlignmentNear, StringAlignmentCenter);

        int devs = filtering ? popcount((unsigned)s.engine.live().device_mask.load())
                             : (int)s.engine.deviceNames().size();
        std::wstring line = fmt(L"%.0f dpi \u00B7 %d Hz \u00B7 output %.0f \u00B7 %d device%s",
                                s.cfg.device.dpi, s.cfg.device.poll_rate, p.output_dpi, devs,
                                devs == 1 ? L"" : L"s");
        drawText(g, c.f->micro, kDim, line, RectF(in.X, in.Y + 38, in.Width, 14), StringAlignmentNear,
                 StringAlignmentCenter);

        bool en = s.cfg.device.enabled;
        if (toggle(c, 101, RectF(in.X, in.Y + 56, in.Width, 24), L"Filter mouse input", en)) {
            s.cfg.device.enabled = en;
            s.engine.setEnabled(en);
            s.dirty = true;
        }
        drawText(g, c.f->micro, kFaint, L"F8 toggle  \u00B7  F9 hide  \u00B7  F10 reload",
                 RectF(in.X, in.Y + 84, in.Width, 14), StringAlignmentNear, StringAlignmentCenter);
    }

    // ---------------- calibration card ----------------
    {
        RectF r = nextCard(154);
        RectF in = card(c, r);
        cardTitle(c, in, L"CALIBRATION", fmt(L"%d samples", s.cal.totalSamples()));

        double vBias = 0.5 * (s.cal.biasAt(0) + s.cal.biasAt(180));
        double hBias = 0.5 * (s.cal.biasAt(90) + s.cal.biasAt(270));
        std::wstring line;
        if (s.cal.hasData()) {
            line = fmt(L"vertical %+.0f%%   \u00B7   horizontal %+.0f%%", (vBias - 1.0) * 100.0,
                       (hBias - 1.0) * 100.0);
        } else {
            line = L"no data \u2014 run the flick task";
        }
        drawText(g, c.f->label, s.cal.hasData() ? kText : kDim, line,
                 RectF(in.X, in.Y + 20, in.Width, 18), StringAlignmentNear, StringAlignmentCenter);

        // progress
        RectF bar(in.X, in.Y + 46, in.Width, 4);
        fillRound(g, bar, 2, kTrack);
        double prog = std::min(1.0, (double)s.cal.totalSamples() / 36.0);
        if (prog > 0) fillRound(g, RectF(bar.X, bar.Y, (REAL)(bar.Width * prog), bar.Height), 2, kCyan);

        drawText(g, c.f->micro, kFaint,
                 s.task.active ? L"aim at the ring, stop, repeat"
                               : L"3 sessions \u00D7 12 targets, raw input only",
                 RectF(in.X, in.Y + 56, in.Width, 14), StringAlignmentNear, StringAlignmentCenter);

        if (s.task.active) {
            if (button(c, 201, RectF(in.X, in.Y + 78, 110, 26), L"Stop")) {
                s.task.stop();
                s.engine.setBypass(false);
                ClipCursor(nullptr);
                s.toastMsg(L"Calibration stopped");
            }
        } else {
            if (button(c, 202, RectF(in.X, in.Y + 78, 110, 26), L"Start", true)) {
                s.task.start();
                s.cal.begin();
                s.engine.setBypass(true);
                s.toastMsg(L"Calibration started \u2014 flick to each ring");
            }
        }
        bool canApply = s.cal.hasData() && !s.task.active;
        if (button(c, 203, RectF(in.X + 120, in.Y + 78, 150, 26), L"Apply bias to field", false, canApply)) {
            dirEnsure(p);
            for (int i = 0; i < p.dir_count; i++) {
                double a = (double)i * 360.0 / p.dir_count;
                double b = s.cal.biasAt(a);
                if (b > 0.01) p.dir_gain[(size_t)i] = std::max(0.3, std::min(3.0, p.dir_gain[(size_t)i] / b));
            }
            s.dirty = true;
            s.toastMsg(L"Bias applied \u2014 overshoot directions softened");
        }
        if (button(c, 204, RectF(in.X + 278, in.Y + 78, 74, 26), L"Clear", false, s.cal.hasData())) {
            s.cal.reset();
            s.toastMsg(L"Calibration data cleared");
        }
    }

    // ---------------- field card ----------------
    {
        RectF r = nextCard(196);
        RectF in = card(c, r);
        cardTitle(c, in, L"DIRECTIONAL FIELD", fmt(L"%d nodes", p.dir_count));

        static const wchar_t* nodeItems[] = { L"8", L"16", L"32", L"64" };
        static const int nodeVals[] = { 8, 16, 32, 64 };
        int nodeIdx = 1;
        for (int i = 0; i < 4; i++) if (nodeVals[i] == p.dir_count) nodeIdx = i;
        if (selector(c, 301, RectF(in.X, in.Y + 20, in.Width, 26), L"Nodes", nodeItems, 4, nodeIdx)) {
            p.dir_count = nodeVals[nodeIdx];
            dirEnsure(p);
            s.dirty = true;
        }

        static const wchar_t* interpItems[] = { L"linear", L"smooth", L"curved" };
        int interp = std::max(0, std::min(2, p.dir_interp));
        if (selector(c, 302, RectF(in.X, in.Y + 52, in.Width, 26), L"Interpolation", interpItems, 3, interp)) {
            p.dir_interp = interp;
            s.dirty = true;
        }

        double floorV = p.dir_floor;
        if (slider(c, 303, RectF(in.X, in.Y + 84, in.Width, 34), L"Gain floor", floorV, 0.02, 1.0, false,
                   fmt(L"%.2f\u00D7", floorV))) {
            p.dir_floor = floorV;
            s.dirty = true;
        }

        double mn = 1e9, mx = -1e9;
        for (double v : p.dir_gain) { mn = std::min(mn, v); mx = std::max(mx, v); }
        drawText(g, c.f->micro, kDim, fmt(L"range %.2f\u00D7 \u2013 %.2f\u00D7", mn, mx),
                 RectF(in.X, in.Y + 124, in.Width, 14), StringAlignmentNear, StringAlignmentCenter);

        if (button(c, 304, RectF(in.X, in.Y + 142, 110, 26), L"Reset 1.00\u00D7")) {
            for (double& v : p.dir_gain) v = 1.0;
            s.dirty = true;
            s.toastMsg(L"Field reset");
        }
        if (button(c, 305, RectF(in.X + 120, in.Y + 142, 130, 26), L"Load example")) {
            dirEnsure(p);
            for (int i = 0; i < p.dir_count; i++) {
                double a = (double)i * 360.0 / p.dir_count;
                // a mild vertical preference, the shape from the reference shot
                p.dir_gain[(size_t)i] = 0.9 + 0.35 * std::pow(std::fabs(std::cos(a * 3.14159265 / 180.0)), 2.0)
                                              + 0.12 * std::sin(a * 3.14159265 / 90.0);
                p.dir_gain[(size_t)i] = std::max(0.4, std::min(1.8, p.dir_gain[(size_t)i]));
            }
            s.dirty = true;
            s.toastMsg(L"Example field loaded");
        }
    }

    // ---------------- acceleration card ----------------
    {
        RectF r = nextCard(300);
        RectF in = card(c, r);
        cardTitle(c, in, L"ACCELERATION", widen(modeName(p.accel_x.mode)));

        static const wchar_t* modeItems[] = { L"classic", L"jump", L"natural", L"synchronous", L"power", L"lut", L"none" };
        int mode = (int)p.accel_x.mode;
        if (selector(c, 401, RectF(in.X, in.Y + 20, in.Width, 26), L"Mode", modeItems, 7, mode)) {
            p.accel_x.mode = (AccelMode)mode;
            p.accel_y.mode = (AccelMode)mode;
            s.dirty = true;
        }

        bool gainCurve = p.accel_x.gain;
        if (toggle(c, 402, RectF(in.X, in.Y + 52, in.Width, 24), L"Gain curve (off = velocity)", gainCurve)) {
            p.accel_x.gain = gainCurve;
            p.accel_y.gain = gainCurve;
            s.dirty = true;
        }

        double acc = p.accel_x.acceleration;
        if (slider(c, 403, RectF(in.X, in.Y + 82, in.Width, 34), L"Acceleration", acc, 0.0001, 0.05, true,
                   fmt(L"%.4f", acc))) {
            p.accel_x.acceleration = acc;
            p.accel_y.acceleration = acc;
            s.dirty = true;
        }

        double cap = p.accel_x.cap.y;
        if (slider(c, 404, RectF(in.X, in.Y + 118, in.Width, 34), L"Gain cap", cap, 1.01, 5.0, false,
                   fmt(L"%.2f\u00D7", cap))) {
            p.accel_x.cap.y = cap;
            p.accel_y.cap.y = cap;
            s.dirty = true;
        }

        static const wchar_t* capItems[] = { L"in/out", L"input", L"output" };   // order must match CapMode { IO, In, Out }
        static_assert((int)CapMode::IO == 0 && (int)CapMode::In == 1 && (int)CapMode::Out == 2,
                      "capItems order must track the CapMode enum");
        int capMode = (int)p.accel_x.cap_mode;
        if (selector(c, 405, RectF(in.X, in.Y + 158, in.Width, 26), L"Cap mode", capItems, 3, capMode)) {
            p.accel_x.cap_mode = (CapMode)capMode;
            p.accel_y.cap_mode = (CapMode)capMode;
            s.dirty = true;
        }

        double off = p.accel_x.input_offset;
        if (slider(c, 406, RectF(in.X, in.Y + 190, in.Width, 34), L"Input offset", off, 0.0, 40.0, false,
                   fmt(L"%.1f", off))) {
            p.accel_x.input_offset = off;
            p.accel_y.input_offset = off;
            s.dirty = true;
        }

        double sm = p.accel_x.smooth;
        if (slider(c, 407, RectF(in.X, in.Y + 226, in.Width, 34), L"Smooth", sm, 0.0, 1.0, false,
                   fmt(L"%.2f", sm))) {
            p.accel_x.smooth = sm;
            p.accel_y.smooth = sm;
            s.dirty = true;
        }
    }

    // ---------------- output card ----------------
    {
        RectF r = nextCard(286);
        RectF in = card(c, r);
        cardTitle(c, in, L"OUTPUT", std::wstring());

        double dpi = s.cfg.device.dpi;
        if (slider(c, 501, RectF(in.X, in.Y + 20, in.Width, 34), L"Mouse DPI", dpi, 400, 3200, false,
                   fmt(L"%.0f", dpi), 100)) {
            s.cfg.device.dpi = dpi;
            s.dirty = true;
        }

        double outDpi = p.output_dpi;
        if (slider(c, 502, RectF(in.X, in.Y + 56, in.Width, 34), L"Output DPI", outDpi, 400, 3200, false,
                   fmt(L"%.0f", outDpi), 10)) {
            p.output_dpi = outDpi;
            s.dirty = true;
        }

        static const wchar_t* pollItems[] = { L"125", L"250", L"500", L"1000", L"2000", L"4000", L"8000" };
        static const int pollVals[] = { 125, 250, 500, 1000, 2000, 4000, 8000 };
        int pollIdx = 3;
        for (int i = 0; i < 7; i++) if (pollVals[i] == s.cfg.device.poll_rate) pollIdx = i;
        if (selector(c, 503, RectF(in.X, in.Y + 94, in.Width, 26), L"Polling Hz", pollItems, 7, pollIdx)) {
            s.cfg.device.poll_rate = pollVals[pollIdx];
            s.dirty = true;
        }

        bool lock = s.cfg.device.poll_lock;
        if (toggle(c, 504, RectF(in.X, in.Y + 126, in.Width, 24), L"Lock packet interval", lock)) {
            s.cfg.device.poll_lock = lock;
            s.dirty = true;
        }

        double rot = p.degrees_rotation;
        if (slider(c, 505, RectF(in.X, in.Y + 156, in.Width, 34), L"Rotation", rot, -180, 180, false,
                   fmt(L"%.0f\u00B0", rot), 1)) {
            p.degrees_rotation = rot;
            s.dirty = true;
        }

        double snap = p.degrees_snap;
        if (slider(c, 506, RectF(in.X, in.Y + 192, in.Width, 34), L"Angle snap", snap, 0, 45, false,
                   fmt(L"%.0f\u00B0", snap), 1)) {
            p.degrees_snap = snap;
            s.dirty = true;
        }

        double hl = p.speed.input_halflife;
        if (slider(c, 507, RectF(in.X, in.Y + 228, in.Width, 34), L"Input smoothing", hl, 0, 20, false,
                   fmt(L"%.1f ms", hl), 0.5)) {
            p.speed.input_halflife = hl;
            s.dirty = true;
        }
    }

    REAL contentBottom = y + (REAL)scroll;
    s.ui.scroll_max = std::max(0.0, (double)(contentBottom - (panel.Y + panel.Height)));

    if (s.ui.scroll_max > 0 && hovered(c, panel) && c.io->wheel != 0) {
        s.ui.scroll -= c.io->wheel * 48.0;
        s.ui.scroll = std::max(0.0, std::min(s.ui.scroll_max, s.ui.scroll));
    }

    g.Restore(gs);

    // scrollbar
    if (s.ui.scroll_max > 0.5) {
        REAL trackH = panel.Height - 8;
        REAL frac = (REAL)(panel.Height / (panel.Height + s.ui.scroll_max));
        REAL thumbH = std::max(30.0f, trackH * frac);
        REAL t = (REAL)(s.ui.scroll / s.ui.scroll_max);
        RectF thumb(panel.X + panel.Width - 4, panel.Y + 4 + (trackH - thumbH) * t, 3, thumbH);
        fillRound(g, thumb, 1.5f, Color(160, 80, 88, 100));
    }
}

// ---------------------------------------------------------------------------
// header + footer
// ---------------------------------------------------------------------------
void drawHeader(Ctx& c, int w, AppState& s) {
    Graphics& g = *c.g;
    drawText(g, c.f->h1, kText, L"MRD-ACCEL", RectF(20, 12, 200, 26), StringAlignmentNear,
             StringAlignmentCenter);
    drawText(g, c.f->micro, kFaint, L"directional sensitivity engine", RectF(21, 34, 240, 14),
             StringAlignmentNear, StringAlignmentCenter);

    bool filtering = s.engine.backend() == Backend::Interception;
    std::wstring pill = filtering ? L"FILTERING" : L"PREVIEW";
    REAL pw = measure(g, c.f->micro, pill) + 34;
    RectF pr((REAL)w - pw - 20, 16, pw, 22);
    fillRound(g, pr, 11, filtering ? Color(255, 22, 38, 28) : Color(255, 38, 32, 18));
    strokeRound(g, pr, 11, filtering ? Color(255, 44, 74, 50) : Color(255, 74, 58, 26), 1);
    SolidBrush dot(filtering ? kGreen : Color(255, 240, 176, 64));
    g.FillEllipse(&dot, RectF(pr.X + 10, pr.Y + 7, 8, 8));
    drawText(g, c.f->micro, filtering ? kGreen : Color(255, 240, 176, 64), pill,
             RectF(pr.X + 22, pr.Y, pr.Width - 22, pr.Height), StringAlignmentCenter,
             StringAlignmentCenter);
}

void drawFooter(Ctx& c, int w, int h, AppState& s) {
    Graphics& g = *c.g;
    Pen line(Color(255, 28, 31, 38), 1);
    g.DrawLine(&line, PointF(16, (REAL)h - 40), PointF((REAL)w - 16, (REAL)h - 40));

    drawText(g, c.f->label, kDim, widen(s.cfg.profile.name), RectF(20, (REAL)h - 32, 200, 20),
             StringAlignmentNear, StringAlignmentCenter);
    drawText(g, c.f->micro, kFaint, L"settings.json", RectF(20, (REAL)h - 18, 200, 14),
             StringAlignmentNear, StringAlignmentCenter);

    std::wstring live = fmt(L"%.2f\u00D7  \u00B7  %.0f in/s  \u00B7  %.0f\u00B0  \u00B7  %.0f ev/s",
                            s.dir_gain, s.speed, s.angle, s.events_per_sec);
    drawText(g, c.f->mono, kText, live, RectF((REAL)w - 430, (REAL)h - 32, 410, 20),
             StringAlignmentFar, StringAlignmentCenter);

    if (!s.ui.toast.empty() && s.now < s.ui.toast_until) {
        REAL tw = measure(g, c.f->label, s.ui.toast) + 28;
        RectF box(((REAL)w - tw) / 2, (REAL)h - 76, tw, 26);
        fillRound(g, box, 13, Color(245, 28, 32, 39));
        strokeRound(g, box, 13, kBorderHi, 1);
        drawText(g, c.f->label, kText, s.ui.toast, box, StringAlignmentCenter, StringAlignmentCenter);
    }
}

} // namespace

void AppState::toastMsg(const std::wstring& s, double seconds) {
    ui.toast = s;
    ui.toast_until = now + seconds;
}

void renderApp(Graphics& g, int w, int h, AppState& s) {
    Fonts fonts(s.scale);
    UiIO* io = &s.io;
    // mouse coords are physical; layout is logical
    POINT logical{ (LONG)(io->mouse.x / s.scale), (LONG)(io->mouse.y / s.scale) };
    UiIO lio = *io;
    lio.mouse = logical;

    Ctx c;
    c.g = &g;
    c.s = &s;
    c.io = &lio;
    c.f = &fonts;

    s.ui.hot = 0;

    g.Clear(kBg);

    // faint top glow
    {
        LinearGradientBrush glow(Point(0, 0), Point(0, 120), Color(18, 228, 255, 63),
                                 Color(0, 228, 255, 63));
        g.FillRectangle(&glow, RectF(0, 0, (REAL)w, 120));
    }

    REAL margin = 16;
    REAL headerH = 52;
    REAL footerH = 46;
    REAL rightW = std::min(420.0f, w * 0.38f);

    RectF left(margin, headerH, w - rightW - margin * 3, h - headerH - footerH - margin * 0.5f);
    RectF right(w - rightW - margin, headerH, rightW, h - headerH - footerH - margin * 0.5f);

    drawHeader(c, w, s);

    // left panel
    fillRound(g, left, 14, kPanel);
    strokeRound(g, left, 14, kBorder, 1);

    {
        RectF titleRow(left.X + 20, left.Y + 14, left.Width - 40, 20);
        drawText(g, c.f->h2, kText, s.task.active ? L"Calibration" : L"Directional field",
                 RectF(titleRow.X, titleRow.Y, titleRow.Width - 160, 20), StringAlignmentNear,
                 StringAlignmentCenter);
        drawText(g, c.f->micro, kFaint,
                 s.task.active ? fmt(L"%d/%d", s.task.index + 1, s.task.per_session)
                               : fmt(L"%d nodes \u00B7 %.2f\u00D7 avg", s.cfg.profile.dir_count,
                                     [&] {
                                         double sum = 0;
                                         for (double v : s.cfg.profile.dir_gain) sum += v;
                                         return s.cfg.profile.dir_gain.empty()
                                                    ? 1.0
                                                    : sum / (double)s.cfg.profile.dir_gain.size();
                                     }()),
                 RectF(titleRow.X + titleRow.Width - 170, titleRow.Y, 170, 20), StringAlignmentFar,
                 StringAlignmentCenter);
    }

    if (s.task.active) drawCalibration(c, left, s);
    else drawRadar(c, left, s);

    // right panel
    drawRightPanel(c, right, s);

    drawFooter(c, w, h, s);
}

} // namespace da
