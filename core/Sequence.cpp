// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Sequence.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <cstdio>

namespace evk {

namespace {
bool before(const TrackEvent& x, const TrackEvent& y) { return x.tick < y.tick; }
uint32_t noteEnd(const TrackEvent& e) { return e.kind == TrackEvent::Note ? e.tick + std::max<uint32_t>(1, e.gate) : e.tick; }
}

void sortEvents(std::vector<TrackEvent>& t) { std::stable_sort(t.begin(), t.end(), before); }

Sequence::Sequence() {
    for (int i = 0; i < 16; ++i) channel[size_t(i)] = i;
}

int findStepNote(const Pattern& p, int note, uint32_t at, uint32_t len, bool* onGrid) {
    int found = -1;
    for (size_t i = 0; i < p.events.size(); ++i) {
        const auto& e = p.events[i];
        if (e.kind != TrackEvent::Note || e.a != note || e.tick < at || e.tick >= at + len) continue;
        if (e.tick == at) { if (onGrid) *onGrid = true; return int(i); }
        if (found < 0) found = int(i);
    }
    if (onGrid) *onGrid = false;
    return found;
}

bool setStep(Pattern& p, int note, uint32_t at, uint32_t len, bool on, int velocity) {
    if (on) {
        if (findStepNote(p, note, at, len) >= 0) return false;
        TrackEvent e; e.kind = TrackEvent::Note; e.tick = at; e.a = uint8_t(std::clamp(note, 0, 127));
        e.b = uint8_t(std::clamp(velocity, 1, 127)); e.gate = std::max<uint32_t>(1, len);
        p.events.push_back(e);
        sortEvents(p.events);
        return true;
    }
    const size_t before = p.events.size();
    p.events.erase(std::remove_if(p.events.begin(), p.events.end(), [&](const TrackEvent& e) {
        return e.kind == TrackEvent::Note && e.a == note && e.tick >= at && e.tick < at + len; }), p.events.end());
    return p.events.size() != before;
}

std::vector<std::pair<uint32_t, uint32_t>> ratchetHits(const TrackEvent& e) {
    const int n = std::clamp(int(e.ratchet), 1, 4);
    const uint32_t len = std::max<uint32_t>(1, e.gate);
    std::vector<std::pair<uint32_t, uint32_t>> h;
    if (n == 1) { h.push_back({e.tick, len}); return h; }
    const uint32_t step = std::max<uint32_t>(1, len / uint32_t(n));
    for (int k = 0; k < n; ++k) h.push_back({e.tick + uint32_t(k) * step, std::max<uint32_t>(1, step * 3 / 4)});   // a gap before the next
    return h;
}

std::string condName(uint8_t c, int a, int b) {
    switch (c) {
        case TrackEvent::Every: return std::to_string(a) + ":" + std::to_string(b);
        case TrackEvent::First: return "The first time only";
        case TrackEvent::NotFirst: return "Except the first time";
        case TrackEvent::Pre: return "If the previous conditional step played";
        case TrackEvent::NotPre: return "If the previous conditional step was skipped";
        default: return "Always";
    }
}

// ---------------------------------------------------------------- humanize
namespace {
uint64_t hmix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
double hval(uint32_t seed, long long k, int salt) {           // -1..1, the same for the same arguments
    return double(hmix((uint64_t(seed) << 44) ^ (uint64_t(uint32_t(salt)) << 36) ^ uint64_t(k & 0xFFFFFFFFFll)) >> 11) / 4503599627370496.0 - 1.0;
}
double smoothNoise(uint32_t seed, double x, double period, int salt) {   // -1..1, gliding from one value to the next
    const double p = x / period;
    const long long k = (long long) std::floor(p);
    const double f = (1.0 - std::cos((p - double(k)) * 3.14159265358979)) * 0.5;
    return hval(seed, k, salt) * (1.0 - f) + hval(seed, k + 1, salt) * f;
}
} // namespace

float humanizeEvenness(uint32_t gap) { return std::clamp(float(gap) / 48.0f, 0.35f, 1.0f); }

std::vector<float> humanizeEvenness(const std::vector<TrackEvent>& ev) {
    std::vector<uint32_t> ticks;
    for (const auto& e : ev) if (e.kind == TrackEvent::Note) ticks.push_back(e.tick);
    std::sort(ticks.begin(), ticks.end());
    ticks.erase(std::unique(ticks.begin(), ticks.end()), ticks.end());
    std::vector<float> out(ev.size(), 1.0f);
    for (size_t i = 0; i < ev.size(); ++i) {
        if (ev[i].kind != TrackEvent::Note) continue;
        const auto it = std::lower_bound(ticks.begin(), ticks.end(), ev[i].tick);
        uint32_t gap = 1u << 30;
        if (it != ticks.begin()) gap = std::min(gap, ev[i].tick - *(it - 1));
        if (it + 1 < ticks.end()) gap = std::min(gap, *(it + 1) - ev[i].tick);
        out[i] = humanizeEvenness(gap);
    }
    return out;
}

HumanizeShift humanizeAt(const Humanize& h, uint32_t at, uint32_t inBar, uint32_t barLength, int key, float evenness) {
    HumanizeShift r;
    const uint32_t seed = h.seed;
    if (h.timing > 0 || h.feel != 0) {
        // up to 8 clocks (about 40 ms at 120) of drift: mostly over two bars, some from beat to beat; and the feel
        const double drift = 0.65 * smoothNoise(seed, at, 768.0, 1) + 0.35 * smoothNoise(seed, at, 96.0, 2);
        r.ticks = 8.0 * h.timing / 100.0 * drift * std::clamp(double(evenness), 0.35, 1.0) + 4.0 * std::clamp<int>(h.feel, -50, 50) / 50.0;
    }
    if (h.velocity > 0) {
        // the beat it's on: the bar's first beat hardest, then beats, then eighths; sixteenths softer
        const uint32_t bar = std::max<uint32_t>(1, barLength), m = inBar % bar;
        const double accent = m == 0 ? 1.0 : m % 96 == 0 ? 0.4 : m % 48 == 0 ? 0.0 : -0.5;
        const double wobble = 0.6 * smoothNoise(seed, at, 192.0, 3) + 0.4 * hval(seed, (long long) at * 131 + key, 4);
        r.velocity = 1.0 + h.velocity / 100.0 * (0.10 * accent + 0.12 * wobble);
    }
    if (h.length > 0) r.gate = 1.0 + h.length / 100.0 * 0.35 * hval(seed, (long long) at * 977 + key, 5);
    return r;
}

void humanizeNote(TrackEvent& n, const Humanize& h, uint32_t inPattern, uint32_t barLength, float evenness, uint32_t floorTick) {
    if (n.kind != TrackEvent::Note || !h.any()) return;
    const auto s = humanizeAt(h, n.tick, inPattern, barLength, n.a, evenness);
    const long long t = (long long) n.tick + (long long) std::llround(s.ticks);
    n.tick = uint32_t(std::max<long long>(floorTick, t));
    n.b = uint8_t(std::clamp<long>(std::lround(n.b * s.velocity), 1, 127));
    n.gate = uint32_t(std::max<long>(1, std::lround(double(n.gate) * s.gate)));
}

std::vector<TrackEvent> Sequence::expandChain(uint32_t* length) const {
    std::vector<TrackEvent> out;
    uint32_t pos = 0;
    std::array<uint16_t, 100> seen{};                 // times each pattern has been laid in so far
    std::vector<std::pair<size_t, int>> laid;         // (first event index, pattern) per occurrence, for the totals
    struct Frame { size_t begin; int remaining; };
    std::vector<Frame> stack;
    size_t i = 0;
    int guard = 0;
    while (i < chain.size() && ++guard < 100000 && pos < 999u * 32u * 384u) {
        const ChainStep& st = chain[i];
        if (st.kind == ChainStep::Play) {
            if (st.value >= 1 && st.value <= 99) {
                const Pattern& p = patterns[size_t(st.value - 1)];
                if (!p.empty()) {
                    const uint32_t len = uint32_t(p.bars) * ticksPerBar(p.beatsPerBar, p.beatUnit);
                    laid.push_back({out.size(), st.value});
                    const uint16_t occ = seen[size_t(st.value)]++;
                    const bool human = p.humanize.any();
                    const auto even = human ? humanizeEvenness(p.events) : std::vector<float>();
                    const uint32_t barLen = ticksPerBar(p.beatsPerBar, p.beatUnit);
                    for (size_t q = 0; q < p.events.size(); ++q) {
                        const auto& e = p.events[q];
                        if (e.tick < len) {
                            TrackEvent x = e;
                            x.tick += pos;
                            x.occ = occ;
                            if (x.kind == TrackEvent::Note) x.gate = std::min(x.gate, len - e.tick);   // a pattern's notes end with it
                            if (human) humanizeNote(x, p.humanize, e.tick, barLen, even[q], pos);
                            out.push_back(x);
                        }
                    }
                    pos += len;
                }
            }
            ++i;
        } else if (st.kind == ChainStep::RepeatBegin) {
            stack.push_back({i + 1, -1});
            ++i;
        } else {
            if (stack.empty()) stack.push_back({0, -1});                // an end mark without a begin repeats from the start
            Frame& f = stack.back();
            if (f.remaining < 0) f.remaining = std::clamp(st.value, 1, 99) - 1;
            if (f.remaining > 0) { --f.remaining; i = f.begin; }
            else { stack.pop_back(); ++i; }
        }
    }
    for (size_t k = 0; k < laid.size(); ++k) {          // how many times each pattern occurs in all
        const size_t end = k + 1 < laid.size() ? laid[k + 1].first : out.size();
        for (size_t j = laid[k].first; j < end; ++j) out[j].occN = std::max<uint16_t>(1, seen[size_t(laid[k].second)]);
    }
    sortEvents(out);
    if (length) *length = pos;
    return out;
}

void Sequence::meterAt(int bar, int& b, int& u) const {
    b = beatsPerBar; u = beatUnit;
    for (const auto& c : meterChanges) { if (c.bar > bar) break; b = c.beats; u = c.unit; }
}

uint32_t Sequence::barLength(int bar) const { int b, u; meterAt(bar, b, u); return ticksPerBar(b, u); }

uint32_t Sequence::barStart(int bar) const {
    bar = std::max(1, bar);
    if (meterChanges.empty()) return uint32_t(bar - 1) * ticksPerBar();
    uint64_t t = 0;
    int at = 1;
    uint32_t len = ticksPerBar();
    for (const auto& c : meterChanges) {
        if (c.bar >= bar) break;
        t += uint64_t(std::max(0, c.bar - at)) * len;
        at = std::max(at, c.bar);
        len = ticksPerBar(c.beats, c.unit);
    }
    t += uint64_t(bar - at) * len;
    return uint32_t(std::min<uint64_t>(t, 0xFFFFFFFFu));
}

int Sequence::barAt(uint32_t tick) const {
    if (meterChanges.empty()) return int(tick / ticksPerBar()) + 1;
    uint64_t t = 0;
    int at = 1;
    uint32_t len = ticksPerBar();
    for (const auto& c : meterChanges) {
        const uint64_t next = t + uint64_t(std::max(0, c.bar - at)) * len;
        if (tick < next) break;
        t = next;
        at = std::max(at, c.bar);
        len = ticksPerBar(c.beats, c.unit);
    }
    return at + int((tick - t) / len);
}

void Sequence::tidyMeters() {
    std::stable_sort(meterChanges.begin(), meterChanges.end(), [](const MeterChange& a, const MeterChange& b) { return a.bar < b.bar; });
    std::vector<MeterChange> out;
    int b = beatsPerBar, u = beatUnit;
    for (auto c : meterChanges) {
        c.bar = std::clamp(c.bar, 1, 999); c.beats = std::clamp(c.beats, 1, 32); c.unit = std::clamp(c.unit, 1, 16);
        if (!out.empty() && out.back().bar == c.bar) { out.pop_back(); if (!out.empty()) { b = out.back().beats; u = out.back().unit; } else { b = beatsPerBar; u = beatUnit; } }
        if (c.beats == b && c.unit == u) continue;
        out.push_back(c); b = c.beats; u = c.unit;
    }
    meterChanges = std::move(out);
}

void Sequence::setMeter(int from, int to, int beats, int unit) {
    from = std::clamp(from, 1, 999); to = std::clamp(to, from, 999);
    if (from == 1 && to >= 999) { beatsPerBar = beats; beatUnit = unit; meterChanges.clear(); return; }
    int keepB, keepU; meterAt(to + 1, keepB, keepU);              // the bar after keeps what it had
    bool after = false;
    for (const auto& c : meterChanges) after = after || c.bar == to + 1;
    meterChanges.erase(std::remove_if(meterChanges.begin(), meterChanges.end(), [&](const MeterChange& c) { return c.bar >= from && c.bar <= to; }),
                       meterChanges.end());
    meterChanges.push_back({from, beats, unit});
    if (to < 999 && !after) meterChanges.push_back({to + 1, keepB, keepU});
    tidyMeters();
}

uint32_t Sequence::lengthTicks() const {
    uint32_t end = 0;
    for (const auto& t : tracks)
        for (const auto& e : t) end = std::max(end, noteEnd(e));
    uint32_t chainLen = 0;
    expandChain(&chainLen);
    end = std::max(end, chainLen);
    end = std::max(end, blocksEnd());
    const int bars = std::max(std::max(0, barsMin), end == 0 ? 0 : barAt(end - 1));
    return barStart(bars + 1);
}

float AutoLane::valueAt(double tick) const {
    if (points.empty()) return 0;
    if (tick <= points.front().tick) return points.front().value;
    if (tick >= points.back().tick) return points.back().value;
    auto it = std::upper_bound(points.begin(), points.end(), tick, [](double t, const AutoPoint& p) { return t < double(p.tick); });
    const auto& b = *it; const auto& a = *(it - 1);
    const double span = double(b.tick) - double(a.tick);
    return span <= 0 ? b.value : float(a.value + (b.value - a.value) * ((tick - a.tick) / span));
}

bool AutoLane::isController(int* part, int* cc) const {
    int p = -1, c = -1;
    if (std::sscanf(target.c_str(), "cc:%d:%d", &p, &c) != 2 || p < 0 || p > 15 || c < 0 || c > 127) return false;
    if (part) *part = p;
    if (cc) *cc = c;
    return true;
}

bool Sequence::needsLaying() const {
    if (!blocks.empty()) return true;
    for (const auto& l : automation) if (l.isController() && !l.points.empty()) return true;
    return false;
}

uint32_t Sequence::blocksEnd() const {
    uint32_t end = 0;
    for (const auto& b : blocks) if (b.bars > 0) end = std::max(end, barStart(b.startBar + b.bars));
    return end;
}

int Sequence::trackForPart(int part) const {
    part &= 15;
    if (part < kTracks && (channel[size_t(part)] & 15) == part) return part;
    for (int t = 0; t < kTracks; ++t) if ((channel[size_t(t)] & 15) == part) return t;
    for (int t = 0; t < kTracks; ++t) {                    // an empty track no other part's blocks will want
        if (!tracks[size_t(t)].empty()) continue;
        bool wanted = false;
        for (const auto& c : clips) wanted = wanted || ((c.part & 15) == t && t != part);
        if (!wanted) return t;
    }
    return -1;
}

Sequence Sequence::withBlocks() const {
    Sequence o = *this;
    o.blocks.clear();
    if (!needsLaying()) { o.automation.clear(); return o; }
    std::array<int, 16> trackOf;
    trackOf.fill(-2);
    // in song order, each clip's repeats counted through the whole song (as the pattern track counts its patterns),
    // so a note that plays "the first time only" or "1:2" does so across every block of that clip
    std::vector<const Block*> order;
    for (const auto& b : blocks) order.push_back(&b);
    std::stable_sort(order.begin(), order.end(), [](const Block* a, const Block* b) { return a->startBar < b->startBar; });
    auto repsOf = [&](const Block& b) {
        const Pattern& p = clips[size_t(b.clip)].pattern;
        const uint32_t len = uint32_t(p.bars) * ticksPerBar(p.beatsPerBar, p.beatUnit);
        return int((barStart(b.startBar + b.bars) - barStart(b.startBar) + len - 1) / len);
    };
    std::vector<int> total(clips.size(), 0), seen(clips.size(), 0);
    for (const auto* b : order)
        if (b->clip >= 0 && b->clip < int(clips.size()) && b->bars > 0 && clips[size_t(b->clip)].pattern.bars > 0) total[size_t(b->clip)] += repsOf(*b);
    for (const auto* bp : order) {
        const Block& b = *bp;
        if (b.clip < 0 || b.clip >= int(clips.size()) || b.bars <= 0) continue;
        const Clip& c = clips[size_t(b.clip)];
        const Pattern& p = c.pattern;
        if (p.bars <= 0) continue;
        const int part = c.part & 15;
        if (trackOf[size_t(part)] == -2) {
            trackOf[size_t(part)] = o.trackForPart(part);
            if (trackOf[size_t(part)] >= 0) o.channel[size_t(trackOf[size_t(part)])] = part;
        }
        const int t = trackOf[size_t(part)];
        if (t < 0) continue;
        const uint32_t from = barStart(b.startBar), to = barStart(b.startBar + b.bars);
        const uint32_t len = uint32_t(p.bars) * ticksPerBar(p.beatsPerBar, p.beatUnit);
        const int reps = repsOf(b);
        const bool human = p.humanize.any();
        const auto even = human ? humanizeEvenness(p.events) : std::vector<float>();
        const uint32_t barLen = ticksPerBar(p.beatsPerBar, p.beatUnit);
        for (int r = 0; r < reps; ++r) {
            const uint32_t at = from + uint32_t(r) * len;
            const uint16_t occ = uint16_t(seen[size_t(b.clip)]++);
            for (size_t q = 0; q < p.events.size(); ++q) {
                const auto& e = p.events[q];
                if (e.tick >= len || at + e.tick >= to) continue;
                TrackEvent n = e;
                n.tick = at + e.tick;
                n.occ = occ; n.occN = uint16_t(std::max(1, total[size_t(b.clip)]));
                if (human) humanizeNote(n, p.humanize, e.tick, barLen, even[q], from);
                o.tracks[size_t(t)].push_back(n);
            }
        }
    }
    // the controller lanes: a controller event wherever the value moves (every 1/32 note at most) on the part's track
    for (const auto& l : automation) {
        int part, cc;
        if (!l.isController(&part, &cc) || l.points.empty()) continue;
        if (trackOf[size_t(part)] == -2) {
            trackOf[size_t(part)] = o.trackForPart(part);
            if (trackOf[size_t(part)] >= 0) o.channel[size_t(trackOf[size_t(part)])] = part;
        }
        const int t = trackOf[size_t(part)];
        if (t < 0) continue;
        int last = -1;
        for (uint32_t tk = l.points.front().tick; tk <= l.points.back().tick; tk += 12) {
            const int v = std::clamp(int(std::lround(l.valueAt(tk) * 127.0)), 0, 127);
            if (v == last) continue;
            TrackEvent e; e.tick = tk; e.kind = TrackEvent::Control; e.a = uint8_t(cc); e.b = uint8_t(v);
            o.tracks[size_t(t)].push_back(e);
            last = v;
        }
    }
    o.automation.clear();
    for (auto& tr : o.tracks) sortEvents(tr);
    return o;
}

int Sequence::lengthBars() const { const uint32_t t = lengthTicks(); return t == 0 ? 0 : barAt(t - 1); }

bool Sequence::empty() const {
    for (const auto& t : tracks) if (!t.empty()) return false;
    if (!blocks.empty()) return false;
    uint32_t len = 0;
    expandChain(&len);
    return len == 0;
}

namespace {
void convertEvents(const SongTrack& t, std::vector<TrackEvent>& dst) {
    for (const auto& e : t.events) {
        TrackEvent x;
        x.tick = e.tick;
        switch (e.kind) {
            case SongEvent::Note:
                if (e.a > 127 || e.b < 1 || e.b > 127) continue;
                x.kind = TrackEvent::Note; x.a = e.a; x.b = e.b; x.gate = std::max<uint32_t>(1, e.gate); break;
            case SongEvent::Control: x.kind = TrackEvent::Control; x.a = uint8_t(e.a & 127); x.b = uint8_t(e.b & 127); break;
            case SongEvent::Bend: x.kind = TrackEvent::Bend; x.a = uint8_t(e.a & 127); x.b = uint8_t(e.b & 127); break;
            case SongEvent::Aftertouch: x.kind = TrackEvent::Aftertouch; x.a = uint8_t(e.a & 127); break;
            default: continue;
        }
        dst.push_back(x);
    }
    sortEvents(dst);
}
}

Sequence Sequence::fromDisk(const Song& song) {
    Sequence s;
    s.tempo = std::clamp(song.tempoGuess, 30, 250);
    for (int k = 0; k < 16; ++k) s.channel[size_t(k)] = song.channels[size_t(k)] & 15;
    for (const auto& t : song.tracks) {
        if (t.number < 0 || t.number >= kTracks) continue;
        convertEvents(t, s.tracks[size_t(t.number)]);
    }
    // the song's time signature: the disk keeps one per measure; a Sequence has one, so take the most used
    // (COREA_1 and COREA_2 start with a 1/4 bar, then 4/4)
    if (!song.meters.empty()) {
        std::map<std::pair<int, int>, int> uses;
        const int bars = std::clamp(int(song.lengthTicks / 384) + 1, 1, int(song.meters.size()));
        for (int b = 0; b < bars; ++b) {
            int beats = 4, unit = 4;
            if (decodeMeter(song.meters[size_t(b)], beats, unit)) ++uses[{beats, unit}];
        }
        int best = 0;
        for (const auto& [m, n] : uses) if (n > best) { best = n; s.beatsPerBar = m.first; s.beatUnit = m.second; }
        // and every bar that differs from it
        for (int b = 0; b < bars; ++b) {
            int beats = 4, unit = 4;
            if (decodeMeter(song.meters[size_t(b)], beats, unit)) s.meterChanges.push_back({b + 1, beats, unit});
        }
        s.tidyMeters();
    }
    // the disk's patterns, each with its own time signature
    for (const auto& sp : song.patterns) {
        if (sp.number < 1 || sp.number > 99) continue;
        Pattern& p = s.patterns[size_t(sp.number - 1)];
        p.bars = std::clamp(sp.bars, 1, 32); p.beatsPerBar = sp.beatsPerBar; p.beatUnit = sp.beatUnit;
        convertEvents(sp.track, p.events);
        const uint32_t len = uint32_t(p.bars) * ticksPerBar(p.beatsPerBar, p.beatUnit);
        p.events.erase(std::remove_if(p.events.begin(), p.events.end(), [&](const TrackEvent& e) { return e.tick >= len; }), p.events.end());
    }
    // track 16, the pattern track
    for (uint8_t b : song.patternTrack) {
        ChainStep st;
        if (b == 0x80) st.kind = ChainStep::RepeatBegin;
        else if (b > 0x80) { st.kind = ChainStep::RepeatEnd; st.value = std::clamp(int(b - 0x80) + 1, 2, 99); }   // the disk keeps the repeats after the first play (0x83 = 4 times; the synth's own playback, 0.27.6)
        else st.value = b;
        s.chain.push_back(st);
    }
    s.barsMin = song.lengthTicks == 0 ? 0 : s.barAt(song.lengthTicks - 1);
    return s;
}

// ---------------------------------------------------------------- edit jobs
namespace {
struct Span { uint32_t start, end; };
Span spanOf(const Sequence& s, BarRange r) {
    const int from = std::max(1, r.from), to = std::max(from, r.to);
    return {s.barStart(from), s.barStart(to + 1)};
}
bool in(const TrackEvent& e, Span sp) { return e.tick >= sp.start && e.tick < sp.end; }
}

uint32_t quantizeTicks(int division) { return division > 0 ? uint32_t(384 / division) : 0; }

void jobQuantize(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int division, bool gateToo) {
    const uint32_t g = quantizeTicks(division);
    if (g == 0) return;
    const Span sp = spanOf(s, r);
    for (auto& e : t) {
        if (e.kind != TrackEvent::Note || !in(e, sp)) continue;
        const uint32_t b0 = s.barStart(s.barAt(e.tick));                // to the grid within its bar
        e.tick = b0 + uint32_t(std::lround(double(e.tick - b0) / g)) * g;
        if (gateToo) e.gate = std::max(g, uint32_t(std::lround(double(e.gate) / g)) * g);
    }
    sortEvents(t);
}

void jobModifyGate(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int rate, int offset) {
    const Span sp = spanOf(s, r);
    for (auto& e : t)
        if (e.kind == TrackEvent::Note && in(e, sp))
            e.gate = uint32_t(std::clamp<long>(std::lround(double(e.gate) * std::clamp(rate, 0, 200) / 100.0) + offset, 1, 8188));
}

void jobModifyVelocity(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int rate, int offset) {
    const Span sp = spanOf(s, r);
    for (auto& e : t)
        if (e.kind == TrackEvent::Note && in(e, sp))   // multiplied around 64 (manual), then the offset
            e.b = uint8_t(std::clamp<long>(64 + std::lround((int(e.b) - 64) * std::clamp(rate, 0, 200) / 100.0) + offset, 1, 127));
}

void jobCrescendo(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int range) {
    const Span sp = spanOf(s, r);
    const double len = double(sp.end - sp.start);
    for (auto& e : t)
        if (e.kind == TrackEvent::Note && in(e, sp))
            e.b = uint8_t(std::clamp<long>(e.b + std::lround(std::clamp(range, -99, 99) * double(e.tick - sp.start) / len), 1, 127));
}

void jobTranspose(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int semis) {
    const Span sp = spanOf(s, r);
    for (auto& e : t)
        if (e.kind == TrackEvent::Note && in(e, sp)) e.a = uint8_t(std::clamp(int(e.a) + semis, 0, 127));
}

void jobThinOut(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, bool at, bool bend, bool cc) {
    const Span sp = spanOf(s, r);
    std::map<int, int> count;                       // per kind (and per controller number)
    std::vector<TrackEvent> out;
    out.reserve(t.size());
    for (const auto& e : t) {
        bool thin = false;
        if (in(e, sp)) {
            if (e.kind == TrackEvent::Aftertouch && at) thin = true;
            if (e.kind == TrackEvent::Bend && bend) thin = true;
            if (e.kind == TrackEvent::Control && cc && !(e.a >= 64 && e.a <= 69)) thin = true;   // switches (sustain...) stay
        }
        if (thin && (count[int(e.kind) * 256 + (e.kind == TrackEvent::Control ? e.a : 0)]++ & 1)) continue;   // every other one
        out.push_back(e);
    }
    t.swap(out);
}

void jobEraseEvents(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, bool at, bool bend, bool cc) {
    const Span sp = spanOf(s, r);
    t.erase(std::remove_if(t.begin(), t.end(), [&](const TrackEvent& e) {
        return in(e, sp) && ((e.kind == TrackEvent::Aftertouch && at) || (e.kind == TrackEvent::Bend && bend) || (e.kind == TrackEvent::Control && cc));
    }), t.end());
}

void jobNoteShift(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int from, int to) {
    const Span sp = spanOf(s, r);
    for (auto& e : t)
        if (e.kind == TrackEvent::Note && in(e, sp) && e.a == from) e.a = uint8_t(std::clamp(to, 0, 127));
}

void jobMoveClock(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int clocks) {
    const Span sp = spanOf(s, r);
    for (auto& e : t)
        if (in(e, sp)) e.tick = uint32_t(std::max<long>(0, long(e.tick) + std::clamp(clocks, -99, 99)));
    sortEvents(t);
}

void jobCopyMeasures(const std::vector<TrackEvent>& src, std::vector<TrackEvent>& dst, const Sequence& s, BarRange r, int destBar, int times) {
    const Span sp = spanOf(s, r);
    const uint32_t len = sp.end - sp.start;
    std::vector<TrackEvent> piece;
    for (const auto& e : src) if (in(e, sp)) { TrackEvent x = e; x.tick -= sp.start; piece.push_back(x); }
    for (int k = 0; k < std::clamp(times, 1, 99); ++k) {
        const uint32_t d = s.barStart(std::max(1, destBar)) + uint32_t(k) * len;
        const Span ds{d, d + len};
        dst.erase(std::remove_if(dst.begin(), dst.end(), [&](const TrackEvent& e) { return in(e, ds); }), dst.end());   // the copy replaces
        for (auto x : piece) { x.tick += d; dst.push_back(x); }
    }
    sortEvents(dst);
}

void jobEraseMeasures(std::vector<TrackEvent>& t, const Sequence& s, BarRange r) {
    const Span sp = spanOf(s, r);
    t.erase(std::remove_if(t.begin(), t.end(), [&](const TrackEvent& e) { return in(e, sp); }), t.end());
}

void jobDeleteMeasures(Sequence& s, BarRange r) {
    const Span sp = spanOf(s, r);
    const uint32_t len = sp.end - sp.start;
    for (auto& t : s.tracks) {
        t.erase(std::remove_if(t.begin(), t.end(), [&](const TrackEvent& e) { return in(e, sp); }), t.end());
        for (auto& e : t) if (e.tick >= sp.end) e.tick -= len;
    }
    const int from = std::max(1, r.from), count = std::max(from, r.to) - from + 1;
    int keepB, keepU; s.meterAt(from + count, keepB, keepU);      // the bar after the gap keeps its time signature
    std::vector<MeterChange> m;
    for (auto c : s.meterChanges) {
        if (c.bar < from) m.push_back(c);
        else if (c.bar >= from + count) { c.bar -= count; m.push_back(c); }
    }
    m.push_back({from, keepB, keepU});
    s.meterChanges = m;
    s.tidyMeters();
    s.barsMin = std::max(0, s.barsMin - count);
    // blocks and sections: the ones in the gap go, the ones after move up, the ones across it get shorter
    auto cut = [&](int& start, int& bars) {
        const int end = start + bars, gapEnd = from + count;
        if (end <= from) return true;
        if (start >= gapEnd) { start -= count; return true; }
        const int ns = std::min(start, from), ne = end > gapEnd ? end - count : from;
        start = ns; bars = ne - ns;
        return bars > 0;
    };
    s.blocks.erase(std::remove_if(s.blocks.begin(), s.blocks.end(), [&](Block& b) { return !cut(b.startBar, b.bars); }), s.blocks.end());
    s.sections.erase(std::remove_if(s.sections.begin(), s.sections.end(), [&](SongSection& c) { return !cut(c.startBar, c.bars); }), s.sections.end());
}

void jobCreateMeasures(Sequence& s, int atBar, int count) {
    // new bars take the time signature of the bar they're inserted before
    const int bar = std::max(1, atBar), n = std::clamp(count, 1, 99);
    const uint32_t at = s.barStart(bar), len = uint32_t(n) * s.barLength(bar);
    for (auto& t : s.tracks)
        for (auto& e : t) if (e.tick >= at) e.tick += len;
    for (auto& c : s.meterChanges) if (c.bar > bar) c.bar += n;
    // blocks and sections after move down; one that spans the new bars gets longer
    for (auto& b : s.blocks) { if (b.startBar >= bar) b.startBar += n; else if (b.startBar + b.bars > bar) b.bars += n; }
    for (auto& c : s.sections) { if (c.startBar >= bar) c.startBar += n; else if (c.startBar + c.bars > bar) c.bars += n; }
    s.barsMin = std::max(s.barsMin, bar - 1) + n;
    s.barsMin = std::max(s.barsMin, s.lengthBars());
}

void copyBars(Sequence& s, int from, int count, int to) {
    if (count <= 0) return;
    const int end = from + count;
    std::vector<Block> add;
    for (const auto& b : s.blocks) {
        const int bs = std::max(b.startBar, from), be = std::min(b.startBar + b.bars, end);
        if (be > bs) add.push_back({b.clip, to + (bs - from), be - bs});
    }
    // what's already at the destination makes room
    const int toEnd = to + count;
    std::vector<Block> keep;
    for (const auto& b : s.blocks) {
        const int bs = b.startBar, be = b.startBar + b.bars;
        if (be <= to || bs >= toEnd) { keep.push_back(b); continue; }
        if (bs < to) keep.push_back({b.clip, bs, to - bs});
        if (be > toEnd) keep.push_back({b.clip, toEnd, be - toEnd});
    }
    keep.insert(keep.end(), add.begin(), add.end());
    s.blocks = keep;
    for (auto& t : s.tracks) { const auto src = t; jobCopyMeasures(src, t, s, BarRange{from, end - 1}, to, 1); }
}

void sectionDuplicate(Sequence& s, int i) {
    if (i < 0 || i >= int(s.sections.size())) return;
    const SongSection c = s.sections[size_t(i)];
    const int end = c.startBar + c.bars;
    jobCreateMeasures(s, end, c.bars);
    copyBars(s, c.startBar, c.bars, end);
    s.sections.insert(s.sections.begin() + i + 1, SongSection{c.name, end, c.bars});
    std::stable_sort(s.sections.begin(), s.sections.end(), [](const SongSection& a, const SongSection& b) { return a.startBar < b.startBar; });
}

void sectionDelete(Sequence& s, int i) {
    if (i < 0 || i >= int(s.sections.size())) return;
    const SongSection c = s.sections[size_t(i)];
    jobDeleteMeasures(s, BarRange{c.startBar, c.startBar + c.bars - 1});
}

bool sectionMove(Sequence& s, int i, int dir) {
    std::stable_sort(s.sections.begin(), s.sections.end(), [](const SongSection& a, const SongSection& b) { return a.startBar < b.startBar; });
    const int j = i + (dir < 0 ? -1 : 1);
    if (i < 0 || j < 0 || i >= int(s.sections.size()) || j >= int(s.sections.size())) return false;
    const int first = std::min(i, j);
    const SongSection a = s.sections[size_t(first)], b = s.sections[size_t(first + 1)];
    if (a.startBar + a.bars != b.startBar) return false;            // only sections side by side swap
    // b's bars copied in front of a, then the old b taken out: b, a
    jobCreateMeasures(s, a.startBar, b.bars);
    const int bNow = b.startBar + b.bars;                           // where b went when the bars went in
    copyBars(s, bNow, b.bars, a.startBar);
    std::string bName = b.name;
    s.sections.push_back({bName, a.startBar, b.bars});
    jobDeleteMeasures(s, BarRange{bNow, bNow + b.bars - 1});
    std::stable_sort(s.sections.begin(), s.sections.end(), [](const SongSection& x, const SongSection& y) { return x.startBar < y.startBar; });
    return true;
}

Pattern* Sequence::patternAt(int id) {
    if (id >= 1 && id <= 99) return &patterns[size_t(id - 1)];
    if (id >= 1000 && id - 1000 < int(clips.size())) return &clips[size_t(id - 1000)].pattern;
    return nullptr;
}
const Pattern* Sequence::patternAt(int id) const { return const_cast<Sequence*>(this)->patternAt(id); }

void clearBlocks(Sequence& s, int part, int fromBar, int toBar) {
    std::vector<Block> keep;
    for (const auto& b : s.blocks) {
        const bool mine = b.clip >= 0 && b.clip < int(s.clips.size()) && s.clips[size_t(b.clip)].part == part;
        const int be = b.startBar + b.bars;
        if (!mine || be <= fromBar || b.startBar >= toBar) { keep.push_back(b); continue; }
        if (b.startBar < fromBar) keep.push_back({b.clip, b.startBar, fromBar - b.startBar});
        if (be > toBar) keep.push_back({b.clip, toBar, be - toBar});
    }
    s.blocks = keep;
}

int tapeToBlocks(Sequence& s, int track, const std::string& name, int windowBars) {
    auto meterAt = [&](int bar, int& b, int& u) { s.meterAt(bar, b, u); };
    if (track < 0 || track >= Sequence::kTracks || s.tracks[size_t(track)].empty()) return 0;
    windowBars = std::clamp(windowBars, 1, 32);
    auto ev = std::move(s.tracks[size_t(track)]);
    s.tracks[size_t(track)].clear();
    const int part = s.channel[size_t(track)] & 15;
    uint32_t last = 0;
    for (const auto& e : ev) last = std::max(last, e.tick);
    const int lastBar = s.barAt(last);
    // the bars cut into windows; a window that's the same as an earlier one plays that one's clip
    auto same = [](const TrackEvent& a, const TrackEvent& b) {
        return a.tick == b.tick && a.kind == b.kind && a.a == b.a && a.b == b.b && a.gate == b.gate && a.chance == b.chance
               && a.ratchet == b.ratchet && a.cond == b.cond && a.condA == b.condA && a.condB == b.condB;
    };
    std::vector<int> mine;                       // clips this made
    int made = 0;
    char letter = 'A';
    for (int bar = 1, bars = 1; bar <= lastBar; bar += bars) {
        // a window is up to windowBars bars, all in one time signature (a clip has one)
        int b0, u0, b1, u1;
        meterAt(bar, b0, u0);
        bars = 1;
        while (bars < windowBars && bar + bars <= lastBar) { meterAt(bar + bars, b1, u1); if (b1 != b0 || u1 != u0) break; ++bars; }
        const uint32_t from = s.barStart(bar), to = s.barStart(bar + bars);
        std::vector<TrackEvent> w;
        for (const auto& e : ev) if (e.tick >= from && e.tick < to) { TrackEvent x = e; x.tick -= from; w.push_back(x); }
        if (w.empty()) continue;
        int clip = -1;
        for (int c : mine) {
            const auto& p = s.clips[size_t(c)].pattern;
            if (p.bars != bars || p.events.size() != w.size()) continue;
            bool eq = true;
            for (size_t i = 0; i < w.size() && eq; ++i) eq = same(p.events[i], w[i]);
            if (eq) { clip = c; break; }
        }
        if (clip < 0) {
            Clip c; c.part = part;
            c.pattern.bars = bars;
            s.meterAt(bar, c.pattern.beatsPerBar, c.pattern.beatUnit);
            c.pattern.events = w;
            c.pattern.name = (name + " " + letter).substr(0, 24);
            letter = letter == 'Z' ? 'a' : char(letter + 1);
            s.clips.push_back(c);
            clip = int(s.clips.size()) - 1;
            mine.push_back(clip);
        }
        if (!s.blocks.empty() && s.blocks.back().clip == clip && s.blocks.back().startBar + s.blocks.back().bars == bar)
            s.blocks.back().bars += bars;                   // the same again straight after: one longer block
        else { s.blocks.push_back({clip, bar, bars}); ++made; }
    }
    return made;
}

int tracksToBlocks(Sequence& s) {
    int made = 0;
    for (int t = 0; t < Sequence::kTracks; ++t) made += tapeToBlocks(s, t, "Track " + std::to_string(t + 1), 4);
    made += chainToBlocks(s);
    return made;
}

int chainToBlocks(Sequence& s) {
    if (s.chain.empty()) return 0;
    // the chain walked as the player walks it: pattern numbers in order, each at its bar
    std::vector<int> order;
    {
        std::vector<size_t> starts;
        std::vector<int> count(s.chain.size(), 0);
        size_t i = 0;
        int guard = 0;
        while (i < s.chain.size() && guard++ < 20000) {
            const auto& c = s.chain[i];
            if (c.kind == ChainStep::Play) { order.push_back(c.value); ++i; }
            else if (c.kind == ChainStep::RepeatBegin) { starts.push_back(i + 1); ++i; }
            else {
                const size_t back = starts.empty() ? 0 : starts.back();
                if (++count[i] < std::max(2, c.value)) i = back;
                else { count[i] = 0; if (!starts.empty()) starts.pop_back(); ++i; }
            }
        }
    }
    const int part = s.channel[15] & 15;
    std::map<int, int> clipOf;
    int bar = 1, made = 0;
    for (int pn : order) {
        if (pn < 1 || pn > 99) continue;
        const Pattern& p = s.patterns[size_t(pn - 1)];
        if (p.bars <= 0) continue;
        if (!clipOf.count(pn)) {
            Clip c; c.part = part; c.pattern = p;
            if (c.pattern.name.empty()) c.pattern.name = "Pattern " + std::to_string(pn);
            s.clips.push_back(c);
            clipOf[pn] = int(s.clips.size()) - 1;
        }
        const int clip = clipOf[pn];
        if (!s.blocks.empty() && s.blocks.back().clip == clip && s.blocks.back().startBar + s.blocks.back().bars == bar)
            s.blocks.back().bars += p.bars;                       // the same pattern again: one longer block
        else { s.blocks.push_back({clip, bar, p.bars}); ++made; }
        bar += p.bars;
    }
    s.chain.clear();
    return made;
}

void jobMixTrack(const std::vector<TrackEvent>& src, std::vector<TrackEvent>& dst, const Sequence& s, BarRange r) {
    const Span sp = spanOf(s, r);
    std::vector<TrackEvent> add;
    for (const auto& e : src) if (in(e, sp)) add.push_back(e);
    dst.insert(dst.end(), add.begin(), add.end());
    sortEvents(dst);
}

void jobEraseTrack(std::vector<TrackEvent>& t) { t.clear(); }

void jobClearSong(Sequence& s) {
    for (auto& t : s.tracks) t.clear();
    s.chain.clear();
    s.barsMin = 0;
}

void jobCopyPattern(Sequence& s, int from, int to) {
    if (from < 1 || from > 99 || to < 1 || to > 99 || from == to) return;
    s.patterns[size_t(to - 1)] = s.patterns[size_t(from - 1)];
}

void jobGetPattern(Sequence& s, int track, BarRange r, int pattern) {
    if (track < 1 || track > Sequence::kTracks || pattern < 1 || pattern > 99) return;
    const int from = std::max(1, r.from), to = std::clamp(r.to, from, from + 31);   // patterns are 1-32 bars
    const Span sp = spanOf(s, {from, to});
    Pattern p;
    p.bars = to - from + 1;
    p.beatsPerBar = s.beatsPerBar; p.beatUnit = s.beatUnit;
    for (const auto& e : s.tracks[size_t(track - 1)])
        if (in(e, sp)) { TrackEvent x = e; x.tick -= sp.start; p.events.push_back(x); }
    s.patterns[size_t(pattern - 1)] = p;
}

void jobPutPattern(Sequence& s, int pattern, int track, int atBar) {
    if (track < 1 || track > Sequence::kTracks || pattern < 1 || pattern > 99) return;
    const Pattern& p = s.patterns[size_t(pattern - 1)];
    if (p.empty()) return;
    const uint32_t at = s.barStart(std::max(1, atBar)), len = uint32_t(p.bars) * Sequence::ticksPerBar(p.beatsPerBar, p.beatUnit);
    auto& t = s.tracks[size_t(track - 1)];
    const Span ds{at, at + len};
    t.erase(std::remove_if(t.begin(), t.end(), [&](const TrackEvent& e) { return in(e, ds); }), t.end());
    for (auto x : p.events) if (x.tick < len) { x.tick += at; t.push_back(x); }
    sortEvents(t);
}

void mergeTake(std::vector<TrackEvent>& track, std::vector<TrackEvent> take, uint32_t from, uint32_t to, bool replace, uint32_t q) {
    if (q > 0)
        for (auto& e : take)
            if (e.kind == TrackEvent::Note) e.tick = uint32_t(std::lround(double(e.tick) / q)) * q;
    const Span sp{from, to};
    if (replace) track.erase(std::remove_if(track.begin(), track.end(), [&](const TrackEvent& e) { return in(e, sp); }), track.end());
    for (const auto& e : take) if (in(e, sp)) track.push_back(e);
    sortEvents(track);
}

// ---------------------------------------------------------------- Euclidean lanes
std::vector<bool> euclid(int steps, int pulses, int rotation) {
    steps = std::clamp(steps, 1, 64);
    pulses = std::clamp(pulses, 0, steps);
    std::vector<bool> base((size_t(steps))), out((size_t(steps)));
    // Bresenham form of Bjorklund: hit where the running remainder wraps (E(3,8) = x..x..x.)
    for (int i = 0; i < steps; ++i) base[size_t(i)] = pulses > 0 && (i * pulses) % steps < pulses;
    const int rot = ((rotation % steps) + steps) % steps;
    for (int i = 0; i < steps; ++i) out[size_t(i)] = base[size_t((i + steps - rot) % steps)];   // rotation moves hits later
    return out;
}

std::vector<TrackEvent> printLanes(const std::vector<EuclidLane>& lanes, uint32_t ticksPerBar, int bars, int onlyChannel) {
    std::vector<TrackEvent> out;
    const uint32_t total = ticksPerBar * uint32_t(std::max(0, bars));
    for (const auto& l : lanes) {
        if (!l.on || (onlyChannel >= 0 && l.channel != onlyChannel)) continue;
        const uint32_t step = quantizeTicks(std::clamp(l.division, 1, 48));
        const auto hits = euclid(l.steps, l.pulses, l.rotation);
        const uint32_t gate = std::max<uint32_t>(1, step * uint32_t(std::clamp(l.gatePercent, 1, 100)) / 100);
        for (uint32_t i = 0; i * step < total; ++i) {
            const size_t k = i % hits.size();
            if (!hits[k]) continue;
            bool first = true;                                  // the first hit of each cycle takes the accent
            for (size_t j = 0; j < k; ++j) if (hits[j]) { first = false; break; }
            TrackEvent e;
            e.tick = i * step; e.kind = TrackEvent::Note; e.a = uint8_t(std::clamp(l.note, 0, 127));
            e.b = uint8_t(std::clamp(l.velocity + (first ? l.accent : 0), 1, 127)); e.gate = gate;
            out.push_back(e);
        }
    }
    sortEvents(out);
    return out;
}

// ---------------------------------------------------------------- standard MIDI file
namespace {
void vlq(std::vector<uint8_t>& o, uint32_t v) {
    uint8_t buf[5]; int n = 0;
    buf[n++] = uint8_t(v & 0x7F);
    while ((v >>= 7) > 0) buf[n++] = uint8_t(0x80 | (v & 0x7F));
    while (n > 0) o.push_back(buf[--n]);
}
void be32(std::vector<uint8_t>& o, uint32_t v) { for (int s = 24; s >= 0; s -= 8) o.push_back(uint8_t(v >> s)); }
void be16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }
struct Raw { uint32_t tick; int order; std::vector<uint8_t> bytes; };
void chunk(std::vector<uint8_t>& out, std::vector<Raw> ev, const std::string& name) {
    std::stable_sort(ev.begin(), ev.end(), [](const Raw& a, const Raw& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
    std::vector<uint8_t> d;
    if (!name.empty()) { d.push_back(0); d.push_back(0xFF); d.push_back(0x03); vlq(d, uint32_t(name.size())); d.insert(d.end(), name.begin(), name.end()); }
    uint32_t last = 0;
    for (auto& e : ev) { vlq(d, e.tick - last); last = e.tick; d.insert(d.end(), e.bytes.begin(), e.bytes.end()); }
    d.push_back(0); d.push_back(0xFF); d.push_back(0x2F); d.push_back(0);
    out.insert(out.end(), {'M', 'T', 'r', 'k'});
    be32(out, uint32_t(d.size()));
    out.insert(out.end(), d.begin(), d.end());
}
void addEvents(std::vector<Raw>& out, std::vector<Raw>& tempoOut, const std::vector<TrackEvent>& t, int ch, int baseTempo) {
    const uint8_t c = uint8_t(ch & 15);
    for (const auto& e : t) {
        switch (e.kind) {
            case TrackEvent::Note:
                out.push_back({e.tick, 1, {uint8_t(0x90 | c), e.a, e.b}});
                out.push_back({e.tick + std::max<uint32_t>(1, e.gate), 0, {uint8_t(0x80 | c), e.a, 0}});   // offs first at a tick
                break;
            case TrackEvent::Control: out.push_back({e.tick, 1, {uint8_t(0xB0 | c), e.a, e.b}}); break;
            case TrackEvent::Bend: out.push_back({e.tick, 1, {uint8_t(0xE0 | c), e.a, e.b}}); break;
            case TrackEvent::Aftertouch: out.push_back({e.tick, 1, {uint8_t(0xD0 | c), e.a}}); break;
            case TrackEvent::Tempo: {
                const double bpm = baseTempo * std::clamp(int(e.a) * 2, 10, 200) / 100.0;
                const uint32_t us = uint32_t(60000000.0 / std::max(1.0, bpm));
                tempoOut.push_back({e.tick, 0, {0xFF, 0x51, 0x03, uint8_t(us >> 16), uint8_t(us >> 8), uint8_t(us)}});
                break;
            }
        }
    }
}
}

std::vector<uint8_t> toMidiFile(const Sequence& s) {
    std::vector<uint8_t> out = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1};
    be16(out, uint16_t(1 + Sequence::kTracks + 1));
    be16(out, uint16_t(Sequence::ppq));
    std::vector<Raw> tempoTrack;
    const uint32_t us = uint32_t(60000000 / std::clamp(s.tempo, 30, 250));
    tempoTrack.push_back({0, 0, {0xFF, 0x51, 0x03, uint8_t(us >> 16), uint8_t(us >> 8), uint8_t(us)}});
    int dd = 0; while ((1 << dd) < s.beatUnit) ++dd;
    {
        int b0, u0; s.meterAt(1, b0, u0);
        auto sig = [&](uint32_t tick, int beats, int unit) {
            int d = 0; while ((1 << d) < unit) ++d;
            tempoTrack.push_back({tick, 0, {0xFF, 0x58, 0x04, uint8_t(beats), uint8_t(d), 24, 8}});
        };
        (void) dd;
        sig(0, b0, u0);
        for (const auto& c : s.meterChanges) if (c.bar > 1) sig(s.barStart(c.bar), c.beats, c.unit);
    }
    std::vector<std::vector<Raw>> tracks(Sequence::kTracks + 1);
    auto ratcheted = [](const std::vector<TrackEvent>& t) {
        std::vector<TrackEvent> o;
        for (const auto& e : t) {
            if (e.kind != TrackEvent::Note || e.ratchet <= 1) { o.push_back(e); continue; }
            for (auto [at, g] : ratchetHits(e)) { TrackEvent x = e; x.tick = at; x.gate = g; x.ratchet = 1; o.push_back(x); }
        }
        std::stable_sort(o.begin(), o.end(), [](const TrackEvent& x, const TrackEvent& y) { return x.tick < y.tick; });
        return o;
    };
    for (int t = 0; t < Sequence::kTracks; ++t) addEvents(tracks[size_t(t)], tempoTrack, ratcheted(s.tracks[size_t(t)]), s.channel[size_t(t)], s.tempo);
    addEvents(tracks[size_t(Sequence::kTracks)], tempoTrack, ratcheted(s.expandChain()), s.channel[15], s.tempo);
    chunk(out, tempoTrack, s.name.empty() ? "Evenkeel" : s.name);
    for (int t = 0; t <= Sequence::kTracks; ++t)
        chunk(out, tracks[size_t(t)], t < Sequence::kTracks ? "Track " + std::to_string(t + 1) : std::string("Pattern track"));
    return out;
}

// ---------------------------------------------------------------- session storage
namespace {
void put32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i))); }
void putEvents(std::vector<uint8_t>& o, const std::vector<TrackEvent>& t) {
    put32(o, uint32_t(t.size()));
    for (const auto& e : t) { put32(o, e.tick); o.push_back(e.kind); o.push_back(e.a); o.push_back(e.b); put32(o, e.gate); }
}
struct Reader {
    const std::vector<uint8_t>& b; size_t p = 0; bool ok = true;
    uint32_t u32() { if (p + 4 > b.size()) { ok = false; return 0; } uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= uint32_t(b[p++]) << (8 * i); return v; }
    uint8_t u8() { if (p >= b.size()) { ok = false; return 0; } return b[p++]; }
    bool events(std::vector<TrackEvent>& t) {
        const uint32_t n = u32();
        if (!ok || n > 4000000 || p + size_t(n) * 11 > b.size()) { ok = false; return false; }
        t.resize(n);
        for (auto& e : t) { e.tick = u32(); e.kind = TrackEvent::Kind(std::min<uint8_t>(u8(), 4)); e.a = u8(); e.b = u8(); e.gate = u32(); }
        return ok;
    }
};
}

