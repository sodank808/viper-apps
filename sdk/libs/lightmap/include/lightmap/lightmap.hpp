#pragma once

// lightmap: 2D lighting with shadows over a tile grid, multiplied onto an
// RGB565 frame. Header-only and platform-free (gfx only), so built-in apps,
// ELF apps (set(VIPER_LIBS gfx lightmap)) and the sim's tests share it.
// Shove's lighting is built on it, and Dungeon Delve's.
//
// Everything is measured in cells of the grid, sampled kSub times a cell
// each way: sample (sx, sy) is the point ((sx + 0.5) / kSub, (sy + 0.5) /
// kSub), and samples can be negative (a margin around the grid).
//
// - A Grid says which cells block light: open floor, something that blocks
//   light but stands on lit floor (a crate, a shut door), a wall (its face
//   and top are lit from the floor beside it) or the void (never lit).
// - A light's Transfer is how much of it reaches each sample in a Window
//   around it (falloff times how much of it is seen, 0 to 255), worked out
//   by compute_transfer() only when the light moves or what blocks light
//   changes, then blurred to soften the shadows' staircase edges.
// - A Map is the light over a window of samples: an ambient plus each
//   light's transfer times its color (begin(), add(), finish()). Only lights
//   whose window touches the map need adding.
// - apply() multiplies a frame by one or two maps, read bilinearly and
//   dithered, so the light is smooth whatever the map's resolution.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include "gfx/rect.hpp"
#include "gfx/surface.hpp"

namespace lightmap {

inline constexpr int kSub = 4;   // samples per cell, each way
inline constexpr int kOne = 256; // a map sample's 1.0 (as bright as drawn)

// What a cell does to light
enum Cell : uint8_t {
    kOpen = 0,   // floor
    kBlocks = 1, // blocks light, but the floor under it is lit (a crate)
    kWall = 2,   // blocks light; its face and top are lit from the floor beside it
    kVoid = 3,   // blocks light and is never lit (outside the map)
};

// The cells, row by row; outside it is void. The caller owns the array.
struct Grid {
    const uint8_t *cells = nullptr;
    int w = 0, h = 0;

    uint8_t at(int x, int y) const {
        if (x < 0 || y < 0 || x >= w || y >= h)
            return kVoid;
        return cells[size_t(y) * w + x];
    }
    bool blocks(int x, int y) const { return at(x, y) != kOpen; }
    bool solid(int x, int y) const { return at(x, y) >= kWall; }
};

enum class Falloff : uint8_t {
    Soft,   // an inverse square, softened up close, reaching 0 at the radius
    Linear, // 1 at the light to 0 at the radius (Godot's default light texture)
};

// A light, in cells
struct Light {
    float x = 0.f, y = 0.f;
    float height = 0.5f;             // above the floor, in cells: softens the light right under it
    float radius = 5.f;              // where it fades to nothing, in cells
    float r = 1.f, g = 1.f, b = 1.f; // color times brightness (1 is full)
    Falloff falloff = Falloff::Soft;
    bool flickers = false;
    uint32_t seed = 0; // its flicker's phase
};

inline uint32_t mix_seed(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    return h ^ (h >> 16);
}

// How much of a light gets this far (d in cells, its height included): an
// inverse square softened so it isn't blinding up close, windowed to reach
// exactly 0 at the radius
inline float soft_falloff(float d, float radius) {
    if (d >= radius)
        return 0.f;
    const float w = 1.f - (d * d) / (radius * radius);
    return w * w / (1.f + 0.25f * d * d);
}

inline float falloff(const Light &l, float d) {
    if (l.falloff == Falloff::Linear)
        return d >= l.radius ? 0.f : 1.f - d / l.radius;
    return soft_falloff(d, l.radius);
}

// A torch's brightness now, about 1: three slow waves out of step
inline float flicker(uint32_t seed, uint32_t now_ms) {
    const float t = float(now_ms);
    const float a = float(seed & 0x3ff) * 0.0061f, b = float((seed >> 10) & 0x3ff) * 0.0061f,
                c = float((seed >> 20) & 0x3ff) * 0.0061f;
    return 1.f + 0.07f * std::sin(t * 0.0093f + a) + 0.05f * std::sin(t * 0.0231f + b) +
           0.03f * std::sin(t * 0.0517f + c);
}

// Whether a straight line from p to q passes no cell that blocks light,
// besides the ones it starts and ends in (a grid walk, Amanatides & Woo)
inline bool clear_line(const Grid &g, float px, float py, float qx, float qy) {
    constexpr float kFar = std::numeric_limits<float>::infinity();
    int x = int(std::floor(px)), y = int(std::floor(py));
    const int ex = int(std::floor(qx)), ey = int(std::floor(qy));
    const float dx = qx - px, dy = qy - py;
    const int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1;
    const float adx = std::fabs(dx), ady = std::fabs(dy);
    float tx = adx > 1e-6f ? (sx > 0 ? x + 1 - px : px - x) / adx : kFar;
    float ty = ady > 1e-6f ? (sy > 0 ? y + 1 - py : py - y) / ady : kFar;
    const float stx = adx > 1e-6f ? 1.f / adx : kFar, sty = ady > 1e-6f ? 1.f / ady : kFar;
    for (int n = std::abs(ex - x) + std::abs(ey - y); n > 0; n--) {
        if (tx < ty) {
            x += sx;
            tx += stx;
        } else {
            y += sy;
            ty += sty;
        }
        if (x == ex && y == ey)
            return true;
        if (g.blocks(x, y))
            return false;
    }
    return true;
}

enum class Shadows : uint8_t {
    None, // nothing blocks light
    Hard, // one ray to the light's center
    Soft, // the light is a small flame: rays to either side of it as well
};

// How much of the light a point sees, 0 to 1
inline float visible(const Grid &g, const Light &l, float px, float py, Shadows shadows) {
    if (shadows == Shadows::None)
        return 1.f;
    if (shadows == Shadows::Hard)
        return clear_line(g, px, py, l.x, l.y) ? 1.f : 0.f;
    const float dx = l.x - px, dy = l.y - py;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-4f)
        return 1.f;
    const float nx = -dy / len * 0.22f, ny = dx / len * 0.22f;
    int seen = clear_line(g, px, py, l.x, l.y) ? 2 : 0;
    seen += clear_line(g, px, py, l.x + nx, l.y + ny);
    seen += clear_line(g, px, py, l.x - nx, l.y - ny);
    return seen / 4.f;
}

