#pragma once

// Moving boxes through a grid of tiles and looking across it: what top-down
// and side-on games on a tilemap need from a physics engine. The grid is the
// game's: it passes a callback that says whether the cell (cx, cy) is solid
// (or opaque), so any map type works, and cells off the map can be whatever
// the game says. Positions are in pixels (or any unit), `tile` pixels a cell.
//
//     game::Box body = game::box_around(pos, 10, 6);
//     game::TileHit hit = game::move_box(body, vel * dt, 16, solid);
//     if (hit.x) vel.x = 0;                   // slide along the wall
//     if (hit.any()) vel = vel.bounce(hit.normal());  // or bounce off it
//
//     if (game::line_of_sight(eye, target, 16, opaque)) { ... }
//
// Part of the shared game helpers; see components/game/README.md.

#include <cmath>
#include <cstdlib>

#include "game/geometry.hpp"

namespace game {

namespace tile_detail {
// How far inside a box's edges cells are looked for, so a box resting flush
// against a wall (its edge exactly on the cell boundary) doesn't count as in it
inline constexpr float kEdge = 1e-3f;

inline int cell_of(float v, float tile) { return static_cast<int>(std::floor(v / tile)); }
} // namespace tile_detail

// The cells a box covers, inclusive
struct CellRange {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
};

inline CellRange cells_under(const Box &b, float tile) {
    using tile_detail::cell_of;
    using tile_detail::kEdge;
    return {cell_of(b.left() + kEdge, tile), cell_of(b.top() + kEdge, tile),
            cell_of(b.right() - kEdge, tile), cell_of(b.bottom() - kEdge, tile)};
}

// Whether any cell the box covers is solid; solid(cx, cy) -> bool
template <class Solid> bool box_blocked(const Box &b, float tile, Solid &&solid) {
    const CellRange r = cells_under(b, tile);
    for (int cy = r.y0; cy <= r.y1; ++cy) {
        for (int cx = r.x0; cx <= r.x1; ++cx) {
            if (solid(cx, cy)) {
                return true;
            }
        }
    }
    return false;
}

// What move_box() ran into: which axes were stopped, and which way
struct TileHit {
    bool x = false, y = false; // stopped on that axis
    int dir_x = 0, dir_y = 0;  // the way it was moving when stopped (-1 or 1)

    bool any() const { return x || y; }
    // The walls' normal: pointing back the way it came on each stopped axis
    // (length 1 on one axis, or both axes' at once in a corner)
    Vec2 normal() const {
        return Vec2{static_cast<float>(-dir_x), static_cast<float>(-dir_y)}.normalized();
    }
};

// Move a box by delta, stopping flush against solid cells; x first, then y,
// so a box moving diagonally into a wall slides along it. A long move is taken
// in steps of at most half a tile, so it can't pass through a wall. The box
// should start clear of solid cells: one that starts inside a wall is pushed
// to that wall's near edge on the axis it moves along.
template <class Solid> TileHit move_box(Box &box, Vec2 delta, float tile, Solid &&solid) {
    using tile_detail::cell_of;
    using tile_detail::kEdge;
    TileHit hit;
    const float longest = std::fabs(delta.x) > std::fabs(delta.y) ? std::fabs(delta.x)
                                                                  : std::fabs(delta.y);
    const int steps = longest > 0 ? static_cast<int>(std::ceil(longest / (tile * 0.5f))) : 0;
    const Vec2 step = steps ? delta / static_cast<float>(steps) : Vec2{};
    for (int i = 0; i < steps; ++i) {
        if (step.x != 0 && !hit.x) {
            Box moved = box.moved({step.x, 0});
            if (box_blocked(moved, tile, solid)) {
                // Stop at the edge of the column it ran into
                if (step.x > 0) {
                    box.x = static_cast<float>(cell_of(moved.right() - kEdge, tile)) * tile - box.w;
                } else {
                    box.x = static_cast<float>(cell_of(moved.left() + kEdge, tile) + 1) * tile;
                }
                hit.x = true;
                hit.dir_x = step.x > 0 ? 1 : -1;
            } else {
                box = moved;
            }
        }
        if (step.y != 0 && !hit.y) {
            Box moved = box.moved({0, step.y});
            if (box_blocked(moved, tile, solid)) {
                if (step.y > 0) {
                    box.y = static_cast<float>(cell_of(moved.bottom() - kEdge, tile)) * tile - box.h;
                } else {
                    box.y = static_cast<float>(cell_of(moved.top() + kEdge, tile) + 1) * tile;
                }
                hit.y = true;
                hit.dir_y = step.y > 0 ? 1 : -1;
            } else {
                box = moved;
            }
        }
    }
    return hit;
}

// Every cell a line from a to b passes through, in order from a's cell to b's,
// each once (a grid traversal, Amanatides and Woo). visit(cx, cy) returns
// false to stop early; cells_on_line() returns false if it was stopped.
template <class Visit> bool cells_on_line(Vec2 a, Vec2 b, float tile, Visit &&visit) {
    using tile_detail::cell_of;
    int cx = cell_of(a.x, tile), cy = cell_of(a.y, tile);
    const int ex = cell_of(b.x, tile), ey = cell_of(b.y, tile);
    const float dx = b.x - a.x, dy = b.y - a.y;
    const int sx = dx > 0 ? 1 : dx < 0 ? -1 : 0;
    const int sy = dy > 0 ? 1 : dy < 0 ? -1 : 0;
    const float inf = INFINITY;
    // How far along the line (0 to 1) the next column and row boundaries are,
    // and how far apart they are
    float next_x = sx ? ((static_cast<float>(cx + (sx > 0)) * tile) - a.x) / dx : inf;
    float next_y = sy ? ((static_cast<float>(cy + (sy > 0)) * tile) - a.y) / dy : inf;
    const float step_x = sx ? tile / std::fabs(dx) : inf;
    const float step_y = sy ? tile / std::fabs(dy) : inf;
    // Never more cells than the Manhattan distance, whatever rounding does
    for (int n = std::abs(ex - cx) + std::abs(ey - cy); n >= 0; --n) {
        if (!visit(cx, cy)) {
            return false;
        }
        if (cx == ex && cy == ey) {
            break;
        }
        if (next_x <= next_y && cx != ex) {
            cx += sx;
            next_x += step_x;
        } else if (cy != ey) {
            cy += sy;
            next_y += step_y;
        } else {
            cx += sx;
            next_x += step_x;
        }
    }
    return true;
}

// Whether a can see b: no opaque cell on the line between them. The cells a
// and b are in don't count, so a light on a wall or a monster beside one
// isn't hidden by its own cell. opaque(cx, cy) -> bool.
template <class Opaque> bool line_of_sight(Vec2 a, Vec2 b, float tile, Opaque &&opaque) {
    using tile_detail::cell_of;
    const int ax = cell_of(a.x, tile), ay = cell_of(a.y, tile);
    const int bx = cell_of(b.x, tile), by = cell_of(b.y, tile);
    return cells_on_line(a, b, tile, [&](int cx, int cy) {
        const bool end = (cx == ax && cy == ay) || (cx == bx && cy == by);
        return end || !opaque(cx, cy);
    });
}

} // namespace game
