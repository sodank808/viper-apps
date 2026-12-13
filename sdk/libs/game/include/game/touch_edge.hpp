#pragma once

// Rising-edge detector for a held boolean: a touch, a button, or anything
// else that is down across frames. update() returns true on the frame the
// input first goes down.
//
//     game::TouchEdge tap;
//     if (tap.update(input.touch_down)) { /* began */ }
//
// Part of the shared game helpers; see components/game/README.md.

namespace game {

struct TouchEdge {
    bool was_down = false;

    // True when pressed is true now and was false last update()
    bool update(bool pressed) {
        const bool began = pressed && !was_down;
        was_down = pressed;
        return began;
    }

    bool down() const { return was_down; }
};

} // namespace game
