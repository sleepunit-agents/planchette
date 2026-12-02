// The Core's engine room (VCV spec: "Clock, ticks and reset", "Implementation notes"): clock pulses in, ticks out,
// the engine's Player run over each new span, and its notes turned into what each voice's jacks carry.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "chain.hpp"
#include "hocket/engine.hpp"

namespace bridge {

// Clock pulses → ticks (960 a beat). Between pulses the ticks are spread over the last pulse's period, never past the
// next pulse's tick, so an event inside a pulse lands at its sample and the count never runs ahead.
class TickClock {
public:
    void setPpqn(int ppqn);
    int ppqn() const { return ppqn_; }
    // One sample. `pulse` and `reset` are rising edges.
    void step(bool pulse, bool reset, float sampleRate);
    bool started() const { return pulses_ >= 0; }  // a pulse since the last reset
    bool stopped() const { return stopped_; }        // no pulse for 4 periods
    std::int64_t tick() const { return tick_; }

private:
    int ppqn_ = 24;
    std::int64_t pulses_ = -1;   // pulses counted since the reset (the first is 0)
    std::int64_t since_ = 0;     // samples since the last pulse
    std::int64_t period_ = 0;    // samples between the last two pulses
    bool armed_ = false;         // a reset waits for the next pulse
    bool stopped_ = true;
    std::int64_t tick_ = 0;
};

// What one voice's jacks carry. Triggers are counts: a module fires a pulse each time its count moves.
struct VoiceFrame {
    bool active = false;
    int channels = 1;  // Poly: one per chord note
    std::array<float, kMaxPolyChannels> voct{}, gate{}, velocity{};
    std::uint32_t trigs = 0;  // Mono Trig, Poly Strike
    float turn = 0, slide = 0, bottom = 0;
};

// What a Rhythm's output jacks carry.
struct GroupFrame {
    bool active = false;
    std::uint32_t hits = 0, accents = 0, cycles = 0;
    float gate = 0, line = 0, fill = 0;
};

// What the song's jacks carry (Song outs, Harmony).
struct SongFrame {
    std::uint32_t bars = 0, phrases = 0, generated = 0, changes = 0, passes = 0;
    float tonic = 0, chordRoot = 0, fill = 0;
    std::int64_t bar = -1;
    int chordRootPc = 0;
    int letter = 0;       // the letter playing (the Song panel's), 0 A … 7 H
    bool varied = false;  // a Vary playing
    double barPos = 0;    // where the clock is, in bars from bar 0 (a fraction within the bar), as Bar sees it
    int phraseLength = 4;
};

class Runner {
public:
    Runner();
    ~Runner();

    // A chain, as the Core has read it. The first one plays at once. A change of live values is heard from the next
    // step; anything else waits for the next bar line, and is the new song from there (VCV spec rule 8).
    void setChain(const ChainDesc& chain);
    void setPpqn(int ppqn) { clock_.setPpqn(ppqn); }
    void setFreeze(bool on);
    // Changes that only re-roll what plays (a letter, a Vary, a reroll, Generate): off, they wait for the bar line
    // like any other; on, they're heard from the next step.
    void setInstant(bool on) { instant_ = on; }
    // The notes play this long after the clock, while Bar and Phrase fire on it: something clocked by Bar (a
    // sequencer driving the Letter) has answered by the time the bar line is played. 0: none.
    void setLookahead(float seconds) { lookahead_ = seconds; }

    // One sample: clock and reset edges, and the Run gate (true when unpatched).
    void step(bool pulse, bool reset, bool run, float sampleRate);

    const std::vector<VoiceFrame>& voices() const { return voiceFrames_; }  // per voice in chain order
    const std::vector<GroupFrame>& groups() const { return groupFrames_; }
    const SongFrame& song() const { return songFrame_; }
    std::int64_t tick() const { return last_; }
    bool running() const { return running_; }
    const hocket::Song* currentSong() const;
    void noteGenerated() { ++songFrame_.generated; }
    // How many times the count has gone back to bar 0 (a Reset), so the Core can drop what was tied to the old count.
    std::uint32_t rewinds() const { return rewinds_; }

    // For tests: every event the Player hands back, as it hands it back.
    std::function<void(const hocket::Event&)> onEvent;

private:
    void ahead(bool now, std::int64_t tick);
    void play(std::int64_t from, std::int64_t to);
    void handle(const hocket::Event& e);
    void boundaries(std::int64_t from, std::int64_t to);
    void allOff();
    void remap();
    void adopt(Built b);
    std::size_t firstVoice(std::size_t group) const;

    TickClock clock_;
    std::unique_ptr<hocket::Player> player_;
    std::unique_ptr<hocket::View> view_;  // the playing song as the engine reads it: slots and accents
    Built built_;                     // what the Player is playing
    std::unique_ptr<Built> pending_;  // waiting for the bar line
    std::string key_, pendingKey_;    // their gridKeys
    std::string seedless_, pendingSeedless_;  // and without their seeds
    std::string fullKeyLast_;         // the last chain given, live values and all
    std::vector<std::size_t> voiceIndex_;  // channel − 1 → index into voiceFrames_
    std::vector<std::size_t> voiceGroup_;  // voice index → group index
    std::vector<std::int64_t> groupHitTick_;
    std::int64_t lastChange_ = -1;
    std::int64_t lastQuantum_ = -1;
    std::vector<VoiceFrame> voiceFrames_;
    std::vector<GroupFrame> groupFrames_;
    SongFrame songFrame_;
    std::vector<std::array<int, kMaxPolyChannels>> polyNotes_;  // per voice: the note each poly channel holds, −1 free
    std::vector<int> monoNote_;                                 // per voice: the sounding note, −1 none
    std::vector<std::int64_t> monoOff_;                         // per voice: the tick its last note ended
    std::vector<std::int64_t> groupStep_;                       // per group: the last step count seen
    std::int64_t last_ = 0;
    bool running_ = false;
    bool freeze_ = false;
    bool instant_ = false;
    float lookahead_ = 0.f;
    struct Late {
        bool now;
        std::int64_t tick;
    };
    std::deque<Late> late_;           // the clock, waiting out the lookahead
    std::int64_t aheadTick_ = -1;     // the clock's tick as Bar and Phrase last saw it
    std::uint32_t rewinds_ = 0;
};

}  // namespace bridge
