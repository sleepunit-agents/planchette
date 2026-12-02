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

// ---- Song ---------------------------------------------------------------------------------------------------
// The song's own panel: which letter plays (A, the song as written, or B…H, A with some of its seeds rolled again),
// a Vary that comes back, and the song's outputs. Bar and Phrase fire a moment ahead of the notes, so a sequencer
// clocked by them can choose the next letter in time for the bar line.

static const std::vector<std::string> kLetterNames = {"A", "B", "C", "D", "E", "F", "G", "H"};

struct SongOuts : SongOutsModule {
    enum ParamId { LETTER, VARY, DEPTH, WHAT, NEW_VARY, PARAMS_LEN };
    enum InputId { LETTER_CV, VARY_IN, DEPTH_CV, NEW_IN, INPUTS_LEN };
    enum OutputId { BAR_OUT, PHRASE_OUT, TONIC_OUT, FILL_OUT, GENERATED_OUT, LETTER_OUT, VARIED_OUT, OUTPUTS_LEN };
    enum LightId { VARY_LIGHT, LIGHTS_LEN };

    TrigOut barOut, phraseOut, generatedOut;
    dsp::BooleanTrigger newButton;
    dsp::SchmittTrigger newTrig;

    // What the panel asks for, worked out each sample and read by the Core.
    std::atomic<int> letter{0}, depth{0}, what{0};
    std::atomic<std::uint64_t> varyCount{0};
    // The menu: what a letter rolls again.
    std::atomic<bool> rollNotes{true}, rollRhythm{true}, rollHarmony{false}, rollDeal{false};
    int lastSig = -1;
    std::uint64_t lastCount = 0;

    Kind kind() const override { return Kind::SongOuts; }

