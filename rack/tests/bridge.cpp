// The Rack bridge's checks: a chain plays the engine's song, and the Core's clock layer plays it note for note.
// No framework, as tests/tests.cpp: each CHECK prints where it failed, and the exit code is the failure count.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <tuple>
#include <vector>

#include "chain.hpp"
#include "hocket/engine.hpp"
#include "runner.hpp"

using namespace hocket;
using namespace bridge;

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                                   \
        }                                                                                 \
    } while (0)

static constexpr std::uint64_t kSeed = 0x0123456789ABCDEFull;

// The default song (§13) as a chain: Rhythm, Mono, Mono · Rhythm, Mono (Bass) · Rhythm, Poly.
static ChainDesc defaultChain() {
    ChainDesc c;
    c.core.masterSeed = kSeed;
    GroupDesc leads;
    leads.density = 10;
    VoiceDesc lead;
    lead.octave = 1;
    leads.voices = {lead, lead};
    GroupDesc bass;
    bass.density = 6;
    bass.range = 3;
    VoiceDesc b;
    b.bass = true;
    b.octave = -1;
    b.wander = 4;  // the default song's group Wander, on its only voice: a Rhythm has no Wander knob
    bass.voices = {b};
    GroupDesc chords;
    chords.density = 2;
    chords.steps = 32;
    VoiceDesc chord;
    chord.poly = true;
    chords.voices = {chord};
    c.groups = {leads, bass, chords};
    assignIds(c);
    return c;
}

// The default song with no change matrix (the matrix stays in the plugin).
static Song defaultWithoutMatrix() {
    Song s = defaultSong(kSeed);
    s.matrix.clear();
    return s;
}

using Key = std::tuple<std::int64_t, std::int64_t, int, int, std::uint64_t>;
static std::vector<Key> keyed(const std::vector<Note>& ns) {
    std::vector<Key> out;
    for (const Note& n : ns) out.emplace_back(n.start, n.end, n.note, n.velocity, n.voice);
    std::sort(out.begin(), out.end());
    return out;
}

static void chainIsTheDefaultSong() {
    const ChainDesc c = defaultChain();
    const Song want = defaultWithoutMatrix();
    // The ids and seeds are the ones the engine's default song gets, in the same order.
    CHECK(c.groups[0].id == want.groups[0].id);
    CHECK(c.groups[0].rhythmSeed == want.groups[0].rhythmSeed);
    CHECK(c.groups[1].voices[0].pitchSeed == want.groups[1].voices[0].pitchSeed);
    CHECK(c.groups[2].voices[0].id == want.groups[2].voices[0].id);
    CHECK(c.core.harmonySeed == want.harmony.seed);
    const Built b = buildSong(c);
    const std::int64_t end = barTicks(want) * 64;
    const auto got = keyed(notes(b.song, 0, end)), exp = keyed(notes(want, 0, end));
    CHECK(!exp.empty());
    CHECK(got.size() == exp.size());
    CHECK(got == exp);
    // Channels run in chain order; the owners name each one's place.
    CHECK(b.owner[0] == std::make_pair(0, 0));
    CHECK(b.owner[2] == std::make_pair(1, 0));
    CHECK(b.owner[3] == std::make_pair(2, 0));
    CHECK(b.owner[4] == std::make_pair(-1, -1));
}

// Clock pulses at `bpm` and `ppqn`, `sr` samples a second, for `seconds`; every event the runner hands back.
static void drive(Runner& r, double bpm, int ppqn, double sr, double fromSeconds, double seconds,
                  const std::function<bool(std::int64_t)>& reset = nullptr, const std::function<bool(std::int64_t)>& run = nullptr) {
    const double period = sr * 60.0 / (bpm * ppqn);
    const std::int64_t first = static_cast<std::int64_t>(std::llround(fromSeconds * sr));
    const std::int64_t last = static_cast<std::int64_t>(std::llround((fromSeconds + seconds) * sr));
    for (std::int64_t n = first; n < last; ++n) {
        // A pulse on the first sample at or after each k · period.
        const bool pulse = std::floor(static_cast<double>(n) / period) > std::floor(static_cast<double>(n - 1) / period);
        r.step(pulse, reset && reset(n), !run || run(n), static_cast<float>(sr));
    }
}