// How much of a light reaches a point on the floor: falloff with straight
// distance (its height included) times how much of it the point sees
inline float ray_reach(const Grid &g, const Light &l, float px, float py, Shadows shadows) {
    const float dx = px - l.x, dy = py - l.y;
    const float f = falloff(l, std::sqrt(dx * dx + dy * dy + l.height * l.height));
    if (f <= 0.f)
        return 0.f;
    return f * visible(g, l, px, py, shadows);
}

// A rectangle of samples
struct Window {
    int x0 = 0, y0 = 0, w = 0, h = 0;

    int x1() const { return x0 + w; } // one past the last
    int y1() const { return y0 + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    Window intersect(const Window &o) const {
        const int ax = std::max(x0, o.x0), ay = std::max(y0, o.y0);
        const int bx = std::min(x1(), o.x1()), by = std::min(y1(), o.y1());
        return {ax, ay, std::max(0, bx - ax), std::max(0, by - ay)};
    }
    bool operator==(const Window &) const = default;
};

// The samples covering cells [cx, cx + cw) x [cy, cy + ch)
inline Window cells_window(int cx, int cy, int cw, int ch) {
    return {cx * kSub, cy * kSub, cw * kSub, ch * kSub};
}

// How much of a light reaches each sample of its window
struct Transfer {
    Window win;
    std::vector<uint8_t> t; // win.w x win.h

