#pragma once

// A fixed-step clock: the game updates in steps of the same length whatever
// the frame rate, so its physics and timers act the same at 25 fps and 60.
// Feed it the time since the last frame; it says how many steps to run.
//
//     game::FixedStep clock(16667);             // 60 steps a second
//     // create(), resume():
//     clock.reset();
//     // loop():
//     for (int n = clock.advance(now->dt_ms * 1000); n > 0; --n) {
//         update(clock.step_s());
//     }
//     draw(clock.alpha());                      // how far into the next step
//     return clock.ms_until_next();
//
// After a long frame (loading, a hitch) it runs at most max_steps steps and
// drops the rest of the backlog, so a slow device slows the game down rather
// than spending every frame catching up.
//
// Part of the shared game helpers; see components/game/README.md.

#include <cstdint>

namespace game {

class FixedStep {
  public:
    // step_us: a step's length. A frame longer than max_catch_up_us counts as
    // that long, and at most max_steps run in one advance().
    explicit FixedStep(uint32_t step_us, uint32_t max_catch_up_us = 250000, int max_steps = 4)
        : step_us_(step_us ? step_us : 1), max_catch_up_us_(max_catch_up_us),
          max_steps_(max_steps > 0 ? max_steps : 1) {
        reset();
    }

    // Start over. With step_now, the next advance() runs a step even if no
    // time has passed, so the first frame after create() or resume() isn't
    // empty.
    void reset(bool step_now = true) { acc_us_ = step_now ? step_us_ : 0; }

    // Add the time since the last call; the number of steps to run now
    int advance(uint32_t dt_us) {
        acc_us_ += dt_us < max_catch_up_us_ ? dt_us : max_catch_up_us_;
        uint32_t n = acc_us_ / step_us_;
        if (n > static_cast<uint32_t>(max_steps_)) {
            n = static_cast<uint32_t>(max_steps_);
            acc_us_ %= step_us_; // drop the backlog, keep the fraction
        } else {
            acc_us_ -= n * step_us_;
        }
        return static_cast<int>(n);
    }

    // How long until the next step is due, in ms (at least 1): what loop()
    // returns to be called back in time for it
    uint32_t ms_until_next() const {
        const uint32_t ms = (step_us_ - acc_us_ + 999) / 1000;
        return ms ? ms : 1;
    }

    // How far into the next step the time is, 0 to 1: for drawing moving
    // things between where they were and where they'll be
    float alpha() const { return static_cast<float>(acc_us_) / static_cast<float>(step_us_); }

    uint32_t step_us() const { return step_us_; }
    float step_s() const { return static_cast<float>(step_us_) * 1e-6f; }

  private:
    uint32_t step_us_;
    uint32_t max_catch_up_us_;
    int max_steps_;
    uint32_t acc_us_ = 0;
};

} // namespace game