    SongOuts() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configSwitch(LETTER, 0.f, 7.f, 0.f, "Letter", kLetterNames);
        configSwitch(VARY, 0.f, 1.f, 0.f, "Vary", {"Off", "On"});
        configParam(DEPTH, 1.f, 16.f, 4.f, "Vary depth", " slots")->snapEnabled = true;
        configSwitch(WHAT, 0.f, 2.f, 0.f, "Vary what", {"Notes", "Rhythm", "Both"});
        configButton(NEW_VARY, "New variation");
        configInput(LETTER_CV, "Letter CV (1 V a letter, added to the knob)");
        configInput(VARY_IN, "Vary (gate)");
        configInput(DEPTH_CV, "Vary depth CV");
        configInput(NEW_IN, "New variation (trigger)");
        configOutput(BAR_OUT, "Bar (a moment ahead of the notes)");
        configOutput(PHRASE_OUT, "Phrase (a moment ahead of the notes)");
        configOutput(TONIC_OUT, "Tonic (V/Oct)");
        configOutput(FILL_OUT, "Fill (gate)");
        configOutput(GENERATED_OUT, "Generated (any Generate or reroll)");
        configOutput(LETTER_OUT, "Letter playing (1 V a letter, A is 0 V)");
        configOutput(VARIED_OUT, "Varied (gate: a Vary is playing)");
        configLight(VARY_LIGHT, "Vary");
    }

    void onReset() override {
        varyCount = 0;
        rollNotes = rollRhythm = true;
        rollHarmony = rollDeal = false;
    }

    void describe(bridge::CoreDesc& c) override {
        c.letter = letter;
        c.letterNotes = rollNotes, c.letterRhythm = rollRhythm, c.letterHarmony = rollHarmony, c.letterDeal = rollDeal;
        const int w = what;
        c.varyDepth = depth;
        c.varyNotes = w != 1;
        c.varyRhythm = w != 0;
        c.varyCount = varyCount;
    }

    void process(const ProcessArgs& args) override {
        int l = static_cast<int>(params[LETTER].getValue());
        if (inputs[LETTER_CV].isConnected()) l += static_cast<int>(std::lround(inputs[LETTER_CV].getVoltage()));
        l = clamp(l, 0, bridge::kLetters - 1);
        const bool on = params[VARY].getValue() > 0.f || inputs[VARY_IN].getVoltage() >= 1.f;
        const int d = on ? knobCvInt(this, DEPTH, DEPTH_CV, 1, 16) : 0;
        const int w = clamp(static_cast<int>(params[WHAT].getValue()), 0, 2);
        if (newButton.process(params[NEW_VARY].getValue() > 0.f) | newTrig.process(inputs[NEW_IN].getVoltage(), 0.1f, 1.f)) ++varyCount;
        letter = l, depth = d, what = w;
        const int sig = l | d << 3 | w << 8;
        if (sig != lastSig || varyCount != lastCount) {
            lastSig = sig;
            lastCount = varyCount;
            dirty = true;
        }
        lights[VARY_LIGHT].setBrightness(on ? 1.f : 0.f);

        const bool linkedNow = linked(args.frame);
        const bridge::SongFrame f = linkedNow ? frame.read() : bridge::SongFrame();
        outputs[BAR_OUT].setVoltage(barOut.process(f.bars, args.sampleTime));
        outputs[PHRASE_OUT].setVoltage(phraseOut.process(f.phrases, args.sampleTime));
        outputs[TONIC_OUT].setVoltage(f.tonic);
        outputs[FILL_OUT].setVoltage(f.fill);
        outputs[GENERATED_OUT].setVoltage(generatedOut.process(f.generated, args.sampleTime));
        outputs[LETTER_OUT].setVoltage(static_cast<float>(f.letter));
        outputs[VARIED_OUT].setVoltage(f.varied ? 10.f : 0.f);
    }

    json_t* dataToJson() override {
        json_t* root = json_object();
        json_object_set_new(root, "varyCount", json_integer(static_cast<json_int_t>(varyCount)));
        json_object_set_new(root, "rollNotes", json_boolean(rollNotes));
        json_object_set_new(root, "rollRhythm", json_boolean(rollRhythm));
        json_object_set_new(root, "rollHarmony", json_boolean(rollHarmony));
        json_object_set_new(root, "rollDeal", json_boolean(rollDeal));
        return root;
    }

    void dataFromJson(json_t* root) override {
        if (json_t* j = json_object_get(root, "varyCount"); j && json_is_integer(j)) varyCount = static_cast<std::uint64_t>(json_integer_value(j));
        auto flag = [&](const char* key, std::atomic<bool>& v) {
            if (json_t* j = json_object_get(root, key); j && json_is_boolean(j)) v = json_is_true(j);
        };
        flag("rollNotes", rollNotes);
        flag("rollRhythm", rollRhythm);
        flag("rollHarmony", rollHarmony);
        flag("rollDeal", rollDeal);
    }
};

// The letter playing, big; the one asked for when it hasn't landed yet; and whether a Vary is on.
struct SongDisplay : widget::TransparentWidget {
    SongOuts* module = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        if (!font) return;
        int playing = 0, asked = 0;
        bool varied = false, linkedNow = false;
        if (module) {
            const bridge::SongFrame f = module->frame.read();
            linkedNow = module->linked(APP->engine->getFrame());
            playing = linkedNow ? f.letter : module->letter.load();
            varied = linkedNow && f.varied;
            asked = module->letter;
        }
        nvgFontFaceId(args.vg, font->handle);
        nvgFillColor(args.vg, kDisplayInk);
        nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFontSize(args.vg, 30.f);
        std::string big = kLetterNames[static_cast<std::size_t>(clamp(playing, 0, 7))];
        if (varied) big += "′";
        nvgText(args.vg, 7.f, box.size.y * 0.55f, big.c_str(), nullptr);
        nvgFontSize(args.vg, 9.f);
        nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(args.vg, nvgRGB(0x74, 0xB9, 0xA4));
        const std::string top = !module ? "letter" : !linkedNow ? "no core" : asked != playing ? "next " + kLetterNames[static_cast<std::size_t>(clamp(asked, 0, 7))] : "playing";
        nvgText(args.vg, box.size.x - 6.f, box.size.y * 0.32f, top.c_str(), nullptr);
        if (varied) nvgText(args.vg, box.size.x - 6.f, box.size.y * 0.7f, "varied", nullptr);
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

struct SongOutsWidget : ModuleWidget {
    explicit SongOutsWidget(SongOuts* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/SongOuts.svg")));
        const float W = 50.8f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "SONG");
        l->footer(W);