std::vector<uint8_t> serialize(const Sequence& s) {
    // version 1, or 2 when notes have a chance or ratchets (a list after the chain: which notes, what values)
    bool extras = false;
    auto hasExtras = [](const std::vector<TrackEvent>& t) { for (const auto& e : t) if (e.chance != 100 || e.ratchet != 1) return true; return false; };
    for (const auto& t : s.tracks) extras = extras || hasExtras(t);
    for (const auto& p : s.patterns) extras = extras || hasExtras(p.events);
    bool names = false;
    for (const auto& p : s.patterns) names = names || !p.name.empty();
    // version 3 adds the patterns' names after the note list (written, possibly empty, whenever there are names)
    // version 4 adds the time signature changes at the end (and always writes the note list and names before them)
    // version 5 adds, last, the notes' play conditions and parameter locks
    auto hasDetails = [](const std::vector<TrackEvent>& t) { for (const auto& e : t) if (e.cond != TrackEvent::Always || anyLocks(e.locks)) return true; return false; };
    bool details = false;
    for (const auto& t : s.tracks) details = details || hasDetails(t);
    for (const auto& p : s.patterns) details = details || hasDetails(p.events);
    bool human = false;                                  // version 8 adds the patterns' humanize settings
    for (const auto& p : s.patterns) human = human || p.humanize.any() || p.humanize.seed != 1;
    const bool automated = !s.automation.empty() || human;
    const bool arranged = !s.clips.empty() || !s.blocks.empty() || !s.sections.empty() || automated;
    details = details || arranged;
    const bool meters = !s.meterChanges.empty() || details;
    if (meters) extras = names = true;
    std::vector<uint8_t> o = {'E', 'V', 'K', 'S', uint8_t(human ? 8 : automated ? 7 : arranged ? 6 : details ? 5 : meters ? 4 : names ? 3 : extras ? 2 : 1)};
    put32(o, uint32_t(s.name.size())); o.insert(o.end(), s.name.begin(), s.name.end());
    put32(o, uint32_t(s.tempo)); o.push_back(uint8_t(s.beatsPerBar)); o.push_back(uint8_t(s.beatUnit));
    for (int c : s.channel) o.push_back(uint8_t(c));
    put32(o, uint32_t(s.barsMin));
    for (const auto& t : s.tracks) putEvents(o, t);
    for (const auto& p : s.patterns) { o.push_back(uint8_t(p.bars)); o.push_back(uint8_t(p.beatsPerBar)); o.push_back(uint8_t(p.beatUnit)); putEvents(o, p.events); }
    put32(o, uint32_t(s.chain.size()));
    for (const auto& c : s.chain) { o.push_back(c.kind); o.push_back(uint8_t(c.value)); }
    if (extras || names) {
        auto putExtras = [&](const std::vector<TrackEvent>& t) {
            std::vector<uint32_t> idx;
            for (uint32_t i = 0; i < t.size(); ++i) if (t[i].chance != 100 || t[i].ratchet != 1) idx.push_back(i);
            put32(o, uint32_t(idx.size()));
            for (uint32_t i : idx) { put32(o, i); o.push_back(t[i].chance); o.push_back(t[i].ratchet); }
        };
        for (const auto& t : s.tracks) putExtras(t);
        for (const auto& p : s.patterns) putExtras(p.events);
    }
    if (names)
        for (const auto& p : s.patterns) {
            const std::string n = p.name.substr(0, 24);
            o.push_back(uint8_t(n.size()));
            o.insert(o.end(), n.begin(), n.end());
        }
    if (meters) {
        put32(o, uint32_t(s.meterChanges.size()));
        for (const auto& c : s.meterChanges) { put32(o, uint32_t(c.bar)); o.push_back(uint8_t(c.beats)); o.push_back(uint8_t(c.unit)); }
    }
    if (details) {
        auto putDetails = [&](const std::vector<TrackEvent>& t) {
            std::vector<uint32_t> idx;
            for (uint32_t i = 0; i < t.size(); ++i) if (t[i].cond != TrackEvent::Always || anyLocks(t[i].locks)) idx.push_back(i);
            put32(o, uint32_t(idx.size()));
            for (uint32_t i : idx) {
                const auto& e = t[i];
                put32(o, i); o.push_back(e.cond); o.push_back(e.condA); o.push_back(e.condB);
                o.push_back(uint8_t(kNoteLocks));
                for (const auto& l : e.locks) { o.push_back(l.dest); o.push_back(uint8_t(l.amount)); }
            }
        };
        for (const auto& t : s.tracks) putDetails(t);
        for (const auto& p : s.patterns) putDetails(p.events);
    }
    if (arranged) {
        // version 6: the clips (each written as a small song whose first pattern it is), the blocks, the sections
        put32(o, uint32_t(s.clips.size()));
        for (const auto& c : s.clips) {
            Sequence one;
            one.patterns[0] = c.pattern;
            const auto b = serialize(one);
            o.push_back(uint8_t(c.part & 15));
            put32(o, uint32_t(b.size()));
            o.insert(o.end(), b.begin(), b.end());
        }
        put32(o, uint32_t(s.blocks.size()));
        for (const auto& b : s.blocks) { put32(o, uint32_t(b.clip)); put32(o, uint32_t(b.startBar)); put32(o, uint32_t(b.bars)); }
        put32(o, uint32_t(s.sections.size()));
        for (const auto& c : s.sections) {
            const std::string n = c.name.substr(0, 24);
            o.push_back(uint8_t(n.size())); o.insert(o.end(), n.begin(), n.end());
            put32(o, uint32_t(c.startBar)); put32(o, uint32_t(c.bars));
        }
    }
    if (automated) {
        // version 7: the automation lanes (target, then each point's clock and value in 1/65535ths)
        put32(o, uint32_t(s.automation.size()));
        for (const auto& l : s.automation) {
            const std::string t = l.target.substr(0, 64);
            o.push_back(uint8_t(t.size())); o.insert(o.end(), t.begin(), t.end());
            put32(o, uint32_t(l.points.size()));
            for (const auto& p : l.points) { put32(o, p.tick); put32(o, uint32_t(std::lround(std::clamp(p.value, 0.f, 1.f) * 65535.0))); }
        }
    }
    if (human) {
        uint32_t n = 0;
        for (const auto& p : s.patterns) n += p.humanize.any() || p.humanize.seed != 1;
        put32(o, n);
        for (size_t i = 0; i < s.patterns.size(); ++i) {
            const auto& h = s.patterns[i].humanize;
            if (!h.any() && h.seed == 1) continue;
            o.push_back(uint8_t(i)); o.push_back(h.timing); o.push_back(h.velocity); o.push_back(h.length);
            o.push_back(uint8_t(h.feel)); o.push_back(uint8_t(h.seed >> 8)); o.push_back(uint8_t(h.seed & 0xFF));
        }
    }
    return o;
}

