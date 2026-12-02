// Mono and Poly (VCV spec, "Mono voice", "Poly voice"): a group's members. Each plays the hits its group deals it;
// the Core does the thinking and hands each one its frame.
#include <cstdio>
#include <cstdlib>

#include "plugin.hpp"

using namespace planchette;

namespace {

json_t* voiceJson(VoiceModule* m) {
    json_t* root = json_object();
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(m->id.load()));
    json_object_set_new(root, "id", json_string(b));
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(m->seed.load()));
    json_object_set_new(root, "pitchSeed", json_string(b));
    return root;
}

void voiceFromJson(VoiceModule* m, json_t* root) {
    auto hex = [&](const char* key) -> std::uint64_t {
        json_t* j = json_object_get(root, key);
        return j && json_is_string(j) ? std::strtoull(json_string_value(j), nullptr, 16) : 0;
    };
    m->id = hex("id");
    m->seed = hex("pitchSeed");
}

// Octave: the knob plus 1 V an octave.
int octaveCv(Module* m, int param, int input) {
    float v = m->params[param].getValue();
    if (m->inputs[input].isConnected()) v += m->inputs[input].getVoltage();
    return clamp(static_cast<int>(std::lround(v)), -3, 3);
}

// "No group": lit while the voice has no Rhythm to its left (or no Core at the head of the chain).
struct NoGroupLight : widget::TransparentWidget {
    VoiceModule* module = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        const bool off = module && !module->linked(APP->engine->getFrame());
        nvgBeginPath(args.vg);
        nvgCircle(args.vg, box.size.x / 2, box.size.y / 2, box.size.x / 2);
        nvgFillColor(args.vg, off ? nvgRGB(0xF0, 0x80, 0x3C) : nvgRGB(0x4A, 0x45, 0x40));
        nvgFill(args.vg);
    }
};

// A light in the group's colour, at a brightness the module sets.
struct GroupLight : widget::TransparentWidget {
    VoiceModule* module = nullptr;
    std::atomic<float>* level = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        float a = 0.f;
        int g = 0;
        if (module && level) {
            a = module->linked(APP->engine->getFrame()) ? level->load() : 0.f;
            g = module->group.load();
        }
        nvgBeginPath(args.vg);
        nvgCircle(args.vg, box.size.x / 2, box.size.y / 2, box.size.x / 2);
        NVGcolor c = groupColour(g);
        nvgFillColor(args.vg, a > 0.f ? c : nvgRGB(0x4A, 0x45, 0x40));
        nvgFill(args.vg);
    }
};

void addStatusLights(ModuleWidget* w, Labels* l, VoiceModule* module, std::atomic<float>* level, const char* name, float W) {
    GroupLight* g = new GroupLight;
    g->module = module;
    g->level = level;
    g->box.pos = mm2px(Vec(3.f, 14.f));
    g->box.size = mm2px(Vec(2.2f, 2.2f));
    w->addChild(g);
    l->add(9.f, 15.1f, name, 5.f, kMuted, true);
    NoGroupLight* n = new NoGroupLight;
    n->module = module;
    n->box.pos = mm2px(Vec(W - 5.2f, 14.f));
    n->box.size = mm2px(Vec(2.2f, 2.2f));
    w->addChild(n);
    l->add(W - 13.f, 15.1f, "NO GROUP", 5.f, kMuted, true);
}

}  // namespace

// ---- Mono ---------------------------------------------------------------------------------------------------

struct Mono : VoiceModule {
    enum ParamId { TYPE, OCTAVE, WEIGHT, DENSITY, RANGE, WANDER, REROLL, MUTE, PARAMS_LEN };
    enum InputId { OCTAVE_CV, WEIGHT_CV, DENSITY_CV, RANGE_CV, WANDER_CV, REROLL_IN, MUTE_IN, INPUTS_LEN };
    enum OutputId { VOCT_OUT, GATE_OUT, TRIG_OUT, VELOCITY_OUT, TURN_OUT, SLIDE_OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    dsp::BooleanTrigger rerollButton;
    dsp::SchmittTrigger rerollTrig;
    TrigOut trigOut;
    std::atomic<float> turnLevel{0.f};

    Kind kind() const override { return Kind::Mono; }

