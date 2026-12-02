#include "runner.hpp"

#include <algorithm>

namespace bridge {

using namespace hocket;

namespace {

float volts(int note) { return static_cast<float>(note - 60) / 12.f; }  // 0 V = C4

std::int64_t ceilDiv(std::int64_t a, std::int64_t b) { return a >= 0 ? (a + b - 1) / b : -((-a) / b); }

// The whole chain, live values included: a chain the Runner already has is ignored.
std::string fullKey(const ChainDesc& chain) {
    std::string k = gridKey(chain);
    const CoreDesc& c = chain.core;
    k += "|L" + std::to_string(c.range) + "," + std::to_string(c.wander) + "," + std::to_string(c.accent) + "," +
         std::to_string(c.gatePercent) + "," + std::to_string(c.octaveLow) + "," + std::to_string(c.octaveHigh) + "," +
         std::to_string(c.fill) + "," + std::to_string(c.hold);
    for (const GroupDesc& g : chain.groups) {
        k += "|g" + std::to_string(g.density) + "," + std::to_string(g.probability) + "," + std::to_string(g.ratchet) +
             "," + std::to_string(g.fillNow) + "," + std::to_string(g.mute) + "," + std::to_string(g.range) + "," +
             std::to_string(g.restart);
        for (const VoiceDesc& v : g.voices)
            k += "|v" + std::to_string(v.density) + "," + std::to_string(v.weight) + "," + std::to_string(v.mute) + "," +
                 std::to_string(v.range) + "," + std::to_string(v.wander) + "," + std::to_string(v.accent) + "," +
                 std::to_string(v.gatePercent) + "," + std::to_string(v.octaveLow) + "," + std::to_string(v.octaveHigh);
    }
    return k;
}

// The chain's shape: each group's id, then its voices' ids. Two songs of the same shape can hand notes on from one to
// the other; any other change (a Rhythm added or removed, a voice moved, even one that keeps its channel) rebuilds the
// runner's per-group and per-voice state.
std::vector<std::uint64_t> shape(const Built& b) {
    std::vector<std::uint64_t> ids;
    for (const Group& g : b.song.groups) {
        ids.push_back(~g.id);
        for (const Voice& v : g.voices) ids.push_back(v.id);
    }
    return ids;
}

}  // namespace

// ---- the clock ----------------------------------------------------------------------------------------------

void TickClock::setPpqn(int ppqn) {
    for (int p : {4, 8, 24, 48, 96})
        if (p == ppqn) ppqn_ = ppqn;
}

void TickClock::step(bool pulse, bool reset, float sampleRate) {
    const std::int64_t perPulse = kTicksPerBeat / ppqn_;
    if (reset) {
        // A reset a moment after a pulse (a Clkd's reset often trails its clock by a sample or two) makes that pulse
        // tick 0; otherwise it waits for the next one.
        if (pulses_ >= 0 && since_ <= static_cast<std::int64_t>(sampleRate * 0.002f))
            pulses_ = 0;
        else
            armed_ = true;
    }
    if (pulse) {
        if (armed_ || pulses_ < 0) {
            pulses_ = 0;
            armed_ = false;
        } else {
            ++pulses_;
        }
        if (!stopped_ && since_ > 0) period_ = since_;
        since_ = 0;
        stopped_ = false;
    } else if (pulses_ >= 0) {
        ++since_;
        const std::int64_t limit = period_ > 0 ? 4 * period_ : static_cast<std::int64_t>(2 * sampleRate);
        if (since_ > limit) stopped_ = true;
    }
    if (pulses_ < 0) return;
    const std::int64_t frac = period_ > 0 ? std::min(perPulse - 1, since_ * perPulse / period_) : 0;
    // Ticks so far: whole pulses at the current PPQN. A PPQN change mid-run rescales the count (it's a menu setting).
    tick_ = pulses_ * perPulse + frac;
}

// ---- the runner ---------------------------------------------------------------------------------------------

Runner::Runner() = default;
Runner::~Runner() = default;

const Song* Runner::currentSong() const { return player_ ? &built_.song : nullptr; }

void Runner::setFreeze(bool on) {
    freeze_ = on;
    if (player_) player_->setFreeze(on);
}

void Runner::setChain(const ChainDesc& chain) {
    std::string full = fullKey(chain);
    if (player_ && full == fullKeyLast_) return;
    fullKeyLast_ = full;
    Built b = buildSong(chain);
    const std::string key = gridKey(chain), seedless = gridKey(chain, false);
    if (!player_) {
        player_ = std::make_unique<Player>(b.song);
        player_->setFreeze(freeze_);
        adopt(std::move(b));
        key_ = key;
        seedless_ = seedless;
        remap();
        return;
    }
    if (key == key_ || (instant_ && seedless == seedless_)) {
        // Live values only (or, instant, new seeds on the same layout): heard from the next step. A grid change
        // waiting for the bar line is dropped (the chain went back to what's playing, or this one replaces it).
        pending_.reset();
        const std::int64_t bt = barTicks(built_.song);
        player_->take(Player::ready(b.song, last_ / bt, player_->holdFrom()), true);
        adopt(std::move(b));
        key_ = key;
        return;
    }
    pending_ = std::make_unique<Built>(std::move(b));
    pendingKey_ = key;
    pendingSeedless_ = seedless;
}

void Runner::adopt(Built b) {
    built_ = std::move(b);
    view_ = std::make_unique<View>(built_.song);
}

void Runner::remap() {
    std::size_t n = 0;
    for (const auto& g : built_.song.groups) n += g.voices.size();
    voiceIndex_.assign(kMaxVoices, static_cast<std::size_t>(-1));
    std::size_t idx = 0;
    for (std::size_t gi = 0; gi < built_.song.groups.size(); ++gi)
        for (std::size_t vi = 0; vi < built_.song.groups[gi].voices.size(); ++vi, ++idx) {
            const int ch = built_.song.groups[gi].voices[vi].channel;
            if (ch >= 1 && ch <= kMaxVoices) voiceIndex_[static_cast<std::size_t>(ch - 1)] = idx;
        }
    voiceFrames_.assign(n, VoiceFrame());
    voiceGroup_.assign(n, 0);
    idx = 0;
    for (std::size_t gi = 0; gi < built_.song.groups.size(); ++gi) {
        const Group& g = built_.song.groups[gi];
        for (const Voice& v : g.voices) {
            VoiceFrame& f = voiceFrames_[idx];
            f.active = true;
            f.channels = v.type == VoiceType::Chord ? std::clamp(v.chordSize, 1, kMaxPolyChannels) : 1;
            voiceGroup_[idx++] = gi;
        }
    }
    groupFrames_.assign(built_.song.groups.size(), GroupFrame());
    for (GroupFrame& g : groupFrames_) g.active = true;
    polyNotes_.assign(n, {-1, -1, -1, -1, -1, -1});
    monoNote_.assign(n, -1);
    monoOff_.assign(n, -1);
    groupStep_.assign(built_.song.groups.size(), -1);
    groupHitTick_.assign(built_.song.groups.size(), -1);
}

void Runner::allOff() {
    if (!player_) return;
    for (const Event& e : player_->process(last_, last_, false)) handle(e);
    for (VoiceFrame& f : voiceFrames_) {
        f.gate.fill(0.f);
        f.turn = f.slide = 0.f;
    }
    for (auto& p : polyNotes_) p.fill(-1);
    std::fill(monoNote_.begin(), monoNote_.end(), -1);
    for (GroupFrame& g : groupFrames_) g.gate = 0.f;
}

void Runner::ahead(bool now, std::int64_t tick) {
    if (!now) return;
    if (tick < aheadTick_) songFrame_.bar = -1;  // a reset: back to bar 0
    aheadTick_ = tick;
    const Song& s = built_.song;
    const std::int64_t bar = tick / barTicks(s);
    songFrame_.barPos = static_cast<double>(tick) / static_cast<double>(barTicks(s));
    songFrame_.phraseLength = std::max(1, s.phraseLength);
    if (bar != songFrame_.bar) {
        songFrame_.bar = bar;
        ++songFrame_.bars;
        if (bar % std::max(1, s.phraseLength) == 0) ++songFrame_.phrases;
    }
}

void Runner::step(bool pulse, bool reset, bool run, float sampleRate) {
    clock_.step(pulse, reset, sampleRate);
    if (!player_) return;
    bool now = run && clock_.started() && !clock_.stopped();
    ahead(now, clock_.tick());
    // The notes, the lookahead behind: what the clock said that many samples ago.
    const std::size_t lag = static_cast<std::size_t>(std::max(0.f, lookahead_ * sampleRate + 0.5f));
    late_.push_back({now, clock_.tick()});
    if (late_.size() > lag + 1) late_.erase(late_.begin(), late_.end() - static_cast<std::ptrdiff_t>(lag + 1));
    const Late played = late_.size() > lag ? late_.front() : Late{false, 0};
    now = played.now;
    if (!now) {
        if (running_) allOff();
        running_ = false;
        return;
    }
    running_ = true;
    const std::int64_t end = played.tick + 1;  // everything due at or before the tick being played
    if (end < last_) {
        // A reset: back to bar 0.
        allOff();
        last_ = 0;
        std::fill(groupStep_.begin(), groupStep_.end(), -1);
        std::fill(groupHitTick_.begin(), groupHitTick_.end(), -1);
        ++rewinds_;
        lastChange_ = -1;
        lastQuantum_ = -1;
    }
    if (end > last_) {
        play(last_, end);
        last_ = end;
    }
}

void Runner::play(std::int64_t from, std::int64_t to) {
    if (pending_) {
        const std::int64_t bt = barTicks(built_.song);
        const std::int64_t line = ceilDiv(from, bt) * bt;
        if (line < to) {
            if (line > from) play(from, line);
            // The bar line: the new song from here. If the chain changed shape, what was sounding ends first, so no
            // note is left on a channel that now belongs to someone else, and the frames are laid out again.
            const bool moved = shape(*pending_) != shape(built_);
            if (moved) {
                for (const Event& e : player_->allOff(line)) handle(e);
            }
            player_->take(Player::ready(pending_->song, line / bt, player_->holdFrom()), false);
            adopt(std::move(*pending_));
            lastQuantum_ = -1;
            pending_.reset();
            key_ = pendingKey_;
            seedless_ = pendingSeedless_;
            if (moved) remap();
            play(line, to);
            return;
        }
    }
    for (const Event& e : player_->process(from, to, true)) handle(e);
    boundaries(from, to);
}

void Runner::handle(const Event& e) {
    if (onEvent) onEvent(e);
    if (e.channel < 1 || e.channel > kMaxVoices) return;
    const std::size_t idx = voiceIndex_[static_cast<std::size_t>(e.channel - 1)];
    if (idx >= voiceFrames_.size()) return;
    const std::size_t gi = voiceGroup_[idx];
    VoiceFrame& f = voiceFrames_[idx];
    GroupFrame& g = groupFrames_[gi];
    const bool poly = f.channels > 1 || built_.song.groups[gi].voices[idx - firstVoice(gi)].type == VoiceType::Chord;
    const float v = volts(e.note);
    if (e.kind == Event::On) {
        if (poly) {
            auto& held = polyNotes_[idx];
            int c = -1;
            for (int k = 0; k < f.channels && c < 0; ++k)
                if (held[static_cast<std::size_t>(k)] == e.note) c = k;
            for (int k = 0; k < f.channels && c < 0; ++k)
                if (held[static_cast<std::size_t>(k)] < 0) c = k;
            if (c < 0) c = 0;
            held[static_cast<std::size_t>(c)] = e.note;
            f.voct[static_cast<std::size_t>(c)] = v;
            f.gate[static_cast<std::size_t>(c)] = 10.f;
            f.velocity[static_cast<std::size_t>(c)] = static_cast<float>(e.velocity) * 10.f / 127.f;
            int low = 128;
            for (int n : held)
                if (n >= 0) low = std::min(low, n);
            if (low < 128) f.bottom = volts(low);
        } else {
            // Slide: legato, a note that starts before the last one has ended or right as it ends (§4.3's full gates).
            f.slide = monoNote_[idx] >= 0 || monoOff_[idx] == e.tick ? 10.f : 0.f;
            monoNote_[idx] = e.note;
            f.voct[0] = v;
            f.gate[0] = 10.f;
            f.velocity[0] = static_cast<float>(e.velocity) * 10.f / 127.f;
            // Turn: this voice owns the line until another member's hit.
            const std::size_t first = firstVoice(gi);
            for (std::size_t k = 0; k < built_.song.groups[gi].voices.size(); ++k) voiceFrames_[first + k].turn = 0.f;
            f.turn = 10.f;
            g.line = v;
        }
        ++f.trigs;
        if (groupHitTick_[gi] != e.tick) {
            groupHitTick_[gi] = e.tick;
            ++g.hits;
            // The engine's own reading of the step: its slot through every re-anchor, and that slot's accent.
            const std::vector<Lane> lanes = view_->lanes(e.tick);
            if (gi < lanes.size()) {
                const Lane& lane = lanes[gi];
                const int slot = lane.playing;
                if (slot >= 0 && slot < static_cast<int>(lane.cells.size()) && lane.cells[static_cast<std::size_t>(slot)].accent)
                    ++g.accents;
            }
            if (poly) g.line = f.bottom;
        }
    } else {
        if (poly) {
            auto& held = polyNotes_[idx];
            for (int k = 0; k < kMaxPolyChannels; ++k)
                if (held[static_cast<std::size_t>(k)] == e.note) {
                    held[static_cast<std::size_t>(k)] = -1;
                    f.gate[static_cast<std::size_t>(k)] = 0.f;
                }
        } else if (monoNote_[idx] == e.note) {
            monoNote_[idx] = -1;
            monoOff_[idx] = e.tick;
            f.gate[0] = 0.f;
            f.slide = 0.f;
        }
    }
    // A group's Gate: high while any member sounds.
    float any = 0.f;
    const std::size_t first = firstVoice(gi);
    for (std::size_t k = 0; k < built_.song.groups[gi].voices.size(); ++k)
        for (float gate : voiceFrames_[first + k].gate) any = std::max(any, gate);
    g.gate = any;
}

std::size_t Runner::firstVoice(std::size_t gi) const {
    std::size_t n = 0;
    for (std::size_t k = 0; k < gi; ++k) n += built_.song.groups[k].voices.size();
    return n;
}

void Runner::boundaries(std::int64_t from, std::int64_t to) {
    (void)from;
    // Every step, bar and chord change starts on a multiple of 20 ticks (the divisions' common factor), so the
    // engine is only asked once per 20: what it answers can't change in between, and asking costs a replay.
    const std::int64_t at = to - 1;
    if (at / 20 == lastQuantum_) return;
    lastQuantum_ = at / 20;
    const Song& s = built_.song;
    const std::int64_t bar = at / barTicks(s);
    std::vector<Lane> lanes;
    for (std::size_t gi = 0; gi < s.groups.size(); ++gi) {
        const Group& g = s.groups[gi];
        // The last step that has begun: stepCount names the first step at or after a tick.
        const std::int64_t step = view_->stepCount(gi, to) - 1;
        if (step != groupStep_[gi] && step >= 0) {
            groupStep_[gi] = step;
            // A pass through Steps starts where the step plays the slot the first step of a pass plays.
            if (lanes.empty()) lanes = view_->lanes(at);
            if (gi < lanes.size() && lanes[gi].playing == slotAt(0, g.steps, g.direction, g.offset)) ++groupFrames_[gi].cycles;
        }
        // §4.6: a fill is Fill now, the song's Fill, or the last Fill bars of every Fill every phrases.
        const std::int64_t P = static_cast<std::int64_t>(std::clamp(g.fillEvery, 0, 16)) * std::max(1, s.phraseLength);
        const bool timed = P > 0 && ((bar % P) + P) % P >= P - std::min<std::int64_t>(std::clamp(g.fillBars, 1, 16), P);
        groupFrames_[gi].fill = (g.fillNow || s.fill || timed) ? 10.f : 0.f;
    }
    const int pc = view_->chordRoot(at);
    const std::int64_t ct = changeTicks(s);
    const std::int64_t change = at / ct;
    if (change != lastChange_) {
        if (lastChange_ >= 0 || change == 0) {
            ++songFrame_.changes;
            if (change % std::max(1, s.harmony.length) == 0) ++songFrame_.passes;
        }
        lastChange_ = change;
    }
    songFrame_.chordRootPc = pc;
    songFrame_.chordRoot = static_cast<float>(pc) / 12.f;
    songFrame_.tonic = static_cast<float>(s.root) / 12.f;
    songFrame_.fill = s.fill ? 10.f : 0.f;
    songFrame_.letter = built_.letter;
    songFrame_.varied = built_.varied;
}

}  // namespace bridge
