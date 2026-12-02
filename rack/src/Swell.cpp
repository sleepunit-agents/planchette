// Swell: slow, seeded weather around home, for any value. Add it to a setting you've dialled in and it drifts above and
// below it; Center leans the band, Width opens it. Docked against a Planchette module it takes the song's clock; alone it
// takes Bar and Reset, whose jacks only show then (or whenever something is patched into them).
#include "plugin.hpp"
#include "swell.hpp"

using namespace planchette;

namespace {
const std::vector<int> kLengths = {64, 128, 256, 320};
const std::vector<int> kPulses = {1, 2, 4, 8, 16, 24, 96};

std::string hex64(std::uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}
}  // namespace

struct Swell : Module {
    enum ParamId { CENTER, WIDTH, WEATHER, PARAMS_LEN };
    enum InputId { CENTER_CV, WIDTH_CV, WEATHER_IN, BAR_IN, RESET_IN, INPUTS_LEN };
    enum OutputId { OUT, OUTPUTS_LEN };
    enum LightId { LIGHTS_LEN };

    // The menu, and the seed (saved with the patch).
    std::atomic<int> length{256}, pulses{1}, unipolar{0};
    std::atomic<std::uint64_t> seed{0};
    std::atomic<bool> reseedAsked{false};

    // For the panel.
    std::atomic<bool> docked{false};
    std::atomic<double> showPos{0};
    std::atomic<float> showLo{-0.5f}, showHi{0.5f}, showOut{0.f};
    std::atomic<int> showNow{0}, showNext{0};

    // The audio thread's own.
    swell::Weather now, before;
    double fade = 1;                     // 0..1 from the old weather to the new after Weather
    double center = 0, width = 0.5;      // as they glide toward the knobs
    double out = 0;                      // the output, before its last few ms of smoothing
    double barSeconds = 2;               // how long a bar has been lasting
    double lastPos = 0, stepTime = 0;
    std::int64_t count = -1;             // Bar pulses since Reset (−1: none yet)
    double since = 0, period = 2;        // seconds since the last pulse, and between the last two
    double dockOffset = 0;               // a Reset while docked starts the weather over from that bar
    bool wasDocked = false;
    dsp::BooleanTrigger weatherButton;
    dsp::SchmittTrigger weatherTrig, barTrig, resetTrig;

