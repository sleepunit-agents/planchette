// Core (VCV spec, "Core"): the song. It walks the chain of touching modules, builds the song from their knobs, runs
// the engine off the clock, and hands each module what its jacks carry.
#include <cinttypes>
#include <cstdio>
#include <map>
#include <set>

#include "plugin.hpp"

using namespace planchette;

namespace {

std::string hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016" PRIx64, v);
    return b;
}

bool parseHex(const char* s, std::uint64_t& out) {
    if (!s) return false;
    while (*s == ' ' || *s == '\t' || *s == '\n') ++s;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    std::uint64_t v = 0;
    int n = 0;
    for (; *s; ++s, ++n) {
        const char c = *s;
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c == ' ' || c == '\n' || c == '\r' || c == '\t') break;
        else return false;
        if (n >= 16) return false;
        v = v << 4 | static_cast<std::uint64_t>(d);
    }
    if (!n) return false;
    out = v;
    return true;
}

std::uint64_t jsonHex(json_t* root, const char* key, std::uint64_t fallback) {
    json_t* j = json_object_get(root, key);
    std::uint64_t v = fallback;
    if (j && json_is_string(j)) parseHex(json_string_value(j), v);
    return v;
}

int jsonInt(json_t* root, const char* key, int fallback) {
    json_t* j = json_object_get(root, key);
    return j && json_is_integer(j) ? static_cast<int>(json_integer_value(j)) : fallback;
}

const std::vector<std::string> kNotes = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

}  // namespace

struct Core : Base {
    enum ParamId { ROOT, SCALE, RANGE, WANDER, COLOUR, OCT_JUMPS, ACCENT, GATE, GENERATE, PARAMS_LEN };
    enum InputId {
        CLOCK_IN, RESET_IN, RUN_IN, GENERATE_IN, FREEZE_IN, FILL_IN,
        ROOT_CV, SCALE_CV, RANGE_CV, WANDER_CV, COLOUR_CV, OCT_JUMPS_CV, ACCENT_CV, GATE_CV,
        INPUTS_LEN
    };
    enum OutputId { OUTPUTS_LEN };
    enum LightId { RUN_LIGHT, LIGHTS_LEN };

    bridge::Runner runner;
    bridge::CoreDesc saved;  // seeds, counters and the menu's settings; the knobs are read each time
    int ppqn = 24;
    // Changes that only re-roll what plays (a letter, a Vary, a reroll, Generate) land at the next step, not the
    // next bar line.
    std::atomic<bool> instant{false};
    bool reseed = true;  // a new seed: every module in the chain takes fresh ids, in chain order
    std::atomic<bool> pasted{false};
    std::atomic<std::uint64_t> pastedSeed{0};
    std::atomic<bool> newSeedAsked{false};

    dsp::SchmittTrigger clockTrig, resetTrig, generateTrig;
    dsp::BooleanTrigger generateButton;
    std::uint32_t generates = 0;
    int countdown = 0;
    // Rhythm Resets: each group's restart tick, by group id. Dropped when the count goes back to bar 0.
    std::map<std::uint64_t, std::int64_t> restarts;
    std::uint32_t rewinds = 0;

    // The chain as walked this sample.
    std::vector<HarmonyModule*> harmonies;
    std::vector<SongOutsModule*> outs;
    std::vector<RhythmModule*> rhythms;
    std::vector<std::vector<VoiceModule*>> voices;  // per Rhythm
    std::vector<Module*> walked, lastWalked;

    // For the display (read by the widget).
    std::atomic<int> showRoot{9}, showScale{1}, showChord{-1}, showPhrase{4};
    std::atomic<std::int64_t> showBar{-1};

    Kind kind() const override { return Kind::Core; }