using EKey = std::tuple<std::int64_t, int, int, int, int>;
static std::vector<EKey> ekeyed(const std::vector<Event>& es, std::int64_t below) {
    std::vector<EKey> out;
    for (const Event& e : es)
        if (e.tick < below) out.emplace_back(e.tick, e.kind, e.channel, e.note, e.velocity);
    std::sort(out.begin(), out.end());
    return out;
}

static void clockPlaysTheEngine() {
    const ChainDesc c = defaultChain();
    const Built b = buildSong(c);
    for (int ppqn : {24, 4, 96}) {
        Runner r;
        r.setPpqn(ppqn);
        r.setChain(c);
        std::vector<Event> got;
        r.onEvent = [&](const Event& e) { got.push_back(e); };
        const double bpm = 131.7;  // a pulse every so many samples and a fraction
        const int bars = ppqn == 24 ? 64 : 8;
        drive(r, bpm, ppqn, 48000.0, 0.0, (bars + 1) * 4 * 60.0 / bpm);
        const std::int64_t end = barTicks(b.song) * bars;
        const auto want = ekeyed(events(notes(b.song, 0, end)), end), have = ekeyed(got, end);
        CHECK(!want.empty());
        CHECK(have.size() == want.size());
        CHECK(have == want);
        if (have != want) std::fprintf(stderr, "  at PPQN %d: %zu events, want %zu\n", ppqn, have.size(), want.size());
    }
}

static void resetStartsOver() {
    const ChainDesc c = defaultChain();
    Runner r;
    r.setChain(c);
    std::vector<Event> first, second;
    std::vector<Event>* into = &first;
    r.onEvent = [&](const Event& e) { into->push_back(e); };
    const double sr = 48000.0, bpm = 120.0;
    drive(r, bpm, 24, sr, 0.0, 10.0);  // five bars
    const std::int64_t at = static_cast<std::int64_t>(10.0 * sr);
    into = &second;
    // Reset a sample after a pulse (as a clock module's reset trails its clock): that pulse is bar 0.
    drive(r, bpm, 24, sr, 10.0, 10.0, [&](std::int64_t n) { return n == at + 1; });
    // Everything sounding ended at the reset, and from there the song plays again from bar 0.
    const std::int64_t span = barTicks(buildSong(c).song) * 4;
    std::vector<Event> replay;
    bool after = false;
    for (const Event& e : second) {
        if (!after && e.tick == 0 && e.kind == Event::On) after = true;
        if (after) replay.push_back(e);
    }
    CHECK(after);
    CHECK(ekeyed(replay, span) == ekeyed(first, span));
    CHECK(r.tick() < span / 4 * 6);  // five bars on from the reset, not fifteen from the start
}

static void stopEndsNotesAndCarriesOn() {
    const ChainDesc c = defaultChain();
    Runner r;
    r.setChain(c);
    const double sr = 48000.0, bpm = 120.0;
    drive(r, bpm, 24, sr, 0.0, 3.0);
    CHECK(r.running());
    const std::int64_t before = r.tick();
    // The clock stops: four periods later every gate is down and the count holds.
    Runner* rp = &r;
    for (int n = 0; n < 6000; ++n) rp->step(false, false, true, static_cast<float>(sr));
    CHECK(!r.running());
    for (const VoiceFrame& f : r.voices())
        for (float g : f.gate) CHECK(g == 0.f);
    CHECK(r.tick() >= before);
    // Pulses again: it carries on from the same count.
    const std::int64_t held = r.tick();
    drive(r, bpm, 24, sr, 3.125, 1.0);
    CHECK(r.running());
    CHECK(r.tick() > held);
    // Run low stops it too.
    drive(r, bpm, 24, sr, 4.125, 0.5, nullptr, [](std::int64_t) { return false; });
    CHECK(!r.running());
}

