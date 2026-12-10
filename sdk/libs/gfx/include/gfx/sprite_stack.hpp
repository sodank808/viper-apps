#pragma once

// Sprite stacking: a fake-3D object drawn as a pile of flat slices. Each slice
// is a top-down picture of one layer of voxels; drawing them ground first,
// each turned by the same angle, squashed for the camera's pitch and lifted a
// pixel above the one below, gives a solid object that turns to any angle.
//
//     #include "models/car.hpp"   // written by tools/sprite_stack.py
//     gfx::StackPose pose{.x = 80, .y = 60, .angle = a};
//     gfx::draw_stack(s, models::kCar, pose);
//
// For lighting that stays put while the object turns, an outline and ground
// shadows, draw into a StackCanvas at "art" resolution and present it scaled
// up (StackNormals, StackShades, StackLight, draw_stack_shadow()); the Sprite
// Stack demo (apps/sprite_stack) shows all of it. How to make the models:
// components/gfx/docs/sprite_stacking.md.
//
// Part of gfx's platform-free drawing library; see components/gfx/README.md.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "gfx/surface.hpp"

namespace gfx {

// The part of a slice that has voxels in it: x0 <= x < x1, y0 <= y < y1
// (x0 == x1 for an empty slice)
struct StackBounds {
    uint8_t x0, y0, x1, y1;
};

// A model: `count` slices of w x h palette indices, the ground slice first,
// each row by row. Index 0 is clear. In a slice, +y is the model's front, so
// at angle 0 it faces down the screen, toward the viewer.
struct SpriteStack {
    const char *name = "";
    int w = 0, h = 0, count = 0;
    const uint8_t *voxels = nullptr;     // count * w * h
    const Pixel *palette = nullptr;      // `colors` entries; [0] unused
    int colors = 0;
    const StackBounds *bounds = nullptr; // one a slice, or nullptr for the whole slice

    uint8_t at(int x, int y, int z) const {
        if (x < 0 || y < 0 || z < 0 || x >= w || y >= h || z >= count) {
            return 0;
        }
        return voxels[(z * h + y) * w + x];
    }
};

// Where and how a stack is drawn
struct StackPose {
    float x = 0, y = 0;    // where the middle of the ground slice lands, in surface pixels
    float angle = 0;       // radians, clockwise on screen
    float scale = 1;       // surface pixels a voxel
    float squash = 0.75f;  // the camera's pitch: 1 looks straight down, 0.75 a usual top-down view
    float spacing = 1;     // voxels each slice is lifted above the last: more spreads them apart
    float sway = 0;        // voxels the top slice is pushed right, the rest less (grass in wind)
};

// Which way each voxel faces, worked out from its neighbors (StackNormals)
enum : uint8_t {
    kStackInside = 0, // no empty neighbor nearby, or a thin part with space all round
    kStackWall = 1,   // 1..16: a wall facing (code - 1) sixteenths of a turn from +x, in the slice
    kStackTop = 17,   // nothing above it: seen from above
    kStackCodes = 18,
};

// The facing of every voxel of a model, for StackLight. Work it out once a
// model (it's count * w * h bytes) and keep it with the model.
struct StackNormals {
    std::vector<uint8_t> codes;

    void compute(const SpriteStack &st) {
        codes.assign(static_cast<size_t>(st.count) * st.w * st.h, kStackInside);
        // Empty neighbors up to two voxels away push the normal away from them,
        // nearer ones more: walls come out smooth even on a stepped outline
        float wx[25], wy[25];
        int dxs[25], dys[25], n = 0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                const float w = 1.f / static_cast<float>(dx * dx + dy * dy);
                dxs[n] = dx;
                dys[n] = dy;
                wx[n] = dx * w;
                wy[n] = dy * w;
                n++;
            }
        }
        constexpr float kTau = 6.2831853f;
        uint8_t *out = codes.data();
        for (int z = 0; z < st.count; z++) {
            for (int y = 0; y < st.h; y++) {
                for (int x = 0; x < st.w; x++, out++) {
                    if (!st.at(x, y, z)) {
                        continue;
                    }
                    if (!st.at(x, y, z + 1)) {
                        *out = kStackTop;
                        continue;
                    }
                    float sx = 0, sy = 0;
                    for (int i = 0; i < n; i++) {
                        if (!st.at(x + dxs[i], y + dys[i], z)) {
                            sx += wx[i];
                            sy += wy[i];
                        }
                    }
                    if (sx * sx + sy * sy < 0.04f) {
                        continue;
                    }
                    float a = std::atan2(sy, sx);
                    if (a < 0) {
                        a += kTau;
                    }
                    const int k = static_cast<int>(std::lround(a / kTau * 16)) & 15;
                    *out = static_cast<uint8_t>(kStackWall + k);
                }
            }
        }
    }
};