    Core() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configSwitch(ROOT, 0.f, 11.f, 9.f, "Root", kNotes);
        std::vector<std::string> scales;
        for (const hocket::Scale& s : hocket::kScales) scales.push_back(s.name);
        configSwitch(SCALE, 0.f, 34.f, 1.f, "Scale", scales);
        configParam(RANGE, 1.f, 16.f, 8.f, "Range")->snapEnabled = true;
        configParam(WANDER, 1.f, 16.f, 8.f, "Wander")->snapEnabled = true;
        configParam(COLOUR, 0.f, 16.f, 12.f, "Colour")->snapEnabled = true;
        configParam(OCT_JUMPS, 0.f, 16.f, 16.f, "Octave jumps")->snapEnabled = true;
        configParam(ACCENT, 0.f, 100.f, 50.f, "Accent")->snapEnabled = true;
        configParam(GATE, 1.f, 200.f, 100.f, "Gate", "%")->snapEnabled = true;
        configButton(GENERATE, "Generate (new seeds for everything)");
        configInput(CLOCK_IN, "Clock");
        configInput(RESET_IN, "Reset (the next pulse is bar 0)");
        configInput(RUN_IN, "Run (low: stopped)");
        configInput(GENERATE_IN, "Generate");
        configInput(FREEZE_IN, "Freeze (gate)");
        configInput(FILL_IN, "Fill (gate)");
        configInput(ROOT_CV, "Root CV (1/12 V a semitone)");
        configInput(SCALE_CV, "Scale CV");
        configInput(RANGE_CV, "Range CV");
        configInput(WANDER_CV, "Wander CV");
        configInput(COLOUR_CV, "Colour CV");
        configInput(OCT_JUMPS_CV, "Octave jumps CV");
        configInput(ACCENT_CV, "Accent CV");
        configInput(GATE_CV, "Gate % CV");
        configLight(RUN_LIGHT, "Running");
        newSeed();
    }

    void newSeed() {
        saved.masterSeed = random::u64();
        saved.generateCount = 0;
        saved.idCounter = 0;
        saved.harmonySeed = 0;
        reseed = true;
    }

    void onReset() override {
        const std::uint64_t keep = saved.masterSeed;
        saved = bridge::CoreDesc();
        saved.masterSeed = keep;
        ppqn = 24;
        newSeed();
    }

    // ---- the chain --------------------------------------------------------------------------------------

    void walk() {
        harmonies.clear();
        outs.clear();
        rhythms.clear();
        for (auto& v : voices) v.clear();
        walked.clear();
        // Left: the expanders, at most one of each, touching.
        for (Module* m = leftExpander.module; m;) {
            Base* b = family(m);
            if (!b) break;
            if (b->kind() == Kind::Harmony && harmonies.empty()) harmonies.push_back(static_cast<HarmonyModule*>(b));
            else if (b->kind() == Kind::SongOuts && outs.empty()) outs.push_back(static_cast<SongOutsModule*>(b));
            else break;
            walked.push_back(m);
            m = m->leftExpander.module;
        }
        walked.push_back(nullptr);
        // Right: Rhythms start groups; voices belong to the Rhythm on their left; a Core, a gap or anything else ends it.
        std::size_t groups = 0;
        for (Module* m = rightExpander.module; m;) {
            Base* b = family(m);
            if (!b) break;
            const Kind k = b->kind();
            if (k == Kind::Rhythm) {
                rhythms.push_back(static_cast<RhythmModule*>(b));
                if (voices.size() < ++groups) voices.emplace_back();
            } else if (k == Kind::Mono || k == Kind::Poly) {
                if (!groups) break;  // a voice with no Rhythm to its left: inactive, and so is everything after it
                voices[groups - 1].push_back(static_cast<VoiceModule*>(b));
            } else {
                break;
            }
            walked.push_back(m);
            m = m->rightExpander.module;
        }
        voices.resize(std::max(groups, voices.size()));
    }

    int rootValue() {
        float v = params[ROOT].getValue();
        if (inputs[ROOT_CV].isConnected()) v += inputs[ROOT_CV].getVoltage() * 12.f;  // V/Oct transposes the song
        const int r = static_cast<int>(std::lround(v));
        return ((r % 12) + 12) % 12;
    }

    void read() {
        bridge::ChainDesc d;
        d.core = saved;
        d.core.root = rootValue();
        d.core.scale = knobCvInt(this, SCALE, SCALE_CV, 0, 34);
        d.core.range = knobCvInt(this, RANGE, RANGE_CV, 1, 16);
        d.core.wander = knobCvInt(this, WANDER, WANDER_CV, 1, 16);
        d.core.colour = knobCvInt(this, COLOUR, COLOUR_CV, 0, 16);
        d.core.octaveJumps = knobCvInt(this, OCT_JUMPS, OCT_JUMPS_CV, 0, 16);
        d.core.accent = knobCvInt(this, ACCENT, ACCENT_CV, 0, 100);
        d.core.gatePercent = knobCvInt(this, GATE, GATE_CV, 1, 200);
        d.core.fill = inputs[FILL_IN].getVoltage() >= 1.f;
        if (!harmonies.empty()) harmonies[0]->describe(d.core);
        if (!outs.empty()) outs[0]->describe(d.core);

        std::set<std::uint64_t> seen;
        auto unique = [&](std::uint64_t id) { return reseed || !id || !seen.insert(id).second ? std::uint64_t{0} : id; };
        for (std::size_t gi = 0; gi < rhythms.size(); ++gi) {
            RhythmModule* r = rhythms[gi];
            bridge::GroupDesc g;
            r->describe(g);
            g.id = unique(r->id.load());
            g.rhythmSeed = r->rhythmSeed.load();
            g.dealSeed = r->dealSeed.load();
            for (VoiceModule* vm : voices[gi]) {
                bridge::VoiceDesc v;
                vm->describe(v);
                v.id = unique(vm->id.load());
                v.pitchSeed = vm->seed.load();
                g.voices.push_back(v);
            }
            d.groups.push_back(std::move(g));
        }
        if (reseed) {
            d.core.idCounter = 0;
            d.core.generateCount = 0;
            d.core.harmonySeed = 0;
            reseed = false;
        }
        bridge::assignIds(d);
        for (bridge::GroupDesc& g : d.groups) {
            const auto it = restarts.find(g.id);
            if (it != restarts.end()) g.restart = it->second;
        }

        // What was asked for since the last read: Generate, and each module's rerolls.
        bool generated = false;
        if (generates) {
            generates = 0;
            bridge::generate(d);
            generated = true;
        }
        if (!harmonies.empty() && harmonies[0]->rerolls.exchange(0)) {
            bridge::rerollHarmony(d);
            generated = true;
        }
        for (std::size_t gi = 0; gi < rhythms.size(); ++gi) {
            if (rhythms[gi]->rerolls.exchange(0)) bridge::rerollRhythm(d, gi), generated = true;
            if (rhythms[gi]->redeals.exchange(0)) bridge::rerollDeal(d, gi), generated = true;
            if (rhythms[gi]->rerollAlls.exchange(0)) {
                bridge::rerollRhythm(d, gi);
                for (std::size_t vi = 0; vi < voices[gi].size(); ++vi) bridge::rerollPitch(d, gi, vi);
                generated = true;
            }
            for (std::size_t vi = 0; vi < voices[gi].size(); ++vi)
                if (voices[gi][vi]->rerolls.exchange(0)) bridge::rerollPitch(d, gi, vi), generated = true;
        }
        if (generated) runner.noteGenerated();

        // The seeds live in the modules (a voice keeps its notes wherever it goes); the counters in the Core.
        for (std::size_t gi = 0; gi < rhythms.size(); ++gi) {
            const bridge::GroupDesc& g = d.groups[gi];
            rhythms[gi]->id = g.id;
            rhythms[gi]->rhythmSeed = g.rhythmSeed;
            rhythms[gi]->dealSeed = g.dealSeed;
            for (std::size_t vi = 0; vi < voices[gi].size(); ++vi) {
                voices[gi][vi]->id = g.voices[vi].id;
                voices[gi][vi]->seed = g.voices[vi].pitchSeed;
            }
        }
        saved.idCounter = d.core.idCounter;
        saved.generateCount = d.core.generateCount;
        saved.harmonySeed = d.core.harmonySeed;
        runner.setChain(d);
        showRoot = d.core.root;
        showScale = d.core.scale;
        showPhrase = d.core.phraseLength;
    }

    // Each module gets its frame: matched by id, since a chain that changed plays the old song until the bar line.
    void publish(std::int64_t frame) {
        const hocket::Song* s = runner.currentSong();
        const std::vector<bridge::VoiceFrame>& vf = runner.voices();
        const std::vector<bridge::GroupFrame>& gf = runner.groups();
        auto voiceAt = [&](std::uint64_t id) -> int {
            if (!s || !id) return -1;
            int k = 0;
            for (const hocket::Group& g : s->groups)
                for (const hocket::Voice& v : g.voices) {
                    if (v.id == id) return k;
                    ++k;
                }
            return -1;
        };
        auto groupAt = [&](std::uint64_t id) -> int {
            if (!s || !id) return -1;
            for (std::size_t k = 0; k < s->groups.size(); ++k)
                if (s->groups[k].id == id) return static_cast<int>(k);
            return -1;
        };
        const bridge::VoiceFrame silent;
        for (std::size_t gi = 0; gi < rhythms.size(); ++gi) {
            RhythmModule* r = rhythms[gi];
            r->touch(frame, static_cast<int>(gi));
            const int k = groupAt(r->id.load(std::memory_order_relaxed));
            r->frame.write(k >= 0 && static_cast<std::size_t>(k) < gf.size() ? gf[static_cast<std::size_t>(k)] : bridge::GroupFrame());
            r->members.store(static_cast<int>(voices[gi].size()), std::memory_order_relaxed);
            int owner = -1;
            for (std::size_t vi = 0; vi < voices[gi].size(); ++vi) {
                VoiceModule* vm = voices[gi][vi];
                vm->touch(frame, static_cast<int>(gi));
                const int at = voiceAt(vm->id.load(std::memory_order_relaxed));
                const bool on = at >= 0 && static_cast<std::size_t>(at) < vf.size();
                const bridge::VoiceFrame& f = on ? vf[static_cast<std::size_t>(at)] : silent;
                vm->frame.write(f);
                vm->playing.store(on, std::memory_order_relaxed);
                if (owner < 0 && (f.turn > 0.f || (f.channels > 1 && f.gate[0] > 0.f))) owner = static_cast<int>(vi);
            }
            r->owner.store(owner, std::memory_order_relaxed);
        }
        for (HarmonyModule* h : harmonies) {
            h->touch(frame, -1);
            h->frame.write(runner.song());
        }
        for (SongOutsModule* o : outs) {
            o->touch(frame, -1);
            o->frame.write(runner.song());
        }
        // The clock for anything that docks against the chain (Swell): every module the Core plays for, and itself.
        const bridge::SongFrame sf = runner.song();
        touch(frame, -1);
        clock.write(sf);
        for (Module* m : walked)
            if (Base* b = family(m)) b->clock.write(sf);
        showChord = runner.running() || runner.tick() > 0 ? runner.song().chordRootPc : -1;
        showBar = runner.song().bar;
    }

    void process(const ProcessArgs& args) override {
        if (pasted.exchange(false)) {
            saved.masterSeed = pastedSeed.load();
            reseed = true;
            countdown = 0;
        }
        if (newSeedAsked.exchange(false)) {
            newSeed();
            countdown = 0;
        }
        walk();
        if (walked != lastWalked) {
            lastWalked = walked;
            countdown = 0;
        }
        if (generateButton.process(params[GENERATE].getValue() > 0.f) |
            generateTrig.process(inputs[GENERATE_IN].getVoltage(), 0.1f, 1.f)) {
            ++generates;
            countdown = 0;
        }
        // A Rhythm's Reset: its steps start over from the next tick the Core plays (on the 20-tick grid every step
        // length shares), heard at once.
        if (runner.rewinds() != rewinds) {
            rewinds = runner.rewinds();
            restarts.clear();
            countdown = 0;
        }
        for (RhythmModule* r : rhythms)
            if (r->resets.exchange(0) && r->id.load()) {
                restarts[r->id.load()] = (runner.tick() + 19) / 20 * 20;
                countdown = 0;
            }
        if (!outs.empty() && outs[0]->dirty.exchange(false)) countdown = 0;
        // The knobs, the chain and any rerolls: read every 64 samples, and at once when something changed.
        if (--countdown <= 0) {
            countdown = 64;
            read();
        }
        runner.setPpqn(ppqn);
        runner.setInstant(instant);
        runner.setLookahead(0.002f);  // inaudible, and time for a sequencer clocked by Bar to answer before the bar line
        runner.setFreeze(inputs[FREEZE_IN].getVoltage() >= 1.f);
        const bool pulse = clockTrig.process(inputs[CLOCK_IN].getVoltage(), 0.1f, 1.f);
        const bool reset = resetTrig.process(inputs[RESET_IN].getVoltage(), 0.1f, 1.f);
        const bool run = !inputs[RUN_IN].isConnected() || inputs[RUN_IN].getVoltage() >= 1.f;
        runner.step(pulse, reset, run, args.sampleRate);
        publish(args.frame);
        lights[RUN_LIGHT].setBrightness(runner.running() ? 1.f : 0.f);
    }

    // ---- saved with the patch -------------------------------------------------------------------------------

    json_t* dataToJson() override {
        json_t* root = json_object();
        json_object_set_new(root, "masterSeed", json_string(hex(saved.masterSeed).c_str()));
        json_object_set_new(root, "generateCount", json_string(hex(saved.generateCount).c_str()));
        json_object_set_new(root, "idCounter", json_string(hex(saved.idCounter).c_str()));
        json_object_set_new(root, "harmonySeed", json_string(hex(saved.harmonySeed).c_str()));
        json_object_set_new(root, "ppqn", json_integer(ppqn));
        json_object_set_new(root, "barLength", json_integer(saved.barLength));
        json_object_set_new(root, "phraseLength", json_integer(saved.phraseLength));
        json_object_set_new(root, "octaveLow", json_integer(saved.octaveLow));
        json_object_set_new(root, "octaveHigh", json_integer(saved.octaveHigh));
        json_object_set_new(root, "changesEvery", json_integer(saved.changesEvery));
        json_object_set_new(root, "harmonyLength", json_integer(saved.harmonyLength));
        json_object_set_new(root, "harmonyRange", json_integer(saved.harmonyRange));
        json_object_set_new(root, "harmonyWander", json_integer(saved.harmonyWander));
        json_object_set_new(root, "instant", json_boolean(instant));
        return root;
    }

    void dataFromJson(json_t* root) override {
        saved.masterSeed = jsonHex(root, "masterSeed", saved.masterSeed);
        saved.generateCount = jsonHex(root, "generateCount", 0);
        saved.idCounter = jsonHex(root, "idCounter", 0);
        saved.harmonySeed = jsonHex(root, "harmonySeed", 0);
        ppqn = jsonInt(root, "ppqn", 24);
        saved.barLength = jsonInt(root, "barLength", 4);
        saved.phraseLength = jsonInt(root, "phraseLength", 4);
        saved.octaveLow = jsonInt(root, "octaveLow", -1);
        saved.octaveHigh = jsonInt(root, "octaveHigh", 2);
        saved.changesEvery = jsonInt(root, "changesEvery", 2);
        saved.harmonyLength = jsonInt(root, "harmonyLength", 4);
        saved.harmonyRange = jsonInt(root, "harmonyRange", 8);
        saved.harmonyWander = jsonInt(root, "harmonyWander", 8);
        json_t* in = json_object_get(root, "instant");
        instant = in && json_is_true(in);
        reseed = false;  // the modules keep the ids they were saved with
    }
};

