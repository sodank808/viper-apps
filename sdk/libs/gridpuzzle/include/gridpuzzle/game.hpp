#pragma once

// Game: a level, its state, its rules and its history. The app calls step()
// with the player's input (or Dir::None on a timer, for rule sets whose world
// ticks on its own), and draws state() with the events of the last step.
//
// A level with an exit (Level::doors) isn't over when it's solved: solving
// opens the exit, and the player can still move until they walk out of it
// (finished()).
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <string>
#include <utility>

#include "gridpuzzle/history.hpp"
#include "gridpuzzle/level.hpp"
#include "gridpuzzle/rules.hpp"

namespace gridpuzzle {

class Game {
  public:
    // `rules` must outlive the Game
    Game(const Rules &rules, Level level, size_t history_limit = 4096)
        : rules_(&rules)
        , level_(std::move(level))
        , history_(history_limit) {
        start_ = level_.start_state();
        rules_->init(level_, start_);
        state_ = start_;
        scratch_ = state_;
        events_.reserve(32);
        solved_ = rules_->solved(level_, state_);
        finished_ = rules_->finished(level_, state_);
    }

    const Level &level() const { return level_; }
    const State &state() const { return state_; }
    const Rules &rules() const { return *rules_; }
    bool solved() const { return solved_; }
    // Solved, for a level without a way out; walked out of it, for one with
    bool finished() const { return finished_; }
    // The door the player left by, once finished() in a level with doors
    const Door *left_by() const { return Rules::left_by(level_, state_); }

    // What the last step() did (empty after undo, redo and restart)
    const Events &events() const { return events_; }

    // One step: the player's move in `dir` (none for Dir::None), then the
    // world's tick. Does nothing once the level is finished. Returns true when
    // anything changed. A step without a move is folded into the previous
    // undo entry, so undo goes back a player move at a time.
    bool step(Dir dir) {
        events_.clear();
        if (finished_)
            return false;
        if (dir == Dir::None && !rules_->ticks_without_input())
            return false;
        scratch_.cells = state_.cells; // reuses scratch_'s buffer
        scratch_.meta = state_.meta;
        const uint32_t pushes = state_.meta.pushes;
        bool moved = false;
        if (dir != Dir::None)
            moved = rules_->move(level_, state_, dir, events_);
        bool ticked = false;
        if (moved || rules_->ticks_without_input())
            ticked = rules_->tick(level_, state_, events_);
        if (!moved && !ticked)
            return false;
        state_.meta.ticks++;
        char tag = 0;
        if (moved) {
            static constexpr char kLetters[] = "_udlr";
            tag = kLetters[static_cast<int>(dir)];
            if (state_.meta.pushes != pushes)
                tag = char(tag - 'a' + 'A');
        }
        history_.record(scratch_, state_, !moved && history_.can_undo(), tag);
        update_solved();
        return true;
    }

    bool undo() {
        events_.clear();
        if (!history_.undo(state_))
            return false;
        update_solved();
        return true;
    }

    bool redo() {
        events_.clear();
        if (!history_.redo(state_))
            return false;
        update_solved();
        return true;
    }

    bool can_undo() const { return history_.can_undo(); }
    bool can_redo() const { return history_.can_redo(); }

    // Back to the start. Undoable, so a restart by mistake isn't fatal.
    void restart() {
        events_.clear();
        if (state_.cells == start_.cells && state_.meta == start_.meta)
            return;
        history_.record(state_, start_, false, kRestartTag);
        state_ = start_;
        update_solved();
    }

    // The moves since the start (or the last restart) in Sokoban's notation:
    // u d l r for a move, U D L R for a push.
    std::string lurd() const {
        std::string out;
        size_t from = history_.undo_depth();
        while (from > 0 && history_.tag(from - 1) != kRestartTag)
            from--;
        for (size_t i = from; i < history_.undo_depth(); i++)
            if (history_.tag(i))
                out += history_.tag(i);
        return out;
    }

  private:
    static constexpr char kRestartTag = '!';

    void update_solved() {
        const bool was = solved_;
        solved_ = rules_->solved(level_, state_);
        if (solved_ && !was)
            events_.push_back({Event::Type::Solved});
        else if (!solved_ && was)
            events_.push_back({Event::Type::Unsolved});
        finished_ = rules_->finished(level_, state_);
        if (finished_ && level_.has_way_out())
            events_.push_back({Event::Type::Left, kEmpty, state_.meta.player, state_.meta.player});
    }

    const Rules *rules_;
    Level level_;
    State start_;
    State state_;
    State scratch_;
    History history_;
    Events events_;
    bool solved_ = false;
    bool finished_ = false;
};

} // namespace gridpuzzle
