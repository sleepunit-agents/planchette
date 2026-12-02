// Rhythm (VCV spec, "Rhythm"): one group. One line of hits, dealt as a hocket to the voices on its right.
#include "plugin.hpp"

using namespace planchette;

namespace {

// The generator face (a right-click choice): its knobs, by the engine's names (SPEC §16.4, §16.7).
struct GenKnob {
    const char* key;
    const char* label;
    int lo, hi, def;
};
struct GenFace {
    const char* name;   // the engine's ("" for Random)
    const char* label;
    std::vector<GenKnob> knobs;  // at most three
};
const std::vector<GenFace>& faces() {
    static const std::vector<GenFace> f = {
        {"", "Random", {}},
        {"metric", "Metric", {{"wild", "WILD", 0, 16, 8}, {"beat", "BEAT", 1, 16, 4}}},
        {"register", "Register", {{"length", "LENGTH", 2, 16, 16}, {"lock", "LOCK", 0, 17, 12}, {"bits", "BITS", 1, 8, 8}}},
        {"euclid", "Euclidean", {{"pulses", "PULSES", 1, 64, 4}, {"rotation", "ROTATION", 0, 63, 0}}},
    };
    return f;
}

}  // namespace

struct Rhythm : RhythmModule {
    enum ParamId {
        DENSITY, STEPS, OFFSET, DIVISION, RANGE, PROBABILITY, RATCHET, SWING, FILL_AMOUNT,
        WILD, BEAT, LENGTH, LOCK, BITS, PULSES, ROTATION,
        REROLL, REDEAL, FILL_NOW, MUTE,
        REROLL_ALL,  // after the rest, so older patches keep their values
        PARAMS_LEN
    };
    enum InputId {
        DENSITY_CV, STEPS_CV, OFFSET_CV, DIVISION_CV, RANGE_CV, PROBABILITY_CV, RATCHET_CV, SWING_CV, FILL_AMOUNT_CV,
        GEN1_CV, GEN2_CV, GEN3_CV,
        REROLL_IN, REDEAL_IN, FILL_IN, MUTE_IN, RESET_IN,
        REROLL_ALL_IN,
        INPUTS_LEN
    };
    enum OutputId { HIT_OUT, ACCENT_OUT, GATE_OUT, LINE_OUT, CYCLE_OUT, FILL_OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    std::atomic<int> generator{0};  // index into faces()
    // The menu (§4.4, §4.6): Direction, Step jitter %, Overlap, Repeats, Ramp %, Fill every (phrases), Fill bars.
    std::atomic<int> direction{0}, jitter{0}, overlap{0}, repeats{2}, ramp{0}, fillEvery{0}, fillBars{1};
    dsp::BooleanTrigger rerollButton, redealButton, allButton;
    dsp::SchmittTrigger rerollTrig, redealTrig, resetTrig, allTrig;
    TrigOut hitOut, accentOut, cycleOut;

    Kind kind() const override { return Kind::Rhythm; }

    // The parameter a generator knob is, by face and place.
    static int genParam(int face, int k) {
        static const int map[4][3] = {{-1, -1, -1}, {WILD, BEAT, -1}, {LENGTH, LOCK, BITS}, {PULSES, ROTATION, -1}};
        return face >= 0 && face < 4 && k >= 0 && k < 3 ? map[face][k] : -1;
    }

