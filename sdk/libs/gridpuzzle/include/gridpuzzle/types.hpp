#pragma once

// Positions, directions and the floor values every rule set shares.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cstdint>

namespace gridpuzzle {

enum class Dir : uint8_t { None, Up, Down, Left, Right };

struct Pos {
    int16_t x = 0;
    int16_t y = 0;
    friend constexpr bool operator==(Pos a, Pos b) { return a.x == b.x && a.y == b.y; }
    friend constexpr bool operator!=(Pos a, Pos b) { return !(a == b); }
};

constexpr Pos offset(Dir d) {
    switch (d) {
    case Dir::Up:
        return {0, -1};
    case Dir::Down:
        return {0, 1};
    case Dir::Left:
        return {-1, 0};
    case Dir::Right:
        return {1, 0};
    default:
        return {0, 0};
    }
}

constexpr Pos step(Pos p, Dir d) {
    const Pos o = offset(d);
    return {static_cast<int16_t>(p.x + o.x), static_cast<int16_t>(p.y + o.y)};
}

constexpr Dir opposite(Dir d) {
    switch (d) {
    case Dir::Up:
        return Dir::Down;
    case Dir::Down:
        return Dir::Up;
    case Dir::Left:
        return Dir::Right;
    case Dir::Right:
        return Dir::Left;
    default:
        return Dir::None;
    }
}

// Floor values. 0-15 are the core's; a rule set numbers its own from
// kFirstRuleFloor (one-way arrows, holes, ...).
namespace tile {
constexpr uint8_t Void = 0;  // outside the level: not drawn, never entered
constexpr uint8_t Floor = 1; // open floor
constexpr uint8_t Wall = 2;
constexpr uint8_t Goal = 3; // open floor marked as a target
constexpr uint8_t Door = 4; // a doorway in the outer wall (Level::doors says which kind)
constexpr uint8_t kFirstRuleFloor = 16;
} // namespace tile

// Object kinds are numbered by each rule set; 0 is always empty.
constexpr uint8_t kEmpty = 0;

} // namespace gridpuzzle
