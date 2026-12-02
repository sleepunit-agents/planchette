#include "plugin.hpp"

#include <cmath>

Plugin* pluginInstance;

void init(Plugin* p) {
    pluginInstance = p;
    p->addModel(modelSongOuts);
    p->addModel(modelHarmony);
    p->addModel(modelCore);
    p->addModel(modelRhythm);
    p->addModel(modelMono);
    p->addModel(modelPoly);
    p->addModel(modelSwell);
}

namespace planchette {

const NVGcolor kInk = nvgRGB(0xE9, 0xE4, 0xDA);
const NVGcolor kMuted = nvgRGB(0xAB, 0xA3, 0x98);
const NVGcolor kEdge = nvgRGB(0x3B, 0x37, 0x34);
const NVGcolor kFace = nvgRGB(0x26, 0x23, 0x21);
const NVGcolor kDisplay = nvgRGB(0x0F, 0x14, 0x12);
const NVGcolor kDisplayInk = nvgRGB(0x9B, 0xE3, 0xCB);

Base* family(Module* m) { return m ? dynamic_cast<Base*>(m) : nullptr; }

float knobCv(Module* m, int param, int input, float lo, float hi) {
    float v = m->params[param].getValue();
    if (input >= 0 && m->inputs[input].isConnected()) v += m->inputs[input].getVoltage() / 10.f * (hi - lo);
    return clamp(v, lo, hi);
}

int knobCvInt(Module* m, int param, int input, int lo, int hi) {
    return static_cast<int>(std::lround(knobCv(m, param, input, static_cast<float>(lo), static_cast<float>(hi))));
}

void addValueMenu(Menu* menu, const std::string& name, const std::vector<int>& values, const std::vector<std::string>& labels,
                  std::atomic<int>* target) {
    menu->addChild(createIndexSubmenuItem(
        name, labels,
        [=]() -> size_t {
            const int v = target->load();
            for (size_t i = 0; i < values.size(); ++i)
                if (values[i] == v) return i;
            return 0;
        },
        [=](size_t i) { target->store(values[i]); }));
}

void jsonSetInt(json_t* root, const char* key, int v) { json_object_set_new(root, key, json_integer(v)); }

void jsonGetInt(json_t* root, const char* key, std::atomic<int>& v, int lo, int hi) {
    json_t* j = json_object_get(root, key);
    if (j && json_is_integer(j)) v = clamp(static_cast<int>(json_integer_value(j)), lo, hi);
}

NVGcolor groupColour(int index) {
    static const NVGcolor palette[] = {nvgRGB(0x43, 0xB7, 0xA6), nvgRGB(0xE3, 0xA2, 0x3B), nvgRGB(0xA5, 0x92, 0xF2),
                                       nvgRGB(0xE5, 0x7A, 0x62), nvgRGB(0x5B, 0x9B, 0xE0), nvgRGB(0x8B, 0xC3, 0x4A),
                                       nvgRGB(0xE5, 0x7A, 0xB5), nvgRGB(0xC9, 0xB3, 0x7E)};
    if (index < 0) return kEdge;
    return palette[index % 8];
}

std::string divisionName(int index) {
    // A step's length as a fraction of a whole note (3840 ticks): 1/16, 1/16T, 3/16…
    const int t = hocket::kDivision[static_cast<std::size_t>(clamp(index, 0, 23))];
    int a = t, b = 3840;
    for (int x = a, y = b; y;) {
        const int r = x % y;
        x = y, y = r;
        if (!y) a /= x, b /= x;
    }
    // Triplets read better as T: 1/24 is a 1/16 triplet.
    if (b % 3 == 0 && a == 1) return "1/" + std::to_string(b / 3 * 2) + "T";
    if (b == 1) return std::to_string(a) + (a == 1 ? " bar" : " bars");
    return std::to_string(a) + "/" + std::to_string(b);
}

void Labels::title(float widthMm, const std::string& text) { add(widthMm / 2.f, 5.6f, text, 10.f, kInk, true); }

void Labels::footer(float widthMm) { add(widthMm / 2.f, 124.6f, "planchette", 6.f, kMuted, true); }

void Labels::draw(const DrawArgs& args) {
    std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/DejaVuSans.ttf"));
    if (!font) return;
    nvgFontFaceId(args.vg, font->handle);
    nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (const Label& l : items) {
        nvgFontSize(args.vg, l.size);
        nvgTextLetterSpacing(args.vg, l.bold ? 1.2f : 0.3f);
        nvgFillColor(args.vg, l.colour);
        const Vec p = mm2px(Vec(l.x, l.y));
        nvgText(args.vg, p.x, p.y, l.text.c_str(), nullptr);
        if (l.bold) nvgText(args.vg, p.x + 0.35f, p.y, l.text.c_str(), nullptr);  // DejaVu has no bold here: overprint
    }
}

void Strip::draw(const DrawArgs& args) {
    int g = -1;
    if (module && module->linked(APP->engine->getFrame())) g = module->group.load(std::memory_order_relaxed);
    nvgBeginPath(args.vg);
    nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
    nvgFillColor(args.vg, groupColour(g));
    nvgFill(args.vg);
}

Strip* addStrip(ModuleWidget* w, Base* module, float widthMm, float y) {
    Strip* s = new Strip;
    s->module = module;
    s->box.pos = mm2px(Vec(0.3f, y));
    s->box.size = mm2px(Vec(widthMm - 0.6f, 1.2f));
    w->addChild(s);
    return s;
}

}  // namespace planchette