static void changesLandWhenTheyShould() {
    ChainDesc c = defaultChain();
    Runner r;
    r.setChain(c);
    const double sr = 48000.0, bpm = 120.0;  // a bar is 2 s
    drive(r, bpm, 24, sr, 0.0, 3.0);         // into bar 1
    const std::uint64_t seedBefore = r.currentSong()->groups[0].rhythmSeed;
    // A live value: in the song at once.
    c.groups[0].density = 3;
    r.setChain(c);
    CHECK(r.currentSong()->groups[0].density == 3);
    // A reroll: waits for the bar line.
    rerollRhythm(c, 0);
    r.setChain(c);
    CHECK(r.currentSong()->groups[0].rhythmSeed == seedBefore);
    drive(r, bpm, 24, sr, 3.0, 0.5);  // still bar 1
    CHECK(r.currentSong()->groups[0].rhythmSeed == seedBefore);
    drive(r, bpm, 24, sr, 3.5, 1.0);  // past bar 2's line
    CHECK(r.currentSong()->groups[0].rhythmSeed == c.groups[0].rhythmSeed);
    // A voice moved to another group: a new song from the bar line, with the frames remapped.
    VoiceDesc moved = c.groups[0].voices.back();
    c.groups[0].voices.pop_back();
    c.groups[1].voices.push_back(moved);
    r.setChain(c);
    drive(r, bpm, 24, sr, 4.5, 2.0);
    CHECK(r.currentSong()->groups[0].voices.size() == 1);
    CHECK(r.currentSong()->groups[1].voices.size() == 2);
    CHECK(r.currentSong()->groups[1].voices[1].pitchSeed == moved.pitchSeed);  // its notes go with it
    CHECK(r.voices().size() == 4);
}

static void outputsFollowTheNotes() {
    const ChainDesc c = defaultChain();
    Runner r;
    r.setChain(c);
    std::uint32_t polyMax = 0;
    int polyChannelsSeen = 0, turns = 0, ties = 0;
    const double sr = 48000.0, bpm = 120.0, period = sr * 60.0 / (bpm * 24);
    for (std::int64_t n = 0; n < static_cast<std::int64_t>(16.0 * sr); ++n) {
        const bool pulse = std::floor(static_cast<double>(n) / period) > std::floor(static_cast<double>(n - 1) / period);
        r.step(pulse, false, true, static_cast<float>(sr));
        const VoiceFrame& chord = r.voices()[3];
        int on = 0;
        for (float g : chord.gate) on += g > 0.f;
        polyChannelsSeen = std::max(polyChannelsSeen, on);
        polyMax = std::max(polyMax, chord.trigs);
        // Exactly one of the two leads holds the turn once either has played.
        const float a = r.voices()[0].turn, b = r.voices()[1].turn;
        if (a > 0.f || b > 0.f) turns += (a > 0.f) + (b > 0.f) == 1;
        ties += r.voices()[0].slide > 0.f;
    }
    CHECK(polyChannelsSeen >= 3);  // a four-note chord across its own channels
    CHECK(polyMax > 0);
    CHECK(turns > 0);
    CHECK(r.groups()[0].hits > 0);
    CHECK(r.groups()[0].cycles >= 1);
    CHECK(r.song().bars >= 7);
    CHECK(r.song().phrases >= 2);
    CHECK(r.song().changes >= 1);
    (void)ties;
}