    bool empty() const { return t.empty(); }
    void clear() {
        win = {};
        decltype(t)().swap(t);
    }
    uint8_t at(int sx, int sy) const {
        if (sx < win.x0 || sy < win.y0 || sx >= win.x1() || sy >= win.y1())
            return 0;
        return t[size_t(sy - win.y0) * win.w + (sx - win.x0)];
    }
};

// Where a light can reach, plus the blur's two samples of spread, inside
// `bounds`
inline Window reach_window(const Light &l, const Window &bounds) {
    constexpr int kPad = 2;
    const int x0 = int(std::floor((l.x - l.radius) * kSub)) - kPad;
    const int x1 = int(std::floor((l.x + l.radius) * kSub)) + 1 + kPad;
    const int y0 = int(std::floor((l.y - l.radius) * kSub)) - kPad;
    const int y1 = int(std::floor((l.y + l.radius) * kSub)) + 1 + kPad;
    return Window{x0, y0, x1 - x0 + 1, y1 - y0 + 1}.intersect(bounds);
}

// Two passes of a [1 2 1] filter each way: about a third of a cell of
// gaussian, which rounds the shadows' staircase edges off. The window's
// edges are clamped, so a window padded as reach_window() pads it blurs as
// if the samples around it were there (and dark).
inline void blur(Transfer &tr) {
    const int w = tr.win.w, h = tr.win.h;
    if (w <= 0 || h <= 0)
        return;
    std::vector<uint8_t> tmp(tr.t.size());
    std::vector<uint8_t> &t = tr.t;
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++) {
            const uint8_t *r = &t[size_t(y) * w];
            uint8_t *o = &tmp[size_t(y) * w];
            for (int x = 0; x < w; x++) {
                const int a = r[std::max(0, x - 1)], b = r[x], c = r[std::min(w - 1, x + 1)];
                o[x] = uint8_t((a + 2 * b + c + 2) >> 2);
            }
        }
        for (int y = 0; y < h; y++) {
            const uint8_t *a = &tmp[size_t(std::max(0, y - 1)) * w];
            const uint8_t *b = &tmp[size_t(y) * w];
            const uint8_t *c = &tmp[size_t(std::min(h - 1, y + 1)) * w];
            uint8_t *o = &t[size_t(y) * w];
            for (int x = 0; x < w; x++)
                o[x] = uint8_t((a[x] + 2 * b[x] + c[x] + 2) >> 2);
        }
    }
}

// Works out a light's transfer over its reach_window() inside `bounds`.
// `reach(px, py)` is how much of it gets to a point on the floor (in cells),
// 0 to 1: ray_reach() for rays and shadows, or the caller's own. A wall
// shows its face in the front (lower) half of its cell when there's floor in
// front of it and its top elsewhere: the face is lit as the floor in front
// of it, the top as the brightest floor beside it, a little dimmer.
template <class Reach>
void compute_transfer(const Grid &g, const Light &l, const Window &bounds, bool soften, Reach reach,
                      Transfer &out) {
    out.win = reach_window(l, bounds);
    out.t.assign(size_t(std::max(0, out.win.w)) * std::max(0, out.win.h), 0);
    if (out.win.empty())
        return;
    const float inv = 1.f / kSub;
    // Only the samples it can reach (the window less the blur's padding)
    const int rx0 = std::max(out.win.x0, int(std::floor((l.x - l.radius) * kSub)));
    const int rx1 = std::min(out.win.x1(), int(std::floor((l.x + l.radius) * kSub)) + 2);
    const int ry0 = std::max(out.win.y0, int(std::floor((l.y - l.radius) * kSub)));
    const int ry1 = std::min(out.win.y1(), int(std::floor((l.y + l.radius) * kSub)) + 2);
    for (int sy = ry0; sy < ry1; sy++) {
        const float py = (sy + 0.5f) * inv;
        const int cy = int(std::floor(py));
        uint8_t *row = &out.t[size_t(sy - out.win.y0) * out.win.w];
        for (int sx = rx0; sx < rx1; sx++) {
            const float px = (sx + 0.5f) * inv;
            const int cx = int(std::floor(px));
            float v = 0.f;
            const uint8_t c = g.at(cx, cy);
            if (c < kWall) {
                v = reach(px, py);
            } else if (c == kWall) {
                const float fy = py - cy;
                if (fy >= 0.5f && !g.solid(cx, cy + 1)) {
                    v = reach(px, cy + 1.02f);
                } else {
                    if (!g.solid(cx - 1, cy))
                        v = std::max(v, reach(cx - 0.02f, py));
                    if (!g.solid(cx + 1, cy))
                        v = std::max(v, reach(cx + 1.02f, py));
                    if (!g.solid(cx, cy - 1))
                        v = std::max(v, reach(px, cy - 0.02f));
                    if (!g.solid(cx, cy + 1))
                        v = std::max(v, reach(px, cy + 1.02f));
                    v *= 0.8f; // a top faces up, away from a light on a wall
                }
            }
            row[sx - out.win.x0] = uint8_t(std::clamp(v * 255.f + 0.5f, 0.f, 255.f));
        }
    }
    if (soften)
        blur(out);
}