    Rhythm() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configParam(DENSITY, 1.f, 16.f, 8.f, "Density")->snapEnabled = true;
        configParam(STEPS, 1.f, 64.f, 16.f, "Steps")->snapEnabled = true;
        configParam(OFFSET, 0.f, 63.f, 0.f, "Offset")->snapEnabled = true;
        std::vector<std::string> divisions;
        for (int i = 0; i < 24; ++i) divisions.push_back(divisionName(i));
        configSwitch(DIVISION, 0.f, 23.f, static_cast<float>(hocket::kDivision16th), "Division", divisions);
        configParam(RANGE, 1.f, 16.f, 16.f, "Range (fully right: all of the Core's)")->snapEnabled = true;
        configParam(PROBABILITY, 0.f, 100.f, 100.f, "Probability", "%")->snapEnabled = true;
        configParam(RATCHET, 0.f, 100.f, 0.f, "Ratchet", "%")->snapEnabled = true;
        configParam(SWING, 0.f, 100.f, 0.f, "Swing")->snapEnabled = true;
        configParam(FILL_AMOUNT, 1.f, 16.f, 8.f, "Fill amount")->snapEnabled = true;
        for (int f = 1; f < 4; ++f)
            for (std::size_t k = 0; k < faces()[static_cast<std::size_t>(f)].knobs.size(); ++k) {
                const GenKnob& g = faces()[static_cast<std::size_t>(f)].knobs[k];
                configParam(genParam(f, static_cast<int>(k)), static_cast<float>(g.lo), static_cast<float>(g.hi),
                            static_cast<float>(g.def), std::string(faces()[static_cast<std::size_t>(f)].label) + " " + g.label)
                    ->snapEnabled = true;
            }
        configButton(REROLL, "Reroll rhythm");
        configButton(REDEAL, "Reroll deal");
        configButton(REROLL_ALL, "Reroll all (the rhythm, and new notes for every voice in the group)");
        configSwitch(FILL_NOW, 0.f, 1.f, 0.f, "Fill now", {"Off", "On"});
        configSwitch(MUTE, 0.f, 1.f, 0.f, "Mute", {"Off", "On"});
        const char* cvNames[] = {"Density", "Steps", "Offset", "Division", "Range", "Probability", "Ratchet", "Swing", "Fill amount"};
        for (int i = 0; i < 9; ++i) configInput(DENSITY_CV + i, std::string(cvNames[i]) + " CV");
        configInput(GEN1_CV, "Generator knob 1 CV");
        configInput(GEN2_CV, "Generator knob 2 CV");
        configInput(GEN3_CV, "Generator knob 3 CV");
        configInput(REROLL_IN, "Reroll rhythm");
        configInput(REDEAL_IN, "Reroll deal");
        configInput(REROLL_ALL_IN, "Reroll all (the rhythm and every voice's notes)");
        configInput(FILL_IN, "Fill (gate)");
        configInput(MUTE_IN, "Mute (gate)");
        configInput(RESET_IN, "Reset (the group starts its steps over)");
        configOutput(HIT_OUT, "Hit");
        configOutput(ACCENT_OUT, "Accent");
        configOutput(GATE_OUT, "Gate");
        configOutput(LINE_OUT, "Line (V/Oct)");
        configOutput(CYCLE_OUT, "Cycle");
        configOutput(FILL_OUT, "Fill");
    }

    void describe(bridge::GroupDesc& g) override {
        g.density = knobCvInt(this, DENSITY, DENSITY_CV, 1, 16);
        g.steps = knobCvInt(this, STEPS, STEPS_CV, 1, 64);
        g.offset = knobCvInt(this, OFFSET, OFFSET_CV, 0, 63);
        g.division = knobCvInt(this, DIVISION, DIVISION_CV, 0, 23);
        g.range = knobCvInt(this, RANGE, RANGE_CV, 1, 16);
        g.probability = knobCvInt(this, PROBABILITY, PROBABILITY_CV, 0, 100);
        g.ratchet = knobCvInt(this, RATCHET, RATCHET_CV, 0, 100);
        g.swing = knobCvInt(this, SWING, SWING_CV, 0, 100);
        g.fillAmount = knobCvInt(this, FILL_AMOUNT, FILL_AMOUNT_CV, 1, 16);
        g.fillNow = params[FILL_NOW].getValue() > 0.5f || inputs[FILL_IN].getVoltage() >= 1.f;
        g.mute = params[MUTE].getValue() > 0.5f || inputs[MUTE_IN].getVoltage() >= 1.f;
        g.direction = direction;
        g.jitter = jitter;
        g.overlap = overlap;
        g.repeats = repeats;
        g.ramp = ramp;
        g.fillEvery = fillEvery;
        g.fillBars = fillBars;
        const int f = clamp(generator.load(), 0, 3);
        const GenFace& face = faces()[static_cast<std::size_t>(f)];
        g.generator = face.name;
        g.genParams.clear();
        for (std::size_t k = 0; k < face.knobs.size(); ++k) {
            const GenKnob& knob = face.knobs[k];
            g.genParams[knob.key] = knobCvInt(this, genParam(f, static_cast<int>(k)), GEN1_CV + static_cast<int>(k), knob.lo, knob.hi);
        }
    }

