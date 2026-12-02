// Planchette for VCV Rack: the module family, the handoffs between modules, and what every panel draws.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <rack.hpp>

#include "chain.hpp"
#include "runner.hpp"

using namespace rack;

extern Plugin* pluginInstance;
extern Model* modelCore;
extern Model* modelHarmony;
extern Model* modelSongOuts;
extern Model* modelRhythm;
extern Model* modelMono;
extern Model* modelPoly;
extern Model* modelSwell;

namespace planchette {

enum class Kind { Core, Harmony, SongOuts, Rhythm, Mono, Poly };

// One writer (the Core), one reader (the module), a whole value each sample: the reader never sees half of one.
template <typename T>
struct Handoff {
    T slot[2];
    std::atomic<int> latest{0};
    void write(const T& v) {
        const int w = 1 - latest.load(std::memory_order_relaxed);
        slot[w] = v;
        latest.store(w, std::memory_order_release);
    }
    T read() const { return slot[latest.load(std::memory_order_acquire)]; }
};

// Every module of the family. The Core walks its neighbours and marks each one it plays for.
struct Base : Module {
    virtual Kind kind() const = 0;
    std::atomic<std::int64_t> touched{-(std::int64_t{1} << 40)};  // the engine frame a Core last wrote this
    std::atomic<int> group{-1};                                     // its group's place in the chain (Rhythm, voices)
    Handoff<bridge::SongFrame> clock;  // the song's clock, written by the Core to every module it plays for (Swell reads it)
    bool linked(std::int64_t frame) const { return frame - touched.load(std::memory_order_relaxed) < 64; }
    void touch(std::int64_t frame, int g) {
        touched.store(frame, std::memory_order_relaxed);
        group.store(g, std::memory_order_relaxed);
    }
};

struct VoiceModule : Base {
    Handoff<bridge::VoiceFrame> frame;
    std::atomic<std::uint64_t> id{0}, seed{0};  // the voice's own: they move with it along the chain
    std::atomic<std::uint32_t> rerolls{0};      // asked for, not yet done by the Core
    std::atomic<bool> playing{false};           // in the song the Core is playing now
    virtual void describe(bridge::VoiceDesc& d) = 0;
};

struct RhythmModule : Base {
    Handoff<bridge::GroupFrame> frame;
    std::atomic<std::uint64_t> id{0}, rhythmSeed{0}, dealSeed{0};
    std::atomic<std::uint32_t> rerolls{0}, redeals{0};
    std::atomic<std::uint32_t> rerollAlls{0};  // the rhythm and every voice's notes at once
    std::atomic<std::uint32_t> resets{0};    // Reset pulses, not yet seen by the Core
    std::atomic<int> members{0}, owner{-1};  // for its lights
    virtual void describe(bridge::GroupDesc& d) = 0;
};

struct HarmonyModule : Base {
    Handoff<bridge::SongFrame> frame;
    std::atomic<std::uint32_t> rerolls{0};
    virtual void describe(bridge::CoreDesc& d) = 0;
};

// The Song panel (the "SongOuts" slug, kept so older patches load): Letter, Vary, and the song's outputs.
struct SongOutsModule : Base {
    Handoff<bridge::SongFrame> frame;
    std::atomic<bool> dirty{false};  // its Letter or Vary moved: the Core reads the chain at once
    virtual void describe(bridge::CoreDesc& d) = 0;
};

Base* family(Module* m);

// A knob plus its CV (VCV spec, CV conventions): ±5 V covers the knob's range, the sum clamps, a stepped control rounds.
float knobCv(Module* m, int param, int input, float lo, float hi);
int knobCvInt(Module* m, int param, int input, int lo, int hi);

// A right-click choice from a list of values, kept as the value (so a patch keeps its meaning if the list grows).
void addValueMenu(Menu* menu, const std::string& name, const std::vector<int>& values, const std::vector<std::string>& labels,
                  std::atomic<int>* target);
void jsonSetInt(json_t* root, const char* key, int v);
void jsonGetInt(json_t* root, const char* key, std::atomic<int>& v, int lo, int hi);

// A trigger out: 10 V for 1 ms each time a count moves.
struct TrigOut {
    std::uint32_t seen = 0;
    dsp::PulseGenerator pulse;
    float process(std::uint32_t count, float dt) {
        if (count != seen) {
            seen = count;
            pulse.trigger(1e-3f);
        }
        return pulse.process(dt) ? 10.f : 0.f;
    }
};

// ---- panels --------------------------------------------------------------------------------------------------

extern const NVGcolor kInk, kMuted, kEdge, kFace, kDisplay, kDisplayInk;
NVGcolor groupColour(int index);  // by the group's place in the chain
std::string divisionName(int index);

struct Label {
    float x, y;  // mm, the text's centre
    std::string text;
    float size;  // px at 100 %
    NVGcolor colour;
    bool bold;
};

// The panel's words: titles, control names, the wordmark.
struct Labels : widget::TransparentWidget {
    std::vector<Label> items;
    void add(float x, float y, const std::string& text, float size = 6.5f, NVGcolor colour = nvgRGB(0xD9, 0xD3, 0xC8), bool bold = false) {
        items.push_back({x, y, text, size, colour, bold});
    }
    void title(float widthMm, const std::string& text);
    void footer(float widthMm);
    void draw(const DrawArgs& args) override;
};

// A module's group colour: the strip under its title, lit while a Core plays for it, grey otherwise.
struct Strip : widget::TransparentWidget {
    Base* module = nullptr;
    void draw(const DrawArgs& args) override;
};

Strip* addStrip(ModuleWidget* w, Base* module, float widthMm, float y = 9.2f);

}  // namespace planchette
