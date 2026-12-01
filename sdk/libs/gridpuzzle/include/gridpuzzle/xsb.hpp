#pragma once

// Reading Sokoban levels in the common plain-text format:
//
//   #  wall          @  player          $  box          .  goal
//   *  box on goal   +  player on goal  space, - or _   floor
//
// gridpuzzle adds doorways in the outer wall (Level::doors), which plain
// Sokoban sets don't have:
//
//   E  entrance, with the player in it      X  exit      O  open door
//
// A doorway sits in the wall with the inside on one side and the outside on
// the other; its way out is away from the inside.
//
// The floor is what the player can reach from the start (boxes ignored);
// cells outside the walls become Void. A collection is levels separated by
// any other lines: blank lines, "; comments", and "Title: ..." lines, which
// name the level before them (or the next one, before any level has a map).
// Run-length encoded rows ("3#") aren't supported.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "gridpuzzle/level.hpp"
#include "gridpuzzle/sokoban.hpp"

namespace gridpuzzle::xsb {

namespace detail {

inline bool is_map_char(char c) {
    switch (c) {
    case '#':
    case '@':
    case '+':
    case '$':
    case '*':
    case '.':
    case ' ':
    case '-':
    case '_':
    case 'E':
    case 'X':
    case 'O':
        return true;
    default:
        return false;
    }
}

// A map row: only map characters, with at least one wall or doorway
inline bool is_map_line(std::string_view line) {
    bool wall = false;
    for (char c : line) {
        if (!is_map_char(c))
            return false;
        wall |= c == '#' || c == 'E' || c == 'X' || c == 'O';
    }
    return wall;
}

inline std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        lines.push_back(line);
        start = end + 1;
    }
    return lines;
}

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    return s;
}

} // namespace detail

