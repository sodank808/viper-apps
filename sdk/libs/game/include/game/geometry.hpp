#pragma once

// Geometry for games that move things in floats: a 2D vector, an axis-aligned
// box, overlap tests and easing. The game library's own types, so it doesn't
// need gfx (gfx::Rect is whole pixels, for drawing).
//
// Part of the shared game helpers; see components/game/README.md.

#include <cmath>

namespace game {

struct Vec2 {
    float x = 0, y = 0;

    constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator-() const { return {-x, -y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr Vec2 operator/(float s) const { return {x / s, y / s}; }
    constexpr Vec2 &operator+=(Vec2 o) { return *this = *this + o; }
    constexpr Vec2 &operator-=(Vec2 o) { return *this = *this - o; }
    constexpr Vec2 &operator*=(float s) { return *this = *this * s; }
    constexpr bool operator==(const Vec2 &) const = default;

    constexpr float dot(Vec2 o) const { return x * o.x + y * o.y; }
    constexpr float length_sq() const { return dot(*this); }
    float length() const { return std::sqrt(length_sq()); }

    // This vector at length 1, or zero for a zero vector
    Vec2 normalized() const {
        const float l = length();
        return l > 0 ? Vec2{x / l, y / l} : Vec2{};
    }

    // Bounced off a surface with this unit normal: the part going into the
    // surface turned round (Godot's Vector2.bounce)
    constexpr Vec2 bounce(Vec2 normal) const { return *this - normal * (2 * dot(normal)); }
};

constexpr Vec2 operator*(float s, Vec2 v) { return v * s; }

// An axis-aligned box: its top-left corner and size. Edges are half-open, so
// boxes that only touch don't overlap.
struct Box {
    float x = 0, y = 0, w = 0, h = 0;

    constexpr float left() const { return x; }
    constexpr float top() const { return y; }
    constexpr float right() const { return x + w; }
    constexpr float bottom() const { return y + h; }
    constexpr Vec2 pos() const { return {x, y}; }
    constexpr Vec2 center() const { return {x + w / 2, y + h / 2}; }
    constexpr Box moved(Vec2 d) const { return {x + d.x, y + d.y, w, h}; }

    constexpr bool contains(Vec2 p) const {
        return p.x >= x && p.x < right() && p.y >= y && p.y < bottom();
    }
    constexpr bool overlaps(const Box &o) const {
        return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom();
    }
};

// A box of size w x h centered on c
constexpr Box box_around(Vec2 c, float w, float h) { return {c.x - w / 2, c.y - h / 2, w, h}; }

constexpr bool circles_overlap(Vec2 a, float ra, Vec2 b, float rb) {
    const float r = ra + rb;
    return (a - b).length_sq() < r * r;
}

// Whether a circle overlaps a box: the box's nearest point is inside it
constexpr bool circle_box(Vec2 c, float r, const Box &b) {
    const float nx = c.x < b.x ? b.x : c.x > b.right() ? b.right() : c.x;
    const float ny = c.y < b.y ? b.y : c.y > b.bottom() ? b.bottom() : c.y;
    return (Vec2{nx, ny} - c).length_sq() < r * r;
}

template <class T> constexpr T lerp(T a, T b, float t) { return a + (b - a) * t; }

// t from 0 to 1, fast at first and slowing to a stop
constexpr float ease_out_quad(float t) { return t * (2 - t); }

// t from 0 to 1, slow at both ends
constexpr float ease_in_out(float t) { return t < 0.5f ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t); }

} // namespace game
