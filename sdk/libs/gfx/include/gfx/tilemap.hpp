#pragma once

// Tile grids for games that draw their own frames: a map of cells of any type,
// a view that says where on the screen it's drawn (tile size, scrolling,
// zoom, mapping a touch back to a tile) and a cursor that steps one tile at a
// time, with key repeat. Nothing here knows what a tile is: the game's cell
// type holds whatever it likes, and a callback draws it.
//
//     struct Cell { uint8_t kind = 0; };
//     gfx::Tilemap<Cell> map(64, 48);
//     gfx::TileView view;
//     view.viewport = {0, 14, 320, 160};
//     view.tile = 12;
//     view.set_map(map.width(), map.height());
//     view.center_on(32, 24);
//
//     // each frame
//     gfx::draw_tiles(s, view, map, [&](gfx::Surface &s, gfx::Rect r, int x, int y, const Cell &c)
//     {
//         s.fill(r, palette[c.kind]);
//     });
//
// Hotbar (gfx/hotbar.hpp) is the other half of a tile editor: it picks what to
// place. apps/sparkworks uses both.
//
// Part of gfx's platform-free drawing library; see components/gfx/README.md.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "gfx/rect.hpp"
#include "gfx/surface.hpp"

namespace gfx {

// Up is -y, so a map's row 0 is its top
enum class Dir : uint8_t { Up = 0, Right = 1, Down = 2, Left = 3 };

inline constexpr Dir kDirs[4] = {Dir::Up, Dir::Right, Dir::Down, Dir::Left};

constexpr Dir dir_cw(Dir d) { return static_cast<Dir>((static_cast<uint8_t>(d) + 1) & 3); }
constexpr Dir dir_ccw(Dir d) { return static_cast<Dir>((static_cast<uint8_t>(d) + 3) & 3); }
constexpr Dir dir_opposite(Dir d) { return static_cast<Dir>((static_cast<uint8_t>(d) + 2) & 3); }
constexpr int dir_dx(Dir d) { return d == Dir::Right ? 1 : d == Dir::Left ? -1 : 0; }
constexpr int dir_dy(Dir d) { return d == Dir::Down ? 1 : d == Dir::Up ? -1 : 0; }
constexpr bool dir_horizontal(Dir d) { return d == Dir::Right || d == Dir::Left; }
// From the low two bits of any byte, so a cell can keep its facing in a field
constexpr Dir dir_from(uint8_t v) { return static_cast<Dir>(v & 3); }

// A width x height grid of cells, owned and sized at run time. The cell type
// needs a default constructor and to be copyable. Out-of-range reads and
// writes through get() are safe; at() and operator[] trust the caller.
template <class Cell> class Tilemap {
  public:
    Tilemap() = default;
    Tilemap(int w, int h, const Cell &fill_with = Cell{}) { resize(w, h, fill_with); }
    Tilemap(Tilemap &&) = default;
    Tilemap &operator=(Tilemap &&) = default;
    Tilemap(const Tilemap &) = delete;
    Tilemap &operator=(const Tilemap &) = delete;

    // A new, filled map (what was there is gone). A zero or negative size frees it.
    void resize(int w, int h, const Cell &fill_with = Cell{}) {
        if (w <= 0 || h <= 0) {
            cells_.reset();
            w_ = h_ = 0;
            return;
        }
        cells_.reset(new Cell[static_cast<size_t>(w) * static_cast<size_t>(h)]);
        w_ = w;
        h_ = h;
        fill(fill_with);
    }

    void fill(const Cell &c) { std::fill_n(cells_.get(), size(), c); }

    int width() const { return w_; }
    int height() const { return h_; }
    int size() const { return w_ * h_; }
    bool empty() const { return size() == 0; }
    bool in_bounds(int x, int y) const { return x >= 0 && y >= 0 && x < w_ && y < h_; }
    int index(int x, int y) const { return y * w_ + x; }

    Cell &at(int x, int y) { return cells_[index(x, y)]; }
    const Cell &at(int x, int y) const { return cells_[index(x, y)]; }
    Cell &operator[](int i) { return cells_[i]; }
    const Cell &operator[](int i) const { return cells_[i]; }

    // The cell, or nullptr outside the map
    Cell *get(int x, int y) { return in_bounds(x, y) ? &at(x, y) : nullptr; }
    const Cell *get(int x, int y) const { return in_bounds(x, y) ? &at(x, y) : nullptr; }
    // The neighbor of (x, y) one step in `d`, or nullptr at the edge
    Cell *next(int x, int y, Dir d) { return get(x + dir_dx(d), y + dir_dy(d)); }
    const Cell *next(int x, int y, Dir d) const { return get(x + dir_dx(d), y + dir_dy(d)); }

    std::span<Cell> cells() { return {cells_.get(), static_cast<size_t>(size())}; }
    std::span<const Cell> cells() const { return {cells_.get(), static_cast<size_t>(size())}; }

  private:
    std::unique_ptr<Cell[]> cells_;
    int w_ = 0, h_ = 0;
};

// The tiles a view shows: x0 .. x1 - 1 by y0 .. y1 - 1
struct TileRange {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
};

// Where a map is drawn and how: a viewport on the surface, a tile size in
// pixels, and the scroll position, the map pixel at the viewport's top left.
// A map smaller than the viewport on an axis is centered on it.
struct TileView {
    Rect viewport;
    int tile = 16;
    int scroll_x = 0, scroll_y = 0;
    int map_w = 0, map_h = 0; // in tiles