// compute_transfer() with ray_reach()
inline void compute_transfer(const Grid &g, const Light &l, const Window &bounds, Shadows shadows,
                             bool soften, Transfer &out) {
    compute_transfer(
        g, l, bounds, soften, [&](float px, float py) { return ray_reach(g, l, px, py, shadows); },
        out);
}

// The light over a window of samples: (r, g, b) a sample, kOne is 1.0
class Map {
  public:
    // Starts a frame's light: the ambient everywhere in `win`. Samples are
    // capped at `cap` (kOne units) by finish().
    void begin(const Window &win, float ar, float ag, float ab, int cap = 2 * kOne) {
        win_ = win;
        cap_ = cap;
        const int mw = std::max(0, win.w), mh = std::max(0, win.h);
        const size_t n = size_t(mw) * mh;
        acc_.resize(n * 3);
        rgb_.resize(n * 3);
        amb_[0] = int32_t(ar * kOne * 255);
        amb_[1] = int32_t(ag * kOne * 255);
        amb_[2] = int32_t(ab * kOne * 255);
        // The ambient is filled in only where a light lands, a span of
        // columns a row (touched_); finish() writes it everywhere else
        touched_.resize(size_t(mh) * 2);
        for (int y = 0; y < mh; y++) {
            touched_[size_t(y) * 2] = int16_t(mw);
            touched_[size_t(y) * 2 + 1] = -1;
        }
    }
    // Adds a light: its transfer times its color now (flicker and all)
    void add(const Transfer &tr, float r, float g, float b) {
        const Window w = tr.win.intersect(win_);
        if (w.empty() || tr.empty())
            return;
        // Per 0-255 of transfer, in kOne units
        const int32_t cr = int32_t(r * kOne), cg = int32_t(g * kOne), cb = int32_t(b * kOne);
        const int cx0 = w.x0 - win_.x0, cx1 = w.x1() - 1 - win_.x0;
        for (int sy = w.y0; sy < w.y1(); sy++) {
            const int ry = sy - win_.y0;
            int32_t *row = &acc_[size_t(ry) * win_.w * 3];
            int16_t &lo = touched_[size_t(ry) * 2], &hi = touched_[size_t(ry) * 2 + 1];
            // Ambient into the columns this light reaches that aren't yet,
            // keeping the row's span one piece
            auto fill = [&](int from, int to) {
                for (int x = from; x <= to; x++) {
                    row[x * 3] = amb_[0];
                    row[x * 3 + 1] = amb_[1];
                    row[x * 3 + 2] = amb_[2];
                }
            };
            if (lo > hi) {
                fill(cx0, cx1);
                lo = int16_t(cx0);
                hi = int16_t(cx1);
            } else {
                if (cx0 < lo) {
                    fill(cx0, lo - 1);
                    lo = int16_t(cx0);
                }
                if (cx1 > hi) {
                    fill(hi + 1, cx1);
                    hi = int16_t(cx1);
                }
            }
            const uint8_t *t = &tr.t[size_t(sy - tr.win.y0) * tr.win.w + (w.x0 - tr.win.x0)];
            int32_t *a = &row[cx0 * 3];
            for (int i = 0; i < w.w; i++, a += 3) {
                const int32_t v = t[i];
                if (!v)
                    continue;
                a[0] += cr * v;
                a[1] += cg * v;
                a[2] += cb * v;
            }
        }
    }
    void finish() {
        const int mw = std::max(0, win_.w), mh = std::max(0, win_.h);
        uint16_t amb[3];
        for (int c = 0; c < 3; c++)
            amb[c] = uint16_t(std::min<int32_t>(cap_, amb_[c] / 255));
        const bool amb_one = amb[0] == kOne && amb[1] == kOne && amb[2] == kOne;
        lit_.resize(size_t(mh) * 2);
        for (int y = 0; y < mh; y++) {
            uint16_t *out = &rgb_[size_t(y) * mw * 3];
            const int32_t *in = &acc_[size_t(y) * mw * 3];
            const int lo = touched_[size_t(y) * 2], hi = touched_[size_t(y) * 2 + 1];
            for (int x = 0; x < mw; x++) {
                if (x == lo) {
                    for (; x <= hi; x++)
                        for (int c = 0; c < 3; c++)
                            out[x * 3 + c] = uint16_t(std::min<int32_t>(cap_, in[x * 3 + c] / 255));
                    x--;
                    continue;
                }
                out[x * 3] = amb[0];
                out[x * 3 + 1] = amb[1];
                out[x * 3 + 2] = amb[2];
            }
            // Each row's columns that aren't exactly 1, for apply() to skip
            // the rest (a pixel between samples of 1 stays as it is). Where
            // the ambient isn't 1, the whole row
            int first = 0, last = mw - 1;
            if (amb_one) {
                first = mw;
                last = -1;
                for (int x = lo; x <= hi; x++) {
                    const uint16_t *p = out + x * 3;
                    if (p[0] != kOne || p[1] != kOne || p[2] != kOne) {
                        first = std::min(first, x);
                        last = x;
                    }
                }
            }
            lit_[size_t(y) * 2] = int16_t(first);
            lit_[size_t(y) * 2 + 1] = int16_t(last);
        }
    }
    // The first and last columns of map row `y` that aren't exactly 1
    // (first > last when there are none)
    int lit_first(int y) const { return lit_[size_t(y) * 2]; }
    int lit_last(int y) const { return lit_[size_t(y) * 2 + 1]; }

