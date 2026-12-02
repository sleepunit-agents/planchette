// The Core's expanders, touching its left side (VCV spec, "Harmony expander", "Song outs expander").
#include "plugin.hpp"

using namespace planchette;

// ---- Harmony ------------------------------------------------------------------------------------------------

struct Harmony : HarmonyModule {
    enum ParamId { CHANGES, LENGTH, RANGE, WANDER, REROLL, PARAMS_LEN };
    enum InputId { CHANGES_CV, LENGTH_CV, RANGE_CV, WANDER_CV, REROLL_IN, ROOT_IN, INPUTS_LEN };
    enum OutputId { CHANGE_OUT, ROOT_OUT, PASS_OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    dsp::BooleanTrigger rerollButton;
    dsp::SchmittTrigger rerollTrig;
    TrigOut changeOut, passOut;

    Kind kind() const override { return Kind::Harmony; }

    Harmony() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configSwitch(CHANGES, 0.f, 4.f, 2.f, "Changes every", {"1/4 bar", "1/2 bar", "1 bar", "2 bars", "4 bars"});
        configParam(LENGTH, 1.f, 16.f, 4.f, "Length", " changes")->snapEnabled = true;
        configParam(RANGE, 1.f, 16.f, 8.f, "Range")->snapEnabled = true;
        configParam(WANDER, 1.f, 16.f, 8.f, "Wander")->snapEnabled = true;
        configButton(REROLL, "Reroll the progression");
        configInput(CHANGES_CV, "Changes every CV");
        configInput(LENGTH_CV, "Length CV");
        configInput(RANGE_CV, "Range CV");
        configInput(WANDER_CV, "Wander CV");
        configInput(REROLL_IN, "Reroll the progression");
        configInput(ROOT_IN, "Root in (V/Oct: holds the chord root while patched)");
        configOutput(CHANGE_OUT, "Chord change");
        configOutput(ROOT_OUT, "Chord root (V/Oct)");
        configOutput(PASS_OUT, "Pass (the progression starts over)");
    }

    // The key the Core read last, for quantizing Root in (read on the Core's thread, used on ours).
    std::atomic<int> keyRoot{9}, keyScale{1};

    // Root in, as a note on the song's scale: the nearest scale note to the input (ties go down).
    static int quantize(float volts, int root, int scale) {
        const int note = static_cast<int>(std::lround(volts * 12.f)) + 60;
        const std::uint16_t mask = hocket::kScales[static_cast<std::size_t>(clamp(scale, 0, 34))].mask;
        auto in = [&](int n) { return (mask >> (((n - root) % 12 + 12) % 12)) & 1; };
        for (int d = 0; d <= 6; ++d) {
            if (in(note - d)) return note - d;
            if (in(note + d)) return note + d;
        }
        return note;
    }

    void describe(bridge::CoreDesc& c) override {
        keyRoot = c.root;
        keyScale = c.scale;
        if (inputs[ROOT_IN].isConnected()) {
            const int n = quantize(inputs[ROOT_IN].getVoltage(), c.root, c.scale);
            c.hold = ((n % 12) + 12) % 12;
        }
        c.changesEvery = knobCvInt(this, CHANGES, CHANGES_CV, 0, 4);
        c.harmonyLength = knobCvInt(this, LENGTH, LENGTH_CV, 1, 16);
        c.harmonyRange = knobCvInt(this, RANGE, RANGE_CV, 1, 16);
        c.harmonyWander = knobCvInt(this, WANDER, WANDER_CV, 1, 16);
    }

    void process(const ProcessArgs& args) override {
        if (rerollButton.process(params[REROLL].getValue() > 0.f) | rerollTrig.process(inputs[REROLL_IN].getVoltage(), 0.1f, 1.f))
            ++rerolls;
        const bool on = linked(args.frame);
        const bridge::SongFrame f = on ? frame.read() : bridge::SongFrame();
        outputs[CHANGE_OUT].setVoltage(changeOut.process(f.changes, args.sampleTime));
        // With Root in patched: that input, quantized to the scale, in its own octave.
        if (on && inputs[ROOT_IN].isConnected())
            outputs[ROOT_OUT].setVoltage(static_cast<float>(quantize(inputs[ROOT_IN].getVoltage(), keyRoot, keyScale) - 60) / 12.f);
        else
            outputs[ROOT_OUT].setVoltage(f.chordRoot);
        outputs[PASS_OUT].setVoltage(passOut.process(f.passes, args.sampleTime));
    }
};

