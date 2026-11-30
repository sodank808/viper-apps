#pragma once

// Level: what doesn't move (the floor) plus where things start.
// State: what moves (an object kind per cell, the player, counters).
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cstdint>
#include <string>
#include <vector>

#include "gridpuzzle/types.hpp"

namespace gridpuzzle {

// The small, fixed-size part of a State: copied whole into each undo entry.
struct Meta {
    Pos player{};
    Dir facing = Dir::Down;
    uint32_t moves = 0;  // player moves (pushes included)
    uint32_t pushes = 0; // moves that pushed something
    uint32_t ticks = 0;  // steps taken, with or without input
    uint32_t rng = 0;    // a rule set's random state (xorshift32), 0 if unused
    int32_t aux[4]{};    // rule-defined counters (gems left, keys held, ...)

    friend bool operator==(const Meta &a, const Meta &b) {
        if (a.player != b.player || a.facing != b.facing || a.moves != b.moves ||
            a.pushes != b.pushes || a.ticks != b.ticks || a.rng != b.rng)
            return false;
        for (int i = 0; i < 4; i++)
            if (a.aux[i] != b.aux[i])
                return false;
        return true;
    }
};

struct State {
    std::vector<uint8_t> cells; // object kind per cell, row-major
    Meta meta;
};

class Level {
  public:
    Level() = default;
    Level(int width, int height)
        : width_(width)
        , height_(height)
        , floor_(size_t(width) * height, tile::Void)
        , start_cells_(size_t(width) * height, kEmpty) {}

    int width() const { return width_; }
    int height() const { return height_; }
    bool empty() const { return width_ == 0 || height_ == 0; }

    bool inside(Pos p) const { return p.x >= 0 && p.y >= 0 && p.x < width_ && p.y < height_; }
    size_t index(Pos p) const { return size_t(p.y) * width_ + p.x; }
    Pos pos(size_t i) const { return {int16_t(i % width_), int16_t(i / width_)}; }

    // Outside the level reads as Void
    uint8_t floor_at(Pos p) const { return inside(p) ? floor_[index(p)] : tile::Void; }
    void set_floor(Pos p, uint8_t f) {
        if (inside(p))
            floor_[index(p)] = f;
    }
    const std::vector<uint8_t> &floor() const { return floor_; }

    // Where things start
    void set_start_object(Pos p, uint8_t kind) {
        if (inside(p))
            start_cells_[index(p)] = kind;
    }
    uint8_t start_object(Pos p) const { return inside(p) ? start_cells_[index(p)] : kEmpty; }
    void set_start_player(Pos p) { start_player_ = p; }
    Pos start_player() const { return start_player_; }

    State start_state() const {
        State s;
        s.cells = start_cells_;
        s.meta.player = start_player_;
        return s;
    }

    std::string title;

  private:
    int width_ = 0;
    int height_ = 0;
    std::vector<uint8_t> floor_;
    std::vector<uint8_t> start_cells_;
    Pos start_player_{};
};

} // namespace gridpuzzle