// A model's palette at kLevels brightnesses, darkest first: shadows cooler,
// highlights warmer. Make it once a model.
struct StackShades {
    static constexpr int kLevels = 16;
    static constexpr float kMin = 0.28f, kMax = 1.3f; // the brightness of the first and last

    std::vector<Pixel> table; // kLevels * 256

    void compute(const SpriteStack &st) {
        table.assign(kLevels * 256, 0);
        for (int l = 0; l < kLevels; l++) {
            const float f = level_brightness(l);
            for (int i = 1; i < st.colors && i < 256; i++) {
                const Rgb c = unpack(st.palette[i]);
                float r = c.r * f, g = c.g * f, b = c.b * f;
                if (f < 1) { // a little toward blue in the dark
                    b += (1 - f) * (0.12f * c.b + 16);
                } else { // and toward yellow in the light
                    r += (f - 1) * 36;
                    g += (f - 1) * 22;
                }
                table[l * 256 + i] = rgb(std::min(255, static_cast<int>(r)),
                                         std::min(255, static_cast<int>(g)),
                                         std::min(255, static_cast<int>(b)));
            }
        }
    }

    static float level_brightness(int l) { return kMin + (kMax - kMin) * l / (kLevels - 1); }
    static int level_of(float brightness) {
        const float t = (brightness - kMin) / (kMax - kMin);
        const int l = static_cast<int>(std::lround(t * (kLevels - 1)));
        return std::clamp(l, 0, kLevels - 1);
    }
    const Pixel *level(int l) const { return table.data() + l * 256; }
};

// A sun: where it is, on the screen's ground (radians clockwise from screen
// right, the way light comes from), and how high (radians above the ground)
struct StackLight {
    float azimuth = -2.2f;  // up and to the left
    float elevation = 1.0f; // about 57 degrees
    float ambient = 0.6f;   // what a wall facing away gets
    float diffuse = 0.6f;   // what the sun adds, facing it

    // How bright each facing is on a stack turned `angle`, as a palette from
    // `shades` for each code
    void palettes(float angle, const StackShades &shades, const Pixel *out[kStackCodes]) const {
        // Not quite physical: tops get some light even from a low sun, and walls
        // the full sun whatever its height, so a model reads at any setting
        const float se = std::sin(elevation);
        out[kStackInside] = shades.level(StackShades::level_of(ambient + diffuse * 0.3f));
        const float top = ambient + diffuse * (0.45f + 0.55f * se);
        out[kStackTop] = shades.level(StackShades::level_of(top));
        for (int k = 0; k < 16; k++) {
            const float facing = k * (6.2831853f / 16) + angle; // on screen
            const float lit = std::max(0.f, std::cos(facing - azimuth));
            const float wall = ambient + diffuse * 0.85f * lit;
            out[kStackWall + k] = shades.level(StackShades::level_of(wall));
        }
    }
};