struct HarmonyWidget : ModuleWidget {
    explicit HarmonyWidget(Harmony* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Harmony.svg")));
        const float W = 40.64f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "HARMONY");
        l->footer(W);
        const float cx[2] = {11.f, 29.64f};
        const int knob[4] = {Harmony::CHANGES, Harmony::LENGTH, Harmony::RANGE, Harmony::WANDER};
        const char* name[4] = {"CHANGES", "LENGTH", "RANGE", "WANDER"};
        for (int i = 0; i < 4; ++i) {
            const float x = cx[i % 2], y = i < 2 ? 22.f : 49.f;
            addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x, y)), module, knob[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, y + 12.f)), module, Harmony::CHANGES_CV + i));
            l->add(x, y - 7.6f, name[i], 6.f, kInk, true);
        }
        const float bx[3] = {7.6f, 20.32f, 33.f};
        addParam(createParamCentered<VCVButton>(mm2px(Vec(bx[0], 82.f)), module, Harmony::REROLL));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(bx[1], 82.f)), module, Harmony::REROLL_IN));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(bx[2], 82.f)), module, Harmony::ROOT_IN));
        l->add(bx[0], 76.5f, "REROLL", 5.f);
        l->add(bx[1], 76.5f, "REROLL", 5.f);
        l->add(bx[2], 76.5f, "ROOT IN", 5.f);
        const char* oName[3] = {"CHANGE", "ROOT", "PASS"};
        for (int i = 0; i < 3; ++i) {
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(bx[i], 108.f)), module, Harmony::CHANGE_OUT + i));
            l->add(bx[i], 102.5f, oName[i], 5.f, kMuted);
        }
    }
};

Model* modelHarmony = createModel<Harmony, HarmonyWidget>("Harmony");

// ---- Song outs ----------------------------------------------------------------------------------------------

struct SongOuts : SongOutsModule {
    enum ParamId { PARAMS_LEN };
    enum InputId { INPUTS_LEN };
    enum OutputId { BAR_OUT, PHRASE_OUT, TONIC_OUT, GENERATED_OUT, FILL_OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    TrigOut barOut, phraseOut, generatedOut;

    Kind kind() const override { return Kind::SongOuts; }

    SongOuts() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configOutput(BAR_OUT, "Bar");
        configOutput(PHRASE_OUT, "Phrase");
        configOutput(TONIC_OUT, "Tonic (V/Oct)");
        configOutput(GENERATED_OUT, "Generated (any Generate or reroll)");
        configOutput(FILL_OUT, "Fill (gate)");
    }

    void process(const ProcessArgs& args) override {
        const bool on = linked(args.frame);
        const bridge::SongFrame f = on ? frame.read() : bridge::SongFrame();
        outputs[BAR_OUT].setVoltage(barOut.process(f.bars, args.sampleTime));
        outputs[PHRASE_OUT].setVoltage(phraseOut.process(f.phrases, args.sampleTime));
        outputs[TONIC_OUT].setVoltage(f.tonic);
        outputs[GENERATED_OUT].setVoltage(generatedOut.process(f.generated, args.sampleTime));
        outputs[FILL_OUT].setVoltage(f.fill);
    }
};

struct SongOutsWidget : ModuleWidget {
    explicit SongOutsWidget(SongOuts* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/SongOuts.svg")));
        const float W = 20.32f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->add(W / 2, 4.2f, "SONG", 8.f, kInk, true);
        l->add(W / 2, 8.2f, "OUTS", 8.f, kInk, true);
        l->add(W / 2, 124.6f, "planchette", 5.f, kMuted, true);
        const char* oName[5] = {"BAR", "PHRASE", "TONIC", "GENERATED", "FILL"};
        for (int i = 0; i < 5; ++i) {
            const float y = 24.f + 20.f * i;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(W / 2, y)), module, SongOuts::BAR_OUT + i));
            l->add(W / 2, y - 6.f, oName[i], 5.5f, kMuted);
        }
    }
};

Model* modelSongOuts = createModel<SongOuts, SongOutsWidget>("SongOuts");
