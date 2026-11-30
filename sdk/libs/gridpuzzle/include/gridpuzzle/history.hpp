#pragma once

// Undo and redo, stored as diffs: each entry keeps the State's Meta before and
// after, plus only the cells that changed, so a long game costs a few KB.
// Part of the gridpuzzle core; see components/gridpuzzle/README.md.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "gridpuzzle/level.hpp"

namespace gridpuzzle {

class History {
  public:
    // At most `limit` entries; the oldest are dropped beyond that.
    explicit History(size_t limit = 4096)
        : limit_(limit < 1 ? 1 : limit) {}

    // Records the step from `before` to `after` (same-sized cells). Drops
    // anything that could be redone. With `merge`, folds the step into the
    // last entry instead of adding one (when there is a last entry), so undo
    // takes both back at once. `tag` is the caller's: Game keeps the move's
    // letter there.
    void record(const State &before, const State &after, bool merge, char tag = 0) {
        entries_.resize(cursor_);
        changes_.resize(entries_.empty() ? 0 : entries_.back().first + entries_.back().count);
        if (merge && !entries_.empty()) {
            Entry &last = entries_.back();
            for (size_t i = 0; i < after.cells.size(); i++) {
                if (before.cells[i] == after.cells[i])
                    continue;
                bool found = false;
                for (size_t c = last.first; c < last.first + last.count; c++) {
                    if (changes_[c].index == i) {
                        changes_[c].after = after.cells[i];
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    changes_.push_back({uint32_t(i), before.cells[i], after.cells[i]});
                    last.count++;
                }
            }
            last.after = after.meta;
            return;
        }
        Entry e;
        e.before = before.meta;
        e.after = after.meta;
        e.first = uint32_t(changes_.size());
        e.tag = tag;
        for (size_t i = 0; i < after.cells.size(); i++) {
            if (before.cells[i] != after.cells[i]) {
                changes_.push_back({uint32_t(i), before.cells[i], after.cells[i]});
                e.count++;
            }
        }
        entries_.push_back(e);
        cursor_ = entries_.size();
        trim();
    }

    bool can_undo() const { return cursor_ > 0; }
    bool can_redo() const { return cursor_ < entries_.size(); }

    bool undo(State &state) {
        if (!can_undo())
            return false;
        const Entry &e = entries_[--cursor_];
        for (size_t c = e.first + e.count; c-- > e.first;)
            state.cells[changes_[c].index] = changes_[c].before;
        state.meta = e.before;
        return true;
    }

    bool redo(State &state) {
        if (!can_redo())
            return false;
        const Entry &e = entries_[cursor_++];
        for (size_t c = e.first; c < e.first + e.count; c++)
            state.cells[changes_[c].index] = changes_[c].after;
        state.meta = e.after;
        return true;
    }

    void clear() {
        entries_.clear();
        changes_.clear();
        cursor_ = 0;
    }

    // Entries that can be undone, and their tags in order (oldest first)
    size_t undo_depth() const { return cursor_; }
    char tag(size_t i) const { return entries_[i].tag; }

  private:
    struct Change {
        uint32_t index;
        uint8_t before;
        uint8_t after;
    };
    struct Entry {
        Meta before;
        Meta after;
        uint32_t first = 0; // into changes_
        uint32_t count = 0;
        char tag = 0;
    };

    // Drops the oldest quarter at a time, so dropping isn't a copy per step
    void trim() {
        if (entries_.size() <= limit_)
            return;
        const size_t drop = entries_.size() - limit_ + limit_ / 4;
        const uint32_t first = entries_[drop].first;
        entries_.erase(entries_.begin(), entries_.begin() + drop);
        changes_.erase(changes_.begin(), changes_.begin() + first);
        for (Entry &e : entries_)
            e.first -= first;
        cursor_ = entries_.size();
    }

    std::vector<Entry> entries_;
    std::vector<Change> changes_;
    size_t cursor_ = 0;
    size_t limit_;
};

} // namespace gridpuzzle