namespace stack_detail {

// Calls fn(y, x0, x1, u, v, du, dv) for each row of surface pixels slice z can
// cover with its middle at (cx, cy): pixels x0 <= x < x1, and the slice texel
// under x0 in 16.16 fixed point, stepping (du, dv) a pixel. Texels can still
// fall outside the slice near the ends; check them.
template <typename Fn>
void slice_rows(const Rect &clip, const SpriteStack &st, int z, float cx, float cy,
                const StackPose &p, float ca, float sa, Fn &&fn) {
    const StackBounds b = st.bounds ? st.bounds[z]
                                    : StackBounds{0, 0, static_cast<uint8_t>(st.w),
                                                  static_cast<uint8_t>(st.h)};
    if (b.x0 >= b.x1 || b.y0 >= b.y1 || p.scale <= 0 || p.squash <= 0) {
        return;
    }
    const float hw = st.w * 0.5f, hh = st.h * 0.5f;
    float miny = 1e9f, maxy = -1e9f;
    for (float u : {static_cast<float>(b.x0), static_cast<float>(b.x1)}) {
        for (float v : {static_cast<float>(b.y0), static_cast<float>(b.y1)}) {
            const float lx = (u - hw) * p.scale, ly = (v - hh) * p.scale;
            const float sy = cy + (lx * sa + ly * ca) * p.squash;
            miny = std::min(miny, sy);
            maxy = std::max(maxy, sy);
        }
    }
    const int y0 = std::max(clip.y, static_cast<int>(std::floor(miny)));
    const int y1 = std::min(clip.bottom() - 1, static_cast<int>(std::ceil(maxy)));
    const float is = 1.f / p.scale, iss = 1.f / (p.scale * p.squash);
    const float du = ca * is, dv = -sa * is;
    const int32_t du_fix = static_cast<int32_t>(std::lround(du * 65536.f));
    const int32_t dv_fix = static_cast<int32_t>(std::lround(dv * 65536.f));
    for (int y = y0; y <= y1; y++) {
        // A pixel center t pixels right of cx lands on (du t + ub, dv t + vb)
        const float qy = (y + 0.5f - cy) * iss;
        const float ub = sa * qy + hw, vb = ca * qy + hh;
        float tmin = -1e9f, tmax = 1e9f;
        auto keep_inside = [&](float d, float base, float lo, float hi) {
            if (std::fabs(d) < 1e-6f) {
                if (base < lo || base >= hi) {
                    tmin = 1;
                    tmax = 0;
                }
                return;
            }
            float t0 = (lo - base) / d, t1 = (hi - base) / d;
            if (t0 > t1) {
                std::swap(t0, t1);
            }
            tmin = std::max(tmin, t0);
            tmax = std::min(tmax, t1);
        };
        keep_inside(du, ub, b.x0, b.x1);
        keep_inside(dv, vb, b.y0, b.y1);
        if (tmin > tmax) {
            continue;
        }
        const int x0 = std::max(clip.x, static_cast<int>(std::floor(tmin + cx - 0.5f)));
        const int x1 = std::min(clip.right(), static_cast<int>(std::ceil(tmax + cx - 0.5f)) + 1);
        if (x0 >= x1) {
            continue;
        }
        const float t = x0 + 0.5f - cx;
        fn(y, x0, x1, static_cast<int32_t>(std::lround((ub + du * t) * 65536.f)),
           static_cast<int32_t>(std::lround((vb + dv * t) * 65536.f)), du_fix, dv_fix);
    }
}

// Calls fn(z, cx, cy) for each layer drawn, ground first: a slice is drawn
// once for each surface pixel of its thickness, so a scaled-up stack has no
// gaps between slices (unless spacing spreads them apart)
template <typename Fn> void layers(const SpriteStack &st, const StackPose &p, Fn &&fn) {
    const float gap = p.spacing * p.scale;
    const float thick = p.scale * std::min(1.f, p.spacing);
    const float top = st.count > 1 ? static_cast<float>(st.count - 1) : 1.f;
    for (int z = 0; z < st.count; z++) {
        const float lift = z * gap;
        const int a = static_cast<int>(std::lround(lift));
        const int b = std::max(a + 1, static_cast<int>(std::lround(lift + thick)));
        const float h = z / top;
        const float cx = p.x + p.sway * p.scale * h * h;
        for (int l = a; l < b; l++) {
            fn(z, cx, p.y - static_cast<float>(l));
        }
    }
}

template <bool Lit, bool Masked>
void draw(Surface &s, const SpriteStack &st, const StackPose &p, const Pixel *const *by_code,
          const uint8_t *normals, uint8_t *mask, uint8_t id) {
    const float ca = std::cos(p.angle), sa = std::sin(p.angle);
    const int slice = st.w * st.h;
    layers(st, p, [&](int z, float cx, float cy) {
        const uint8_t *vox = st.voxels + z * slice;
        const uint8_t *nrm = Lit ? normals + z * slice : nullptr;
        slice_rows(s.clip, st, z, cx, cy, p, ca, sa,
                   [&](int y, int x0, int x1, int32_t u, int32_t v, int32_t du, int32_t dv) {
                       Pixel *row = s.row(y);
                       uint8_t *mrow = Masked ? mask + y * s.stride : nullptr;
                       for (int x = x0; x < x1; x++, u += du, v += dv) {
                           const uint32_t iu = static_cast<uint32_t>(u >> 16);
                           const uint32_t iv = static_cast<uint32_t>(v >> 16);
                           if (iu >= static_cast<uint32_t>(st.w) ||
                               iv >= static_cast<uint32_t>(st.h)) {
                               continue;
                           }
                           const int i = static_cast<int>(iv) * st.w + static_cast<int>(iu);
                           if (const uint8_t k = vox[i]) {
                               if constexpr (Lit) {
                                   row[x] = by_code[nrm[i]][k];
                               } else {
                                   row[x] = st.palette[k];
                               }
                               if constexpr (Masked) {
                                   mrow[x] = id;
                               }
                           }
                       }
                   });
    });
}

} // namespace stack_detail