    const Window &window() const { return win_; }
    int width() const { return win_.w; }
    int height() const { return win_.h; }
    const uint16_t *rgb() const { return rgb_.data(); }
    bool empty() const { return win_.empty() || rgb_.empty(); }

    // The light at a point (in cells), read as apply() reads it
    void light_at(float x, float y, int &r, int &g, int &b) const {
        if (empty()) {
            r = g = b = kOne;
            return;
        }
        const int mw = win_.w, mh = win_.h;
        const float u = std::clamp(x * kSub - float(win_.x0) - 0.5f, 0.f, float(mw - 1));
        const float v = std::clamp(y * kSub - float(win_.y0) - 0.5f, 0.f, float(mh - 1));
        const int u0 = int(u), v0 = int(v);
        const int u1 = std::min(mw - 1, u0 + 1), v1 = std::min(mh - 1, v0 + 1);
        const float fu = u - u0, fv = v - v0;
        int out[3];
        for (int c = 0; c < 3; c++) {
            auto at = [&](int uu, int vv) { return float(rgb_[(size_t(vv) * mw + uu) * 3 + c]); };
            const float top = at(u0, v0) + (at(u1, v0) - at(u0, v0)) * fu;
            const float bot = at(u0, v1) + (at(u1, v1) - at(u0, v1)) * fu;
            out[c] = int(top + (bot - top) * fv + 0.5f);
        }
        r = out[0];
        g = out[1];
        b = out[2];
    }

    // apply()'s room for one row of the map, read between two rows
    int32_t *row_buffer() const {
        row_.resize(size_t(std::max(0, win_.w)) * 3);
        return row_.data();
    }
    // apply()'s room for where each column starts on screen
    int *col_buffer() const {
        cols_.resize(size_t(std::max(1, win_.w)));
        return cols_.data();
    }

  private:
    std::vector<int16_t> lit_;     // first and last lit column of each row
    std::vector<int16_t> touched_; // first and last column a light reached, each row
    int32_t amb_[3] = {};
    Window win_;
    int cap_ = 2 * kOne;
    std::vector<int32_t> acc_;
    std::vector<uint16_t> rgb_;
    mutable std::vector<int32_t> row_;
    mutable std::vector<int> cols_;
};

// Where a map is on the frame: cell (0, 0)'s top left at (ox, oy), cells
// cell_w x cell_h pixels, the floor drawn `rise` pixels below where its
// cells are (Shove's walls stand up out of the floor)
struct Placement {
    const Map *map = nullptr;
    int ox = 0, oy = 0;
    int cell_w = 16, cell_h = 16;
    int rise = 0;
};