bool deserialize(const std::vector<uint8_t>& b, Sequence& s) {
    if (b.size() < 5 || std::memcmp(b.data(), "EVKS", 4) != 0 || (b[4] < 1 || b[4] > 8)) return false;
    Sequence n;
    Reader r{b, 5};
    const uint32_t nameLen = r.u32();
    if (!r.ok || r.p + nameLen > b.size()) return false;
    n.name.assign(b.begin() + long(r.p), b.begin() + long(r.p + nameLen)); r.p += nameLen;
    n.tempo = std::clamp(int(r.u32()), 30, 250);
    n.beatsPerBar = std::clamp(int(r.u8()), 1, 32); n.beatUnit = std::clamp(int(r.u8()), 1, 16);
    for (auto& c : n.channel) c = r.u8() & 15;
    n.barsMin = int(std::min<uint32_t>(r.u32(), 999));
    for (auto& t : n.tracks) if (!r.events(t)) return false;
    for (auto& p : n.patterns) {
        p.bars = std::min<int>(r.u8(), 32); p.beatsPerBar = std::clamp(int(r.u8()), 1, 32); p.beatUnit = std::clamp(int(r.u8()), 1, 16);
        if (!r.events(p.events)) return false;
    }
    const uint32_t nc = r.u32();
    if (!r.ok || nc > 999 * 4) return false;
    for (uint32_t i = 0; i < nc; ++i) { ChainStep c; c.kind = ChainStep::Kind(std::min<uint8_t>(r.u8(), 2)); c.value = r.u8(); n.chain.push_back(c); }
    if (b[4] >= 2) {
        auto getExtras = [&](std::vector<TrackEvent>& t) {
            const uint32_t k = r.u32();
            if (!r.ok || k > t.size()) { r.ok = false; return; }
            for (uint32_t j = 0; j < k && r.ok; ++j) {
                const uint32_t i = r.u32(); const uint8_t ch = r.u8(), ra = r.u8();
                if (i < t.size()) { t[i].chance = uint8_t(std::clamp<int>(ch, 1, 100)); t[i].ratchet = uint8_t(std::clamp<int>(ra, 1, 4)); }
            }
        };
        for (auto& t : n.tracks) getExtras(t);
        for (auto& p : n.patterns) getExtras(p.events);
    }
    if (b[4] >= 3)
        for (auto& p : n.patterns) {
            const uint8_t len = r.u8();
            std::string name;
            for (uint8_t i = 0; i < len && r.ok; ++i) name += char(r.u8());
            p.name = name.substr(0, 24);
        }
    if (b[4] >= 4) {
        const uint32_t k = r.u32();
        if (!r.ok || k > 999) return false;
        for (uint32_t i = 0; i < k && r.ok; ++i) { MeterChange c; c.bar = int(r.u32()); c.beats = r.u8(); c.unit = r.u8(); n.meterChanges.push_back(c); }
        n.tidyMeters();
    }
    if (b[4] >= 5) {
        auto getDetails = [&](std::vector<TrackEvent>& t) {
            const uint32_t k = r.u32();
            if (!r.ok || k > t.size()) { r.ok = false; return; }
            for (uint32_t j = 0; j < k && r.ok; ++j) {
                const uint32_t i = r.u32();
                TrackEvent d;
                d.cond = r.u8(); d.condA = r.u8(); d.condB = r.u8();
                const uint8_t nl = r.u8();
                for (uint8_t q = 0; q < nl && r.ok; ++q) {
                    const uint8_t dest = r.u8(); const int8_t amt = int8_t(r.u8());
                    if (q < kNoteLocks) d.locks[q] = {uint8_t(dest < ModSlot::NumDests ? dest : 0), int8_t(std::clamp<int>(amt, -100, 100))};
                }
                if (i < t.size()) {
                    t[i].cond = d.cond < TrackEvent::NumConds ? d.cond : uint8_t(TrackEvent::Always);
                    t[i].condB = uint8_t(std::clamp<int>(d.condB, 2, 8)); t[i].condA = uint8_t(std::clamp<int>(d.condA, 1, t[i].condB));
                    t[i].locks = d.locks;
                }
            }
        };
        for (auto& t : n.tracks) getDetails(t);
        for (auto& p : n.patterns) getDetails(p.events);
    }
    if (b[4] >= 6) {
        const uint32_t nc = r.u32();
        if (!r.ok || nc > 4096) return false;
        for (uint32_t i = 0; i < nc && r.ok; ++i) {
            Clip c;
            c.part = r.u8() & 15;
            const uint32_t len = r.u32();
            if (!r.ok || r.p + len > b.size()) return false;
            Sequence one;
            if (!deserialize(std::vector<uint8_t>(b.begin() + long(r.p), b.begin() + long(r.p + len)), one)) return false;
            r.p += len;
            c.pattern = one.patterns[0];
            n.clips.push_back(c);
        }
        const uint32_t nb = r.u32();
        if (!r.ok || nb > 65536) return false;
        for (uint32_t i = 0; i < nb && r.ok; ++i) {
            Block bl; bl.clip = int(r.u32()); bl.startBar = std::clamp(int(r.u32()), 1, 9999); bl.bars = std::clamp(int(r.u32()), 1, 999);
            if (bl.clip >= 0 && bl.clip < int(n.clips.size())) n.blocks.push_back(bl);
        }
        const uint32_t ns = r.u32();
        if (!r.ok || ns > 999) return false;
        for (uint32_t i = 0; i < ns && r.ok; ++i) {
            SongSection c;
            const uint8_t l = r.u8();
            for (uint8_t k = 0; k < l && r.ok; ++k) c.name += char(r.u8());
            c.startBar = std::clamp(int(r.u32()), 1, 9999); c.bars = std::clamp(int(r.u32()), 1, 999);
            n.sections.push_back(c);
        }
    }
    if (b[4] >= 7) {
        const uint32_t nl = r.u32();
        if (!r.ok || nl > 1024) return false;
        for (uint32_t i = 0; i < nl && r.ok; ++i) {
            AutoLane l;
            const uint8_t len = r.u8();
            for (uint8_t k = 0; k < len && r.ok; ++k) l.target += char(r.u8());
            const uint32_t np = r.u32();
            if (!r.ok || np > 100000) return false;
            for (uint32_t k = 0; k < np && r.ok; ++k) { AutoPoint p; p.tick = r.u32(); p.value = float(r.u32()) / 65535.f; l.points.push_back(p); }
            std::stable_sort(l.points.begin(), l.points.end(), [](const AutoPoint& a, const AutoPoint& c) { return a.tick < c.tick; });
            n.automation.push_back(l);
        }
    }
    if (b[4] >= 8) {
        const uint32_t nh = r.u32();
        if (!r.ok || nh > 99) return false;
        for (uint32_t i = 0; i < nh && r.ok; ++i) {
            const uint8_t at = r.u8();
            Humanize h;
            h.timing = std::min<uint8_t>(100, r.u8()); h.velocity = std::min<uint8_t>(100, r.u8()); h.length = std::min<uint8_t>(100, r.u8());
            h.feel = int8_t(std::clamp<int>(int8_t(r.u8()), -50, 50));
            const uint8_t hi = r.u8(), lo = r.u8();
            h.seed = uint16_t((hi << 8) | lo);
            if (at < 99) n.patterns[at].humanize = h;
        }
    }
    if (!r.ok) return false;
    s = std::move(n);
    return true;
}

} // namespace evk
