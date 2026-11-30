#pragma once

// Sokoban: push every box onto a goal. One box at a time; boxes can't be
// pulled. Levels come from xsb.hpp.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include "gridpuzzle/rules.hpp"

namespace gridpuzzle::sokoban {

constexpr uint8_t Box = 1;

class Rules : public gridpuzzle::Rules {
  public:
    Traits traits(uint8_t kind) const override {
        if (kind == Box)
            return {true, true, false};
        return {};
    }

    bool move(const Level &level, State &state, Dir dir, Events &events) const override {
        Meta &m = state.meta;
        m.facing = dir;
        const Pos to = step(m.player, dir);
        bool pushed = false;
        if (enterable(level, to, dir) && object_at(level, state, to) != kEmpty)
            pushed = push(level, state, to, dir, 1, events);
        if (!enterable(level, to, dir) || object_at(level, state, to) != kEmpty) {
            events.push_back({Event::Type::PlayerBumped, kEmpty, m.player, to});
            return false;
        }
        events.push_back({Event::Type::PlayerMoved, kEmpty, m.player, to});
        m.player = to;
        m.moves++;
        if (pushed)
            m.pushes++;
        return true;
    }

    // Every goal has a box on it (levels can have more boxes than goals)
    bool solved(const Level &level, const State &state) const override {
        bool any = false;
        for (size_t i = 0; i < state.cells.size(); i++) {
            if (level.floor()[i] == tile::Goal) {
                any = true;
                if (state.cells[i] != Box)
                    return false;
            }
        }
        return any;
    }
};

} // namespace gridpuzzle::sokoban