    void process(const ProcessArgs& args) override {
        if (rerollButton.process(params[REROLL].getValue() > 0.f) | rerollTrig.process(inputs[REROLL_IN].getVoltage(), 0.1f, 1.f))
            ++rerolls;
        if (redealButton.process(params[REDEAL].getValue() > 0.f) | redealTrig.process(inputs[REDEAL_IN].getVoltage(), 0.1f, 1.f))
            ++redeals;
        if (allButton.process(params[REROLL_ALL].getValue() > 0.f) | allTrig.process(inputs[REROLL_ALL_IN].getVoltage(), 0.1f, 1.f))
            ++rerollAlls;
        if (resetTrig.process(inputs[RESET_IN].getVoltage(), 0.1f, 1.f)) ++resets;
        const bool on = linked(args.frame);
        const bridge::GroupFrame f = on ? frame.read() : bridge::GroupFrame();
        outputs[HIT_OUT].setVoltage(hitOut.process(f.hits, args.sampleTime));
        outputs[ACCENT_OUT].setVoltage(accentOut.process(f.accents, args.sampleTime));
        outputs[CYCLE_OUT].setVoltage(cycleOut.process(f.cycles, args.sampleTime));
        outputs[GATE_OUT].setVoltage(f.gate);
        outputs[LINE_OUT].setVoltage(f.line);
        outputs[FILL_OUT].setVoltage(f.fill);
    }

    json_t* dataToJson() override {
        json_t* root = json_object();
        char b[24];
        std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(id.load()));
        json_object_set_new(root, "id", json_string(b));
        std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(rhythmSeed.load()));
        json_object_set_new(root, "rhythmSeed", json_string(b));
        std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(dealSeed.load()));
        json_object_set_new(root, "dealSeed", json_string(b));
        json_object_set_new(root, "generator", json_string(faces()[static_cast<std::size_t>(clamp(generator.load(), 0, 3))].label));
        jsonSetInt(root, "direction", direction);
        jsonSetInt(root, "jitter", jitter);
        jsonSetInt(root, "overlap", overlap);
        jsonSetInt(root, "repeats", repeats);
        jsonSetInt(root, "ramp", ramp);
        jsonSetInt(root, "fillEvery", fillEvery);
        jsonSetInt(root, "fillBars", fillBars);
        return root;
    }

    void dataFromJson(json_t* root) override {
        auto hex = [&](const char* key) -> std::uint64_t {
            json_t* j = json_object_get(root, key);
            return j && json_is_string(j) ? std::strtoull(json_string_value(j), nullptr, 16) : 0;
        };
        id = hex("id");
        rhythmSeed = hex("rhythmSeed");
        dealSeed = hex("dealSeed");
        if (json_t* g = json_object_get(root, "generator"))
            for (std::size_t i = 0; i < faces().size(); ++i)
                if (json_is_string(g) && std::string(json_string_value(g)) == faces()[i].label) generator = static_cast<int>(i);
        jsonGetInt(root, "direction", direction, 0, 2);
        jsonGetInt(root, "jitter", jitter, 0, 100);
        jsonGetInt(root, "overlap", overlap, 0, 1);
        jsonGetInt(root, "repeats", repeats, 2, 4);
        jsonGetInt(root, "ramp", ramp, -100, 100);
        jsonGetInt(root, "fillEvery", fillEvery, 0, 16);
        jsonGetInt(root, "fillBars", fillBars, 1, 16);
    }

    void onReset() override {
        generator = 0;
        direction = 0, jitter = 0, overlap = 0, repeats = 2, ramp = 0, fillEvery = 0, fillBars = 1;
    }
};