// A Rhythm duplicated in place (Ctrl-D): a new, empty group lands before the voices, mid-play. The voices keep their
// channels; only the groups change. Then the other ways a chain can change shape while it plays.
static void chainChangesShapeWhilePlaying() {
    const double sr = 48000.0, bpm = 120.0;
    ChainDesc c = defaultChain();
    Runner r;
    r.setChain(c);
    drive(r, bpm, 24, sr, 0.0, 3.0);
    GroupDesc copy = c.groups[0];
    copy.voices.clear();
    c.groups.insert(c.groups.begin(), copy);  // the copy has the original's id: the Core gives it a fresh one
    c.groups[0].id = 0;
    assignIds(c);
    r.setChain(c);
    drive(r, bpm, 24, sr, 3.0, 4.0);
    CHECK(r.currentSong()->groups.size() == 4);
    CHECK(r.groups().size() == 4);
    CHECK(r.currentSong()->groups[0].voices.empty());
    // An empty group plays nothing, and everyone else still plays.
    std::vector<Event> got;
    r.onEvent = [&](const Event& e) { got.push_back(e); };
    drive(r, bpm, 24, sr, 7.0, 4.0);
    CHECK(!got.empty());
    // Every group emptied; then a Rhythm with nothing at all; then back.
    for (GroupDesc& g : c.groups) g.voices.clear();
    r.setChain(c);
    drive(r, bpm, 24, sr, 11.0, 4.0);
    CHECK(r.voices().empty());
    ChainDesc none = c;
    none.groups.clear();
    r.setChain(none);
    drive(r, bpm, 24, sr, 15.0, 4.0);
    CHECK(r.groups().empty());
    const ChainDesc back = defaultChain();
    r.setChain(back);
    got.clear();
    drive(r, bpm, 24, sr, 19.0, 4.0);
    CHECK(r.voices().size() == 4);
    CHECK(!got.empty());
}

// Harmony's Root in: every change plays the held root, and the Chord root output says so. Live: heard at once.
static void rootInHoldsTheChord() {
    ChainDesc c = defaultChain();
    c.core.hold = 2;  // D, in A minor
    const Built b = buildSong(c);
    for (std::int64_t t = 0; t < barTicks(b.song) * 16; t += 480) CHECK(chordRootAt(b.song, t) == 2);
    CHECK(gridKey(c) == gridKey(defaultChain()));
    Runner r;
    r.setChain(defaultChain());
    drive(r, 120.0, 24, 48000.0, 0.0, 2.0);
    r.setChain(c);
    drive(r, 120.0, 24, 48000.0, 2.0, 0.3);
    CHECK(r.song().chordRootPc == 2);
    CHECK(r.currentSong()->harmony.hold == 2);
}

// Rhythm's Reset: from the restart on, the group plays its pattern from its first step, as it did from bar 0.
static void resetRestartsTheGroup() {
    ChainDesc c = defaultChain();
    const Built plain = buildSong(c);
    const std::int64_t bt = barTicks(plain.song), R = 2 * bt + 720;  // a 1/16 three steps into bar 2
    c.groups[0].restart = R;
    const Built moved = buildSong(c);
    CHECK(gridKey(c) == gridKey(defaultChain()));
    auto starts = [](const Song& s, std::uint64_t a, std::uint64_t b, std::int64_t from, std::int64_t to, std::int64_t shift) {
        std::vector<std::int64_t> out;
        for (const Note& n : notes(s, from, to))
            if (n.voice == a || n.voice == b) out.push_back(n.start - shift);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    };
    const std::uint64_t a = c.groups[0].voices[0].id, v2 = c.groups[0].voices[1].id;
    const auto want = starts(plain.song, a, v2, 0, bt, 0), got = starts(moved.song, a, v2, R, R + bt, R);
    CHECK(!want.empty());
    CHECK(got == want);
    // Before the restart nothing moves.
    CHECK(starts(plain.song, a, v2, 0, 2 * bt, 0) == starts(moved.song, a, v2, 0, 2 * bt, 0));
}

