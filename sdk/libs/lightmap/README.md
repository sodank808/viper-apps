# lightmap

Status: implemented; current as of 2026-12-13

2D lighting with shadows over a tile grid, multiplied onto an RGB565 frame: lights with a falloff, walls (and
crates) casting shadows by rays across the grid, softened by a blur, summed into a map that's read bilinearly
and dithered over the frame so RGB565's few dark levels don't band. Header-only and platform-free (it needs
only `gfx`), so built-in apps, ELF apps (`set(VIPER_LIBS gfx lightmap)`) and the sim's tests share it. It
started as Shove's lighting (`apps/shove/main/render/lighting.*`, which is now built on it) and was made
general for Dungeon Delve (`apps/dungeon_delve/main/render/lights.*`).

## How it works

Everything is measured in cells of the grid, sampled `kSub` (4) times a cell each way. Sample `(sx, sy)` is the
point `((sx + 0.5) / 4, (sy + 0.5) / 4)`; samples can be negative, for a margin around the grid.

- A `Grid` is the caller's array of cells: `kOpen` floor, `kBlocks` (blocks light but stands on lit floor, like
  a crate or a shut door), `kWall` (blocks light; its face, the lower half of its cell when there's floor in front,
  is lit as that floor, and its top a little dimmer than the floor beside it) and `kVoid` (never lit; outside the
  grid is void).
- A `Light` has a position, a height above the floor, a radius, a color times its brightness, and a falloff:
  `Soft` (an inverse square, softened up close, reaching 0 at the radius) or `Linear` (Godot's default light
  texture).
- `compute_transfer()` works out how much of a light reaches each sample (0 to 255) in a `Window` around it:
  the light's reach plus two samples for the blur, never the whole map. A torch with a radius of 5 cells is
  about 2 KB. Do it again only when the light moves or what blocks light changes. Shadows are `None`, `Hard` (one
  ray to the light) or `Soft` (rays to either side of it as well); pass your own reach function for anything
  else (Shove's flood fill that bends light round corners).
- A `Map` is the light over a window of samples, usually the view and a margin: `begin()` with an ambient,
  `add()` each light's transfer times its color now (with `flicker()` for a torch), `finish()`. A transfer
  whose window misses the map costs one intersection. The ambient is written only where a light lands (a span
  of columns a row) and filled in plainly by `finish()`, which also notes each row's first and last column that
  isn't exactly 1 (`lit_first()`, `lit_last()`).
- `apply()` multiplies the pixels of an area by up to two maps (the brighter wins, as Shove walks between rooms),
  placed with a `Placement`: where cell (0, 0) is on screen, the cell's size in pixels and a `rise` for games
  whose walls stand up out of the floor.

A sample's 1.0 is `kOne` (256): an ambient of 1 leaves the frame as it was drawn, which is how Godot's additive
lights look (the pixel times one plus the light). `begin()`'s `cap` limits how bright a sample gets.

## Example

```cpp
#include "lightmap/lightmap.hpp"
namespace lm = lightmap;

std::vector<uint8_t> cells(w * h); // lm::kOpen, lm::kWall, ...
const lm::Grid grid{cells.data(), w, h};
lm::Light torch{.x = 4.5f, .y = 2.2f, .radius = 4.f, .r = 1.1f, .g = 0.7f, .b = 0.4f};
lm::Transfer t;
lm::compute_transfer(grid, torch, lm::cells_window(0, 0, w, h), lm::Shadows::Soft, true, t);

lm::Map map;
map.begin(lm::cells_window(cam_cx - 1, cam_cy - 1, 22, 17), 0.4f, 0.35f, 0.45f);
map.add(t, torch.r * lm::flicker(seed, now_ms), torch.g, torch.b);
map.finish();
const lm::Placement p[] = {{&map, -cam_x, -cam_y, 16, 16, 0}};
lm::apply(surface, surface.bounds(), p);
```

## Cost

Working out a transfer is a ray walk per sample in its window (three for soft shadows), so do it when something
changes, not every frame. `add()` is a multiply-add per sample of the window inside the map. `apply()` steps the
light along each row between map columns, a span of pixels a column; where each column starts on screen is
worked out once a call, not per row. With one map, a pixel between samples of exactly 1 is left as it is (the
multiply would give it back unchanged), so it skips rows and spans the lights don't reach: with an ambient of 1
it costs about what the lit pixels do. Shove's dark ambient touches every pixel.

On a Proto1 (ESP32-S3, PSRAM) a 320x240 frame of Dungeon Delve's (ambient 1, a few torches and the knight's
light) takes 10-12 ms to apply and 4-5 ms to build its map; before the skipping and the lazier map it took 32 ms
and 7 ms. Memory bandwidth to PSRAM is most of what's left: reading and writing a lit pixel is about 0.4 us.

## Tests

`sim/tests/test_lightmap.cpp` (`[lightmap]`, `viper_sim_tests`): rays stop at walls but not at their own ends,
falloff, shadows and lit wall faces, a transfer's window staying small, the map summing lights over the
ambient, `apply()` keeping to its clip, an ambient of 1 leaving what no light reaches exactly as it was, and a
map used again (a bigger window, other lights) matching a new one. The skipping was checked against the code
before it over 3,000 random scenes (maps, lights, cell sizes, offsets, one and two maps, dither or not): every
map sample and pixel the same. Shove's tests (`[shove][lighting]`) cover it through Shove.