// ---- the panel ----------------------------------------------------------------------------------------------

// The members' lights: one per voice in the group, the one that owns the current hit lit in the group's colour.
struct MemberLights : widget::TransparentWidget {
    Rhythm* module = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        int members = 3, owner = 1, g = 0;
        if (module) {
            const bool on = module->linked(APP->engine->getFrame());
            members = on ? module->members.load() : 0;
            owner = on ? module->owner.load() : -1;
            g = module->group.load();
        }
        const float r = box.size.y / 2.f;
        for (int i = 0; i < 8; ++i) {
            nvgBeginPath(args.vg);
            nvgCircle(args.vg, r + i * (box.size.x - 2 * r) / 7.f, r, r * 0.8f);
            nvgFillColor(args.vg, i == owner ? groupColour(g) : i < members ? nvgRGB(0x6B, 0x65, 0x5E) : nvgRGB(0x1A, 0x18, 0x17));
            nvgFill(args.vg);
        }
    }
};

// The group's letter, in its colour.
struct GroupBadge : widget::TransparentWidget {
    Rhythm* module = nullptr;
    void draw(const DrawArgs& args) override {
        int g = 0;
        bool on = true;
        if (module) {
            on = module->linked(APP->engine->getFrame());
            g = module->group.load();
        }
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 2.5f);
        nvgFillColor(args.vg, on ? groupColour(g) : kEdge);
        nvgFill(args.vg);
        std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/DejaVuSans.ttf"));
        if (!font || !on) return;
        const char letter[2] = {static_cast<char>('A' + clamp(g, 0, 25)), 0};
        nvgFontFaceId(args.vg, font->handle);
        nvgFontSize(args.vg, 11.f);
        nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(args.vg, nvgRGB(0x17, 0x15, 0x13));
        nvgText(args.vg, box.size.x / 2.f, box.size.y / 2.f + 0.5f, letter, nullptr);
    }
};

// The generator section's names: the chosen face's.
struct GenLabels : widget::TransparentWidget {
    Rhythm* module = nullptr;
    float xs[3] = {};
    float y = 0, titleY = 0, centre = 0;
    void draw(const DrawArgs& args) override {
        std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/DejaVuSans.ttf"));
        if (!font) return;
        const int f = module ? clamp(module->generator.load(), 0, 3) : 0;
        const GenFace& face = faces()[static_cast<std::size_t>(f)];
        nvgFontFaceId(args.vg, font->handle);
        nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFontSize(args.vg, 6.f);
        nvgTextLetterSpacing(args.vg, 1.f);
        nvgFillColor(args.vg, kMuted);
        std::string title = face.label;
        for (char& c : title) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        Vec p = mm2px(Vec(centre, titleY));
        nvgText(args.vg, p.x, p.y, title.c_str(), nullptr);
        nvgTextLetterSpacing(args.vg, 0.3f);
        nvgFontSize(args.vg, 5.5f);
        nvgFillColor(args.vg, nvgRGB(0xD9, 0xD3, 0xC8));
        if (face.knobs.empty()) {
            p = mm2px(Vec(xs[1], y + 7.f));
            nvgFillColor(args.vg, kMuted);
            nvgText(args.vg, p.x, p.y, "no settings", nullptr);
        }
        for (std::size_t k = 0; k < face.knobs.size(); ++k) {
            p = mm2px(Vec(xs[k], y));
            nvgText(args.vg, p.x, p.y, face.knobs[k].label, nullptr);
        }
    }
};

