#pragma once

// gfx::ui::Hotbar and TilePicker: choosing what to place, for editors that
// draw their own frames (a tile editor, a level builder, a sandbox). The
// hotbar is a row of slots, each holding the id of one thing, with one slot
// selected: the thing the next click places. The picker is the whole list as a
// grid, for putting a different thing in the selected slot.
//
// Neither knows what an id means. The app hands over a callback that draws it,
// so the slot shows the same art the map does, and another that names it:
//
//     gfx::ui::Hotbar bar_;
//     gfx::ui::TilePicker picker_;
//     gfx::ui::SlotLayout layout_{.slot = 24};
//
//     bar_.init(9, kDefaultIds);                       // nine slots
//     bar_.step(+1);                                   // R: the next slot
//     const int id = bar_.selected_id();               // what A places
//
//     auto icon = [&](gfx::Surface &s, gfx::Rect r, int id, bool selected) { draw_tile(s, r, id);
//     }; bar_.draw(s, bar_.bounds(area, layout_, gfx::ui::Anchor::Bottom), layout_, theme, icon);
//
//     // touch: a tap on a slot selects it (or opens the picker if it's selected already)
//     const int slot = bar_.hit(bounds, layout_, touch_x, touch_y);
//
// Neither plays sounds or reads buttons: the app fills Keys (gfx/ui.hpp) and
// plays what it likes for each Result.
//
// Part of gfx's platform-free drawing library; see components/gfx/README.md.

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "gfx/color.hpp"
#include "gfx/font3x5.hpp"
#include "gfx/rect.hpp"
#include "gfx/surface.hpp"
#include "gfx/ui.hpp"

namespace gfx::ui {

// Which edge of the area a bar sits against
enum class Anchor : uint8_t { Bottom, Top, Left, Right };

// How slots are laid out, in pixels
struct SlotLayout {
    int slot = 24;         // a slot's width and height
    int gap = 2;           // between slots
    int pad = 2;           // between the bar's border and the slots
    bool vertical = false; // a column, for Anchor::Left and Right
};

class Hotbar {
  public:
    static constexpr int kMaxSlots = 16;
    static constexpr int kEmpty = -1; // a slot holding nothing

    // `slots` empty slots (at most kMaxSlots), filled from `ids` as far as it goes.
    // The first slot is selected.
    void init(int slots, std::span<const int> ids = {}) {
        count_ = std::clamp(slots, 0, kMaxSlots);
        ids_.fill(kEmpty);
        for (int i = 0; i < count_ && i < static_cast<int>(ids.size()); i++) {
            ids_[i] = ids[i];
        }
        selected_ = 0;
    }

    int count() const { return count_; }
    int selected() const { return selected_; }
    int selected_id() const { return id(selected_); }
    // What a slot holds; kEmpty outside the bar
    int id(int slot) const { return slot >= 0 && slot < count_ ? ids_[slot] : kEmpty; }
    void set_id(int slot, int new_id) {
        if (slot >= 0 && slot < count_) {
            ids_[slot] = new_id;
        }
    }
    // All the slots' contents, to keep between runs
    std::span<const int> ids() const { return {ids_.data(), static_cast<size_t>(count_)}; }

    void select(int slot) { selected_ = std::clamp(slot, 0, std::max(0, count_ - 1)); }
    // Moves the selection by `delta` slots, wrapping around
    void step(int delta) {
        if (count_ > 0) {
            selected_ = ((selected_ + delta) % count_ + count_) % count_;
        }
    }

    // The bar's size
    static Rect size_of(int slots, const SlotLayout &l) {
        const int run = slots * l.slot + std::max(0, slots - 1) * l.gap + 2 * l.pad;
        const int across = l.slot + 2 * l.pad;
        return l.vertical ? Rect{0, 0, across, run} : Rect{0, 0, run, across};
    }

    // Where the bar goes: against `anchor`'s edge of `area`, centered along it
    Rect bounds(Rect area, const SlotLayout &l, Anchor anchor) const {
        Rect r = size_of(count_, l);
        switch (anchor) {
        case Anchor::Bottom:
            r.x = area.x + (area.w - r.w) / 2;
            r.y = area.bottom() - r.h;
            break;
        case Anchor::Top:
            r.x = area.x + (area.w - r.w) / 2;
            r.y = area.y;
            break;
        case Anchor::Left:
            r.x = area.x;
            r.y = area.y + (area.h - r.h) / 2;
            break;
        case Anchor::Right:
            r.x = area.right() - r.w;
            r.y = area.y + (area.h - r.h) / 2;
            break;
        }
        return r;
    }

