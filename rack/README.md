# Planchette for VCV Rack

Planchette's engine as a family of Rack modules that snap together side by side. The spec is the doc
"Planchette for VCV Rack — module family spec (draft)"; the panel mockups are the "Planchette for VCV Rack — panel
mockups" canvas.

| Module | HP | Role |
|---|---|---|
| Song outs | 4 | Core expander, on its left: Bar, Phrase, Tonic, Generated, Fill |
| Harmony | 8 | Core expander, on its left: the progression on knobs and jacks |
| Core | 12 | the song: seeds, key, clock in |
| Rhythm | 12 | one group: its rhythm, dealt to the voices on its right |
| Mono | 6 | one Lead or Bass voice |
| Poly | 6 | one Chord voice, on a polyphonic cable |

Where a module sits decides what it belongs to: a Core starts a chain, a Rhythm starts a group, voices belong to the
Rhythm on their left, and order is member order. A gap ends the chain. Changing the chain is a new song from the next
bar line.

Clock the Core from any clock (24 PPQN by default; the Core's menu has 4, 8, 24, 48, 96). Reset makes the next pulse
bar 0. There is no internal clock.

## Layout

- `bridge/`: everything that doesn't need Rack: the chain → `Song` builder (ids and seeds as the engine assigns them),
  the clock → ticks layer, and the runner that plays the engine's `Player` and turns its notes into each voice's
  voltages. Tested by `tests/bridge.cpp` through the root CMake build (`ctest`).
- `src/`: the modules and panels. `src/engine/` compiles `../engine/src` into the plugin unchanged.
- `res/`: plain panels; the words and lights are drawn by the widgets.

## Build (Windows)

MSYS2 with the MinGW toolchain, and the Rack 2 SDK beside the repo (`../sdk/Rack-SDK` from here, or pass `RACK_DIR`):

```sh
# in an MSYS2 MINGW64 shell
make -j8 dist
cp dist/*.vcvplugin "$LOCALAPPDATA/Rack2/plugins-win-x64/"
```

Rack unpacks it on its next start.

## Not yet

- Harmony's Root in and Rhythm's Reset jacks are on the panels but not wired: the engine has no hook for either yet.
- Rhythm's menu (Direction, Step jitter, Overlap, Repeats, Ramp, Fill every / bars, Density from voices) and Mono's
  (notes generator, Tie, Slide, overrides) aren't there yet; only Rhythm's Generator choice is.
- Slide is a guess from the notes (high while a new note starts before the last has ended), not read from the engine.
- Accent and Cycle read Random's accents and the step count; other generators' accents may differ.
- Up to 16 voices a chain (the engine routes each voice on its own MIDI channel).
- The default song's AAAB turnaround is a change-matrix row, which stays in the plugin: a chain built like the default
  song plays it without that row.