// Accent fires on the hits the engine accents, whatever the generator: an accented hit plays at accent velocity.
static void accentsFollowEveryGenerator() {
    for (const char* gen : {"", "metric", "euclid", "register"}) {
        ChainDesc c = defaultChain();
        c.groups[0].generator = gen;
        c.groups[0].direction = 2;  // Pendulum, so a slot isn't its step
        Runner r;
        r.setChain(c);
        std::vector<std::int64_t> accented;
        const std::uint64_t first = c.groups[0].voices[0].id;
        (void)first;
        r.onEvent = [&](const Event& e) {
            if (e.kind == Event::On && (e.channel == 1 || e.channel == 2) && e.velocity == 113) accented.push_back(e.tick);
        };
        drive(r, 120.0, 24, 48000.0, 0.0, 8.0);
        std::sort(accented.begin(), accented.end());
        accented.erase(std::unique(accented.begin(), accented.end()), accented.end());
        CHECK(r.groups()[0].accents == accented.size());
        if (r.groups()[0].accents != accented.size())
            std::fprintf(stderr, "  generator '%s': %u accents, want %zu\n", gen, r.groups()[0].accents, accented.size());
        CHECK(r.groups()[0].cycles >= 1);
    }
}

// The menus: grid settings wait for the bar line, the voice overrides are live, and each reaches the song.
static void menusReachTheSong() {
    ChainDesc c = defaultChain();
    c.groups[0].direction = 1;
    c.groups[0].jitter = 20;
    c.groups[0].overlap = 1;
    c.groups[0].repeats = 3;
    c.groups[0].ramp = -50;
    c.groups[0].fillEvery = 2;
    c.groups[0].fillBars = 2;
    VoiceDesc& v = c.groups[0].voices[0];
    v.notes = "pink";
    v.notesParams = {{"dice", 3}, {"loop", 1}};
    v.tie = true;
    const Built b = buildSong(c);
    const Group& g = b.song.groups[0];
    CHECK(g.direction == Direction::Backward);
    CHECK(g.jitter == 20 && g.overlap == Overlap::Cut && g.repeats == 3 && g.ramp == -50);
    CHECK(g.fillEvery == 2 && g.fillBars == 2);
    CHECK(g.voices[0].notesGen.use == "pink" && g.voices[0].notesGen.params.at("pink").at("dice") == 3);
    CHECK(g.voices[0].tie);
    CHECK(gridKey(c) != gridKey(defaultChain()));
    ChainDesc live = defaultChain();
    live.groups[1].voices[0].accent = 90;
    live.groups[1].voices[0].gatePercent = 150;
    live.groups[1].voices[0].octaveLow = -1;
    live.groups[1].voices[0].octaveHigh = 1;
    CHECK(gridKey(live) == gridKey(defaultChain()));
    const Built lb = buildSong(live);
    CHECK(lb.song.groups[1].voices[0].overrides.accent == 90);
    CHECK(lb.song.groups[1].voices[0].overrides.octaveHigh == 1);
    // Timed fills: the last 2 bars of every 2 phrases (8 bars) light Fill.
    Runner r;
    r.setChain(c);
    bool lit = false, unlit = false;
    const double sr = 48000.0, period = sr * 60.0 / (120.0 * 24);
    for (std::int64_t n = 0; n < static_cast<std::int64_t>(18.0 * sr); ++n) {
        const bool pulse = std::floor(static_cast<double>(n) / period) > std::floor(static_cast<double>(n - 1) / period);
        r.step(pulse, false, true, static_cast<float>(sr));
        const std::int64_t bar = r.tick() / barTicks(b.song);
        if (n % 64) continue;
        const bool want = bar % 8 >= 6;
        if (r.groups()[0].fill > 0.f) {
            lit = true;
            CHECK(want);
        } else {
            unlit = true;
        }
    }
    CHECK(lit && unlit);
}


