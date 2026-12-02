// Swell: very slow weather for any value, after the Swell Scope prototype. One shape per swell (a few hundred bars),
// rolled from a seed: WAVES most of the time, and now and then one of the pile (TIDE, SAW, ARC, SURGE), more likely
// the longer it's been. Center and Width place the band the shape moves through. No Rack, no engine: it's tested alone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace swell {

enum Pattern { Waves, Tide, Saw, Arc, Surge, kPatterns };

inline const char* name(Pattern p) {
    static const char* n[kPatterns] = {"WAVES", "TIDE", "SAW", "ARC", "SURGE"};
    return n[p];
}

struct Point {
    double t, v;  // both 0..1; two points at one t are a drop
};
struct Shape {
    std::vector<Point> pts;
    bool ease;  // cosine between points, or straight lines
};

inline const Shape& shape(Pattern p) {
    static const std::vector<Shape> shapes = [] {
        std::vector<Shape> s(kPatterns);
        // WAVES: four rises, each higher, each fading home.
        const double peaks[4] = {0.55, 0.7, 0.85, 1};
        for (int k = 0; k < 4; ++k) {
            s[Waves].pts.push_back({k / 4.0, 0});
            s[Waves].pts.push_back({k / 4.0 + 0.15625, peaks[k]});
        }
        s[Waves].pts.push_back({1, 0});
        s[Waves].ease = true;
        // TIDE: two up, one back, never home until the drop.
        std::vector<double> moves;
        for (double v = 0; v < 1 - 1e-9;) {
            moves.push_back(0.25), v += 0.25;
            if (v < 1 - 1e-9) moves.push_back(-0.125), v -= 0.125;
        }
        double total = 0;
        for (double m : moves) total += std::fabs(m);
        double t = 0, v = 0;
        s[Tide].pts.push_back({0, 0});
        for (double m : moves) {
            t += std::fabs(m) / total, v += m;
            s[Tide].pts.push_back({std::min(1.0, t), v});
        }
        s[Tide].pts.back() = {1, 1};
        s[Tide].ease = false;
        // SAW: eight ramps, each dropping like a rock.
        for (int k = 0; k < 8; ++k) {
            s[Saw].pts.push_back({k / 8.0, 0});
            s[Saw].pts.push_back({(k + 1) / 8.0, 0.5 + 0.5 * k / 7.0});
        }
        s[Saw].ease = false;
        // ARC: one long rise and fade. SURGE: sits low, then climbs late and drops.
        s[Arc] = {{{0, 0}, {0.6, 1}, {1, 0}}, true};
        s[Surge] = {{{0, 0}, {0.45, 0.25}, {0.6, 0.15}, {0.875, 1}, {1, 1}}, true};
        return s;
    }();
    return shapes[static_cast<std::size_t>(p)];
}

// The shape at t (0..1 through the swell).
inline double eval(const Shape& s, double t) {
    const std::vector<Point>& p = s.pts;
    const std::size_t n = p.size();
    if (t <= 0) return p[0].v;
    if (t >= 1) return p[n - 1].v;
    std::size_t i = 0;
    for (std::size_t j = 0; j < n; ++j) {
        if (p[j].t <= t) i = j;
        else break;
    }
    if (i >= n - 1) return p[n - 1].v;
    const Point a = p[i], b = p[i + 1];
    const double span = b.t - a.t;
    if (span <= 0) return b.v;
    double k = (t - a.t) / span;
    if (s.ease) k = 0.5 - 0.5 * std::cos(3.14159265358979323846 * k);
    return a.v + (b.v - a.v) * k;
}

// One seeded roll per swell, in order; the same seed gives the same weather.
class Weather {
public:
    explicit Weather(std::uint64_t seed = 0) : rng_(seed) { rolled_.reserve(64); }

    Pattern at(std::int64_t i) {
        if (i < 0) i = 0;
        while (static_cast<std::int64_t>(rolled_.size()) <= i) rolled_.push_back(roll(rolled_.size()));
        return rolled_[static_cast<std::size_t>(i)];
    }

    // 0..1: where the shape is at a bar (a fraction within it), for swells `length` bars long from bar 0.
    double value(double bar, int length) {
        if (bar < 0) bar = 0;
        const double L = std::max(1, length);
        const double i = std::floor(bar / L);
        return eval(shape(at(static_cast<std::int64_t>(i))), (bar - i * L) / L);
    }

private:
    static constexpr double kBaseOdds = 0.15, kPityStep = 0.15;
    static constexpr int kPityAfter = 6, kPileCap = 2;

    double next() {
        std::uint64_t z = (rng_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
    }

    Pattern roll(std::size_t i) {
        Pattern p = Waves;
        if (i > 0) {
            const double odds = pileRun_ >= kPileCap ? 0 : std::min(0.9, kBaseOdds + std::max(0, normRun_ - (kPityAfter - 1)) * kPityStep);
            const double r = next(), pick = next();  // both drawn every time, so the sequence stays put
            if (r < odds) {
                std::vector<Pattern> pool;
                for (Pattern q : {Tide, Saw, Arc, Surge})
                    if (q != lastPile_) pool.push_back(q);
                p = pool[std::min(pool.size() - 1, static_cast<std::size_t>(pick * pool.size()))];
            }
        }
        if (p == Waves) ++normRun_, pileRun_ = 0;
        else ++pileRun_, normRun_ = 0, lastPile_ = p;
        return p;
    }

    std::uint64_t rng_;
    std::vector<Pattern> rolled_;
    int normRun_ = 0, pileRun_ = 0;
    Pattern lastPile_ = kPatterns;
};

// The band, in −1..1 around home: Center leans it, Width (0..1) opens it; at a wall it shrinks.
struct Band {
    double lo, hi;
};
inline Band band(double center, double width) {
    return {std::max(-1.0, center - width), std::min(1.0, center + width)};
}
inline double place(const Band& b, double v) { return b.lo + v * (b.hi - b.lo); }

}  // namespace swell