    Mono() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configSwitch(TYPE, 0.f, 1.f, 0.f, "Type", {"Lead", "Bass"});
        configParam(OCTAVE, -3.f, 3.f, 1.f, "Octave")->snapEnabled = true;
        configParam(WEIGHT, 0.f, 16.f, 8.f, "Weight (its share of the group's hits)")->snapEnabled = true;
        configParam(DENSITY, 0.f, 16.f, 8.f, "Density (read under Density from voices)")->snapEnabled = true;
        configParam(RANGE, 1.f, 16.f, 16.f, "Range (fully right: all of the group's)")->snapEnabled = true;
        configParam(WANDER, 0.f, 16.f, 0.f, "Wander (fully left: inherit)")->snapEnabled = true;
        configButton(REROLL, "Reroll pitch");
        configSwitch(MUTE, 0.f, 1.f, 0.f, "Mute", {"Off", "On"});
        configInput(OCTAVE_CV, "Octave CV (1 V an octave)");
        configInput(WEIGHT_CV, "Weight CV");
        configInput(DENSITY_CV, "Density CV");
        configInput(RANGE_CV, "Range CV");
        configInput(WANDER_CV, "Wander CV");
        configInput(REROLL_IN, "Reroll pitch");
        configInput(MUTE_IN, "Mute (gate)");
        configOutput(VOCT_OUT, "V/Oct");
        configOutput(GATE_OUT, "Gate");
        configOutput(TRIG_OUT, "Trigger");
        configOutput(VELOCITY_OUT, "Velocity (0–10 V)");
        configOutput(TURN_OUT, "Turn (high while this voice owns the line)");
        configOutput(SLIDE_OUT, "Slide (high while a note ties into the next)");
    }

    void describe(bridge::VoiceDesc& v) override {
        v.poly = false;
        v.bass = params[TYPE].getValue() > 0.5f;
        v.octave = octaveCv(this, OCTAVE, OCTAVE_CV);
        v.weight = knobCvInt(this, WEIGHT, WEIGHT_CV, 0, 16);
        v.density = knobCvInt(this, DENSITY, DENSITY_CV, 0, 16);
        v.range = knobCvInt(this, RANGE, RANGE_CV, 1, 16);
        v.wander = knobCvInt(this, WANDER, WANDER_CV, 0, 16);
        v.mute = params[MUTE].getValue() > 0.5f || inputs[MUTE_IN].getVoltage() >= 1.f;
    }

    void process(const ProcessArgs& args) override {
        if (rerollButton.process(params[REROLL].getValue() > 0.f) | rerollTrig.process(inputs[REROLL_IN].getVoltage(), 0.1f, 1.f))
            ++rerolls;
        const bool on = linked(args.frame);
        const bridge::VoiceFrame f = on ? frame.read() : bridge::VoiceFrame();
        outputs[VOCT_OUT].setVoltage(f.voct[0]);
        outputs[GATE_OUT].setVoltage(f.gate[0]);
        outputs[TRIG_OUT].setVoltage(trigOut.process(f.trigs, args.sampleTime));
        outputs[VELOCITY_OUT].setVoltage(f.velocity[0]);
        outputs[TURN_OUT].setVoltage(f.turn);
        outputs[SLIDE_OUT].setVoltage(f.slide);
        turnLevel.store(f.turn > 0.f ? 1.f : 0.f, std::memory_order_relaxed);
    }

    json_t* dataToJson() override { return voiceJson(this); }
    void dataFromJson(json_t* root) override { voiceFromJson(this, root); }
};

struct MonoWidget : ModuleWidget {
    explicit MonoWidget(Mono* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Mono.svg")));
        const float W = 30.48f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "MONO");
        l->footer(W);
        addStrip(this, module, W);
        addStatusLights(this, l, module, module ? &module->turnLevel : nullptr, "TURN", W);

        addParam(createParamCentered<CKSS>(mm2px(Vec(W / 2, 22.5f)), module, Mono::TYPE));
        l->add(W / 2 - 9.f, 22.5f, "LEAD", 5.5f, kInk, true);
        l->add(W / 2 + 9.f, 22.5f, "BASS", 5.5f, kInk, true);

