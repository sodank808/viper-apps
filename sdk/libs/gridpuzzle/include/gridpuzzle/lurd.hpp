#pragma once

// Playing move strings in Sokoban's notation: u d l r move, U D L R push.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cstddef>
#include <string_view>

#include "gridpuzzle/game.hpp"

namespace gridpuzzle {

constexpr Dir dir_from_letter(char c) {
    switch (c | 0x20) { // lower case
    case 'u':
        return Dir::Up;
    case 'd':
        return Dir::Down;
    case 'l':
        return Dir::Left;
    case 'r':
        return Dir::Right;
    default:
        return Dir::None;
    }
}

// Plays `moves` (whitespace is skipped). Stops at the first letter that isn't
// a direction, a move that's blocked, or a push letter that didn't push (or
// a move letter that did). Returns how many letters were played.
inline size_t apply_lurd(Game &game, std::string_view moves) {
    size_t played = 0;
    for (char c : moves) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
            continue;
        const Dir d = dir_from_letter(c);
        if (d == Dir::None)
            break;
        const uint32_t pushes = game.state().meta.pushes;
        const Pos player = game.state().meta.player;
        if (!game.step(d) || game.state().meta.player == player)
            break;
        const bool pushed = game.state().meta.pushes != pushes;
        const bool upper = c >= 'A' && c <= 'Z';
        if (pushed != upper) {
            game.undo();
            break;
        }
        played++;
    }
    return played;
}

} // namespace gridpuzzle
