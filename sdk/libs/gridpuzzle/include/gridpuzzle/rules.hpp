#pragma once

// The Rules interface a block-pushing game implements, the events a step
// reports, and the push helper rule sets share.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cstdint>
#include <vector>

#include "gridpuzzle/level.hpp"
#include "gridpuzzle/types.hpp"

namespace gridpuzzle {

// What a step did, for the renderer to animate
struct Event {
    enum class Type : uint8_t {
        PlayerMoved,   // from -> to
        PlayerBumped,  // tried to move from `from` toward `to` and couldn't
        ObjectMoved,   // `kind` from -> to
        ObjectRemoved, // `kind` at `from` (collected, fell in a hole, ...)
        Solved,        // the level's goals are met (an exit door opens)
        Unsolved,      // they aren't any more (an exit door shuts again)
        Left,          // the player walked into the exit or open door at `to`
    };
    Type type;
    uint8_t kind = kEmpty;
    Pos from{};
    Pos to{};
};
using Events = std::vector<Event>;

struct Traits {
    bool solid = false;    // stops the player and other objects
    bool pushable = false; // the player can push it (if it's solid)
    bool collectible = false;
};

class Rules {
  public:
    virtual ~Rules() = default;

    virtual Traits traits(uint8_t kind) const = 0;

    // True when the world moves on its own: the app then calls
    // Game::step(Dir::None) on a timer.
    virtual bool ticks_without_input() const { return false; }

    // Sets up counters in meta.aux etc. once, on the level's start state
    virtual void init(const Level &, State &) const {}

    // The player's move. Returns true when anything changed.
    virtual bool move(const Level &level, State &state, Dir dir, Events &events) const = 0;

    // The world's turn, after the player's move (or alone, when the world
    // ticks without input). Returns true when anything changed.
    virtual bool tick(const Level &, State &, Events &) const { return false; }

    virtual bool solved(const Level &level, const State &state) const = 0;

    // Whether something moving in `dir` may enter `p`, ignoring objects on
    // it. By default anything but walls, doorways and the void.
    virtual bool enterable(const Level &level, Pos p, Dir /*dir*/) const {
        const uint8_t f = level.floor_at(p);
        return f != tile::Void && f != tile::Wall && f != tile::Door;
    }

    // Doors. An entrance is open while the player stands in it, so it shuts
    // behind them for good once they step in (until undo or restart). An
    // exit is open while the level is solved. An open door always is.
    bool door_open(const Level &level, const State &state, const Door &door) const {
        switch (door.kind) {
        case Door::Kind::Entrance:
            return state.meta.player == door.pos;
        case Door::Kind::Exit:
            return solved(level, state);
        case Door::Kind::Open:
            return true;
        }
        return false;
    }

    // Whether the player moving in `dir` may enter `p`, ignoring objects: as
    // enterable(), and through an open doorway on the way out
    bool player_can_enter(const Level &level, const State &state, Pos p, Dir dir) const {
        if (level.floor_at(p) == tile::Door) {
            const Door *door = level.door_at(p);
            return door && door->kind != Door::Kind::Entrance && door->out == dir &&
                   door_open(level, state, *door);
        }
        return enterable(level, p, dir);
    }

    // The door the player has left by (stands in an exit or open door), or
    // nullptr
    static const Door *left_by(const Level &level, const State &state) {
        const Door *door = level.door_at(state.meta.player);
        return door && door->kind != Door::Kind::Entrance ? door : nullptr;
    }

    // Done with the level: left it, for a level with a way out; solved it,
    // for one without. Rule sets may override (e.g. Kye: out of lives).
    virtual bool finished(const Level &level, const State &state) const {
        return level.has_way_out() ? left_by(level, state) != nullptr : solved(level, state);
    }

    // Helpers for rule sets
    static uint8_t object_at(const Level &level, const State &state, Pos p) {
        return level.inside(p) ? state.cells[level.index(p)] : kEmpty;
    }
    static void set_object(const Level &level, State &state, Pos p, uint8_t kind) {
        if (level.inside(p))
            state.cells[level.index(p)] = kind;
    }

    // Pushes the row of pushable objects starting at `first` one cell in
    // `dir`, if it's at most `max_chain` long and the cell past it is
    // enterable and empty. Reports each object moved. Returns false (and
    // changes nothing) when it can't.
    bool push(const Level &level, State &state, Pos first, Dir dir, int max_chain,
              Events &events) const {
        Pos end = first;
        int n = 0;
        for (;;) {
            const uint8_t k = object_at(level, state, end);
            if (k == kEmpty)
                break;
            const Traits t = traits(k);
            if (!t.solid || !t.pushable)
                return false;
            if (++n > max_chain)
                return false;
            end = step(end, dir);
        }
        if (n == 0 || !enterable(level, end, dir))
            return false;
        // Move from the far end back, so nothing is overwritten
        const Dir back = opposite(dir);
        for (Pos to = end; to != first;) {
            const Pos from = step(to, back);
            const uint8_t k = object_at(level, state, from);
            set_object(level, state, to, k);
            set_object(level, state, from, kEmpty);
            events.push_back({Event::Type::ObjectMoved, k, from, to});
            to = from;
        }
        return true;
    }
};

} // namespace gridpuzzle
