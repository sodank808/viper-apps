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
    int menu = 0;         // the menu that's open (menues.c's current_menu)
    int choice = 0;       // its highlighted item, from 0
    int32_t x = 0, y = 0, z = 0; // the player, playing: where,
    int ang = 0, horiz = 0;      // which way it faces and looks,
    int weapon = 0, ammo = 0;    // what it holds,
    int health = 0;
    int map = 0;          // and whether the map shows
    bool music = false;   // a song is playing
    std::string save_dir; // where the config and saved games go
    uint32_t frames = 0;  // frames shown
    size_t heap_used = 0; // the engine's memory
    size_t heap_peak = 0;
};
Status status();
// Tilts the view as a hit does (the game eases it back), while the engine
// waits for its turn
void tilt_view(int ang);

} // namespace duke3d
