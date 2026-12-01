#pragma once

// Classic .kye ASCII level format (Python Kye / Colin Garbutt). A file starts
// with a level count, then each level is: title, hint, exit message, and a
// board of equal-length rows (classically 30 x 20). Character map matches
// Python Kye's KGame.cell_lookup. Spaces are empty floor; edge cells that are
// blank become walls when width/height match a bordered board.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "gridpuzzle/kye.hpp"
#include "gridpuzzle/level.hpp"

namespace gridpuzzle::kye {

struct LevelInfo {
    Level level;
    std::string hint;
    std::string exit_message;
};

namespace detail {

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

inline std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = i;
        while (j < text.size() && text[j] != '\n')
            j++;
        std::string_view line = text.substr(i, j - i);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        lines.push_back(line);
        i = j < text.size() ? j + 1 : j;
    }
    return lines;
}

// Maps a .kye character to floor and/or object. Returns false on unknown.
inline bool map_char(char c, uint8_t &floor_out, uint8_t &obj_out, bool &is_player) {
    floor_out = tile::Floor;
    obj_out = kEmpty;
    is_player = false;
    switch (c) {
    case ' ':
    case '.':
        return true;
    case 'K':
    case 'k':
        is_player = true;
        return true;
    case '*':
        obj_out = Diamond;
        return true;
    case 'e':
        obj_out = Earth;
        return true;
    case 'b':
        obj_out = Block;
        return true;
    case 'B':
        obj_out = RoundBlock;
        return true;
    case 'a':
        obj_out = TurnerCW;
        return true;
    case 'c':
        obj_out = TurnerCCW;
        return true;
    case 'S':
        obj_out = StickyH;
        return true;
    case 's':
        obj_out = StickyV;
        return true;
    case 'H':
        obj_out = BlackHole;
        return true;
    case 'r':
        obj_out = SliderR;
        return true;
    case 'l':
        obj_out = SliderL;
        return true;
    case 'u':
        obj_out = SliderU;
        return true;
    case 'd':
        obj_out = SliderD;
        return true;
    case '>':
        obj_out = RockyR;
        return true;
    case '<':
        obj_out = RockyL;
        return true;
    case '^':
        obj_out = RockyU;
        return true;
    case 'v':
        obj_out = RockyD;
        return true;
    case 'R':
        obj_out = BouncerR;
        return true;
    case 'L':
        obj_out = BouncerL;
        return true;
    case 'U':
        obj_out = BouncerU;
        return true;
    case 'D':
        obj_out = BouncerD;
        return true;
    case '}':
        obj_out = Timer3;
        return true;
    case '|':
        obj_out = Timer4;
        return true;
    case '{':
        obj_out = Timer5;
        return true;
    case 'z':
        obj_out = Timer6;
        return true;
    case 'y':
        obj_out = Timer7;
        return true;
    case 'x':
        obj_out = Timer8;
        return true;
    case 'w':
        obj_out = Timer9;
        return true;
    case 'A':
        obj_out = AutoSliderU; // facing set from x%4 after place
        return true;
    case 'F':
        obj_out = AutoRockyU;
        return true;
    case 'E':
        obj_out = BeastGnasher;
        return true;
    case 'T':
        obj_out = BeastTwister;
        return true;
    case '[':
        obj_out = BeastSpike;
        return true;
    case '~':
        obj_out = BeastSnake;
        return true;
    case 'C':
        obj_out = BeastBlob;
        return true;
    case 'f':
        floor_out = floor::OneWayR;
        return true;
    case 'g':
        floor_out = floor::OneWayL;
        return true;
    case 'i':
        floor_out = floor::OneWayU;
        return true;
    case 'h':
        floor_out = floor::OneWayD;
        return true;
    case '1':
        floor_out = floor::Wall1;
        return true;
    case '2':
        floor_out = floor::Wall2;
        return true;
    case '3':
        floor_out = floor::Wall3;
        return true;
    case '4':
        floor_out = floor::Wall4;
        return true;
    case '5':
        floor_out = tile::Wall;
        return true;
    case '6':
        floor_out = floor::Wall6;
        return true;
    case '7':
        floor_out = floor::Wall7;
        return true;
    case '8':
        floor_out = floor::Wall8;
        return true;
    case '9':
        floor_out = floor::Wall9;
        return true;
    default:
        return false;
    }
}

inline uint8_t auto_facing(uint8_t base_u, int x) {
    // Python Kye: setang(x % 4) -> 0 up, 1 left, 2 down, 3 right
    static const Dir kAng[] = {Dir::Up, Dir::Left, Dir::Down, Dir::Right};
    const bool rocky = is_auto_rocky(base_u);
    return with_dir(rocky ? AutoRockyR : AutoSliderR, kAng[x & 3]);
}

} // namespace detail

