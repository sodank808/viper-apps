#pragma once

// A player's name as a game's pixel font can draw it. Names come from Settings
// as UTF-8, over link play (viper_link_status()) or from this unit
// (viper_player_name()); the games' fonts have capitals, digits and ASCII
// punctuation.
//
//     char label[11] = "PLAYER 1";                  // what to say without a name
//     game::player_label(p.name, label, sizeof label);
//     std::snprintf(buf, sizeof buf, "%s'S TURN", label);
//
// Part of the shared game helpers; see components/game/README.md.

#include <cstddef>

namespace game {

// Copies `name` into `out` in capitals, without what ASCII can't show, cut to
// size - 1 characters. Returns false and leaves `out` as it was when that
// leaves nothing to draw, so a fallback put there first stays.
inline bool player_label(const char *name, char *out, size_t size) {
    if (!name || !out || size < 2) {
        return false;
    }
    size_t n = 0;
    const char *c = name;
    for (; *c && n < size - 1; ++c) {
        const char ch = *c >= 'a' && *c <= 'z' ? static_cast<char>(*c - 'a' + 'A') : *c;
        if (ch >= ' ' && ch <= '~' && (ch != ' ' || n > 0)) {
            out[n++] = ch;
        }
    }
    if (n == 0) {
        return false; // (nothing was written)
    }
    // No space at the end, nor a hyphen left hanging by the cut
    // (the first character isn't a space, so something stays)
    while (n > 1 && (out[n - 1] == ' ' || (*c && out[n - 1] == '-'))) {
        --n;
    }
    out[n] = 0;
    return true;
}

} // namespace game