    Rect slot_rect(Rect bar, const SlotLayout &l, int slot) const {
        const int off = l.pad + slot * (l.slot + l.gap);
        return l.vertical ? Rect{bar.x + l.pad, bar.y + off, l.slot, l.slot}
                          : Rect{bar.x + off, bar.y + l.pad, l.slot, l.slot};
    }

    // The slot under a pixel, or -1. The gaps between slots count as the slot
    // beside them, so a finger doesn't fall between two.
    int hit(Rect bar, const SlotLayout &l, int px, int py) const {
        if (!bar.contains(px, py)) {
            return -1;
        }
        const int pos = (l.vertical ? py - bar.y : px - bar.x) - l.pad + l.gap / 2;
        const int slot = pos < 0 ? 0 : pos / (l.slot + l.gap);
        return std::min(slot, count_ - 1);
    }

    // Draws the bar. icon(surface, rect, id, selected) draws what a slot holds
    // inside `rect`; it isn't called for an empty slot. Slots 1 to 9 and then 0
    // are numbered, so a keyboard or a gamepad's hint can name them.
    template <class DrawIcon>
    void draw(Surface &s, Rect bar, const SlotLayout &l, const Theme &t, DrawIcon &&icon,
              bool numbers = true) const {
        box(s, bar, t);
        for (int i = 0; i < count_; i++) {
            const Rect r = slot_rect(bar, l, i);
            const bool on = i == selected_;
            s.fill(r, t.line);
            const Rect inner = r.grow(-1);
            s.fill(inner, rgb_hex(0x101318));
            if (ids_[i] != kEmpty) {
                const Rect art = inner.grow(-std::max(1, l.slot / 8));
                icon(s, art, ids_[i], on);
            }
            if (numbers && l.slot >= 18 && i < 10) {
                const char digit[2] = {static_cast<char>('0' + (i + 1) % 10), 0};
                s.text(kFont3x5, digit, r.x + 2, r.y + 2, on ? t.text : t.dim);
            }
            if (on) {
                s.frame(r.grow(1), t.accent, 2);
            }
        }
    }

  private:
    std::array<int, kMaxSlots> ids_{};
    int count_ = 0;
    int selected_ = 0;
};

// How the picker's grid is laid out, in pixels
struct PickerLayout {
    int cell = 28;       // a cell's width and height
    int gap = 3;         // between cells
    int pad = 6;         // between the box's border and the grid
    int max_columns = 8; // at most this many across (and fewer when the area is narrow)
};

// Where the picker's parts are for a given count, area and layout
struct PickerGeometry {
    Rect box;  // the whole picker
    Rect grid; // the cells' area
    int columns = 1;
    int rows = 1;
    int visible_rows = 1;
    int first_row = 0; // the row at the top of the grid
    int title_h = 0;   // above the grid
    int name_h = 0;    // below it
    int cursor = 0;

    Rect cell_rect(const PickerLayout &l, int i) const {
        const int row = i / columns - first_row;
        return Rect{grid.x + (i % columns) * (l.cell + l.gap), grid.y + row * (l.cell + l.gap),
                    l.cell, l.cell};
    }
};

// Every choice laid out in a grid, with a highlight that moves: for putting
// something in a hotbar slot. ids are 0 .. count - 1.
class TilePicker {
  public:
    int cursor = 0;

    // Starts on `id` (clamped when it's used)
    void open(int id) { cursor = std::max(0, id); }

    // up, down, left and right move the cursor (left and right wrap), A
    // chooses it (Chosen, item = the id) and B backs out (Back)
    Result update(const Keys &keys, int count, int columns) {
        if (count <= 0) {
            return keys.b ? Result{Result::Back, 0} : Result{};
        }
        cursor = std::clamp(cursor, 0, count - 1);
        columns = std::max(1, columns);
        int next = cursor;
        if (keys.left) {
            next = (cursor + count - 1) % count;
        } else if (keys.right) {
            next = (cursor + 1) % count;
        } else if (keys.up && cursor >= columns) {
            next = cursor - columns;
        } else if (keys.down) {
            next = cursor + columns < count
                       ? cursor + columns
                       : (cursor / columns < (count - 1) / columns ? count - 1 : cursor);
        }
        if (keys.a) {
            return {Result::Chosen, cursor};
        }
        if (keys.b) {
            return {Result::Back, cursor};
        }
        if (next != cursor) {
            cursor = next;
            return {Result::Moved, cursor};
        }
        return {};
    }