    Swell() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configParam(CENTER, -1.f, 1.f, 0.f, "Center (where the band sits around home)", " V", 0.f, 5.f);
        configParam(WIDTH, 0.f, 1.f, 0.5f, "Width (how far the weather strays)", "%", 0.f, 100.f);
        configButton(WEATHER, "Weather (a new seed)");
        configInput(CENTER_CV, "Center CV (added; ±5 V the whole range)");
        configInput(WIDTH_CV, "Width CV (added; 10 V the whole range)");
        configInput(WEATHER_IN, "Weather (a new seed)");
        configInput(BAR_IN, "Bar (a pulse a bar, or more: see the menu); patched, it overrides a dock");
        configInput(RESET_IN, "Reset (the weather starts over)");
        configOutput(OUT, "Swell");
        setSeed(random::u64());
    }

    void setSeed(std::uint64_t s) {
        seed = s;
        now = swell::Weather(s);
        before = now;
        fade = 1;
    }

    void onReset() override {
        length = 256, pulses = 1, unipolar = 0;
        count = -1, since = 0, dockOffset = 0;
        setSeed(random::u64());
    }

    // A Planchette module on either side that a Core is playing for.
    Base* dock(std::int64_t frame) {
        for (Module* m : {leftExpander.module, rightExpander.module})
            if (Base* b = family(m); b && b->linked(frame)) return b;
        return nullptr;
    }

    void process(const ProcessArgs& args) override {
        const double dt = args.sampleTime;
        if (reseedAsked.exchange(false) | weatherButton.process(params[WEATHER].getValue() > 0.f) |
            weatherTrig.process(inputs[WEATHER_IN].getVoltage(), 0.1f, 1.f)) {
            before = now;
            seed = random::u64();
            now = swell::Weather(seed);
            fade = 0;
        }

        // Where we are, in bars.
        const bool reset = resetTrig.process(inputs[RESET_IN].getVoltage(), 0.1f, 1.f);
        Base* d = inputs[BAR_IN].isConnected() ? nullptr : dock(args.frame);
        double pos;
        if (d) {
            const bridge::SongFrame f = d->clock.read();
            if (!wasDocked || f.barPos < lastPos + dockOffset - 0.5) dockOffset = 0;  // docked again, or the Core reset
            if (reset) dockOffset = std::floor(f.barPos);
            pos = std::max(0.0, f.barPos - dockOffset);
        } else {
            if (reset) count = -1, since = 0;
            since += dt;
            if (barTrig.process(inputs[BAR_IN].getVoltage(), 0.1f, 1.f)) {
                if (count >= 0) period = std::clamp(since, 0.005, 60.0);
                ++count;
                since = 0;
            }
            const int ppb = std::max(1, pulses.load());
            pos = count < 0 ? 0 : (count + std::min(since / period, 0.999)) / ppb;
        }
        wasDocked = d != nullptr;
        docked = wasDocked;
        // How long a bar lasts, from how fast the position moves (for the glides).
        // The position moves in the clock's steps, so it's timed from one step to the next; a stop doesn't count.
        const double moved = pos - lastPos;
        stepTime += dt;
        if (moved != 0) {
            if (moved > 0 && moved < 0.5 && stepTime < 4) barSeconds += (std::clamp(stepTime / moved, 0.05, 60.0) - barSeconds) * 0.05;
            stepTime = 0;
        }
        lastPos = pos;

        // Center and Width glide over about a bar, so a turn or a stepped CV never jumps.
        double c = params[CENTER].getValue(), w = params[WIDTH].getValue();
        if (inputs[CENTER_CV].isConnected()) c += inputs[CENTER_CV].getVoltage() / 5.0;
        if (inputs[WIDTH_CV].isConnected()) w += inputs[WIDTH_CV].getVoltage() / 10.0;
        c = std::clamp(c, -1.0, 1.0), w = std::clamp(w, 0.0, 1.0);
        const double k = 1 - std::exp(-dt / (0.35 * barSeconds));
        center += (c - center) * k;
        width += (w - width) * k;

        // The weather, crossfaded over two bars after a new seed.
        const int L = length.load();
        double v = now.value(pos, L);
        if (fade < 1) {
            fade = std::min(1.0, fade + dt / (2 * barSeconds));
            const double s = fade * fade * (3 - 2 * fade);
            v = before.value(pos, L) * (1 - s) + v * s;
        }
        const swell::Band b = swell::band(center, width);
        const double target = swell::place(b, v);
        out += (target - out) * (1 - std::exp(-dt / 0.004));  // a few ms: the clock's steps and SAW's drops don't click
        outputs[OUT].setVoltage(static_cast<float>(unipolar ? (out + 1) * 5 : out * 5));

        showPos = pos;
        showLo = static_cast<float>(b.lo), showHi = static_cast<float>(b.hi), showOut = static_cast<float>(out);
        const std::int64_t i = static_cast<std::int64_t>(std::floor(pos / std::max(1, L)));
        showNow = now.at(i), showNext = now.at(i + 1);
    }

    json_t* dataToJson() override {
        json_t* root = json_object();
        json_object_set_new(root, "seed", json_string(hex64(seed).c_str()));
        jsonSetInt(root, "length", length);
        jsonSetInt(root, "pulses", pulses);
        jsonSetInt(root, "unipolar", unipolar);
        return root;
    }

    void dataFromJson(json_t* root) override {
        if (json_t* j = json_object_get(root, "seed"); j && json_is_string(j)) setSeed(std::strtoull(json_string_value(j), nullptr, 16));
        jsonGetInt(root, "length", length, 1, 1024);
        jsonGetInt(root, "pulses", pulses, 1, 96);
        jsonGetInt(root, "unipolar", unipolar, 0, 1);
    }
};

// This swell's shape in its band, home as a line, where we are, and what's next.
struct SwellDisplay : widget::TransparentWidget {
    Swell* module = nullptr;
    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return;
        const float W = box.size.x, H = box.size.y, top = 11.f, bot = H - 4.f;
        double pos = 0;
        float lo = -0.5f, hi = 0.5f;
        int nowP = 0, nextP = 0, L = 256;
        bool dockedNow = false;
        if (module) {
            pos = module->showPos, lo = module->showLo, hi = module->showHi;
            nowP = module->showNow, nextP = module->showNext, L = std::max(1, module->length.load());
            dockedNow = module->docked;
        }
        auto Y = [&](double v) { return static_cast<float>(bot - (v + 1) / 2 * (bot - top)); };
        // Home, and the band.
        nvgBeginPath(args.vg);
        nvgRect(args.vg, 3.f, Y(hi), W - 6.f, Y(lo) - Y(hi));
        nvgFillColor(args.vg, nvgRGBA(0x9B, 0xE3, 0xCB, 0x18));
        nvgFill(args.vg);
        nvgBeginPath(args.vg);
        nvgMoveTo(args.vg, 3.f, Y(0));
        nvgLineTo(args.vg, W - 3.f, Y(0));
        nvgStrokeColor(args.vg, nvgRGBA(0x9B, 0xE3, 0xCB, 0x50));
        nvgStrokeWidth(args.vg, 0.8f);
        nvgStroke(args.vg);
        // The shape across the whole swell.
        const swell::Shape& s = swell::shape(static_cast<swell::Pattern>(clamp(nowP, 0, swell::kPatterns - 1)));
        nvgBeginPath(args.vg);
        for (int x = 0; x <= 120; ++x) {
            const double t = x / 120.0;
            const float px = 3.f + static_cast<float>(t) * (W - 6.f), py = Y(lo + swell::eval(s, t) * (hi - lo));
            if (x) nvgLineTo(args.vg, px, py);
            else nvgMoveTo(args.vg, px, py);
        }
        nvgStrokeColor(args.vg, kDisplayInk);
        nvgStrokeWidth(args.vg, 1.2f);
        nvgStroke(args.vg);
        // Where we are.
        const double t = pos / L - std::floor(pos / L);
        const float cx = 3.f + static_cast<float>(t) * (W - 6.f);
        nvgBeginPath(args.vg);
        nvgMoveTo(args.vg, cx, top);
        nvgLineTo(args.vg, cx, bot);
        nvgStrokeColor(args.vg, nvgRGB(0xE3, 0xA2, 0x3B));
        nvgStrokeWidth(args.vg, 1.f);
        nvgStroke(args.vg);
        // The words.
        std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        if (!font) return;
        nvgFontFaceId(args.vg, font->handle);
        nvgFontSize(args.vg, 8.5f);
        nvgFillColor(args.vg, kDisplayInk);
        nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgText(args.vg, 4.f, 6.f, swell::name(static_cast<swell::Pattern>(clamp(nowP, 0, swell::kPatterns - 1))), nullptr);
        nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(args.vg, nvgRGB(0x74, 0xB9, 0xA4));
        const std::string right = !module ? "next WAVES" : std::string(dockedNow ? "docked · " : "") + "next " +
                                                               swell::name(static_cast<swell::Pattern>(clamp(nextP, 0, swell::kPatterns - 1)));
        nvgText(args.vg, W - 4.f, 6.f, right.c_str(), nullptr);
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

struct SwellWidget : ModuleWidget {
    Labels* clockLabels = nullptr;
    PortWidget* barPort = nullptr;
    PortWidget* resetPort = nullptr;