        SongDisplay* d = new SongDisplay;
        d->module = module;
        d->box.pos = mm2px(Vec(4.f, 11.f));
        d->box.size = mm2px(Vec(W - 8.f, 15.f));
        addChild(d);

        // Letter: the knob, and CV added to it.
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(14.f, 40.f)), module, SongOuts::LETTER));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(36.f, 40.f)), module, SongOuts::LETTER_CV));
        l->add(14.f, 32.2f, "LETTER", 6.5f, kInk, true);
        l->add(36.f, 34.6f, "CV", 5.f, kMuted);
        l->add(25.f, 40.f, "A–H", 5.f, kMuted);

        // Vary: on (button or gate), depth, what, and a new variation.
        l->add(W / 2, 56.f, "VARY", 6.5f, kInk, true);
        addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(mm2px(Vec(8.f, 66.f)), module, SongOuts::VARY,
                                                                                         SongOuts::VARY_LIGHT));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(19.f, 66.f)), module, SongOuts::VARY_IN));
        addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(31.8f, 66.f)), module, SongOuts::DEPTH));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(43.f, 66.f)), module, SongOuts::DEPTH_CV));
        l->add(8.f, 60.6f, "ON", 5.f);
        l->add(19.f, 60.6f, "GATE", 5.f);
        l->add(31.8f, 60.6f, "DEPTH", 5.f);
        l->add(43.f, 60.6f, "CV", 5.f, kMuted);
        addParam(createParamCentered<CKSSThree>(mm2px(Vec(8.f, 81.f)), module, SongOuts::WHAT));
        l->add(17.5f, 77.4f, "BOTH", 4.5f, kMuted);
        l->add(17.5f, 81.f, "RHYTHM", 4.5f, kMuted);
        l->add(17.5f, 84.6f, "NOTES", 4.5f, kMuted);
        addParam(createParamCentered<VCVButton>(mm2px(Vec(31.8f, 81.f)), module, SongOuts::NEW_VARY));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(43.f, 81.f)), module, SongOuts::NEW_IN));
        l->add(31.8f, 75.6f, "NEW", 5.f);
        l->add(43.f, 75.6f, "NEW", 5.f);

        // The outputs.
        const char* top[4] = {"BAR", "PHRASE", "TONIC", "FILL"};
        const char* bottom[3] = {"GEN", "LETTER", "VARIED"};
        for (int i = 0; i < 4; ++i) {
            const float x = 7.6f + 11.87f * i;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, 101.f)), module, SongOuts::BAR_OUT + i));
            l->add(x, 95.5f, top[i], 5.f, kMuted);
        }
        for (int i = 0; i < 3; ++i) {
            const float x = 13.5f + 11.87f * i;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, 114.5f)), module, SongOuts::GENERATED_OUT + i));
            l->add(x, 109.f, bottom[i], 5.f, kMuted);
        }
    }

    void appendContextMenu(Menu* menu) override {
        SongOuts* m = getModule<SongOuts>();
        if (!m) return;
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("A letter rolls again"));
        auto item = [&](const char* name, std::atomic<bool>* v) {
            menu->addChild(createBoolMenuItem(name, "", [=]() { return v->load(); }, [=](bool on) {
                *v = on;
                m->dirty = true;
            }));
        };
        item("Notes", &m->rollNotes);
        item("Rhythm", &m->rollRhythm);
        item("Progression", &m->rollHarmony);
        item("Deal", &m->rollDeal);
    }
};

Model* modelSongOuts = createModel<SongOuts, SongOutsWidget>("SongOuts");