    PickerGeometry geometry(Rect area, int count, const PickerLayout &l, const Theme &t) const {
        PickerGeometry g;
        const int fh = t.font->height * t.scale;
        const int step = l.cell + l.gap;
        const int fit = std::max(1, (area.w - 2 * l.pad - 8 + l.gap) / step);
        g.columns = std::max(1, std::min({count, l.max_columns, fit}));
        g.rows = std::max(1, (count + g.columns - 1) / g.columns);
        g.title_h = fh + 2 * l.gap + 2;
        g.name_h = fh + 2 * l.gap + 2;
        const int room = area.h - 2 * l.pad - g.title_h - g.name_h - 8;
        g.visible_rows = std::clamp(room / step, 1, g.rows);
        g.cursor = std::clamp(cursor, 0, std::max(0, count - 1));
        g.first_row =
            std::clamp(g.cursor / g.columns - (g.visible_rows - 1) / 2, 0, g.rows - g.visible_rows);
        const int gw = g.columns * l.cell + (g.columns - 1) * l.gap;
        const int gh = g.visible_rows * l.cell + (g.visible_rows - 1) * l.gap;
        const int bw = gw + 2 * l.pad;
        const int bh = gh + 2 * l.pad + g.title_h + g.name_h;
        g.box = Rect{area.x + (area.w - bw) / 2, area.y + (area.h - bh) / 2, bw, bh};
        g.grid = Rect{g.box.x + l.pad, g.box.y + l.pad + g.title_h, gw, gh};
        return g;
    }

    // The id under a pixel, or -1
    int hit(Rect area, int count, const PickerLayout &l, const Theme &t, int px, int py) const {
        const PickerGeometry g = geometry(area, count, l, t);
        if (!g.grid.contains(px, py)) {
            return -1;
        }
        const int step = l.cell + l.gap;
        const int col = (px - g.grid.x) / step, row = (py - g.grid.y) / step;
        const int i = (g.first_row + row) * g.columns + col;
        return col < g.columns && i < count ? i : -1;
    }

    // Draws the picker over `area`, dimming what's behind it. icon(surface,
    // rect, id, highlighted) draws a cell; name(id) gives the highlighted
    // one's name.
    template <class DrawIcon, class NameOf>
    void draw(Surface &s, Rect area, int count, const PickerLayout &l, const Theme &t,
              std::string_view title, DrawIcon &&icon, NameOf &&name) const {
        s.darken(area, 10);
        const PickerGeometry g = geometry(area, count, l, t);
        box(s, g.box, t);
        text_centered(s, t, title, g.box.x, g.box.w, g.box.y + l.pad, t.text, t.scale);
        for (int i = 0; i < count; i++) {
            const int row = i / g.columns;
            if (row < g.first_row || row >= g.first_row + g.visible_rows) {
                continue;
            }
            const Rect r = g.cell_rect(l, i);
            const bool on = i == g.cursor;
            s.fill(r, on ? t.line : rgb_hex(0x101318));
            icon(s, r.grow(-std::max(1, l.cell / 8)), i, on);
            if (on) {
                s.frame(r.grow(1), t.accent, 2);
            }
        }
        if (count > 0) {
            text_centered(s, t, name(g.cursor), g.box.x, g.box.w, g.grid.bottom() + l.gap + 2,
                          t.accent, t.scale);
        }
        // More above or below the visible rows
        if (g.first_row > 0) {
            s.text(*t.font, "^", g.box.right() - l.pad - 6, g.box.y + l.pad, t.dim, t.scale);
        }
        if (g.first_row + g.visible_rows < g.rows) {
            s.text(*t.font, "v", g.box.right() - l.pad - 6, g.grid.bottom() + l.gap + 2, t.dim,
                   t.scale);
        }
    }
};

} // namespace gfx::ui
