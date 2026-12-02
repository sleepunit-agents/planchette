# Planchette for VCV Rack

Planchette's engine as a family of Rack modules that snap together side by side. The spec is the doc
"Planchette for VCV Rack — module family spec (draft)"; the panel mockups are the "Planchette for VCV Rack — panel
mockups" canvas.

| Module | HP | Role |
|---|---|---|
| Song | 10 | Core expander, on its left: the letter playing, a Vary that comes back, and the song's outputs |
| Harmony | 8 | Core expander, on its left: the progression on knobs and jacks |
| Core | 12 | the song: seeds, key, clock in |
| Rhythm | 12 | one group: its rhythm, dealt to the voices on its right |
| Mono | 6 | one Lead or Bass voice |
| Poly | 6 | one Chord voice, on a polyphonic cable |
| Swell | 8 | slow, seeded weather around home for any value; docks against the chain or runs alone |

The plugin's brand is sleepunit; its slug stays `Planchette`, so patches keep loading.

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

## Letters and Vary

The change matrix and the form strip stay in the plugin; in Rack the patch makes the changes, and the Song panel gives
it two things it can't make on its own:

- **Letter** (knob, plus 1 V a letter on its CV): A is the song as the knobs set it. B…H are A with some of its seeds
  rolled again, each with its own salt (the menu picks what a letter rolls: notes and rhythm by default, the progression
  and the deal too). Every B is the same B, and A comes back note for note. A sequencer clocked by Bar or Phrase, into
  Letter CV, is the form strip: one high step in four plays B on every fourth bar.
- **Vary** (button or gate): while it's on, Depth slots of every Lead and Bass line's notes, of every group's rhythm, or
  both, play varied; off, the line is exactly itself again. New (button or trigger) draws another variation. A gate on
  the last bar of every phrase is the AAAB turnaround.

Letters, Vary and rerolls land at the next bar line, or at the next step (the Core's menu). Bar and Phrase fire 2 ms
ahead of the notes, so a sequencer they clock has answered before the bar line is played. Letter out carries the letter
playing (1 V a letter), Varied is high while a Vary plays.

## Rerolls

Rhythm's **Reroll** gives the group a new rhythm, **Redeal** a new split of its hits, and **All** a new rhythm plus new
notes for every voice in the group at once. Mono's and Poly's own Reroll changes just that voice's notes (or voicing).
Under the Alternate and Bells deals every Lead and Bass plays the first one's tune, so that voice's Reroll is the
group's new tune.

## Swell

Very slow weather to add to a value you've already dialled in: patch it into a cutoff's CV and it drifts above and
below where you set the knob. One shape per swell (256 bars by default), rolled from the seed: WAVES (four rises, each
higher, each fading home) most of the time, and now and then TIDE, SAW, ARC or SURGE, likelier the longer it's been.
The same seed is the same weather every time.

- **Center** leans the band around home (at noon the quiet stretches sit a little below, the peaks above); **Width**
  opens it, up to ±5 V. Both glide over about a bar. The attenuator at the destination (or an 8VERT) sets how hard
  each one takes it.
- **Weather** (button or trigger): a new seed, crossfaded over two bars.
- **Clock.** Touching a Planchette module a Core is playing for, it reads the song's bar position, and its Bar and
  Reset jacks hide. Alone, they show: Bar takes a pulse a bar (or more; see the menu) and glides between pulses. A
  jack with a cable in it always shows and wins: Bar patched overrides the dock, Reset patched starts the weather over.
- **Menu:** swell length (64, 128, 256, 320 bars), pulses per bar on Bar, output ±5 V or 0–10 V. The engine is
  `bridge/swell.hpp`, tested by `tests/swell.cpp`.

## Right-click menus

- **Core:** when letters, Vary and rerolls land (bar line or next step), Clock PPQN, bar and phrase length, Octave low/high, the harmony's settings for when there's no Harmony
  expander, and copy/paste/new master seed.
- **Rhythm:** Generator, Direction, Step jitter, Overlap (Ring or Cut), ratchet Repeats and Ramp, and timed fills
  (Fill every N phrases, for the last Fill bars of each).
- **Song:** what a letter rolls again (notes, rhythm, progression, deal).
- **Mono:** Notes (Wander, 1/f Wander with its dice and Riff/Run, Register with Length/Lock/Bits, Pedal), Tie, and
  overrides for Accent, Gate % and Octave low/high.

## Engine hooks

Live inputs the plugin doesn't have, added to the engine as fields that are off by default (the golden renders
don't move):

- `Harmony::hold`: a pitch class every chord change plays instead of the progression's. Harmony's Root in sets it,
  quantized to the scale, while a cable is plugged in; the Chord root output then carries the quantized input.
- `Group::restart`: a tick from which the group's steps count from 0 again. Rhythm's Reset sets it to the next tick the
  Core plays; a Reset on the Core (back to bar 0) clears every restart.
- `Song::vary`: a Vary that's on while it's set, as a permanent Vary Pitch and Vary Rhythm would be, from its own seed.
  The Song panel's Vary sets it.

And one for speed: a song with nothing on its clock (no row or cord on, no irama) keeps a handful of states instead of
replaying bar by bar from bar 0, so a long set costs no more at bar 5000 than at bar 1. The runner reads the step and
the chord from its `View`, which keeps its replay, instead of a fresh one each time.

## Outputs

Accent and Cycle read the engine's own `View` of the playing song, so they match what plays for every generator and
direction, through re-anchors. Slide is high from a note that starts before or as the last one ends (a legato gate)
until it ends. Rhythm's Fill includes timed fills.

## Not yet

- Mono's Slide menu item: the engine has Tie but no separate slide, so there's nothing for it to switch.
- Rhythm's Density from voices: Mono's Density knob was taken off in favour of Weight.
- Up to 16 voices a chain (the engine routes each voice on its own MIDI channel).
- The default song's AAAB turnaround is a change-matrix row, which stays in the plugin: a chain built like the default
  song plays it without that row.