        const float cx[2] = {8.f, 22.48f};
        const int knob[4] = {Mono::OCTAVE, Mono::WEIGHT, Mono::RANGE, Mono::WANDER};
        const char* name[4] = {"OCTAVE", "WEIGHT", "RANGE", "WANDER"};
        const int cv[4] = {Mono::OCTAVE_CV, Mono::WEIGHT_CV, Mono::RANGE_CV, Mono::WANDER_CV};
        for (int i = 0; i < 4; ++i) {
            const float x = cx[i % 2], y = i < 2 ? 34.f : 55.f;
            addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(x, y)), module, knob[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, y + 9.5f)), module, cv[i]));
            l->add(x, y - 5.4f, name[i], 5.5f);
        }
        const float bx[3] = {5.6f, 15.24f, 24.9f};
        addParam(createParamCentered<Trimpot>(mm2px(Vec(bx[0], 76.f)), module, Mono::DENSITY));
        addParam(createParamCentered<VCVButton>(mm2px(Vec(bx[1], 76.f)), module, Mono::REROLL));
        addParam(createParamCentered<VCVLatch>(mm2px(Vec(bx[2], 76.f)), module, Mono::MUTE));
        const char* bName[3] = {"DENSITY", "REROLL", "MUTE"};
        const int in[3] = {Mono::DENSITY_CV, Mono::REROLL_IN, Mono::MUTE_IN};
        for (int i = 0; i < 3; ++i) {
            l->add(bx[i], 71.f, bName[i], 5.f);
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(bx[i], 85.f)), module, in[i]));
        }
        const char* oName[6] = {"V/OCT", "GATE", "TRIG", "VEL", "TURN", "SLIDE"};
        for (int i = 0; i < 6; ++i) {
            const float x = bx[i % 3], y = i < 3 ? 102.f : 115.f;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, y)), module, Mono::VOCT_OUT + i));
            l->add(x, y - 5.4f, oName[i], 5.f, kMuted);
        }
    }
};

Model* modelMono = createModel<Mono, MonoWidget>("Mono");

// ---- Poly ---------------------------------------------------------------------------------------------------

struct Poly : VoiceModule {
    enum ParamId { SIZE, VOICING, ARTICULATION, OCTAVE, WEIGHT, REROLL, MUTE, PARAMS_LEN };
    enum InputId { SIZE_CV, VOICING_CV, ARTICULATION_CV, OCTAVE_CV, WEIGHT_CV, REROLL_IN, MUTE_IN, INPUTS_LEN };
    enum OutputId { VOCT_OUT, GATE_OUT, VELOCITY_OUT, STRIKE_OUT, BOTTOM_OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    dsp::BooleanTrigger rerollButton;
    dsp::SchmittTrigger rerollTrig;
    TrigOut strikeOut;
    std::atomic<float> strikeLevel{0.f};

    Kind kind() const override { return Kind::Poly; }

    Poly() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configParam(SIZE, 1.f, 6.f, 4.f, "Chord size", " notes")->snapEnabled = true;
        configParam(VOICING, 1.f, 16.f, 1.f, "Voicing")->snapEnabled = true;
        configSwitch(ARTICULATION, 0.f, 3.f, 0.f, "Articulation", {"Sustain", "Restrike accents", "Restrike hits", "Pulse"});
        configParam(OCTAVE, -3.f, 3.f, 1.f, "Octave")->snapEnabled = true;
        configParam(WEIGHT, 0.f, 16.f, 8.f, "Weight")->snapEnabled = true;
        configButton(REROLL, "Reroll voicing");
        configSwitch(MUTE, 0.f, 1.f, 0.f, "Mute", {"Off", "On"});
        configInput(SIZE_CV, "Size CV");
        configInput(VOICING_CV, "Voicing CV");
        configInput(ARTICULATION_CV, "Articulation CV");
        configInput(OCTAVE_CV, "Octave CV (1 V an octave)");
        configInput(WEIGHT_CV, "Weight CV");
        configInput(REROLL_IN, "Reroll voicing");
        configInput(MUTE_IN, "Mute (gate)");
        configOutput(VOCT_OUT, "V/Oct (one channel per chord note)");
        configOutput(GATE_OUT, "Gate (per channel)");
        configOutput(VELOCITY_OUT, "Velocity (per channel, 0–10 V)");
        configOutput(STRIKE_OUT, "Strike");
        configOutput(BOTTOM_OUT, "Bottom (the lowest sounding note)");
    }

    void describe(bridge::VoiceDesc& v) override {
        v.poly = true;
        v.chordSize = knobCvInt(this, SIZE, SIZE_CV, 1, 6);
        v.voicing = knobCvInt(this, VOICING, VOICING_CV, 1, 16);
        v.articulation = knobCvInt(this, ARTICULATION, ARTICULATION_CV, 0, 3);
        v.octave = octaveCv(this, OCTAVE, OCTAVE_CV);
        v.weight = knobCvInt(this, WEIGHT, WEIGHT_CV, 0, 16);
        v.mute = params[MUTE].getValue() > 0.5f || inputs[MUTE_IN].getVoltage() >= 1.f;
    }