// How draw_stack() colors a stack: flat (its palette), or lit, which needs the
// model's normals and shades
struct StackLook {
    const StackNormals *normals = nullptr;
    const StackShades *shades = nullptr;
    StackLight light;
};

// Draws the stack. With a mask (a byte a pixel, the surface's stride and
// origin; StackCanvas has one), every pixel it draws is marked `id` there, for
// StackCanvas::outline().
inline void draw_stack(Surface &s, const SpriteStack &st, const StackPose &p,
                       const StackLook &look = {}, uint8_t *mask = nullptr, uint8_t id = 1) {
    if (!st.voxels || st.w <= 0 || st.h <= 0) {
        return;
    }
    const bool lit = look.normals && look.shades &&
                     look.normals->codes.size() == static_cast<size_t>(st.count) * st.w * st.h &&
                     !look.shades->table.empty();
    if (lit) {
        const Pixel *by_code[kStackCodes];
        look.light.palettes(p.angle, *look.shades, by_code);
        const uint8_t *n = look.normals->codes.data();
        if (mask) {
            stack_detail::draw<true, true>(s, st, p, by_code, n, mask, id);
        } else {
            stack_detail::draw<true, false>(s, st, p, by_code, n, nullptr, id);
        }
    } else if (mask) {
        stack_detail::draw<false, true>(s, st, p, nullptr, nullptr, mask, id);
    } else {
        stack_detail::draw<false, false>(s, st, p, nullptr, nullptr, nullptr, id);
    }
}

// Marks the shadow the stack casts on the ground in `mask`, as `value`, where
// nothing is marked yet: each slice's outline is moved away from the sun by
// its height. StackCanvas::darken() then darkens it, once however many slices
// overlap. Draw shadows before the stacks.
inline void draw_stack_shadow(Surface &s, const SpriteStack &st, const StackPose &p,
                              const StackLight &light, uint8_t *mask, uint8_t value = 255) {
    if (!st.voxels || !mask || light.elevation <= 0.05f) {
        return;
    }
    const float ca = std::cos(p.angle), sa = std::sin(p.angle);
    const float reach = std::cos(light.elevation) / std::sin(light.elevation) * p.spacing * p.scale;
    const float ox = -std::cos(light.azimuth) * reach;
    const float oy = -std::sin(light.azimuth) * reach * p.squash;
    const int slice = st.w * st.h;
    for (int z = 0; z < st.count; z++) {
        const uint8_t *vox = st.voxels + z * slice;
        stack_detail::slice_rows(
            s.clip, st, z, p.x + ox * z, p.y + oy * z, p, ca, sa,
            [&](int y, int x0, int x1, int32_t u, int32_t v, int32_t du, int32_t dv) {
                uint8_t *mrow = mask + y * s.stride;
                for (int x = x0; x < x1; x++, u += du, v += dv) {
                    const uint32_t iu = static_cast<uint32_t>(u >> 16);
                    const uint32_t iv = static_cast<uint32_t>(v >> 16);
                    if (iu < static_cast<uint32_t>(st.w) && iv < static_cast<uint32_t>(st.h) &&
                        vox[iv * st.w + iu] && mrow[x] == 0) {
                        mrow[x] = value;
                    }
                }
            });
    }
}

