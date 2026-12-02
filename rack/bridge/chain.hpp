// A chain of touching modules, as the Core reads it (VCV spec: "The family and placement rules"), and the Song the
// engine plays from it. No Rack here: the modules fill a ChainDesc from their knobs and jacks, and everything after
// that is plain C++ the tests can drive.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "hocket/song.hpp"

namespace bridge {

// Inside the engine each voice plays on its own MIDI channel, which is how the Core routes notes back to modules.
constexpr int kMaxVoices = 16;
constexpr int kMaxPolyChannels = 6;

struct CoreDesc {
    std::uint64_t masterSeed = 0, generateCount = 0, idCounter = 0;
    std::uint64_t harmonySeed = 0;  // 0: the seed a new song on masterSeed has (§13)
    int root = 9, scale = 1, range = 8, wander = 8, colour = 12, octaveJumps = 16, accent = 50, gatePercent = 100;
    int barLength = 4, phraseLength = 4, octaveLow = -1, octaveHigh = 2;
    // The harmony: from the Harmony expander's knobs, or the Core's saved settings when there is none.
    int changesEvery = 2, harmonyLength = 4, harmonyRange = 8, harmonyWander = 8;
    bool fill = false;
};

struct VoiceDesc {
    std::uint64_t id = 0, pitchSeed = 0;  // 0: not given one yet (assignIds)
    bool poly = false;
    bool bass = false;  // Mono: Lead or Bass
    int octave = 1, weight = 8, density = 8;
    int range = 16;   // 16: all of the group's pool
    int wander = 0;   // 0: inherit
    bool mute = false;
    int chordSize = 4, voicing = 1, articulation = 0;  // Poly
};

struct GroupDesc {
    std::uint64_t id = 0, rhythmSeed = 0, dealSeed = 0;
    int density = 8, steps = 16, offset = 0, division = hocket::kDivision16th;
    int range = 16;  // 16: all of the Core's pool
    int probability = 100, ratchet = 0, swing = 0, fillAmount = 8;
    bool fillNow = false, mute = false;
    std::string generator;                // "" (Random), "metric", "register", "euclid"
    std::map<std::string, int> genParams;  // the chosen generator's knobs, by the engine's keys
    std::vector<VoiceDesc> voices;
};

struct ChainDesc {
    CoreDesc core;
    std::vector<GroupDesc> groups;
};

// Gives every group and voice without an id one, with fresh seeds, the way the engine builds a song (§8: adding never
// re-rolls anything already there). The same chain built in the same order on the same seed gets the same seeds.
void assignIds(ChainDesc& chain);

struct Built {
    hocket::Song song;
    // Per engine channel 1…16 (index channel − 1): the group and voice it belongs to, or {-1, -1}.
    std::vector<std::pair<int, int>> owner;
};
// The song a chain plays. Voices past the 16th play nothing.
Built buildSong(const ChainDesc& chain);

// Everything in the chain except its live values (§9.3: Range, Wander, Accent, Gate %, Octave Low/High, Fill,
// Density, Probability, Ratchet, Fill now, Mute, Weight). Two chains with the same key differ only in live values:
// the change is heard from the next step. Otherwise it waits for the next bar line.
std::string gridKey(const ChainDesc& chain);

// Generate and the rerolls (§2.2), on the chain: the new seeds land in the descs, for the modules to keep.
void generate(ChainDesc& chain);
void rerollHarmony(ChainDesc& chain);
void rerollRhythm(ChainDesc& chain, std::size_t group);
void rerollDeal(ChainDesc& chain, std::size_t group);
void rerollPitch(ChainDesc& chain, std::size_t group, std::size_t voice);

}  // namespace bridge