// ---- the panel ----------------------------------------------------------------------------------------------

struct CoreDisplay : widget::TransparentWidget {
    Core* module = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        if (!font) return;
        int root = 9, scale = 1, chord = -1, phrase = 4;
        std::int64_t bar = -1;
        if (module) {
            root = module->showRoot, scale = module->showScale, chord = module->showChord, phrase = module->showPhrase;
            bar = module->showBar;
        }
        std::string key = kNotes[static_cast<std::size_t>(clamp(root, 0, 11))] + " " +
                          hocket::kScales[static_cast<std::size_t>(clamp(scale, 0, 34))].name;
        for (char& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        const std::string chordText = chord >= 0 ? "chord " + hocket::noteName(chord) : "stopped";
        const std::string where = bar >= 0 ? "bar " + std::to_string(bar % std::max(1, phrase) + 1) + " · phrase " +
                                                 std::to_string(bar / std::max(1, phrase) + 1)
                                           : "waiting for clock";
        nvgFontFaceId(args.vg, font->handle);
        nvgFillColor(args.vg, kDisplayInk);
        nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFontSize(args.vg, 11.f);
        nvgText(args.vg, 6.f, box.size.y * 0.3f, key.c_str(), nullptr);
        nvgFontSize(args.vg, 9.f);
        nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgText(args.vg, box.size.x - 6.f, box.size.y * 0.3f, chordText.c_str(), nullptr);
        nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(args.vg, nvgRGB(0x74, 0xB9, 0xA4));
        nvgText(args.vg, 6.f, box.size.y * 0.72f, where.c_str(), nullptr);
    }
    void draw(const DrawArgs& args) override {
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 4.f);
        nvgFillColor(args.vg, kDisplay);
        nvgFill(args.vg);
        nvgStrokeColor(args.vg, nvgRGB(0x2A, 0x34, 0x30));
        nvgStrokeWidth(args.vg, 1.f);
        nvgStroke(args.vg);
    }
};