    void set_map(int w, int h) {
        map_w = w;
        map_h = h;
        clamp();
    }
    template <class Cell> void set_map(const Tilemap<Cell> &m) { set_map(m.width(), m.height()); }

    // Keeps the map covering the viewport; call after changing the viewport,
    // the tile size or the scroll position
    void clamp() {
        scroll_x = clamp_axis(scroll_x, map_w * tile, viewport.w);
        scroll_y = clamp_axis(scroll_y, map_h * tile, viewport.h);
    }

    void scroll_by(int dx, int dy) {
        scroll_x += dx;
        scroll_y += dy;
        clamp();
    }

    // Where tile (tx, ty) is on the surface (off-screen tiles included)
    Rect tile_rect(int tx, int ty) const {
        return Rect{viewport.x + tx * tile - scroll_x, viewport.y + ty * tile - scroll_y, tile,
                    tile};
    }

    // The tile under a surface pixel: false when it's outside the viewport or
    // the map
    bool tile_at(int px, int py, int &tx, int &ty) const {
        if (!viewport.contains(px, py)) {
            return false;
        }
        tx = floor_div(px - viewport.x + scroll_x, tile);
        ty = floor_div(py - viewport.y + scroll_y, tile);
        return tx >= 0 && ty >= 0 && tx < map_w && ty < map_h;
    }

    // The tiles that show, partly or whole
    TileRange visible() const {
        TileRange r;
        r.x0 = std::max(0, floor_div(scroll_x, tile));
        r.y0 = std::max(0, floor_div(scroll_y, tile));
        r.x1 = std::min(map_w, floor_div(scroll_x + viewport.w - 1, tile) + 1);
        r.y1 = std::min(map_h, floor_div(scroll_y + viewport.h - 1, tile) + 1);
        return r;
    }

    // Tile (tx, ty) in the middle of the viewport
    void center_on(int tx, int ty) {
        scroll_x = tx * tile + tile / 2 - viewport.w / 2;
        scroll_y = ty * tile + tile / 2 - viewport.h / 2;
        clamp();
    }

    // Scrolls just far enough to bring tile (tx, ty) into view, `margin`
    // tiles from the viewport's edges: a cursor the view follows
    void reveal(int tx, int ty, int margin = 1) {
        reveal_axis(scroll_x, tx * tile, tile, viewport.w, margin * tile);
        reveal_axis(scroll_y, ty * tile, tile, viewport.h, margin * tile);
        clamp();
    }

