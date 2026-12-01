#pragma once

// Whether a solved Sokoban room can be walked out of. With as many boxes as
// goals, the solved room always has a box on every goal, and those boxes can
// wall the player off from the exit: solve it from the wrong side and the
// exit opens out of reach. exit_reach() counts where the player can be when
// the last box lands, and how many of those cells can still walk to an exit.
// A room with a few such dead ends is a harder puzzle; one where most of
// them are is a trap. Quick enough for tests over every level (no search of
// the room's states); it counts cells, not how likely a player is to end up
// in each.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <vector>

#include "gridpuzzle/level.hpp"
#include "gridpuzzle/types.hpp"

namespace gridpuzzle::sokoban {

struct ExitReach {
    int positions = 0; // cells the player can be on when the room is solved
    int exitable = 0;  // those that can walk to an exit or open door from there
};

inline ExitReach exit_reach(const Level &level) {
    ExitReach r;
    const size_t n = level.floor().size();
    // With a box on every goal, the player walks only on plain floor. Label
    // each walkable region.
    std::vector<int> region(n, -1);
    std::vector<int> size;
    for (size_t i = 0; i < n; i++) {
        if (level.floor()[i] != tile::Floor || region[i] >= 0)
            continue;
        const int id = int(size.size());
        size.push_back(0);
        std::vector<Pos> todo{level.pos(i)};
        region[i] = id;
        while (!todo.empty()) {
            const Pos p = todo.back();
            todo.pop_back();
            size[id]++;
            for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
                const Pos q = step(p, d);
                if (level.floor_at(q) == tile::Floor && region[level.index(q)] < 0) {
                    region[level.index(q)] = id;
                    todo.push_back(q);
                }
            }
        }
    }
    auto region_at = [&](Pos p) {
        return level.floor_at(p) == tile::Floor ? region[level.index(p)] : -1;
    };

    // A region the last push can end in: the player pushes a box from C onto
    // the goal next to it, from the floor behind C, and stands on C. (C and
    // the cell behind it are plain floor: a goal there would be left empty.)
    std::vector<bool> ends(size.size(), false), out(size.size(), false);
    for (size_t i = 0; i < n; i++) {
        if (level.floor()[i] != tile::Goal)
            continue;
        const Pos goal = level.pos(i);
        for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
            const Pos c = step(goal, opposite(d));
            const int id = region_at(c);
            if (id >= 0 && region_at(step(c, opposite(d))) >= 0)
                ends[id] = true;
        }
    }
    // A region that reaches the cell inside an exit or open door
    for (const Door &d : level.doors) {
        if (d.kind == Door::Kind::Entrance)
            continue;
        const int id = region_at(step(d.pos, opposite(d.out)));
        if (id >= 0)
            out[id] = true;
    }
    for (size_t id = 0; id < size.size(); id++) {
        if (!ends[id])
            continue;
        r.positions += size[id];
        if (out[id])
            r.exitable += size[id];
    }
    return r;
}

} // namespace gridpuzzle::sokoban