struct CoreWidget : ModuleWidget {
    explicit CoreWidget(Core* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Core.svg")));
        const float W = 60.96f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "CORE");
        l->footer(W);

        CoreDisplay* d = new CoreDisplay;
        d->module = module;
        d->box.pos = mm2px(Vec(4.f, 9.5f));
        d->box.size = mm2px(Vec(W - 8.f, 12.f));
        addChild(d);

        // Root, Scale, Range, Wander: a knob and its CV each.
        const float cx[2] = {12.f, 42.5f};
        const float ry[2] = {33.f, 51.f};
        const int big[4] = {Core::ROOT, Core::SCALE, Core::RANGE, Core::WANDER};
        const int bigCv[4] = {Core::ROOT_CV, Core::SCALE_CV, Core::RANGE_CV, Core::WANDER_CV};
        const char* bigName[4] = {"ROOT", "SCALE", "RANGE", "WANDER"};
        for (int i = 0; i < 4; ++i) {
            const float x = cx[i % 2], y = ry[i / 2];
            addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x, y)), module, big[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x + 11.5f, y + 1.f)), module, bigCv[i]));
            l->add(x, y - 7.8f, bigName[i], 6.5f, kInk, true);
            l->add(x + 11.5f, y - 4.6f, "CV", 5.f, kMuted);
        }
        // Colour, Octave jumps, Accent, Gate %.
        const int small[4] = {Core::COLOUR, Core::OCT_JUMPS, Core::ACCENT, Core::GATE};
        const int smallCv[4] = {Core::COLOUR_CV, Core::OCT_JUMPS_CV, Core::ACCENT_CV, Core::GATE_CV};
        const char* smallName[4] = {"COLOUR", "OCT JUMPS", "ACCENT", "GATE %"};
        for (int i = 0; i < 4; ++i) {
            const float x = 7.6f + 15.25f * i;
            addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(x, 69.f)), module, small[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, 79.f)), module, smallCv[i]));
            l->add(x, 63.5f, smallName[i], 5.5f);
        }
        addParam(createParamCentered<VCVButton>(mm2px(Vec(37.f, 91.f)), module, Core::GENERATE));
        l->add(37.f, 86.f, "GENERATE", 5.5f, kDisplayInk, true);
        addChild(createLightCentered<SmallLight<GreenLight>>(mm2px(Vec(24.f, 91.f)), module, Core::RUN_LIGHT));
        l->add(24.f, 86.f, "RUN", 5.f, kMuted);
        // Clock, Reset, Run, Generate, Freeze, Fill.
        const int jack[6] = {Core::CLOCK_IN, Core::RESET_IN, Core::RUN_IN, Core::GENERATE_IN, Core::FREEZE_IN, Core::FILL_IN};
        const char* jackName[6] = {"CLOCK", "RESET", "RUN", "GEN", "FREEZE", "FILL"};
        for (int i = 0; i < 6; ++i) {
            const float x = 5.6f + 9.95f * i;
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, 108.f)), module, jack[i]));
            l->add(x, 102.f, jackName[i], 5.f);
        }
    }

    void appendContextMenu(Menu* menu) override {
        Core* m = getModule<Core>();
        if (!m) return;
        menu->addChild(new MenuSeparator);
        static const std::vector<int> ppqns = {4, 8, 24, 48, 96};
        menu->addChild(createIndexSubmenuItem(
            "Clock PPQN", {"4", "8", "24", "48", "96"},
            [=]() -> size_t {
                for (size_t i = 0; i < ppqns.size(); ++i)
                    if (ppqns[i] == m->ppqn) return i;
                return 2;
            },
            [=](size_t i) { m->ppqn = ppqns[i]; }));
        std::vector<std::string> beats, bars, octaves, changes = {"1/4 bar", "1/2 bar", "1 bar", "2 bars", "4 bars"}, counts;
        for (int i = 1; i <= 16; ++i) beats.push_back(std::to_string(i)), bars.push_back(std::to_string(i));
        for (int i = -1; i <= 2; ++i) octaves.push_back((i > 0 ? "+" : "") + std::to_string(i));
        for (int i = 1; i <= 16; ++i) counts.push_back(std::to_string(i));
        menu->addChild(createIndexSubmenuItem(
            "Letters, Vary and rerolls land", {"At the bar line", "At the next step"},
            [=]() -> size_t { return m->instant ? 1 : 0; }, [=](size_t i) { m->instant = i == 1; }));
        menu->addChild(createIndexSubmenuItem(
            "Bar length (beats)", beats, [=]() -> size_t { return static_cast<size_t>(m->saved.barLength - 1); },
            [=](size_t i) { m->saved.barLength = static_cast<int>(i) + 1; }));
        menu->addChild(createIndexSubmenuItem(
            "Phrase length (bars)", bars, [=]() -> size_t { return static_cast<size_t>(m->saved.phraseLength - 1); },
            [=](size_t i) { m->saved.phraseLength = static_cast<int>(i) + 1; }));
        menu->addChild(createIndexSubmenuItem(
            "Octave low", octaves, [=]() -> size_t { return static_cast<size_t>(clamp(m->saved.octaveLow, -1, 2) + 1); },
            [=](size_t i) { m->saved.octaveLow = static_cast<int>(i) - 1; }));
        menu->addChild(createIndexSubmenuItem(
            "Octave high", octaves, [=]() -> size_t { return static_cast<size_t>(clamp(m->saved.octaveHigh, -1, 2) + 1); },
            [=](size_t i) { m->saved.octaveHigh = static_cast<int>(i) - 1; }));
        menu->addChild(createSubmenuItem("Harmony (with no Harmony expander)", "", [=](Menu* sub) {
            sub->addChild(createIndexSubmenuItem(
                "Changes every", changes, [=]() -> size_t { return static_cast<size_t>(m->saved.changesEvery); },
                [=](size_t i) { m->saved.changesEvery = static_cast<int>(i); }));
            sub->addChild(createIndexSubmenuItem(
                "Length (changes)", counts, [=]() -> size_t { return static_cast<size_t>(m->saved.harmonyLength - 1); },
                [=](size_t i) { m->saved.harmonyLength = static_cast<int>(i) + 1; }));
            sub->addChild(createIndexSubmenuItem(
                "Range", counts, [=]() -> size_t { return static_cast<size_t>(m->saved.harmonyRange - 1); },
                [=](size_t i) { m->saved.harmonyRange = static_cast<int>(i) + 1; }));
            sub->addChild(createIndexSubmenuItem(
                "Wander", counts, [=]() -> size_t { return static_cast<size_t>(m->saved.harmonyWander - 1); },
                [=](size_t i) { m->saved.harmonyWander = static_cast<int>(i) + 1; }));
        }));
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("Master seed " + hex(m->saved.masterSeed)));
        menu->addChild(createMenuItem("Copy master seed", "", [=]() {
            glfwSetClipboardString(APP->window->win, hex(m->saved.masterSeed).c_str());
        }));
        menu->addChild(createMenuItem("Paste master seed", "", [=]() {
            std::uint64_t v;
            if (parseHex(glfwGetClipboardString(APP->window->win), v)) {
                m->pastedSeed = v;
                m->pasted = true;
            }
        }));
        menu->addChild(createMenuItem("New master seed", "", [=]() { m->newSeedAsked = true; }));
    }
};

Model* modelCore = createModel<Core, CoreWidget>("Core");
