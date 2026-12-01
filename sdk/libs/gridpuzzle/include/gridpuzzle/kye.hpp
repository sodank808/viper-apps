#pragma once

// Kye: collect every diamond on a real-time block-pushing grid. Object kinds,
// the player's move, and the world's tick (sliders, rockies, bouncers,
// stickies, timers, shooters, beasts, black holes). No diagonal movement
// (same as the PuzzleScript port). Levels come from kye_format.hpp.
//
// Tick scan: row-major; each object acts at most once per tick. Frequencies
// match Python Kye (benley/kye): sliders/rockies/stickies every tick,
// beasts every 3, black holes every 5, bouncers every 5, shooters every 7.
// Timers drop one display count every 10 ticks.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "gridpuzzle/rules.hpp"

namespace gridpuzzle::kye {

// --- Object kinds (0 is empty) ---
constexpr uint8_t Diamond = 1;
constexpr uint8_t Earth = 2;
constexpr uint8_t Block = 3;
constexpr uint8_t RoundBlock = 4;
constexpr uint8_t TurnerCW = 5; // turns incoming slider/rocky clockwise
constexpr uint8_t TurnerCCW = 6;
constexpr uint8_t StickyH = 7; // magnet, active on left/right
constexpr uint8_t StickyV = 8; // magnet, active on up/down
constexpr uint8_t BlackHole = 9;
constexpr uint8_t BlackHoleBusy1 = 10; // just swallowed; counts down to BlackHole
constexpr uint8_t BlackHoleBusy2 = 11;
constexpr uint8_t BlackHoleBusy3 = 12;
constexpr uint8_t BlackHoleBusy4 = 13;

constexpr uint8_t SliderR = 14;
constexpr uint8_t SliderL = 15;
constexpr uint8_t SliderU = 16;
constexpr uint8_t SliderD = 17;
constexpr uint8_t RockyR = 18;
constexpr uint8_t RockyL = 19;
constexpr uint8_t RockyU = 20;
constexpr uint8_t RockyD = 21;
constexpr uint8_t BouncerR = 22;
constexpr uint8_t BouncerL = 23;
constexpr uint8_t BouncerU = 24;
constexpr uint8_t BouncerD = 25;

constexpr uint8_t Timer3 = 26;
constexpr uint8_t Timer4 = 27;
constexpr uint8_t Timer5 = 28;
constexpr uint8_t Timer6 = 29;
constexpr uint8_t Timer7 = 30;
constexpr uint8_t Timer8 = 31;
constexpr uint8_t Timer9 = 32;

constexpr uint8_t AutoSliderR = 33;
constexpr uint8_t AutoSliderL = 34;
constexpr uint8_t AutoSliderU = 35;
constexpr uint8_t AutoSliderD = 36;
constexpr uint8_t AutoRockyR = 37;
constexpr uint8_t AutoRockyL = 38;
constexpr uint8_t AutoRockyU = 39;
constexpr uint8_t AutoRockyD = 40;

constexpr uint8_t BeastGnasher = 41;
constexpr uint8_t BeastTwister = 42;
constexpr uint8_t BeastSpike = 43;
constexpr uint8_t BeastSnake = 44;
constexpr uint8_t BeastBlob = 45;

// --- Floor tiles (from kFirstRuleFloor) ---
namespace floor {
constexpr uint8_t OneWayR = tile::kFirstRuleFloor + 0; // allows entering toward Right
constexpr uint8_t OneWayL = tile::kFirstRuleFloor + 1;
constexpr uint8_t OneWayU = tile::kFirstRuleFloor + 2;
constexpr uint8_t OneWayD = tile::kFirstRuleFloor + 3;
// Round wall corners: numeric-keypad roundness (1=SW … 9=NE); 5 is tile::Wall
constexpr uint8_t Wall1 = tile::kFirstRuleFloor + 4;
constexpr uint8_t Wall2 = tile::kFirstRuleFloor + 5;
constexpr uint8_t Wall3 = tile::kFirstRuleFloor + 6;
constexpr uint8_t Wall4 = tile::kFirstRuleFloor + 7;
constexpr uint8_t Wall6 = tile::kFirstRuleFloor + 8;
constexpr uint8_t Wall7 = tile::kFirstRuleFloor + 9;
constexpr uint8_t Wall8 = tile::kFirstRuleFloor + 10;
constexpr uint8_t Wall9 = tile::kFirstRuleFloor + 11;
} // namespace floor

// Meta::aux: [0] diamonds left, [1] lives (extras; start 3), [2] death cooldown,
// [3] packed spawn (x | y<<16) for respawn.
constexpr int kAuxGems = 0;
constexpr int kAuxLives = 1;
constexpr int kAuxDeath = 2;
constexpr int kAuxSpawn = 3;
constexpr int kStartingLives = 3;
constexpr int kDeathCooldown = 8;

inline bool is_wall_floor(uint8_t f) {
    return f == tile::Wall || (f >= floor::Wall1 && f <= floor::Wall9);
}

inline bool is_one_way(uint8_t f) { return f >= floor::OneWayR && f <= floor::OneWayD; }

inline Dir one_way_dir(uint8_t f) {
    switch (f) {
    case floor::OneWayR:
        return Dir::Right;
    case floor::OneWayL:
        return Dir::Left;
    case floor::OneWayU:
        return Dir::Up;
    case floor::OneWayD:
        return Dir::Down;
    default:
        return Dir::None;
    }
}

// Keypad roundness: 0 = square, 5 = fully round, else corner mask 1..9
inline int wall_roundness(uint8_t f) {
    if (f == tile::Wall)
        return 0;
    if (f == floor::Wall1)
        return 1;
    if (f == floor::Wall2)
        return 2;
    if (f == floor::Wall3)
        return 3;
    if (f == floor::Wall4)
        return 4;
    if (f == floor::Wall6)
        return 6;
    if (f == floor::Wall7)
        return 7;
    if (f == floor::Wall8)
        return 8;
    if (f == floor::Wall9)
        return 9;
    return 0;
}

inline bool is_slider(uint8_t k) { return k >= SliderR && k <= SliderD; }
inline bool is_rocky(uint8_t k) { return k >= RockyR && k <= RockyD; }
inline bool is_bouncer(uint8_t k) { return k >= BouncerR && k <= BouncerD; }
inline bool is_beast(uint8_t k) { return k >= BeastGnasher && k <= BeastBlob; }
inline bool is_timer(uint8_t k) { return k >= Timer3 && k <= Timer9; }
inline bool is_auto_slider(uint8_t k) { return k >= AutoSliderR && k <= AutoSliderD; }
inline bool is_auto_rocky(uint8_t k) { return k >= AutoRockyR && k <= AutoRockyD; }
inline bool is_black_hole(uint8_t k) {
    return k == BlackHole || (k >= BlackHoleBusy1 && k <= BlackHoleBusy4);
}
inline bool is_sticky(uint8_t k) { return k == StickyH || k == StickyV; }

inline Dir kind_dir(uint8_t k) {
    switch (k) {
    case SliderR:
    case RockyR:
    case BouncerR:
    case AutoSliderR:
    case AutoRockyR:
        return Dir::Right;
    case SliderL:
    case RockyL:
    case BouncerL:
    case AutoSliderL:
    case AutoRockyL:
        return Dir::Left;
    case SliderU:
    case RockyU:
    case BouncerU:
    case AutoSliderU:
    case AutoRockyU:
        return Dir::Up;
    case SliderD:
    case RockyD:
    case BouncerD:
    case AutoSliderD:
    case AutoRockyD:
        return Dir::Down;
    default:
        return Dir::None;
    }
}

inline uint8_t with_dir(uint8_t base_r, Dir d) {
    switch (d) {
    case Dir::Right:
        return base_r;
    case Dir::Left:
        return uint8_t(base_r + 1);
    case Dir::Up:
        return uint8_t(base_r + 2);
    case Dir::Down:
        return uint8_t(base_r + 3);
    default:
        return base_r;
    }
}

inline uint8_t turn_cw(uint8_t k) {
    const Dir d = kind_dir(k);
    Dir n = Dir::None;
    switch (d) {
    case Dir::Right:
        n = Dir::Down;
        break;
    case Dir::Down:
        n = Dir::Left;
        break;
    case Dir::Left:
        n = Dir::Up;
        break;
    case Dir::Up:
        n = Dir::Right;
        break;
    default:
        return k;
    }
    if (is_slider(k))
        return with_dir(SliderR, n);
    if (is_rocky(k))
        return with_dir(RockyR, n);
    return k;
}

inline uint8_t turn_ccw(uint8_t k) {
    const Dir d = kind_dir(k);
    Dir n = Dir::None;
    switch (d) {
    case Dir::Right:
        n = Dir::Up;
        break;
    case Dir::Up:
        n = Dir::Left;
        break;
    case Dir::Left:
        n = Dir::Down;
        break;
    case Dir::Down:
        n = Dir::Right;
        break;
    default:
        return k;
    }
    if (is_slider(k))
        return with_dir(SliderR, n);
    if (is_rocky(k))
        return with_dir(RockyR, n);
    return k;
}

inline int object_roundness(uint8_t k) {
    if (k == RoundBlock || is_rocky(k))
        return 5;
    return 0;
}

inline uint32_t xorshift32(uint32_t &s) {
    if (s == 0)
        s = 1;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

inline int rand_n(State &state, int n) {
    if (n <= 1)
        return 0;
    return int(xorshift32(state.meta.rng) % uint32_t(n));
}

class Rules : public gridpuzzle::Rules {
  public:
    Traits traits(uint8_t kind) const override {
        switch (kind) {
        case Diamond:
        case Earth:
            return {false, false, true};
        case Block:
        case RoundBlock:
        case TurnerCW:
        case TurnerCCW:
        case StickyH:
        case StickyV:
            return {true, true, false};
        case BlackHole:
        case BlackHoleBusy1:
        case BlackHoleBusy2:
        case BlackHoleBusy3:
        case BlackHoleBusy4:
            return {true, false, false};
        default:
            break;
        }
        if (is_slider(kind) || is_rocky(kind) || is_bouncer(kind) || is_timer(kind) ||
            is_auto_slider(kind) || is_auto_rocky(kind))
            return {true, true, false};
        if (is_beast(kind))
            return {true, false, false};
        return {};
    }

    bool ticks_without_input() const override { return true; }

    void init(const Level &level, State &state) const override {
        int gems = 0;
        for (uint8_t k : state.cells)
            if (k == Diamond)
                gems++;
        // No diamonds: not a win board (keep -1 so solved() stays false)
        state.meta.aux[kAuxGems] = gems > 0 ? gems : -1;
        state.meta.aux[kAuxLives] = kStartingLives;
        state.meta.aux[kAuxDeath] = 0;
        state.meta.aux[kAuxSpawn] =
            int32_t(uint16_t(state.meta.player.x)) | (int32_t(uint16_t(state.meta.player.y)) << 16);
        if (state.meta.rng == 0)
            state.meta.rng = 0xC0FFEEu ^ uint32_t(level.width() * 131 + level.height());
    }

    bool enterable(const Level &level, Pos p, Dir dir) const override {
        const uint8_t f = level.floor_at(p);
        if (f == tile::Void || is_wall_floor(f))
            return false;
        if (is_one_way(f))
            return dir == one_way_dir(f); // objects use object_enterable instead
        return f == tile::Floor || f == tile::Goal || f == tile::Door || f >= tile::kFirstRuleFloor;
    }

    // Floors objects may enter (one-ways always block non-player)
    bool object_enterable(const Level &level, Pos p) const {
        const uint8_t f = level.floor_at(p);
        if (f == tile::Void || is_wall_floor(f) || is_one_way(f))
            return false;
        return true;
    }

    bool move(const Level &level, State &state, Dir dir, Events &events) const override {
        if (dir == Dir::None || state.meta.aux[kAuxDeath] > 0)
            return false;
        Meta &m = state.meta;
        m.facing = dir;
        const Pos to = step(m.player, dir);
        if (!player_may_enter(level, state, to, dir)) {
            events.push_back({Event::Type::PlayerBumped, kEmpty, m.player, to});
            return false;
        }

        const uint8_t ahead = object_at(level, state, to);
        if (ahead == Diamond || ahead == Earth) {
            set_object(level, state, to, kEmpty);
            events.push_back({Event::Type::ObjectRemoved, ahead, to, to});
            if (ahead == Diamond) {
                m.aux[kAuxGems] = std::max(int32_t(0), m.aux[kAuxGems] - 1);
            }
        } else if (is_black_hole(ahead)) {
            if (!hole_can_swallow(ahead)) {
                events.push_back({Event::Type::PlayerBumped, kEmpty, m.player, to});
                return false;
            }
            // Fall in: lose a life at `to`, then respawn
            events.push_back({Event::Type::PlayerMoved, kEmpty, m.player, to});
            m.player = to;
            m.moves++;
            kill_player(level, state, events);
            return true;
        } else if (ahead != kEmpty) {
            if (!traits(ahead).pushable || !push_one(level, state, to, dir, events)) {
                events.push_back({Event::Type::PlayerBumped, kEmpty, m.player, to});
                return false;
            }
            m.pushes++;
        }

        events.push_back({Event::Type::PlayerMoved, kEmpty, m.player, to});
        m.player = to;
        m.moves++;
        return true;
    }

    bool tick(const Level &level, State &state, Events &events) const override {
        bool changed = false;
        if (state.meta.aux[kAuxDeath] > 0) {
            state.meta.aux[kAuxDeath]--;
            changed = true;
            if (state.meta.aux[kAuxDeath] == 0 && state.meta.aux[kAuxLives] >= 0)
                respawn(level, state, events);
            return changed;
        }

        // Magnets first: pull stickables, then magnets toward the player
        changed |= tick_magnets(level, state, events);

        const size_t n = state.cells.size();
        std::vector<uint8_t> acted(n, 0);

        // Timers (every tick's "second" slice)
        for (size_t i = 0; i < n; i++) {
            const uint8_t k = state.cells[i];
            if (!is_timer(k))
                continue;
            if ((state.meta.ticks % 10) != 0)
                continue;
            const Pos p = level.pos(i);
            if (k == Timer3) {
                set_object(level, state, p, kEmpty);
                events.push_back({Event::Type::ObjectRemoved, k, p, p});
            } else {
                set_object(level, state, p, uint8_t(k - 1));
                events.push_back({Event::Type::ObjectMoved, k, p, p}); // flash
            }
            changed = true;
        }

        // Black-hole busy countdown
        if ((state.meta.ticks % 5) == 0) {
            for (size_t i = 0; i < n; i++) {
                const uint8_t k = state.cells[i];
                if (k < BlackHoleBusy1 || k > BlackHoleBusy4)
                    continue;
                const Pos p = level.pos(i);
                if (k == BlackHoleBusy1)
                    set_object(level, state, p, BlackHole);
                else
                    set_object(level, state, p, uint8_t(k - 1));
                changed = true;
            }
        }

        // Sliders and rockies every tick
        for (size_t i = 0; i < n; i++) {
            if (acted[i])
                continue;
            const uint8_t k = state.cells[i];
            if (!is_slider(k) && !is_rocky(k))
                continue;
            if (try_advance_slider(level, state, level.pos(i), k, events, acted))
                changed = true;
        }

        // Bouncers every 5 ticks
        if ((state.meta.ticks % 5) == 0) {
            for (size_t i = 0; i < n; i++) {
                if (acted[i])
                    continue;
                const uint8_t k = state.cells[i];
                if (!is_bouncer(k))
                    continue;
                if (try_bouncer(level, state, level.pos(i), k, events, acted))
                    changed = true;
            }
        }

        // Shooters every 7 ticks: rotate, maybe spawn
        if ((state.meta.ticks % 7) == 0) {
            for (size_t i = 0; i < n; i++) {
                uint8_t k = state.cells[i];
                if (!is_auto_slider(k) && !is_auto_rocky(k))
                    continue;
                const Pos p = level.pos(i);
                const bool rocky = is_auto_rocky(k);
                const Dir d = kind_dir(k);
                const Dir rotated = rotate_cw_dir(d);
                const uint8_t nk = with_dir(rocky ? AutoRockyR : AutoSliderR, rotated);
                set_object(level, state, p, nk);
                changed = true;
                // Spawn along the new facing when the cell is empty
                const Pos sp = step(p, rotated);
                if (object_enterable(level, sp) && object_at(level, state, sp) == kEmpty &&
                    !is_player(state, sp)) {
                    const uint8_t shot = with_dir(rocky ? RockyR : SliderR, rotated);
                    set_object(level, state, sp, shot);
                    events.push_back({Event::Type::ObjectMoved, shot, p, sp});
                    if (size_t(level.index(sp)) < acted.size())
                        acted[level.index(sp)] = 1;
                    changed = true;
                }
            }
        }

        // Beasts every 3 ticks
        if ((state.meta.ticks % 3) == 0) {
            for (size_t i = 0; i < n; i++) {
                if (acted[i])
                    continue;
                const uint8_t k = state.cells[i];
                if (!is_beast(k))
                    continue;
                if (try_beast(level, state, level.pos(i), k, events, acted))
                    changed = true;
            }
        }

        if (state.meta.aux[kAuxDeath] == 0 && beast_adjacent(level, state, state.meta.player)) {
            kill_player(level, state, events);
            changed = true;
        }
        return changed;
    }

    bool solved(const Level &, const State &state) const override {
        return state.meta.aux[kAuxGems] == 0 && state.meta.aux[kAuxLives] >= 0 &&
               state.meta.aux[kAuxDeath] == 0;
    }

    // Game over: lives exhausted after death cooldown
    bool finished(const Level &level, const State &state) const override {
        if (state.meta.aux[kAuxLives] < 0 && state.meta.aux[kAuxDeath] == 0)
            return true;
        return gridpuzzle::Rules::finished(level, state);
    }

  private:
    static bool is_player(const State &state, Pos p) { return state.meta.player == p; }

    static bool hole_can_swallow(uint8_t k) { return k == BlackHole; }

    bool player_may_enter(const Level &level, const State &state, Pos p, Dir dir) const {
        if (!level.inside(p))
            return false;
        const uint8_t f = level.floor_at(p);
        if (is_wall_floor(f) || f == tile::Void)
            return false;
        if (is_one_way(f) && dir != one_way_dir(f))
            return false;
        return true;
    }

    // Push a single pushable (Kye pushes one at a time)
    bool push_one(const Level &level, State &state, Pos first, Dir dir, Events &events) const {
        const uint8_t k = object_at(level, state, first);
        if (k == kEmpty || !traits(k).pushable)
            return false;
        const Pos to = step(first, dir);
        if (!object_enterable(level, to) || is_player(state, to))
            return false;
        const uint8_t dest = object_at(level, state, to);
        if (dest == kEmpty) {
            set_object(level, state, to, k);
            set_object(level, state, first, kEmpty);
            events.push_back({Event::Type::ObjectMoved, k, first, to});
            return true;
        }
        if (is_black_hole(dest) && hole_can_swallow(dest)) {
            set_object(level, state, first, kEmpty);
            events.push_back({Event::Type::ObjectRemoved, k, first, to});
            set_object(level, state, to, BlackHoleBusy4);
            return true;
        }
        return false;
    }

    int roundness_at(const Level &level, const State &state, Pos p) const {
        if (!level.inside(p))
            return 0;
        const uint8_t o = object_at(level, state, p);
        if (o != kEmpty)
            return object_roundness(o);
        return wall_roundness(level.floor_at(p));
    }

    bool cell_free_for_object(const Level &level, const State &state, Pos p) const {
        if (!object_enterable(level, p) || is_player(state, p))
            return false;
        return object_at(level, state, p) == kEmpty;
    }

    bool try_advance_slider(const Level &level, State &state, Pos p, uint8_t k, Events &events,
                            std::vector<uint8_t> &acted) const {
        const Dir d = kind_dir(k);
        const Pos to = step(p, d);
        const uint8_t ahead = level.inside(to) ? object_at(level, state, to) : uint8_t(0xFF);

        if (cell_free_for_object(level, state, to)) {
            return move_obj(level, state, p, to, k, events, acted);
        }
        if (level.inside(to) && is_black_hole(ahead) && hole_can_swallow(ahead)) {
            set_object(level, state, p, kEmpty);
            events.push_back({Event::Type::ObjectRemoved, k, p, to});
            set_object(level, state, to, BlackHoleBusy4);
            acted[level.index(p)] = 1;
            return true;
        }
        if (level.inside(to) && (ahead == TurnerCW || ahead == TurnerCCW)) {
            const uint8_t nk = ahead == TurnerCW ? turn_cw(k) : turn_ccw(k);
            set_object(level, state, p, nk);
            acted[level.index(p)] = 1;
            return true;
        }
        // Rocky roll around rounded obstacles
        if (is_rocky(k) && level.inside(to)) {
            const int tr = roundness_at(level, state, to);
            if (tr != 0) {
                Pos roll = rocky_deflect(level, state, p, d, tr);
                if (roll.x >= 0 && cell_free_for_object(level, state, roll))
                    return move_obj(level, state, p, roll, with_dir(RockyR, d), events, acted);
            }
        }
        acted[level.index(p)] = 1;
        return false;
    }

    // Returns a valid Pos to roll into, or {-1,-1}
    Pos rocky_deflect(const Level &level, State &state, Pos p, Dir d, int tr) const {
        // Simplified from Python Kye: try the two perpendicular cells past the
        // obstacle's rounded corner when free.
        bool plus = false, minus = false;
        const int dx = offset(d).x;
        const int dy = offset(d).y;
        if (dx != 0) {
            if (tr % 3 == 2 || (tr + dx) % 3 == 2) {
                minus = tr > 3;
                plus = tr < 7;
            } else if (tr == 5) {
                plus = minus = true;
            }
        } else {
            int t = tr;
            if (t < 4 || t > 6)
                t -= 3 * dy;
            if (t == 4)
                minus = true;
            else if (t == 5)
                plus = minus = true;
            else if (t == 6)
                plus = true;
        }
        if (dx != 0) {
            if (plus &&
                (!cell_free_for_object(level, state, {p.x, int16_t(p.y + 1)}) ||
                 !cell_free_for_object(level, state, {int16_t(p.x + dx), int16_t(p.y + 1)})))
                plus = false;
            if (minus &&
                (!cell_free_for_object(level, state, {p.x, int16_t(p.y - 1)}) ||
                 !cell_free_for_object(level, state, {int16_t(p.x + dx), int16_t(p.y - 1)})))
                minus = false;
        } else {
            if (plus &&
                (!cell_free_for_object(level, state, {int16_t(p.x + 1), p.y}) ||
                 !cell_free_for_object(level, state, {int16_t(p.x + 1), int16_t(p.y + dy)})))
                plus = false;
            if (minus &&
                (!cell_free_for_object(level, state, {int16_t(p.x - 1), p.y}) ||
                 !cell_free_for_object(level, state, {int16_t(p.x - 1), int16_t(p.y + dy)})))
                minus = false;
        }
        if (!plus && !minus)
            return {-1, -1};
        if (plus && minus) {
            if (rand_n(state, 2) == 0)
                plus = false;
            else
                minus = false;
        }
        if (dx != 0)
            return {int16_t(p.x + dx), int16_t(p.y + (plus ? 1 : -1))};
        return {int16_t(p.x + (plus ? 1 : -1)), int16_t(p.y + dy)};
    }

    bool try_bouncer(const Level &level, State &state, Pos p, uint8_t k, Events &events,
                     std::vector<uint8_t> &acted) const {
        const Dir d = kind_dir(k);
        const Pos to = step(p, d);
        if (cell_free_for_object(level, state, to))
            return move_obj(level, state, p, to, k, events, acted);
        if (level.inside(to) && is_black_hole(object_at(level, state, to)) &&
            hole_can_swallow(object_at(level, state, to))) {
            set_object(level, state, p, kEmpty);
            events.push_back({Event::Type::ObjectRemoved, k, p, to});
            set_object(level, state, to, BlackHoleBusy4);
            acted[level.index(p)] = 1;
            return true;
        }
        // Nudge whatever is ahead, then reverse
        if (level.inside(to) && object_at(level, state, to) != kEmpty)
            push_one(level, state, to, d, events);
        const Dir back = opposite(d);
        const uint8_t nk = with_dir(BouncerR, back);
        set_object(level, state, p, nk);
        acted[level.index(p)] = 1;
        return true;
    }

    bool try_beast(const Level &level, State &state, Pos p, uint8_t k, Events &events,
                   std::vector<uint8_t> &acted) const {
        Pos target = p;
        const bool wander = rand_n(state, 2) == 0;
        if (wander) {
            const int r = rand_n(state, 5);
            if (r == 4) {
                acted[level.index(p)] = 1;
                return false;
            }
            static const Dir kDirs[] = {Dir::Left, Dir::Right, Dir::Up, Dir::Down};
            target = step(p, kDirs[r]);
        } else {
            const Pos ky = state.meta.player;
            const int dx = ky.x - p.x;
            const int dy = ky.y - p.y;
            if (dy != 0)
                target = {p.x, int16_t(p.y + (dy > 0 ? 1 : -1))};
            else if (dx != 0)
                target = {int16_t(p.x + (dx > 0 ? 1 : -1)), p.y};
        }
        if (cell_free_for_object(level, state, target))
            return move_obj(level, state, p, target, k, events, acted);
        if (wander && level.inside(target) && is_black_hole(object_at(level, state, target)) &&
            hole_can_swallow(object_at(level, state, target))) {
            set_object(level, state, p, kEmpty);
            events.push_back({Event::Type::ObjectRemoved, k, p, target});
            set_object(level, state, target, BlackHoleBusy4);
            acted[level.index(p)] = 1;
            return true;
        }
        // Try the other axis toward Kye
        if (!wander) {
            const Pos ky = state.meta.player;
            Pos alt = p;
            if (target.x == p.x && ky.x != p.x)
                alt = {int16_t(p.x + (ky.x > p.x ? 1 : -1)), p.y};
            else if (target.y == p.y && ky.y != p.y)
                alt = {p.x, int16_t(p.y + (ky.y > p.y ? 1 : -1))};
            if (alt != p && cell_free_for_object(level, state, alt))
                return move_obj(level, state, p, alt, k, events, acted);
        }
        acted[level.index(p)] = 1;
        return false;
    }

    bool move_obj(const Level &level, State &state, Pos from, Pos to, uint8_t k, Events &events,
                  std::vector<uint8_t> &acted) const {
        set_object(level, state, to, k);
        set_object(level, state, from, kEmpty);
        events.push_back({Event::Type::ObjectMoved, k, from, to});
        acted[level.index(from)] = 1;
        if (level.inside(to))
            acted[level.index(to)] = 1;
        return true;
    }

    static Dir rotate_cw_dir(Dir d) {
        switch (d) {
        case Dir::Right:
            return Dir::Down;
        case Dir::Down:
            return Dir::Left;
        case Dir::Left:
            return Dir::Up;
        case Dir::Up:
            return Dir::Right;
        default:
            return Dir::Up;
        }
    }

    bool beast_adjacent(const Level &level, const State &state, Pos p) const {
        static const Dir kDirs[] = {Dir::Up, Dir::Down, Dir::Left, Dir::Right};
        for (Dir d : kDirs) {
            const Pos n = step(p, d);
            if (level.inside(n) && is_beast(object_at(level, state, n)))
                return true;
        }
        return false;
    }

    void kill_player(const Level &, State &state, Events &) const {
        state.meta.aux[kAuxLives]--;
        state.meta.aux[kAuxDeath] = kDeathCooldown;
    }

    void respawn(const Level &level, State &state, Events &) const {
        const int32_t pack = state.meta.aux[kAuxSpawn];
        Pos spawn{int16_t(pack & 0xffff), int16_t((pack >> 16) & 0xffff)};
        // Spiral out if blocked
        if (!cell_free_for_object(level, state, spawn) &&
            object_at(level, state, spawn) != kEmpty) {
            bool found = false;
            for (int r = 0; r < 20 && !found; r++) {
                for (int dy = -r; dy <= r && !found; dy++) {
                    for (int dx = -r; dx <= r && !found; dx++) {
                        Pos c{int16_t(spawn.x + dx), int16_t(spawn.y + dy)};
                        if (cell_free_for_object(level, state, c)) {
                            spawn = c;
                            found = true;
                        }
                    }
                }
            }
        }
        // Clear anything on the spawn (shouldn't happen often)
        if (object_at(level, state, spawn) != kEmpty)
            set_object(level, state, spawn, kEmpty);
        state.meta.player = spawn;
    }

    // Magnet pull: stickables one cell from an active face are held; two cells
    // with a gap are pulled into the gap. Stickies also slide toward Kye.
    bool tick_magnets(const Level &level, State &state, Events &events) const {
        bool changed = false;
        const size_t n = state.cells.size();
        std::vector<uint8_t> moved(n, 0);

        // Stickies toward Kye
        for (size_t i = 0; i < n; i++) {
            const uint8_t k = state.cells[i];
            if (!is_sticky(k) || moved[i])
                continue;
            const Pos p = level.pos(i);
            const Dir axis = k == StickyH ? Dir::Right : Dir::Down; // axis of activity
            const Pos ky = state.meta.player;
            for (int sign : {-1, 1}) {
                const Dir d = sign < 0 ? opposite(axis) : axis;
                // Only along the magnet's active axis
                if (k == StickyH && ky.y != p.y)
                    continue;
                if (k == StickyV && ky.x != p.x)
                    continue;
                const Pos mid = step(p, d);
                const Pos far = step(mid, d);
                if (far == ky && cell_free_for_object(level, state, mid)) {
                    changed |= move_obj(level, state, p, mid, k, events, moved);
                    break;
                }
            }
        }

        // Pull other stickables
        for (size_t i = 0; i < n; i++) {
            if (moved[i])
                continue;
            const uint8_t k = state.cells[i];
            if (k == kEmpty || is_sticky(k) || is_black_hole(k) || k == Diamond || k == Earth)
                continue;
            if (!traits(k).solid)
                continue;
            // Timers and autos are "quick magnetable"; beasts/bouncers too
            const Pos p = level.pos(i);
            Pos pull = magnet_pull_target(level, state, p, k);
            if (pull.x >= 0 && cell_free_for_object(level, state, pull))
                changed |= move_obj(level, state, p, pull, k, events, moved);
        }
        return changed;
    }

    // Where `p` would be pulled, or {-1,-1}. Stuck on a magnet returns p (no move).
    Pos magnet_pull_target(const Level &level, const State &state, Pos p, uint8_t self) const {
        bool stuck = false;
        Pos dest = {-1, -1};
        static const Dir kDirs[] = {Dir::Left, Dir::Right, Dir::Up, Dir::Down};
        for (Dir d : kDirs) {
            const Pos near = step(p, d);
            const uint8_t a = object_at(level, state, near);
            if (is_sticky(a) && sticky_faces(a, d)) {
                stuck = true;
                continue;
            }
            if (a != kEmpty)
                continue;
            const Pos far = step(near, d);
            const uint8_t b = object_at(level, state, far);
            if (is_sticky(b) && sticky_faces(b, d)) {
                // Magnets only pull other magnets on the inactive sides
                if (is_sticky(self) && sticky_faces(self, d))
                    continue;
                dest = near;
            }
        }
        if (dest.x >= 0)
            return dest;
        (void)stuck;
        return {-1, -1};
    }

    // True when the magnet at the far cell is active toward us (we approached
    // along `from_us`, the direction from us to the magnet).
    static bool sticky_faces(uint8_t sticky, Dir from_us) {
        if (sticky == StickyH)
            return from_us == Dir::Left || from_us == Dir::Right;
        if (sticky == StickyV)
            return from_us == Dir::Up || from_us == Dir::Down;
        return false;
    }
};

} // namespace gridpuzzle::kye