    // A new tile size, keeping what's under the surface pixel (px, py) where
    // it is (the viewport's center by default; pass it explicitly)
    void set_tile_size(int new_tile, int px, int py) {
        if (new_tile < 1 || new_tile == tile) {
            return;
        }
        const int ax = px - viewport.x, ay = py - viewport.y;
        // The map position under the anchor, in 1/256 tiles
        const int mx = (scroll_x + ax) * 256 / tile;
        const int my = (scroll_y + ay) * 256 / tile;
        tile = new_tile;
        scroll_x = mx * tile / 256 - ax;
        scroll_y = my * tile / 256 - ay;
        clamp();
    }
    void set_tile_size(int new_tile) {
        set_tile_size(new_tile, viewport.x + viewport.w / 2, viewport.y + viewport.h / 2);
    }

  private:
    static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

    static int clamp_axis(int scroll, int map_px, int view_px) {
        if (map_px <= view_px) {
            return -(view_px - map_px) / 2;
        }
        return std::clamp(scroll, 0, map_px - view_px);
    }

    // The tile at `pos` (pixels from the map's edge), `size` wide, with
    // `margin` pixels of map showing on both sides of it if it can
    static void reveal_axis(int &scroll, int pos, int size, int view_px, int margin) {
        margin = std::clamp(margin, 0, std::max(0, (view_px - size) / 2));
        if (pos - margin < scroll) {
            scroll = pos - margin;
        } else if (pos + size + margin > scroll + view_px) {
            scroll = pos + size + margin - view_px;
        }
    }
};

// Draws every visible tile with draw(surface, rect, x, y, cell), clipped to
// the viewport. The callback draws the empty tiles too, so it can paint the
// ground; clear the surface first for anything outside the map.
template <class Cell, class DrawTile>
void draw_tiles(Surface &s, const TileView &view, const Tilemap<Cell> &map, DrawTile &&draw) {
    const Rect saved = s.clip;
    s.set_clip(view.viewport.intersect(saved));
    const TileRange r = view.visible();
    for (int ty = r.y0; ty < r.y1; ty++) {
        for (int tx = r.x0; tx < r.x1; tx++) {
            draw(s, view.tile_rect(tx, ty), tx, ty, map.at(tx, ty));
        }
    }
    s.clip = saved;
}

// A cell highlight that moves a tile at a time. update() takes the direction
// held (-1, 0 or 1 on each axis) every frame: the first step is at once, the
// next after `delay_ms`, then one every `repeat_ms` for as long as it's held.
struct TileCursor {
    int x = 0, y = 0;

    // Moves by (dx, dy), staying inside a w x h map. True if it moved.
    bool move(int dx, int dy, int w, int h) {
        const int nx = std::clamp(x + dx, 0, std::max(0, w - 1));
        const int ny = std::clamp(y + dy, 0, std::max(0, h - 1));
        const bool moved = nx != x || ny != y;
        x = nx;
        y = ny;
        return moved;
    }

    void set(int nx, int ny, int w, int h) {
        x = std::clamp(nx, 0, std::max(0, w - 1));
        y = std::clamp(ny, 0, std::max(0, h - 1));
        hold_dx_ = hold_dy_ = 0;
    }

    // True when the cursor moved this frame
    bool update(int dx, int dy, int dt_ms, int w, int h, int delay_ms = 220, int repeat_ms = 70) {
        if (!dx && !dy) {
            hold_dx_ = hold_dy_ = 0;
            return false;
        }
        if (dx != hold_dx_ || dy != hold_dy_) {
            hold_dx_ = dx;
            hold_dy_ = dy;
            held_ms_ = 0;
            repeating_ = false;
            return move(dx, dy, w, h);
        }
        held_ms_ += dt_ms;
        const int wait = repeating_ ? repeat_ms : delay_ms;
        if (held_ms_ >= wait) {
            held_ms_ -= wait;
            repeating_ = true;
            return move(dx, dy, w, h);
        }
        return false;
    }

  private:
    int hold_dx_ = 0, hold_dy_ = 0;
    int held_ms_ = 0;
    bool repeating_ = false;
};

} // namespace gfx