struct RhythmWidget : ModuleWidget {
    std::vector<std::pair<int, Widget*>> genKnobs;  // (param, widget)
    std::vector<std::pair<int, Widget*>> genJacks;  // (slot, widget)

    explicit RhythmWidget(Rhythm* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Rhythm.svg")));
        const float W = 60.96f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W - 8.f, "RHYTHM");
        l->footer(W);
        addStrip(this, module, W);
        GroupBadge* badge = new GroupBadge;
        badge->module = module;
        badge->box.pos = mm2px(Vec(W - 9.f, 2.4f));
        badge->box.size = mm2px(Vec(6.f, 6.f));
        addChild(badge);

        l->add(9.f, 16.f, "MEMBERS", 5.f, kMuted, true);
        MemberLights* lights = new MemberLights;
        lights->module = module;
        lights->box.pos = mm2px(Vec(20.f, 14.6f));
        lights->box.size = mm2px(Vec(37.f, 2.8f));
        addChild(lights);

        const float col[4] = {7.6f, 22.86f, 38.1f, 53.34f};
        const int row1[4] = {Rhythm::DENSITY, Rhythm::STEPS, Rhythm::OFFSET, Rhythm::DIVISION};
        const char* row1Name[4] = {"DENSITY", "STEPS", "OFFSET", "DIVISION"};
        const int row2[4] = {Rhythm::RANGE, Rhythm::PROBABILITY, Rhythm::RATCHET, Rhythm::SWING};
        const char* row2Name[4] = {"RANGE", "PROB", "RATCHET", "SWING"};
        for (int i = 0; i < 4; ++i) {
            addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(col[i], 26.f)), module, row1[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(col[i], 35.5f)), module, Rhythm::DENSITY_CV + i));
            l->add(col[i], 20.6f, row1Name[i], 5.5f);
            addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(col[i], 47.f)), module, row2[i]));
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(col[i], 56.5f)), module, Rhythm::RANGE_CV + i));
            l->add(col[i], 41.6f, row2Name[i], 5.5f);
        }
        // Fill amount, then the generator's own knobs (one face at a time).
        addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(col[0], 70.f)), module, Rhythm::FILL_AMOUNT));
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(col[0], 79.5f)), module, Rhythm::FILL_AMOUNT_CV));
        l->add(col[0], 64.6f, "FILL AMT", 5.5f);
        GenLabels* gl = new GenLabels;
        gl->module = module;
        gl->box.size = mm2px(Vec(W, 128.5f));
        gl->xs[0] = col[1], gl->xs[1] = col[2], gl->xs[2] = col[3];
        gl->y = 64.6f, gl->titleY = 61.2f, gl->centre = 38.1f;
        addChild(gl);
        for (int f = 1; f < 4; ++f)
            for (int k = 0; k < 3; ++k) {
                const int p = Rhythm::genParam(f, k);
                if (p < 0) continue;
                Widget* w = createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(col[k + 1], 70.f)), module, p);
                addParam(static_cast<ParamWidget*>(w));
                genKnobs.push_back({p, w});
            }
        for (int k = 0; k < 3; ++k) {
            Widget* w = createInputCentered<PJ301MPort>(mm2px(Vec(col[k + 1], 79.5f)), module, Rhythm::GEN1_CV + k);
            addInput(static_cast<PortWidget*>(w));
            genJacks.push_back({k, w});
        }

        const float bx[6] = {5.3f, 15.37f, 25.44f, 35.52f, 45.59f, 55.66f};
        addParam(createParamCentered<VCVButton>(mm2px(Vec(bx[0], 91.f)), module, Rhythm::REROLL));
        addParam(createParamCentered<VCVButton>(mm2px(Vec(bx[1], 91.f)), module, Rhythm::REROLL_ALL));
        addParam(createParamCentered<VCVButton>(mm2px(Vec(bx[2], 91.f)), module, Rhythm::REDEAL));
        addParam(createParamCentered<VCVLatch>(mm2px(Vec(bx[3], 91.f)), module, Rhythm::FILL_NOW));
        addParam(createParamCentered<VCVLatch>(mm2px(Vec(bx[4], 91.f)), module, Rhythm::MUTE));
        // ALL: Reroll, and every voice in the group gets new notes with it.
        const char* bName[6] = {"REROLL", "ALL", "REDEAL", "FILL NOW", "MUTE", "RESET"};
        const int in[6] = {Rhythm::REROLL_IN, Rhythm::REROLL_ALL_IN, Rhythm::REDEAL_IN, Rhythm::FILL_IN, Rhythm::MUTE_IN, Rhythm::RESET_IN};
        for (int i = 0; i < 6; ++i) {
            l->add(bx[i], 86.f, bName[i], 5.f);
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(bx[i], 100.5f)), module, in[i]));
        }
        const char* oName[6] = {"HIT", "ACCENT", "GATE", "LINE", "CYCLE", "FILL"};
        for (int i = 0; i < 6; ++i) {
            const float x = 5.6f + 9.95f * i;
            addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, 115.f)), module, Rhythm::HIT_OUT + i));
            l->add(x, 109.5f, oName[i], 5.f, kMuted);
        }
    }

    void step() override {
        Rhythm* m = getModule<Rhythm>();
        const int f = m ? clamp(m->generator.load(), 0, 3) : 0;
        for (auto& [p, w] : genKnobs) {
            bool show = false;
            for (int k = 0; k < 3; ++k) show = show || Rhythm::genParam(f, k) == p;
            w->visible = show;
        }
        const std::size_t n = faces()[static_cast<std::size_t>(f)].knobs.size();
        for (auto& [k, w] : genJacks) w->visible = static_cast<std::size_t>(k) < n;
        ModuleWidget::step();
    }

    void appendContextMenu(Menu* menu) override {
        Rhythm* m = getModule<Rhythm>();
        if (!m) return;
        menu->addChild(new MenuSeparator);
        std::vector<std::string> names;
        for (const GenFace& f : faces()) names.push_back(f.label);
        menu->addChild(createIndexSubmenuItem(
            "Generator", names, [=]() -> size_t { return static_cast<size_t>(m->generator.load()); },
            [=](size_t i) { m->generator = static_cast<int>(i); }));
        addValueMenu(menu, "Direction", {0, 1, 2}, {"Forward", "Backward", "Pendulum"}, &m->direction);
        addValueMenu(menu, "Step jitter", {0, 5, 10, 20, 30, 50, 75, 100}, {"Off", "5%", "10%", "20%", "30%", "50%", "75%", "100%"},
                     &m->jitter);
        addValueMenu(menu, "Overlap", {0, 1}, {"Ring (notes ring on)", "Cut (a hit ends the last)"}, &m->overlap);
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("Ratchets"));
        addValueMenu(menu, "Repeats", {2, 3, 4}, {"2", "3", "4"}, &m->repeats);
        addValueMenu(menu, "Ramp", {-100, -75, -50, -25, 0, 25, 50, 75, 100},
                     {"-100%", "-75%", "-50%", "-25%", "Flat", "+25%", "+50%", "+75%", "+100%"}, &m->ramp);
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("Timed fills"));
        std::vector<int> every, bars;
        std::vector<std::string> everyNames, barNames;
        for (int i = 0; i <= 16; ++i) every.push_back(i), everyNames.push_back(i ? std::to_string(i) + (i == 1 ? " phrase" : " phrases") : "Off");
        for (int i = 1; i <= 16; ++i) bars.push_back(i), barNames.push_back(std::to_string(i) + (i == 1 ? " bar" : " bars"));
        addValueMenu(menu, "Fill every", every, everyNames, &m->fillEvery);
        addValueMenu(menu, "Fill bars (the last of each)", bars, barNames, &m->fillBars);
    }
};

Model* modelRhythm = createModel<Rhythm, RhythmWidget>("Rhythm");