// Parse one level from title + hint + bye + board lines (no count line).
inline LevelInfo parse_level_lines(std::string_view title, std::string_view hint,
                                   std::string_view bye, const std::vector<std::string_view> &rows,
                                   std::string *error = nullptr) {
    LevelInfo info;
    if (rows.empty()) {
        if (error)
            *error = "empty board";
        return info;
    }
    const int height = int(rows.size());
    const int width = int(rows[0].size());
    if (width <= 0) {
        if (error)
            *error = "empty row";
        return info;
    }
    for (const auto &row : rows) {
        if (int(row.size()) != width) {
            if (error)
                *error = "ragged board";
            return info;
        }
    }

    Level level(width, height);
    level.title = std::string(detail::trim(title));
    info.hint = std::string(detail::trim(hint));
    info.exit_message = std::string(detail::trim(bye));
    bool have_player = false;

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            char c = rows[size_t(y)][size_t(x)];
            const bool edge = x == 0 || y == 0 || x == width - 1 || y == height - 1;
            if (c == ' ' && edge)
                c = '5';
            uint8_t fl = tile::Floor;
            uint8_t obj = kEmpty;
            bool player = false;
            if (!detail::map_char(c, fl, obj, player)) {
                if (error)
                    *error = std::string("unknown char '") + c + "'";
                return {};
            }
            if (edge && !is_wall_floor(fl) && fl != tile::Wall) {
                // Non-wall on the edge: force a square wall (Python Kye)
                fl = tile::Wall;
                obj = kEmpty;
                player = false;
            }
            level.set_floor({int16_t(x), int16_t(y)}, fl);
            if (is_auto_slider(obj) || is_auto_rocky(obj))
                obj = detail::auto_facing(obj, x);
            if (obj != kEmpty)
                level.set_start_object({int16_t(x), int16_t(y)}, obj);
            if (player) {
                level.set_start_player({int16_t(x), int16_t(y)});
                have_player = true;
            }
        }
    }
    if (!have_player)
        level.set_start_player({1, 1});
    info.level = std::move(level);
    return info;
}

// A single board (optional Title:/Hint:/Bye: headers above, or raw rows).
inline Level parse(std::string_view text, std::string *error = nullptr) {
    const auto lines = detail::split_lines(text);
    std::string_view title, hint, bye;
    std::vector<std::string_view> rows;
    for (std::string_view line : lines) {
        auto t = detail::trim(line);
        if (t.size() >= 6 && t.substr(0, 6) == "Title:") {
            title = detail::trim(t.substr(6));
            continue;
        }
        if (t.size() >= 5 && t.substr(0, 5) == "Hint:") {
            hint = detail::trim(t.substr(5));
            continue;
        }
        if (t.size() >= 4 && t.substr(0, 4) == "Bye:") {
            bye = detail::trim(t.substr(4));
            continue;
        }
        if (t.empty() && rows.empty())
            continue;
        if (t.empty())
            break;
        rows.push_back(line); // keep original width (spaces matter)
    }
    return parse_level_lines(title, hint, bye, rows, error).level;
}

// Classic .kye collection: optional count line, then title/hint/bye/board…
inline std::vector<LevelInfo> parse_collection(std::string_view text, int *skipped = nullptr) {
    if (skipped)
        *skipped = 0;
    const auto lines = detail::split_lines(text);
    size_t i = 0;
    // Optional leading count
    if (i < lines.size()) {
        auto t = detail::trim(lines[i]);
        bool all_digit = !t.empty();
        for (char c : t)
            if (!std::isdigit(static_cast<unsigned char>(c)))
                all_digit = false;
        if (all_digit)
            i++;
    }

    std::vector<LevelInfo> out;
    while (i < lines.size()) {
        // Skip blanks
        while (i < lines.size() && detail::trim(lines[i]).empty())
            i++;
        if (i >= lines.size())
            break;
        const std::string_view title = lines[i++];
        std::string_view hint, bye;
        if (i < lines.size())
            hint = lines[i++];
        if (i < lines.size())
            bye = lines[i++];

        std::vector<std::string_view> rows;
        // Classic boards are 20 rows; also accept until blank or EOF. If the
        // next non-empty line after a short board looks like a new title
        // (no walls), stop — but prefer reading equal-width runs.
        int expect = 20;
        // Peek: if fewer than 20 lines remain with content, take what's there
        while (i < lines.size() && int(rows.size()) < expect) {
            if (detail::trim(lines[i]).empty() && !rows.empty()) {
                // Blank ends a non-classic (short) board
                if (int(rows.size()) != 20)
                    break;
            }
            if (detail::trim(lines[i]).empty()) {
                i++;
                if (!rows.empty())
                    break;
                continue;
            }
            // New level title heuristic: after at least one row, a line with
            // no wall digits and shorter than the board width that isn't a
            // board row — handled by requiring equal width
            if (!rows.empty() && lines[i].size() != rows[0].size())
                break;
            rows.push_back(lines[i++]);
        }
        std::string err;
        LevelInfo info = parse_level_lines(title, hint, bye, rows, &err);
        if (info.level.empty()) {
            if (skipped)
                (*skipped)++;
            continue;
        }
        out.push_back(std::move(info));
    }
    return out;
}

inline std::vector<Level> parse_levels(std::string_view text, int *skipped = nullptr) {
    auto infos = parse_collection(text, skipped);
    std::vector<Level> levels;
    levels.reserve(infos.size());
    for (auto &info : infos)
        levels.push_back(std::move(info.level));
    return levels;
}

} // namespace gridpuzzle::kye
