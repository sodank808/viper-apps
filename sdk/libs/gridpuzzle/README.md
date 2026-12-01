# gridpuzzle

Status: implemented; current as of 2026-12-01. The core, Sokoban rules, Kye rules, doorways and a solver, tested in the sim and used by Shove (`apps/shove`) and Kye (`apps/kye`). Plan: `docs/plans/block_puzzle.md`.

A core for block-pushing grid puzzles: the grid, the player's moves, pushes, undo and redo, restarts, move strings and Sokoban's level format. A rule set (`Rules`) adds what's particular to its game, so Sokoban and a real-time gem-collecting game share everything else. Plain C++, header-only, with no LVGL, ESP-IDF or `System` calls, so built-in apps, ELF apps and the sim's tests use the same code.

- **Built-in apps:** add `gridpuzzle` to the component's `REQUIRES`.
- **ELF apps:** `set(VIPER_LIBS gridpuzzle)` (with any others) before `project_elf()`.
- **Tests:** `sim/tests/test_gridpuzzle.cpp` (`[gridpuzzle]`), `sim/tests/test_kye.cpp` (`[gridpuzzle][kye]`), Shove's (`apps/shove/tests`, `[shove]`), and Kye's (`apps/kye/tests`, `[kye]`).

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

Kye (`kye.hpp`, `kye_format.hpp`): `gridpuzzle::kye::Rules` with `ticks_without_input()`, diamonds, earth, blocks, sliders/rockies, bouncers, stickies, turners, timers, shooters, beasts, black holes and one-ways. Levels use the classic `.kye` ASCII format via `kye::parse` / `kye::parse_collection`.

`solve(rules, level)` (`solver.hpp`) finds the fewest moves that solve a level, breadth first over every state it reaches, so it's for checking small levels on the host: a level with three or four boxes takes thousands to a few million states. It gives up past `max_states`, and on rule sets whose world ticks on its own.

## Model

- `Level` is what doesn't move: the floor (`tile::Void`, `Floor`, `Wall`, `Goal`; a rule set numbers its own from `tile::kFirstRuleFloor`) and where things start.
- `State` is what does: an object kind per cell (0 is empty; kinds are the rule set's), and `Meta` (the player, the way they face, move, push and tick counts, an RNG word and four rule-defined counters).
- The player is a position, not a cell kind, so every rule set handles it the same way.
- `Rules` says what each kind is (`traits()`: solid, pushable, collectible), plays the player's move, ticks the world, and checks the win. `push()` moves a row of pushable objects; `enterable()` says which floor can be entered from which side.
- `Game::step()` runs the move and then the tick. A rule set whose world moves on its own (`ticks_without_input()`) is stepped with `Dir::None` on a timer, and those steps fold into the previous undo entry, so undo goes back a player move at a time.
- `History` stores each step as the `Meta` before and after plus only the cells that changed, and keeps the last 4096 steps by default.
- Everything is deterministic: the same level and the same steps always give the same state.

## Doorways

A level can have doorways in its outer wall (`Level::doors`, on `tile::Door` cells), so levels can be rooms chained into a dungeon. In the level text they're `E` (the entrance, with the player standing in it), `X` (an exit) and `O` (an open door); `xsb::parse` works out each one's way out (`Door::out`), away from the inside.

- **Entrance:** open while the player stands in it, so it shuts behind them once they step into the room. Undo and restart put them back in it.
- **Exit:** open while the level is solved. It shuts again if a box comes off its goal (`Event::Unsolved`).
- **Open:** always open.
- Only the player goes through a doorway, and only outward. Walking into an exit or open door finishes the level (`Game::finished()`, `Event::Left`, `Game::left_by()`), so in a level with a way out, solving it opens the exit and the player can keep moving until they leave. A level without one is finished when solved, as before.
- A level with doors and no goals is a passage: solved, with its exit open, from the start.
- `solve()` finds the fewest moves to finish a level, walking out included.
- `sokoban::exit_reach()` (`exits.hpp`) checks that solving a room doesn't wall the player off from its exit. With a box on every goal, it counts the cells the player can be on as the last box lands and how many of them can still walk out. It's a count over the floor, not a search of the room's states, so it's quick enough for tests over every level; it can count a few positions no play actually reaches, which only makes it stricter.
