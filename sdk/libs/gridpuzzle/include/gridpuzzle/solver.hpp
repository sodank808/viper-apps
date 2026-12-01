#pragma once

// A breadth-first solver for small levels: the fewest player moves that
// finish a level (solve it, or solve it and walk out of its exit, for a level
// with doors), as a move string (lurd.hpp). For checking that levels are
// solvable and for tests; it keeps every state it has seen, so it's meant
// for the host, or for a device on a level of a few boxes.
//
// Only for rule sets whose world doesn't tick on its own.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "gridpuzzle/level.hpp"
#include "gridpuzzle/rules.hpp"

namespace gridpuzzle {

struct SolveResult {
    bool solved = false;
    bool gave_up = false; // seen more than max_states, or a ticking rule set
    std::string moves;    // the solution, when solved
    size_t states = 0;    // states seen
};

inline SolveResult solve(const Rules &rules, const Level &level, size_t max_states = 200000) {
    SolveResult result;
    if (rules.ticks_without_input()) {
        result.gave_up = true;
        return result;
    }
    State start = level.start_state();
    rules.init(level, start);
    if (rules.finished(level, start)) {
        result.solved = true;
        return result;
    }

    // A state is its cells plus the player; the counters don't matter
    auto key_of = [](const State &s) {
        std::string k(s.cells.begin(), s.cells.end());
        k.append(reinterpret_cast<const char *>(&s.meta.player), sizeof s.meta.player);
        for (int32_t v : s.meta.aux)
            k.append(reinterpret_cast<const char *>(&v), sizeof v);
        return k;
    };
    struct Node {
        uint32_t parent;
        char letter;
        State state;
    };
    std::deque<Node> nodes; // stable addresses for the keys' views
    std::deque<std::string> keys;
    std::unordered_map<std::string_view, uint32_t> seen;

    nodes.push_back({UINT32_MAX, 0, start});
    keys.push_back(key_of(start));
    seen.emplace(keys.back(), 0);

    Events events;
    static constexpr char kLetters[] = "_udlr";
    for (size_t i = 0; i < nodes.size(); i++) {
        for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
            State next = nodes[i].state;
            events.clear();
            const uint32_t pushes = next.meta.pushes;
            if (!rules.move(level, next, d, events))
                continue;
            rules.tick(level, next, events);
            std::string key = key_of(next);
            if (seen.count(key))
                continue;
            char letter = kLetters[static_cast<int>(d)];
            if (next.meta.pushes != pushes)
                letter = char(letter - 'a' + 'A');
            nodes.push_back({uint32_t(i), letter, std::move(next)});
            keys.push_back(std::move(key));
            seen.emplace(keys.back(), uint32_t(nodes.size() - 1));
            if (rules.finished(level, nodes.back().state)) {
                for (uint32_t n = uint32_t(nodes.size() - 1); nodes[n].parent != UINT32_MAX;
                     n = nodes[n].parent)
                    result.moves.insert(result.moves.begin(), nodes[n].letter);
                result.solved = true;
                result.states = nodes.size();
                return result;
            }
            if (nodes.size() > max_states) {
                result.gave_up = true;
                result.states = nodes.size();
                return result;
            }
        }
        // Expanded nodes' states aren't needed again
        decltype(nodes[i].state.cells)().swap(nodes[i].state.cells);
    }
    result.states = nodes.size();
    return result;
}

} // namespace gridpuzzle