    explicit SwellWidget(Swell* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Swell.svg")));
        const float W = 40.64f;
        Labels* l = new Labels;
        l->box.size = mm2px(Vec(W, 128.5f));
        addChild(l);
        l->title(W, "SWELL");
        l->add(W / 2.f, 124.6f, "sleepunit", 6.f, kMuted, true);

        SwellDisplay* d = new SwellDisplay;
        d->module = module;
        d->box.pos = mm2px(Vec(3.f, 11.f));
        d->box.size = mm2px(Vec(W - 6.f, 22.f));
        addChild(d);

        // Center, Width and Weather, each with its jack.
        const char* names[3] = {"CENTER", "WIDTH", "WEATHER"};
        const float ys[3] = {46.f, 62.f, 78.f};
        for (int i = 0; i < 3; ++i) {
            l->add(12.f, ys[i] - 7.6f, names[i], 6.f, kInk, true);
            l->add(30.f, ys[i] - 6.4f, i == 2 ? "TRIG" : "CV", 5.f, kMuted);
            addInput(createInputCentered<PJ301MPort>(mm2px(Vec(30.f, ys[i])), module, Swell::CENTER_CV + i));
        }
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(12.f, ys[0])), module, Swell::CENTER));
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(12.f, ys[1])), module, Swell::WIDTH));
        addParam(createParamCentered<VCVButton>(mm2px(Vec(12.f, ys[2])), module, Swell::WEATHER));

        // The clock: only when nothing docked gives one, or when something's patched in.
        clockLabels = new Labels;
        clockLabels->box.size = mm2px(Vec(W, 128.5f));
        clockLabels->add(12.f, 91.4f, "BAR", 5.f);
        clockLabels->add(30.f, 91.4f, "RESET", 5.f);
        addChild(clockLabels);
        barPort = createInputCentered<PJ301MPort>(mm2px(Vec(12.f, 97.5f)), module, Swell::BAR_IN);
        resetPort = createInputCentered<PJ301MPort>(mm2px(Vec(30.f, 97.5f)), module, Swell::RESET_IN);
        addInput(barPort);
        addInput(resetPort);

        addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(W / 2.f, 114.5f)), module, Swell::OUT));
        l->add(W / 2.f, 108.6f, "OUT", 5.f, kMuted);
    }

    void step() override {
        Swell* m = getModule<Swell>();
        if (m) {
            const bool alone = !m->docked;
            const bool bar = alone || m->inputs[Swell::BAR_IN].isConnected();
            const bool reset = alone || m->inputs[Swell::RESET_IN].isConnected();
            barPort->setVisible(bar);
            resetPort->setVisible(reset);
            clockLabels->setVisible(bar || reset);
        }
        ModuleWidget::step();
    }

    void appendContextMenu(Menu* menu) override {
        Swell* m = getModule<Swell>();
        if (!m) return;
        menu->addChild(new MenuSeparator);
        addValueMenu(menu, "Swell length", kLengths, {"64 bars", "128 bars", "256 bars", "320 bars"}, &m->length);
        addValueMenu(menu, "Bar input pulses per bar", kPulses, {"1 (a bar)", "2", "4 (beats)", "8", "16 (16ths)", "24", "96 (24 ppqn)"},
                     &m->pulses);
        addValueMenu(menu, "Output", {0, 1}, {"±5 V around home", "0–10 V"}, &m->unipolar);
        menu->addChild(createMenuLabel("Seed " + hex64(m->seed)));
    }
};

Model* modelSwell = createModel<Swell, SwellWidget>("Swell");
