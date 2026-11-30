# gridpuzzle

Status: implemented; current as of 2026-11-30. The core, Sokoban rules and a solver, tested in the sim and used by Shove (`apps/shove`). Plan: `docs/plans/block_puzzle.md`.

A core for block-pushing grid puzzles: the grid, the player's moves, pushes, undo and redo, restarts, move strings and Sokoban's level format. A rule set (`Rules`) adds what's particular to its game, so Sokoban and a real-time gem-collecting game share everything else. Plain C++, header-only, with no LVGL, ESP-IDF or `System` calls, so built-in apps, ELF apps and the sim's tests use the same code.

- **Built-in apps:** add `gridpuzzle` to the component's `REQUIRES`.
- **ELF apps:** `set(VIPER_LIBS gridpuzzle)` (with any others) before `project_elf()`.
- **Tests:** `sim/tests/test_gridpuzzle.cpp` (`[gridpuzzle]`), and Shove's (`apps/shove/tests`, `[shove]`).

## Use

```cpp
#include "gridpuzzle/game.hpp"
#include "gridpuzzle/sokoban.hpp"
#include "gridpuzzle/xsb.hpp"

gridpuzzle::sokoban::Rules rules;                  // stateless; must outlive the Game
std::string error;
gridpuzzle::Level level = gridpuzzle::xsb::parse(text, &error); // empty() on failure
gridpuzzle::Game game(rules, std::move(level));

game.step(gridpuzzle::Dir::Left);  // true when something changed
for (const gridpuzzle::Event &e : game.events()) { /* tween e.from -> e.to */ }
game.undo(); game.redo(); game.restart();  // restart can be undone too
if (game.solved()) { /* ... */ }
std::string moves = game.lurd();   // "rDurD": what was played since the start
```

`xsb::parse_collection(text)` reads a whole level set (titles from `Title:` lines). `apply_lurd(game, "rDurD")` plays a move string and stops at the first letter that doesn't play as written; tests use it to check solutions.

`solve(rules, level)` (`solver.hpp`) finds the fewest moves that solve a level, breadth first over every state it reaches, so it's for checking small levels on the host: a level with three or four boxes takes thousands to a few million states. It gives up past `max_states`, and on rule sets whose world ticks on its own.

## Model

- `Level` is what doesn't move: the floor (`tile::Void`, `Floor`, `Wall`, `Goal`; a rule set numbers its own from `tile::kFirstRuleFloor`) and where things start.
- `State` is what does: an object kind per cell (0 is empty; kinds are the rule set's), and `Meta` (the player, the way they face, move, push and tick counts, an RNG word and four rule-defined counters).
- The player is a position, not a cell kind, so every rule set handles it the same way.
- `Rules` says what each kind is (`traits()`: solid, pushable, collectible), plays the player's move, ticks the world, and checks the win. `push()` moves a row of pushable objects; `enterable()` says which floor can be entered from which side.
- `Game::step()` runs the move and then the tick. A rule set whose world moves on its own (`ticks_without_input()`) is stepped with `Dir::None` on a timer, and those steps fold into the previous undo entry, so undo goes back a player move at a time.
- `History` stores each step as the `Meta` before and after plus only the cells that changed, and keeps the last 4096 steps by default.
- Everything is deterministic: the same level and the same steps always give the same state.