// A picture at "art" resolution (a few screen pixels a voxel) with a byte a
// pixel saying what's there: 0 the background, 1..254 the stack drawn with
// that id (draw later stacks with higher ids), 255 shadow. Draw into
// `surface`, then darken() the shadows, outline() the stacks once, and
// present() it scaled up to the screen.
class StackCanvas {
  public:
    static constexpr uint8_t kShadow = 255;

    Surface surface;

    void resize(int w, int h) {
        pixels_.assign(static_cast<size_t>(w) * h, 0);
        mask_.assign(static_cast<size_t>(w) * h, 0);
        surface = Surface(pixels_.data(), w, h);
    }
    void release() {
        decltype(pixels_)().swap(pixels_);
        decltype(mask_)().swap(mask_);
        surface = Surface();
    }
    int w() const { return surface.w; }
    int h() const { return surface.h; }
    uint8_t *mask() { return mask_.data(); }
    void clear_mask() { std::fill(mask_.begin(), mask_.end(), 0); }

    // Blends `tint` over the pixels marked `value`
    void darken(Pixel tint, uint32_t a32, uint8_t value = kShadow) {
        for (size_t i = 0; i < mask_.size(); i++) {
            if (mask_[i] == value) {
                pixels_[i] = blend(pixels_[i], tint, a32);
            }
        }
    }

    // A one-pixel line around each stack: on the pixels next to it that are
    // background, shadow, or a stack drawn before it (so behind it)
    void outline(Pixel c) {
        const int w = surface.w, h = surface.h;
        for (int y = 0; y < h; y++) {
            const uint8_t *m = mask_.data() + y * w;
            Pixel *row = pixels_.data() + y * w;
            for (int x = 0; x < w; x++) {
                const int here = m[x] == kShadow ? 0 : m[x];
                auto front = [&](int nx, int ny) {
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
                        return false;
                    }
                    const uint8_t n = mask_[ny * w + nx];
                    return n != kShadow && n > here;
                };
                if (front(x - 1, y) || front(x + 1, y) || front(x, y - 1) || front(x, y + 1)) {
                    row[x] = c;
                }
            }
        }
    }

    // The canvas with its top left at (x, y) of dst, each pixel scale x scale
    void present(Surface &dst, int x, int y, int scale) const {
        if (scale < 1 || pixels_.empty()) {
            return;
        }
        const Rect r = Rect{x, y, surface.w * scale, surface.h * scale}.intersect(dst.clip);
        if (r.w <= 0 || r.h <= 0) {
            return;
        }
        for (int dy = r.y; dy < r.bottom(); dy++) {
            Pixel *out = dst.row(dy);
            const int sy = (dy - y) / scale;
            if (dy > r.y && (dy - y) % scale != 0) {
                std::memcpy(out + r.x, dst.row(dy - 1) + r.x, r.w * sizeof(Pixel));
                continue;
            }
            const Pixel *in = pixels_.data() + sy * surface.w;
            int dx = r.x;
            const int first = (dx - x) / scale;
            int left = scale - (dx - x) % scale; // pixels of the first texel still to go
            for (int sx = first; dx < r.right(); sx++) {
                const Pixel c = in[sx];
                for (int k = 0; k < left && dx < r.right(); k++) {
                    out[dx++] = c;
                }
                left = scale;
            }
        }
    }

  private:
    std::vector<Pixel> pixels_;
    std::vector<uint8_t> mask_;
};

} // namespace gfx
