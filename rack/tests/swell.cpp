// Swell's checks: the shapes match the prototype's, the weather is the seed's, and the band behaves at its walls.
#include <cmath>
#include <cstdio>

#include "swell.hpp"

using namespace swell;

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                                   \
        }                                                                                 \
    } while (0)

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

static void shapes() {
    // WAVES: home at the start, its last peak the top, home at the end.
    CHECK(near(eval(shape(Waves), 0), 0));
    CHECK(near(eval(shape(Waves), 0.75 + 0.15625), 1));
    CHECK(near(eval(shape(Waves), 0.15625), 0.55));
    CHECK(near(eval(shape(Waves), 1), 0));
    // TIDE climbs to the top and never comes home before the end.
    CHECK(near(eval(shape(Tide), 1), 1));
    for (double t = 0.3; t < 1; t += 0.01) CHECK(eval(shape(Tide), t) > 0.1);
    // SAW drops at each eighth: just after one it's back at 0.
    CHECK(eval(shape(Saw), 0.125 - 1e-6) > 0.49);
    CHECK(near(eval(shape(Saw), 0.125), 0));
    // ARC peaks at 0.6; SURGE ends at the top.
    CHECK(near(eval(shape(Arc), 0.6), 1));
    CHECK(near(eval(shape(Surge), 1), 1));
    // Every shape stays in 0..1.
    for (int p = 0; p < kPatterns; ++p)
        for (double t = 0; t <= 1; t += 0.001) {
            const double v = eval(shape(static_cast<Pattern>(p)), t);
            CHECK(v >= -1e-9 && v <= 1 + 1e-9);
        }
}

static void weather() {
    Weather a(42), b(42), c(43);
    CHECK(a.at(0) == Waves);  // the first swell is always the usual one
    int pile = 0, differ = 0, run = 0, maxRun = 0;
    for (int i = 0; i < 400; ++i) {
        CHECK(a.at(i) == b.at(i));
        differ += a.at(i) != c.at(i);
        if (a.at(i) != Waves) {
            ++pile;
            CHECK(i == 0 || a.at(i) != a.at(i - 1));  // the pile never repeats itself back to back
            maxRun = std::max(maxRun, ++run);
        } else {
            run = 0;
        }
    }
    CHECK(pile > 40 && pile < 250);  // the pile turns up, but WAVES is the usual
    CHECK(maxRun <= 2);              // at most two from the pile in a row
    CHECK(differ > 0);
    // Asking out of order gives the same as asking in order.
    Weather d(42);
    const Pattern late = d.at(300);
    CHECK(late == a.at(300));
    // value() follows the swell it's in.
    Weather e(7);
    CHECK(near(e.value(0, 256), 0));
    CHECK(near(e.value(256 * 3 + 0.6 * 256, 256), eval(shape(e.at(3)), 0.6)));
}

static void bands() {
    Band b = band(0, 0.5);
    CHECK(near(b.lo, -0.5) && near(b.hi, 0.5));
    CHECK(near(place(b, 0), -0.5) && near(place(b, 1), 0.5));
    b = band(0.8, 0.5);  // against the top wall: it shrinks
    CHECK(near(b.hi, 1) && near(b.lo, 0.3));
    b = band(0.2, 0);  // no width: pinned to Center
    CHECK(near(place(b, 0.7), 0.2));
}

int main() {
    shapes();
    weather();
    bands();
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    else std::printf("swell: all passed\n");
    return failures;
}