// A song with nothing on its clock plays from its few still states exactly as the bar-by-bar replay would, restarts
// and a live Vary included.
static void stillSongsMatchTheReplay() {
    const Built b = buildSong(defaultChain());
    const std::int64_t bt = barTicks(b.song);
    Song still = b.song;
    still.groups[0].restart = 5 * bt + 360;
    still.groups[2].restart = 9 * bt;
    Song replayed = still;
    Row inert;  // on, so the replay runs bar by bar, and never acts
    inert.id = 999;
    inert.scope = Scope::Group;
    inert.target = replayed.groups[0].id;
    inert.param = Param::Density;
    inert.every = 1;
    inert.chance = 0;
    replayed.matrix.push_back(inert);
    for (bool vary : {false, true}) {
        Song a = still, z = replayed;
        if (vary) a.vary = z.vary = Song::LiveVary{77, 5, true, true};
        const auto want = keyed(notes(z, 0, 24 * bt));
        CHECK(!want.empty());
        CHECK(keyed(notes(a, 0, 24 * bt)) == want);
    }
}

// The note-ons a runner played in [from, to), and the song's.
using OnKey = std::tuple<std::int64_t, int, int, int>;
static std::vector<OnKey> ons(const std::vector<Event>& es, std::int64_t from, std::int64_t to) {
    std::vector<OnKey> out;
    for (const Event& e : es)
        if (e.kind == Event::On && e.tick >= from && e.tick < to) out.emplace_back(e.tick, e.channel, e.note, e.velocity);
    std::sort(out.begin(), out.end());
    return out;
}
static std::vector<OnKey> ons(const Song& s, std::int64_t from, std::int64_t to) { return ons(events(notes(s, 0, to)), from, to); }

// A letter is A with its seeds rolled again: the same B every time, A exactly again after it.
static void lettersComeBack() {
    ChainDesc c = defaultChain();
    const Built a = buildSong(c);
    const std::int64_t bt = barTicks(a.song);
    c.core.letter = 1;
    const Built b = buildSong(c), again = buildSong(c);
    CHECK(ons(b.song, 0, 8 * bt) == ons(again.song, 0, 8 * bt));
    CHECK(ons(b.song, 0, 8 * bt) != ons(a.song, 0, 8 * bt));
    CHECK(b.song.harmony.seed == a.song.harmony.seed);  // the progression stays, unless the menu says otherwise
    CHECK(b.letter == 1);
    CHECK(gridKey(c) != gridKey(defaultChain()));
    CHECK(gridKey(c, false) == gridKey(defaultChain(), false));
    c.core.letterHarmony = true;
    CHECK(buildSong(c).song.harmony.seed != a.song.harmony.seed);

    // Playing: B from the bar line after it's asked for, then A again, note for note.
    ChainDesc d = defaultChain();
    Runner r;
    r.setChain(d);
    std::vector<Event> got;
    r.onEvent = [&](const Event& e) { got.push_back(e); };
    const double sr = 48000.0, bpm = 120.0;  // a bar is 2 s
    drive(r, bpm, 24, sr, 0.0, 3.0);          // into bar 1
    d.core.letter = 1;
    r.setChain(d);
    drive(r, bpm, 24, sr, 3.0, 2.0);  // bar 2 is B
    d.core.letter = 0;
    r.setChain(d);
    drive(r, bpm, 24, sr, 5.0, 6.0);  // bar 3 on is A
    CHECK(ons(got, 0, 2 * bt) == ons(a.song, 0, 2 * bt));
    CHECK(ons(got, 2 * bt, 3 * bt) == ons(b.song, 2 * bt, 3 * bt));
    CHECK(ons(got, 3 * bt, 5 * bt) == ons(a.song, 3 * bt, 5 * bt));
    CHECK(r.song().letter == 0);
}