// Parses one level from its map rows. On failure returns an empty Level and
// says why in `*error`.
inline Level parse_rows(const std::vector<std::string_view> &rows, std::string *error = nullptr) {
    auto fail = [&](const char *why) {
        if (error)
            *error = why;
        return Level{};
    };
    int width = 0;
    for (std::string_view r : rows)
        width = std::max(width, int(r.size()));
    const int height = int(rows.size());
    if (width == 0 || height == 0)
        return fail("no map");
    if (width > 255 || height > 255)
        return fail("map too big");

    Level level(width, height);
    std::vector<uint8_t> wall(size_t(width) * height, 0);
    std::vector<uint8_t> goal(size_t(width) * height, 0);
    std::vector<uint8_t> door(size_t(width) * height, 0); // a Door::Kind + 1
    int players = 0;
    Pos player{};
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < int(rows[y].size()); x++) {
            const Pos p{int16_t(x), int16_t(y)};
            const size_t i = level.index(p);
            switch (rows[y][x]) {
            case '#':
                wall[i] = 1;
                break;
            case '@':
                player = p;
                players++;
                break;
            case '+':
                player = p;
                players++;
                goal[i] = 1;
                break;
            case '$':
                level.set_start_object(p, sokoban::Box);
                break;
            case '*':
                level.set_start_object(p, sokoban::Box);
                goal[i] = 1;
                break;
            case '.':
                goal[i] = 1;
                break;
            case 'E':
                player = p;
                players++;
                door[i] = 1 + uint8_t(Door::Kind::Entrance);
                break;
            case 'X':
                door[i] = 1 + uint8_t(Door::Kind::Exit);
                break;
            case 'O':
                door[i] = 1 + uint8_t(Door::Kind::Open);
                break;
            default:
                break;
            }
        }
    }
    if (players != 1)
        return fail(players == 0 ? "no player" : "more than one player");
    level.set_start_player(player);

    // Flood the inside from a start cell; walls and doorways bound it. False
    // when it gets out of the map.
    std::vector<uint8_t> inside(wall.size(), 0);
    auto flood = [&](Pos from) {
        std::fill(inside.begin(), inside.end(), 0);
        std::vector<Pos> todo{from};
        inside[level.index(from)] = 1;
        while (!todo.empty()) {
            const Pos p = todo.back();
            todo.pop_back();
            for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
                const Pos n = step(p, d);
                if (!level.inside(n))
                    return false;
                const size_t i = level.index(n);
                if (wall[i] || door[i] || inside[i])
                    continue;
                inside[i] = 1;
                todo.push_back(n);
            }
        }
        return true;
    };
    if (!door[level.index(player)]) {
        if (!flood(player))
            return fail("not enclosed by walls");
    } else {
        // The player is in the entrance: the inside is the side of it whose
        // flood stays in
        bool found = false;
        for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
            const Pos n = step(player, d);
            if (level.inside(n) && !wall[level.index(n)] && !door[level.index(n)] && flood(n)) {
                found = true;
                break;
            }
        }
        if (!found)
            return fail("entrance doesn't open into an enclosed room");
    }

    // Each doorway: one side inside, the other its way out
    for (size_t i = 0; i < door.size(); i++) {
        if (!door[i])
            continue;
        const Pos p = level.pos(i);
        Dir in = Dir::None;
        int sides = 0;
        for (Dir d : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
            const Pos n = step(p, d);
            if (level.inside(n) && inside[level.index(n)]) {
                in = d;
                sides++;
            }
        }
        if (sides != 1)
            return fail("doorway not in the outer wall");
        const Pos beyond = step(p, opposite(in));
        if (level.inside(beyond) && wall[level.index(beyond)])
            return fail("doorway leads into a wall");
        level.doors.push_back({p, opposite(in), Door::Kind(door[i] - 1)});
    }

    int boxes = 0, goals = 0;
    for (size_t i = 0; i < wall.size(); i++) {
        const Pos p = level.pos(i);
        const bool box = level.start_object(p) == sokoban::Box;
        if (wall[i]) {
            level.set_floor(p, tile::Wall);
        } else if (door[i]) {
            level.set_floor(p, tile::Door);
        } else if (inside[i]) {
            level.set_floor(p, goal[i] ? tile::Goal : tile::Floor);
            boxes += box;
            goals += goal[i];
        } else if (box || goal[i]) {
            return fail("box or goal the player can't reach");
        }
    }
    if (goals == 0 && level.doors.empty())
        return fail("no goals");
    if (boxes < goals)
        return fail("fewer boxes than goals");
    if (error)
        error->clear();
    return level;
}

// One level from text that holds just its map
inline Level parse(std::string_view text, std::string *error = nullptr) {
    std::vector<std::string_view> rows;
    for (std::string_view line : detail::split_lines(text))
        if (detail::is_map_line(line))
            rows.push_back(line);
    return parse_rows(rows, error);
}

// Every level in a collection, in order. Levels that don't parse are
// skipped; `skipped` (if given) counts them.
inline std::vector<Level> parse_collection(std::string_view text, int *skipped = nullptr) {
    std::vector<Level> levels;
    std::vector<std::string_view> rows;
    std::string pending_title;
    bool title_for_last = false; // the last level hasn't been named yet
    if (skipped)
        *skipped = 0;

    auto finish = [&] {
        if (rows.empty())
            return;
        Level l = parse_rows(rows);
        rows.clear();
        if (l.empty()) {
            if (skipped)
                (*skipped)++;
            pending_title.clear();
            title_for_last = false;
            return;
        }
        l.title = std::move(pending_title);
        pending_title.clear();
        title_for_last = l.title.empty();
        levels.push_back(std::move(l));
    };

    for (std::string_view line : detail::split_lines(text)) {
        if (detail::is_map_line(line)) {
            rows.push_back(line);
            continue;
        }
        finish();
        const std::string_view t = detail::trim(line);
        if (t.size() >= 6 && t.substr(0, 6) == "Title:") {
            const std::string name(detail::trim(t.substr(6)));
            if (title_for_last && !levels.empty()) {
                levels.back().title = name;
                title_for_last = false;
            } else {
                pending_title = name;
            }
        }
    }
    finish();
    return levels;
}

} // namespace gridpuzzle::xsb
