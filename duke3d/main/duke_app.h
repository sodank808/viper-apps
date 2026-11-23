#pragma once
// What duke_app.cpp shares with the app's tests

#include <cstddef>
#include <cstdint>
#include <string>

namespace duke3d {

// How the app is doing, for the tests
struct Status {
    bool open = false;    // the app is open
    bool running = false; // the engine is running
    std::string message;  // what the app shows instead (missing data, an error)
    int mode = 0;         // the game's mode bits (MODE_MENU 1, MODE_DEMO 2, MODE_GAME 4, ...)
    bool demo = false;    // a demo is playing
    int volume = 0;       // the episode, from 0
    int level = 0;        // the level, from 0
    uint32_t frames = 0;  // frames shown
    size_t heap_used = 0; // the engine's memory
    size_t heap_peak = 0;
};
Status status();

} // namespace duke3d
