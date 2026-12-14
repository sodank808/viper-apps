#pragma once

// A fixed number of slots for things that come and go every few frames
// (bullets, particles, enemies): no heap after construction, and nothing
// moves when one goes, so pointers to live items stay good.
//
//     game::Pool<Bullet, 64> bullets;
//     if (Bullet *b = bullets.spawn()) { b->pos = muzzle; }   // null when full
//     for (Bullet &b : bullets) { b.pos += b.vel * dt; }      // the live ones
//     bullets.remove_if([](const Bullet &b) { return b.dead; });
//
// spawn() gives a value-initialized T. Iterating visits the live items in slot
// order; an item spawned while iterating may or may not be visited in that
// pass, and removing items while iterating is safe (the iterator skips them).
//
// Part of the shared game helpers; see components/game/README.md.

#include <array>
#include <cstddef>

namespace game {

template <class T, std::size_t N> class Pool {
    static_assert(N > 0, "a pool needs a slot");

  public:
    // A free slot holding T{}, or nullptr when every slot is taken
    T *spawn() {
        for (std::size_t i = 0; i < N; ++i) {
            std::size_t slot = (next_ + i) % N;
            if (!live_[slot]) {
                live_[slot] = true;
                items_[slot] = T{};
                ++count_;
                next_ = (slot + 1) % N;
                return &items_[slot];
            }
        }
        return nullptr;
    }

    // Free the slot an item from spawn() is in
    void remove(const T *item) {
        const std::size_t slot = static_cast<std::size_t>(item - items_.data());
        if (slot < N && live_[slot]) {
            live_[slot] = false;
            --count_;
        }
    }

    // Free every live item pred is true for; how many it freed
    template <class Pred> std::size_t remove_if(Pred pred) {
        std::size_t removed = 0;
        for (std::size_t i = 0; i < N; ++i) {
            if (live_[i] && pred(static_cast<const T &>(items_[i]))) {
                live_[i] = false;
                ++removed;
            }
        }
        count_ -= removed;
        return removed;
    }

    void clear() {
        live_.fill(false);
        count_ = 0;
        next_ = 0;
    }

    std::size_t size() const { return count_; }
    static constexpr std::size_t capacity() { return N; }
    bool empty() const { return count_ == 0; }
    bool full() const { return count_ == N; }

    template <class P, class Item> class Iter {
      public:
        Iter(P *pool, std::size_t i) : pool_(pool), i_(i) { skip(); }
        Item &operator*() const { return pool_->items_[i_]; }
        Item *operator->() const { return &pool_->items_[i_]; }
        Iter &operator++() {
            ++i_;
            skip();
            return *this;
        }
        bool operator==(const Iter &o) const { return i_ == o.i_; }

      private:
        void skip() {
            while (i_ < N && !pool_->live_[i_]) {
                ++i_;
            }
        }
        P *pool_;
        std::size_t i_;
    };
    using iterator = Iter<Pool, T>;
    using const_iterator = Iter<const Pool, const T>;

    iterator begin() { return {this, 0}; }
    iterator end() { return {this, N}; }
    const_iterator begin() const { return {this, 0}; }
    const_iterator end() const { return {this, N}; }

  private:
    std::array<T, N> items_{};
    std::array<bool, N> live_{};
    std::size_t count_ = 0;
    std::size_t next_ = 0; // where spawn() looks first, so freed slots aren't reused at once
};

} // namespace game