    void process(const ProcessArgs& args) override {
        if (rerollButton.process(params[REROLL].getValue() > 0.f) | rerollTrig.process(inputs[REROLL_IN].getVoltage(), 0.1f, 1.f))
            ++rerolls;
        const bool on = linked(args.frame);
        const bridge::VoiceFrame f = on ? frame.read() : bridge::VoiceFrame();
        const int n = clamp(f.channels, 1, bridge::kMaxPolyChannels);
        outputs[VOCT_OUT].setChannels(n);
        outputs[GATE_OUT].setChannels(n);
        outputs[VELOCITY_OUT].setChannels(n);
        for (int c = 0; c < n; ++c) {
            outputs[VOCT_OUT].setVoltage(f.voct[static_cast<std::size_t>(c)], c);
            outputs[GATE_OUT].setVoltage(f.gate[static_cast<std::size_t>(c)], c);
            outputs[VELOCITY_OUT].setVoltage(f.velocity[static_cast<std::size_t>(c)], c);
        }
        const float strike = strikeOut.process(f.trigs, args.sampleTime);
        outputs[STRIKE_OUT].setVoltage(strike);
        outputs[BOTTOM_OUT].setVoltage(f.bottom);
        float any = 0.f;
        for (int c = 0; c < n; ++c) any = std::max(any, f.gate[static_cast<std::size_t>(c)]);
        strikeLevel.store(any > 0.f ? 1.f : 0.f, std::memory_order_relaxed);
    }

    json_t* dataToJson() override { return voiceJson(this); }
    void dataFromJson(json_t* root) override { voiceFromJson(this, root); }
};

struct PolyWidget : ModuleWidget {
    explicit PolyWidget(Poly* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Poly.svg")));
        const float W = 30.48f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "POLY");
        l->footer(W);
        addStrip(this, module, W);
        addStatusLights(this, l, module, module ? &module->strikeLevel : nullptr, "SOUNDS", W);

        const float cx[2] = {8.f, 22.48f};
        const int knob[4] = {Poly::SIZE, Poly::VOICING, Poly::ARTICULATION, Poly::OCTAVE};
        const char* name[4] = {"SIZE", "VOICING", "ARTIC", "OCTAVE"};
        const int cv[4] = {Poly::SIZE_CV, Poly::VOICING_CV, Poly::ARTICULATION_CV, Poly::OCTAVE_CV};
        for (int i = 0; i < 4; ++i) {
            const float x = cx[i % 2], y = i < 2 ? 27.f : 48.f;
            addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(x, y)), module, knob[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, y + 9.5f)), module, cv[i]));
            l->add(x, y - 5.4f, name[i], 5.5f);
        }
        addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(8.f, 69.f)), module, Poly::WEIGHT));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(22.48f, 69.f)), module, Poly::WEIGHT_CV));
        l->add(8.f, 63.6f, "WEIGHT", 5.5f);
        l->add(22.48f, 63.6f, "CV", 5.f, kMuted);

        addParam(createParamCentered<VCVButton>(mm2px(Vec(8.f, 80.f)), module, Poly::REROLL));
        addParam(createParamCentered<VCVLatch>(mm2px(Vec(22.48f, 80.f)), module, Poly::MUTE));
        l->add(8.f, 76.f, "REROLL", 5.f);
        l->add(22.48f, 76.f, "MUTE", 5.f);
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(8.f, 88.5f)), module, Poly::REROLL_IN));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(22.48f, 88.5f)), module, Poly::MUTE_IN));

        const float bx[3] = {5.6f, 15.24f, 24.9f};
        const char* oName[5] = {"V/OCT", "GATE", "VEL", "STRIKE", "BOTTOM"};
        for (int i = 0; i < 5; ++i) {
            const float x = i < 3 ? bx[i] : (i == 3 ? 10.4f : 20.1f), y = i < 3 ? 102.f : 115.f;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, y)), module, Poly::VOCT_OUT + i));
            l->add(x, y - 5.4f, oName[i], 5.f, kMuted);
        }
    }
};

Model* modelPoly = createModel<Poly, PolyWidget>("Poly");