// Vary: a few slots of each line, and the line exactly again when it's off. Instant: heard from the next step.
static void varyComesBack() {
    ChainDesc c = defaultChain();
    const Built a = buildSong(c);
    const std::int64_t bt = barTicks(a.song);
    c.core.varyDepth = 3;
    const Built v = buildSong(c);
    CHECK(v.varied);
    const auto plain = ons(a.song, 0, 4 * bt), varied = ons(v.song, 0, 4 * bt);
    CHECK(plain != varied);
    // Notes only: the rhythm stays, so the same ticks play, on the same channels.
    auto when = [](std::vector<OnKey> k) {
        for (auto& x : k) std::get<2>(x) = std::get<3>(x) = 0;
        return k;
    };
    CHECK(when(plain) == when(varied));
    c.core.varyCount = 1;
    CHECK(ons(buildSong(c).song, 0, 4 * bt) != varied);  // New: another variation

    ChainDesc d = defaultChain();
    Runner r;
    r.setInstant(true);
    r.setChain(d);
    std::vector<Event> got;
    r.onEvent = [&](const Event& e) { got.push_back(e); };
    const double sr = 48000.0, bpm = 120.0;
    drive(r, bpm, 24, sr, 0.0, 3.0);  // half way through bar 1
    d.core.varyDepth = 3;
    r.setChain(d);
    CHECK(r.currentSong()->vary.depth == 3);  // instant: in the song at once
    drive(r, bpm, 24, sr, 3.0, 2.0);
    CHECK(ons(got, 2 * bt, 5 * bt / 2) == ons(v.song, 2 * bt, 5 * bt / 2));
    d.core.varyDepth = 0;
    r.setChain(d);
    drive(r, bpm, 24, sr, 5.0, 3.0);
    CHECK(ons(got, 3 * bt, 4 * bt) == ons(a.song, 3 * bt, 4 * bt));
    // Instant only covers what plays: a change of layout still waits for the bar line.
    d.groups[0].steps = 12;
    r.setChain(d);
    CHECK(r.currentSong()->groups[0].steps == 16);
}

// The lookahead: Bar fires on the clock, the bar line's notes that many samples later.
static void barLeadsTheNotes() {
    const ChainDesc c = defaultChain();
    Runner r;
    r.setLookahead(0.002f);
    r.setChain(c);
    const double sr = 48000.0, period = sr * 60.0 / (120.0 * 24);
    const std::int64_t bt = barTicks(buildSong(c).song);
    std::int64_t barAt = -1, noteAt = -1, n = 0;
    r.onEvent = [&](const Event& e) {
        if (noteAt < 0 && e.kind == Event::On && e.tick >= bt) noteAt = n;
    };
    std::uint32_t bars = 0;
    for (; n < static_cast<std::int64_t>(3 * sr); ++n) {
        const bool pulse = std::floor(static_cast<double>(n) / period) > std::floor(static_cast<double>(n - 1) / period);
        r.step(pulse, false, true, static_cast<float>(sr));
        if (r.song().bars != bars) {
            bars = r.song().bars;
            if (bars == 2) barAt = n;  // bar 1's line
        }
    }
    CHECK(barAt > 0);
    CHECK(noteAt - barAt == 96);
    if (noteAt - barAt != 96) std::fprintf(stderr, "  bar at %lld, its notes at %lld\n", (long long)barAt, (long long)noteAt);
}

int main() {
    rootInHoldsTheChord();
    stillSongsMatchTheReplay();
    lettersComeBack();
    varyComesBack();
    barLeadsTheNotes();
    resetRestartsTheGroup();
    accentsFollowEveryGenerator();
    menusReachTheSong();
    chainChangesShapeWhilePlaying();
    chainIsTheDefaultSong();
    clockPlaysTheEngine();
    resetStartsOver();
    stopEndsNotesAndCarriesOn();
    changesLandWhenTheyShould();
    outputsFollowTheNotes();
    if (failures) std::fprintf(stderr, "%d failed\n", failures);
    else std::printf("bridge: all passed\n");
    return failures;
}