// Multiplies every pixel of `area` (inside the surface's clip) by the light
// there: the brightest of `maps` (up to two). Ordered dithering keeps
// RGB565's few dark levels from banding.
inline void apply(gfx::Surface &s, gfx::Rect area, std::span<const Placement> maps,
                  bool dither = true) {
    static constexpr int kMaxMaps = 2;
    static constexpr int32_t kIdentity = int32_t(kOne) << 16;   // light of 1, 16.16
    static constexpr int32_t kIdentityRow = int32_t(kOne) << 8; // in a row buffer, x256
    static constexpr uint8_t kBayer[4][4] = {
        {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const gfx::Rect r = area.intersect(s.clip);
    if (r.w <= 0 || r.h <= 0)
        return;
    struct Use {
        const Map *m;
        int oy, cell_h, rise;
        int32_t *row;   // this pixel row's light, per map column (x3), x256
        int64_t u0, du; // the map column at r.x and per pixel, 16.16
    };
    Use use[kMaxMaps];
    int count = 0;
    for (const Placement &p : maps) {
        if (count == kMaxMaps || !p.map || p.map->empty() || p.cell_w <= 0 || p.cell_h <= 0)
            continue;
        Use &u = use[count++];
        u.m = p.map;
        u.oy = p.oy;
        u.cell_h = p.cell_h;
        u.rise = p.rise;
        u.row = p.map->row_buffer();
        // map column = (px - ox) / cell * sub - x0 - 0.5
        u.du = (int64_t(kSub) << 16) / p.cell_w;
        u.u0 = (int64_t(r.x - p.ox) * kSub << 16) / p.cell_w - (int64_t(p.map->window().x0) << 16) -
               (1 << 15);
    }
    if (!count)
        return;
    // One pixel times the light (x256), rounded with the dither
    auto shade = [dither](gfx::Pixel *px, const uint8_t *bayer, int x, int lr, int lg, int lb) {
        const int bias = dither ? bayer[x & 3] * 16 + 8 : 128;
        const gfx::Pixel p = px[x];
        const int pr = std::min(31, (((p >> 11) & 0x1f) * lr + bias) >> 8);
        const int pg = std::min(63, (((p >> 5) & 0x3f) * lg + bias) >> 8);
        const int pb = std::min(31, ((p & 0x1f) * lb + bias) >> 8);
        px[x] = gfx::Pixel((pr << 11) | (pg << 5) | pb);
    };
    // With one map, where each map column starts along a row, the same on
    // every row: cols[0] is the first pixel past column 0's left edge (the
    // pixels before it read column 0 flat), cols[c] the first pixel at
    // column c, and from cols[mw - 1] on they read the last column flat
    int *cols = nullptr;
    if (count == 1) {
        const Use &u = use[0];
        const int mw = u.m->width();
        cols = u.m->col_buffer();
        auto clamp_x = [&](int64_t d) { return int(std::clamp<int64_t>(r.x + d, r.x, r.right())); };
        // the first pixel with u > 0, then with u >= c
        cols[0] = clamp_x(u.u0 > 0 ? 0 : (-u.u0) / u.du + 1);
        for (int c = 1; c < mw; c++) {
            const int64_t d = (int64_t(c) << 16) - u.u0;
            cols[c] = std::max(cols[0], clamp_x(d <= 0 ? 0 : (d + u.du - 1) / u.du));
        }
    }
    for (int y = r.y; y < r.bottom(); y++) {
        // With one map, only the columns that aren't 1 (and their
        // neighbours, which reach them) are read: [c_lo, c_hi]
        int c_lo = 0, c_hi = 0;
        for (int k = 0; k < count; k++) {
            Use &u = use[k];
            const Map &m = *u.m;
            const int mw = m.width(), mh = m.height();
            // map row = (py - oy - rise) / cell * sub - y0 - 0.5
            int64_t v = (int64_t(y - u.oy - u.rise) * kSub << 16) / u.cell_h -
                        (int64_t(m.window().y0) << 16) - (1 << 15);
            v = std::clamp<int64_t>(v, 0, int64_t(mh - 1) << 16);
            const int v0 = int(v >> 16), v1 = std::min(mh - 1, v0 + 1);
            const int fv = int((v >> 8) & 0xff);
            c_lo = 0;
            c_hi = mw - 1;
            if (count == 1) {
                c_lo = std::min(m.lit_first(v0), m.lit_first(v1));
                c_hi = std::max(m.lit_last(v0), m.lit_last(v1));
                if (c_lo > c_hi)
                    break; // all 1: the row stays as it is
                c_lo = std::max(0, c_lo - 1);
                c_hi = std::min(mw - 1, c_hi + 1);
            }
            const uint16_t *a = m.rgb() + size_t(v0) * mw * 3;
            const uint16_t *b = m.rgb() + size_t(v1) * mw * 3;
            for (int i = c_lo * 3; i < (c_hi + 1) * 3; i++)
                u.row[i] = a[i] * (256 - fv) + b[i] * fv;
        }
        if (count == 1 && c_lo > c_hi)
            continue;
        gfx::Pixel *px = s.row(y);
        const uint8_t *bayer = kBayer[y & 3];
        if (count == 1) {
            // One map (all but Shove's walk between rooms): along the row
            // the light is a straight line between map columns, so step it
            // a column's pixels at a time. Columns at 1 on both rows are
            // skipped: a pixel between samples of 1 stays as it is.
            const Use &u = use[0];
            const int mw = u.m->width();
            const int *xs = cols;
            auto flat = [&](int c, int x0, int x1) {
                const int32_t lr = u.row[c * 3] << 8, lg = u.row[c * 3 + 1] << 8,
                              lb = u.row[c * 3 + 2] << 8;
                if (lr == kIdentity && lg == kIdentity && lb == kIdentity)
                    return;
                for (int x = x0; x < x1; x++)
                    shade(px, bayer, x, lr >> 16, lg >> 16, lb >> 16);
            };
            if (c_lo == 0)
                flat(0, r.x, xs[0]);
            // Spans need their column and the next: c_hi is the last read
            const int c_end = std::min(c_hi - 1, mw - 2);
            for (int c = c_lo; c <= c_end; c++) {
                const int x0 = xs[c], x1 = xs[c + 1];
                if (x0 >= x1)
                    continue;
                const int32_t *p0 = &u.row[c * 3], *p1 = p0 + 3;
                if (p0[0] == kIdentityRow && p0[1] == kIdentityRow && p0[2] == kIdentityRow &&
                    p1[0] == kIdentityRow && p1[1] == kIdentityRow && p1[2] == kIdentityRow)
                    continue;
                // 16.16 of light at the span's first pixel, stepping by the
                // column's slope a pixel
                const int32_t uf = int32_t(u.u0 + int64_t(u.du) * (x0 - r.x));
                const int fu = (uf >> 8) & 0xff;
                int32_t lr = p0[0] * (256 - fu) + p1[0] * fu;
                int32_t lg = p0[1] * (256 - fu) + p1[1] * fu;
                int32_t lb = p0[2] * (256 - fu) + p1[2] * fu;
                const int32_t dr = int32_t((int64_t(p1[0] - p0[0]) * u.du) >> 8);
                const int32_t dg = int32_t((int64_t(p1[1] - p0[1]) * u.du) >> 8);
                const int32_t db = int32_t((int64_t(p1[2] - p0[2]) * u.du) >> 8);
                for (int x = x0; x < x1; x++) {
                    shade(px, bayer, x, lr >> 16, lg >> 16, lb >> 16);
                    lr += dr;
                    lg += dg;
                    lb += db;
                }
            }
            if (c_hi == mw - 1)
                flat(mw - 1, xs[mw - 1], r.right());
            continue;
        }
        int64_t uu[kMaxMaps];
        for (int k = 0; k < count; k++)
            uu[k] = use[k].u0;
        for (int x = r.x; x < r.right(); x++) {
            int lr = 0, lg = 0, lb = 0;
            for (int k = 0; k < count; k++) {
                const Use &u = use[k];
                const int mw = u.m->width();
                const int64_t c = std::clamp<int64_t>(uu[k], 0, int64_t(mw - 1) << 16);
                uu[k] += u.du;
                const int c0 = int(c >> 16), c1 = std::min(mw - 1, c0 + 1);
                const int fu = int((c >> 8) & 0xff);
                const int32_t *p0 = &u.row[size_t(c0) * 3], *p1 = &u.row[size_t(c1) * 3];
                lr = std::max(lr, int((p0[0] * (256 - fu) + p1[0] * fu) >> 16));
                lg = std::max(lg, int((p0[1] * (256 - fu) + p1[1] * fu) >> 16));
                lb = std::max(lb, int((p0[2] * (256 - fu) + p1[2] * fu) >> 16));
            }
            const int bias = dither ? bayer[x & 3] * 16 + 8 : 128;
            const gfx::Pixel p = px[x];
            const int pr = std::min(31, (((p >> 11) & 0x1f) * lr + bias) >> 8);
            const int pg = std::min(63, (((p >> 5) & 0x3f) * lg + bias) >> 8);
            const int pb = std::min(31, ((p & 0x1f) * lb + bias) >> 8);
            px[x] = gfx::Pixel((pr << 11) | (pg << 5) | pb);
        }
    }
}

} // namespace lightmap
