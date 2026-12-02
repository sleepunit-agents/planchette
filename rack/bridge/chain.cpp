#include "chain.hpp"

#include <algorithm>
#include <cstdio>

#include "hocket/rng.hpp"

namespace bridge {

using namespace hocket;

namespace {

// A song holding only what newId and seedFor read: the master seed and the id counter.
Song seedSong(const CoreDesc& c) {
    Song s;
    s.masterSeed = c.masterSeed;
    s.idCounter = c.idCounter;
    s.generateCount = c.generateCount;
    return s;
}

std::uint64_t harmonySeedOf(const CoreDesc& c) {
    return c.harmonySeed ? c.harmonySeed : hash(c.masterSeed, {"generate", std::uint64_t{0}, "harmony"});
}

}  // namespace

void assignIds(ChainDesc& chain) {
    Song s = seedSong(chain.core);
    const std::uint64_t n = chain.core.generateCount;
    for (GroupDesc& g : chain.groups) {
        if (!g.id) {
            g.id = newId(s);
            g.rhythmSeed = seedFor(s, n, "group", g.id, "rhythm");
            g.dealSeed = seedFor(s, n, "group", g.id, "deal");
        }
        for (VoiceDesc& v : g.voices)
            if (!v.id) {
                v.id = newId(s);
                v.pitchSeed = seedFor(s, n, "voice", v.id, "pitch");
            }
    }
    chain.core.idCounter = s.idCounter;
    if (!chain.core.harmonySeed) chain.core.harmonySeed = harmonySeedOf(chain.core);
}

Built buildSong(const ChainDesc& chain) {
    const CoreDesc& c = chain.core;
    Built b;
    b.owner.assign(kMaxVoices, {-1, -1});
    Song& s = b.song;
    s.masterSeed = c.masterSeed;
    s.generateCount = c.generateCount;
    s.idCounter = c.idCounter;
    s.matrixSeed = c.masterSeed;
    s.barLength = c.barLength;
    s.phraseLength = c.phraseLength;
    s.root = ((c.root % 12) + 12) % 12;
    s.scale = c.scale;
    s.range = c.range;
    s.wander = c.wander;
    s.colour = c.colour;
    s.octaveJumps = c.octaveJumps;
    s.accent = c.accent;
    s.gatePercent = c.gatePercent;
    s.octaveLow = std::min(c.octaveLow, c.octaveHigh);
    s.octaveHigh = std::max(c.octaveLow, c.octaveHigh);
    s.fill = c.fill ? 1 : 0;
    s.harmony.seed = harmonySeedOf(c);
    s.harmony.changesEvery = c.changesEvery;
    s.harmony.length = c.harmonyLength;
    s.harmony.range = c.harmonyRange;
    s.harmony.wander = c.harmonyWander;
    s.harmony.hold = c.hold >= 0 ? c.hold % 12 : -1;
    b.letter = std::clamp(c.letter, 0, kLetters - 1);
    // A letter: A's seeds rolled with the letter's salt, as the form's letters are (§18.1).
    auto roll = [&](std::uint64_t seed) { return b.letter ? hash(seed, {"form", static_cast<std::uint64_t>(b.letter)}) : seed; };
    if (c.letterHarmony) s.harmony.seed = roll(s.harmony.seed);
    if (c.varyDepth > 0 && (c.varyNotes || c.varyRhythm)) {
        s.vary.seed = hash(c.masterSeed, {"vary", c.varyCount});
        s.vary.depth = std::clamp(c.varyDepth, 1, 16);
        s.vary.notes = c.varyNotes;
        s.vary.rhythm = c.varyRhythm;
        b.varied = true;
    }

    int channel = 0;
    for (std::size_t gi = 0; gi < chain.groups.size(); ++gi) {
        const GroupDesc& gd = chain.groups[gi];
        Group g;
        g.id = gd.id;
        g.name = std::string(1, static_cast<char>('A' + gi % 26));
        g.rhythmSeed = c.letterRhythm ? roll(gd.rhythmSeed) : gd.rhythmSeed;
        g.dealSeed = c.letterDeal ? roll(gd.dealSeed) : gd.dealSeed;
        g.density = gd.density;
        g.steps = gd.steps;
        g.offset = gd.offset;
        g.beatDivision = gd.division;
        g.swing = gd.swing;
        g.probability = gd.probability;
        g.ratchet = gd.ratchet;
        g.fillAmount = gd.fillAmount;
        g.fillNow = gd.fillNow;
        g.mute = gd.mute;
        g.direction = static_cast<Direction>(std::clamp(gd.direction, 0, 2));
        g.jitter = gd.jitter;
        g.overlap = gd.overlap ? Overlap::Cut : Overlap::Ring;
        g.repeats = gd.repeats;
        g.ramp = gd.ramp;
        g.fillEvery = gd.fillEvery;
        g.fillBars = gd.fillBars;
        g.restart = gd.restart;
        // Pools only narrow: a Rhythm's Range is at most the Core's, and fully right is all of it.
        if (gd.range < 16) g.overrides.range = std::min(gd.range, c.range);
        if (!gd.generator.empty()) {
            g.rhythmGen.use = gd.generator;
            g.rhythmGen.params[gd.generator] = gd.genParams;
        }
        const int groupRange = g.overrides.range.value_or(c.range);
        for (std::size_t vi = 0; vi < gd.voices.size(); ++vi) {
            if (channel >= kMaxVoices) break;
            const VoiceDesc& vd = gd.voices[vi];
            Voice v;
            v.id = vd.id;
            v.type = vd.poly ? VoiceType::Chord : vd.bass ? VoiceType::Bass : VoiceType::Lead;
            v.channel = ++channel;
            v.octaveTranspose = vd.octave;
            v.weight = vd.weight;
            v.density = vd.density;
            v.mute = vd.mute;
            v.pitchSeed = c.letterNotes ? roll(vd.pitchSeed) : vd.pitchSeed;
            v.chordSize = vd.chordSize;
            v.voicing = vd.voicing;
            v.articulation = static_cast<Articulation>(std::clamp(vd.articulation, 0, 3));
            if (vd.range < 16) v.overrides.range = std::min(vd.range, groupRange);
            if (vd.wander > 0) v.overrides.wander = vd.wander;
            if (!vd.poly) {
                v.tie = vd.tie;
                if (!vd.notes.empty()) {
                    v.notesGen.use = vd.notes;
                    v.notesGen.params[vd.notes] = vd.notesParams;
                }
            }
            if (vd.accent >= 0) v.overrides.accent = vd.accent;
            if (vd.gatePercent >= 0) v.overrides.gatePercent = vd.gatePercent;
            if (vd.octaveLow != kInherit) v.overrides.octaveLow = vd.octaveLow;
            if (vd.octaveHigh != kInherit) v.overrides.octaveHigh = vd.octaveHigh;
            g.voices.push_back(v);
            b.owner[static_cast<std::size_t>(channel - 1)] = {static_cast<int>(gi), static_cast<int>(vi)};
        }
        s.groups.push_back(std::move(g));
    }
    sanitize(s);
    return b;
}

std::string gridKey(const ChainDesc& chain, bool seeds) {
    const CoreDesc& c = chain.core;
    auto seed = [&](std::uint64_t x) { return static_cast<unsigned long long>(seeds ? x : 0); };
    std::string k;
    char buf[256];
    std::snprintf(buf, sizeof buf, "%llx %llx %llx|%d %d %d %d %d %d|%d %d %d %d;",
                  seed(c.masterSeed), seed(c.generateCount), seed(harmonySeedOf(c)), c.root, c.scale, c.colour, c.octaveJumps,
                  c.barLength, c.phraseLength, c.changesEvery, c.harmonyLength, c.harmonyRange, c.harmonyWander);
    k += buf;
    if (seeds) {
        std::snprintf(buf, sizeof buf, "L%d %d%d%d%d|V%d %d%d %llx;", c.letter, c.letterNotes, c.letterRhythm, c.letterHarmony,
                      c.letterDeal, c.varyDepth, c.varyNotes, c.varyRhythm, static_cast<unsigned long long>(c.varyCount));
        k += buf;
    }
    for (const GroupDesc& g : chain.groups) {
        std::snprintf(buf, sizeof buf, "G%llx %llx %llx|%d %d %d %d %d|%d %d %d %d %d %d %d|%s",
                      static_cast<unsigned long long>(g.id), seed(g.rhythmSeed),
                      seed(g.dealSeed), g.steps, g.offset, g.division, g.swing, g.fillAmount,
                      g.direction, g.jitter, g.overlap, g.repeats, g.ramp, g.fillEvery, g.fillBars, g.generator.c_str());
        k += buf;
        for (const auto& [key, value] : g.genParams) k += " " + key + "=" + std::to_string(value);
        k += ";";
        for (const VoiceDesc& v : g.voices) {
            std::snprintf(buf, sizeof buf, "V%llx %llx|%d %d %d|%d %d %d|%d %s", static_cast<unsigned long long>(v.id),
                          seed(v.pitchSeed), v.poly, v.bass, v.octave, v.chordSize, v.voicing,
                          v.articulation, v.tie, v.notes.c_str());
            k += buf;
            for (const auto& [key, value] : v.notesParams) k += " " + key + "=" + std::to_string(value);
            k += ";";
        }
    }
    return k;
}

void generate(ChainDesc& chain) {
    CoreDesc& c = chain.core;
    Song s = seedSong(c);
    const std::uint64_t n = ++c.generateCount;
    s.generateCount = n;
    c.harmonySeed = hash(c.masterSeed, {"generate", n, "harmony"});
    for (GroupDesc& g : chain.groups) {
        g.rhythmSeed = seedFor(s, n, "group", g.id, "rhythm");
        g.dealSeed = seedFor(s, n, "group", g.id, "deal");
        for (VoiceDesc& v : g.voices) v.pitchSeed = seedFor(s, n, "voice", v.id, "pitch");
    }
}

void rerollHarmony(ChainDesc& chain) {
    CoreDesc& c = chain.core;
    c.harmonySeed = hash(c.masterSeed, {"generate", ++c.generateCount, "harmony"});
}

void rerollRhythm(ChainDesc& chain, std::size_t group) {
    if (group >= chain.groups.size()) return;
    Song s = seedSong(chain.core);
    GroupDesc& g = chain.groups[group];
    g.rhythmSeed = seedFor(s, ++chain.core.generateCount, "group", g.id, "rhythm");
}

void rerollDeal(ChainDesc& chain, std::size_t group) {
    if (group >= chain.groups.size()) return;
    Song s = seedSong(chain.core);
    GroupDesc& g = chain.groups[group];
    g.dealSeed = seedFor(s, ++chain.core.generateCount, "group", g.id, "deal");
}

void rerollPitch(ChainDesc& chain, std::size_t group, std::size_t voice) {
    if (group >= chain.groups.size() || voice >= chain.groups[group].voices.size()) return;
    Song s = seedSong(chain.core);
    VoiceDesc& v = chain.groups[group].voices[voice];
    v.pitchSeed = seedFor(s, ++chain.core.generateCount, "voice", v.id, "pitch");
}

}  // namespace bridge
