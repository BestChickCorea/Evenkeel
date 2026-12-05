// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Clockwork.h"
#include "NoteFx.h"
#include "Sequence.h"
#include <algorithm>
#include <cmath>

namespace evk::clockwork {

const char* engineName(int e) {
    static const char* n[] = { "Rhythm lanes", "Turing machine", "Grids", "Bouncing ball", "Phasing", "Cellular", "Markov melody", "Metamorph" };
    return e >= 0 && e < NumEngines ? n[e] : "?";
}

namespace {

uint64_t mix(uint64_t x) {                      // splitmix64: the same input always gives the same "random" number
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
double rand01(int seed, long index, int salt) {
    return double(mix((uint64_t(uint32_t(seed)) << 40) ^ (uint64_t(uint32_t(salt)) << 32) ^ uint64_t(uint32_t(index))) >> 11) / 9007199254740992.0;
}
double stepTicks(int division) { return double(quantizeTicks(std::clamp(division, 1, 48))); }

// every step k of length `step` (plus `delay` on odd steps) with from <= time < to
template <typename F> void eachStep(double step, double from, double to, int swing, F f) {
    if (step <= 0 || to <= from) return;
    const double d = swingDelay(step, swing);
    for (long k = std::max(0L, long(std::floor((from - d) / step))); ; ++k) {
        const double base = double(k) * step;
        if (base >= to) break;
        const double t = base + ((k & 1) ? d : 0.0);
        if (t >= from && t < to) f(k, t);
    }
}

// ---- Turing machine: a 16-bit register; each step its bit (length - 1) comes back round to bit 0, flipped now and then
struct Machine {
    uint32_t reg;
    const TuringLane& l;
    explicit Machine(const TuringLane& lane) : reg(uint32_t(mix(uint64_t(uint32_t(lane.seed)) * 7919u + 17u)) & 0xFFFFu), l(lane) {
        if (reg == 0) reg = 0xACE1u;
    }
    void advance(long i) {                      // from step i to step i + 1
        const int len = std::clamp(l.length, 2, 16);
        uint32_t top = (reg >> (len - 1)) & 1u;
        const double flip = (100 - std::clamp(l.lock, 0, 100)) / 200.0;    // lock 0: half the time, as random as it gets
        if (flip > 0 && rand01(l.seed, i, 1) < flip) top ^= 1u;
        reg = ((reg << 1) | top) & 0xFFFFu;
    }
    TuringStep now() const {
        TuringStep s;
        const int density = std::clamp(l.density, 0, 100);
        const uint32_t gateBits = reg & 0xFFu;
        s.hit = density > 0 && gateBits >= uint32_t((100 - density) * 256 / 100);
        int steps[12];
        const int n = NoteFx::scaleSteps(l.scale, steps);
        const int degrees = n * std::clamp(l.octaves, 1, 3) + 1;
        const uint32_t pitchBits = uint32_t(mix(reg) & 0xFFu);              // the register scrambled: the same state, the same note
        const int d = int(pitchBits * uint32_t(degrees) / 256u);
        s.note = std::clamp(l.note + 12 * (d / n) + steps[d % n], 0, 127);
        return s;
    }
};

// ---- Grids: nine drum patterns on a 3 x 3 map (x: straight, in between, broken; y: sparse, medium, busy). Each step a
// weight 0-9 per drum (kick, snare, hats); the map is read between them, and a drum plays where its weight clears its
// density. Evenkeel's own patterns, two bars of sixteenths.
struct Node { const char* k; const char* s; const char* h; };
const Node kMap[3][3] = {   // [y][x]
    { { "9000300060003000" "9000300060003000", "0000900000009000" "0000900000009000", "6030603060306030" "6030603060306030" },
      { "9000003090000000" "9000003090004000", "0000000090000000" "0000000090000000", "6000600060006000" "6000600060006000" },
      { "9000000000900000" "0090000000000000", "0000900000000090" "0000900000000000", "7050705070507050" "7050705070507050" } },
    { { "9000900090009000" "9000900090009000", "0000900000009000" "0000900000009000", "3070307030703070" "3070307030703070" },
      { "9000003090002000" "9030003090000000", "0000900300009002" "0000900300009040", "7357735773577357" "7357735773577357" },
      { "9000000090300000" "0090000040000300", "0000900030009000" "0300900000009003", "7373737373737373" "7373737373737373" } },
    { { "9000900090009000" "9000900090009060", "0000900000009030" "0000900300009060", "9595959595959595" "9595959595959595" },
      { "9030903090309030" "9030003090309050", "0030900300309003" "0030900300309066", "9696969696969696" "9696969696969696" },
      { "9030004090300040" "0090300090004030", "0300903003009030" "0300903009309099", "9767976797679767" "9767976797679767" } },
};
float nodeWeight(int yi, int xi, int part, int step) {
    const Node& n = kMap[yi][xi];
    const char* p = part == 0 ? n.k : part == 1 ? n.s : n.h;
    return float(p[step & 31] - '0') / 9.0f;
}

} // namespace

double swingDelay(double step, int swing) { return step * std::clamp(swing, 0, 100) / 300.0; }

const std::vector<Ratio>& ratios() {
    static const std::vector<Ratio> r { { 1, 1, "1:1" }, { 3, 2, "3:2" }, { 2, 3, "2:3" }, { 4, 3, "4:3" }, { 3, 4, "3:4" },
                                        { 5, 4, "5:4" }, { 4, 5, "4:5" }, { 5, 3, "5:3" }, { 7, 4, "7:4" }, { 2, 1, "2:1" }, { 1, 2, "1:2" } };
    return r;
}

TuringStep turingAt(const TuringLane& l, long index) {
    Machine m(l);
    for (long i = 0; i < index; ++i) m.advance(i);
    return m.now();
}

float gridsWeight(const GridsSettings& g, int part, int step) {
    const float x = std::clamp(g.x, 0.0f, 1.0f) * 2.0f, y = std::clamp(g.y, 0.0f, 1.0f) * 2.0f;
    const int x0 = std::min(1, int(x)), y0 = std::min(1, int(y));
    const float fx = x - float(x0), fy = y - float(y0);
    const float a = nodeWeight(y0, x0, part, step) * (1 - fx) + nodeWeight(y0, x0 + 1, part, step) * fx;
    const float b = nodeWeight(y0 + 1, x0, part, step) * (1 - fx) + nodeWeight(y0 + 1, x0 + 1, part, step) * fx;
    return a * (1 - fy) + b * fy;
}

bool gridsHit(const GridsSettings& g, int part, long step, int* velocity) {
    if (part < 0 || part >= kGridParts) return false;
    float w = gridsWeight(g, part, int(step % kGridSteps));
    if (g.chaos > 0) w += float((rand01(g.seed, step, 100 + part) - 0.5) * g.chaos / 100.0 * 0.8);   // up to +-0.4
    const float need = 1.0f - std::clamp(g.density[size_t(part)], 0, 100) / 100.0f;
    const bool hit = g.density[size_t(part)] > 0 && w > 0.04f && w >= need;
    if (velocity) *velocity = std::clamp(g.velocity[size_t(part)] + (w >= 0.85f ? g.accent : 0), 1, 127);
    return hit;
}

static void rawHits(const Settings& s, double from, double to, std::vector<Hit>& out);

// The hits as the sequencers place them, then humanized: worked out a little either side of the stretch (humanize moves
// a hit up to 12 clocks), and kept where they land inside it, so every hit plays exactly once however the song is cut up.
void hits(const Settings& s, double from, double to, std::vector<Hit>& out) {
    if (to <= from) return;
    bool any = false;
    for (const auto& h : s.human) any = any || h.any();
    if (!any) { rawHits(s, from, to, out); return; }
    const size_t first = out.size();
    rawHits(s, std::max(0.0, from - 16.0), to + 16.0, out);
    size_t keep = first;
    for (size_t i = first; i < out.size(); ++i) {
        Hit h = out[i];
        const auto& hu = s.human[size_t(std::clamp(h.engine, 0, NumEngines - 1))];
        if (hu.any()) {
            const double step = h.engine == Euclidean ? stepTicks(s.eu[size_t(h.lane)].division) * std::max(1, s.eu[size_t(h.lane)].ratioDen) / std::max(1, s.eu[size_t(h.lane)].ratioNum)
                              : h.engine == Turing ? stepTicks(s.turing[size_t(h.lane)].division)
                              : h.engine == Grids ? stepTicks(s.grids.division) : std::max(24.0, h.gate * 1.6);
            const uint32_t at = uint32_t(std::llround(h.tick));
            const auto sh = humanizeAt(hu, at, at, 384, h.note, humanizeEvenness(uint32_t(step)));
            h.tick = std::max(0.0, h.tick + std::round(sh.ticks));
            h.velocity = std::clamp(int(std::lround(h.velocity * sh.velocity)), 1, 127);
            h.gate = std::max(1.0, h.gate * sh.gate);
        }
        if (h.tick >= from && h.tick < to) out[keep++] = h;
    }
    out.resize(keep);
}

static void rawHits(const Settings& s, double from, double to, std::vector<Hit>& out) {
    if (to <= from) return;
    auto add = [&](double t, double gate, int note, int vel, int ch, int engine, int lane) {
        Hit h; h.tick = t; h.gate = std::max(1.0, gate); h.note = std::clamp(note, 0, 127); h.velocity = std::clamp(vel, 1, 127);
        h.channel = std::clamp(ch, 0, 15); h.engine = engine; h.lane = lane;
        out.push_back(h);
    };
    for (int n = 0; n < kEuclidLanes; ++n) {
        const auto& l = s.eu[size_t(n)];
        const int steps = std::clamp(l.steps, 1, 64);
        const uint64_t used = steps >= 64 ? ~uint64_t(0) : ((uint64_t(1) << steps) - 1);
        if (!l.on || (l.mask & used) == 0) continue;
        int first = 0;
        while (first < 64 && !(l.mask & (uint64_t(1) << first))) ++first;
        const double step = stepTicks(l.division) * std::max(1, l.ratioDen) / std::max(1, l.ratioNum);
        eachStep(step, from, to, l.swing, [&](long k, double t) {
            const int i = int(k % steps);
            if (l.mask & (uint64_t(1) << i))
                add(t, step * std::clamp(l.gatePercent, 1, 100) / 100.0, l.note, l.velocity + (i == first ? l.accent : 0), l.channel, Euclidean, n);
        });
    }
    for (int n = 0; n < kTuringLanes; ++n) {
        const auto& l = s.turing[size_t(n)];
        if (!l.on) continue;
        const double step = stepTicks(l.division);
        const long k0 = std::max(0L, long(std::ceil(from / step - 1e-9)));
        Machine m(l);
        for (long i = 0; i < k0; ++i) m.advance(i);
        for (long k = k0; double(k) * step < to; ++k) {
            const double t = double(k) * step;
            if (t >= from) {
                const auto st = m.now();
                if (st.hit) add(t, step * std::clamp(l.gatePercent, 1, 100) / 100.0, st.note, l.velocity, l.channel, Turing, n);
            }
            m.advance(k);
        }
    }
    if (s.grids.on) {
        const auto& g = s.grids;
        const double step = stepTicks(g.division);
        eachStep(step, from, to, 0, [&](long k, double t) {
            for (int p = 0; p < kGridParts; ++p) {
                int vel = 100;
                if (gridsHit(g, p, k, &vel)) add(t, step * 0.5, g.note[size_t(p)], vel, g.channel, Grids, p);
            }
        });
    }
    // ---- Bouncing ball: each drop's gaps shrink by `bounce` (or, rising, grow towards the next drop)
    for (int n = 0; n < kBounceLanes; ++n) {
        const auto& l = s.bounce[size_t(n)];
        if (!l.on) continue;
        const double period = kBar * std::clamp(l.everyBars, 1, 8);
        const double decay = std::clamp(l.bounce, 30, 95) / 100.0;
        for (long d = std::max(0L, long(std::floor(from / period))); double(d) * period < to; ++d) {
            const double start = double(d) * period;
            double at = 0, gap = std::max(6, l.first);
            for (int k = 0; k < 64 && gap >= 6.0 && at < period; ++k) {
                const double t = l.rising ? start + period - at - gap : start + at;   // rising: the same bounces backwards, ending on the next drop
                const int b = l.rising ? -1 : k;
                (void) b;
                if (t >= from && t < to && t >= start) {
                    const double faded = 1.0 - std::clamp(l.fade, 0, 100) / 100.0 * (1.0 - std::pow(decay, k));
                    add(t, std::max(3.0, gap * std::clamp(l.gatePercent, 1, 100) / 100.0), l.note, int(std::lround(l.velocity * faded)), l.channel, Bounce, n);
                }
                at += gap;
                gap *= decay;
            }
        }
    }
    // ---- Phasing: voice 1 on the grid, voice 2 the same figure a little faster (or a step further every few bars)
    if (s.phasing.on) {
        const auto& p = s.phasing;
        const auto& figs = phasingFigures();
        const auto& f = figs[size_t(std::clamp(p.figure, 0, int(figs.size()) - 1))].notes;
        const long len = long(f.size());
        const double step = stepTicks(p.division);
        const double gate = step * std::clamp(p.gatePercent, 1, 100) / 100.0;
        eachStep(step, from, to, 0, [&](long k, double t) {
            if (const int v = f[size_t(k % len)]; v >= 0) add(t, gate, p.root + v, p.velocity1, p.channel1, Phasing, 0);
            if (p.stepwise) {
                const long shift = long(std::floor(t / (kBar * std::clamp(p.everyBars, 1, 16))));
                if (const int v = f[size_t((k + shift) % len)]; v >= 0) add(t, gate, p.root + v, p.velocity2, p.channel2, Phasing, 1);
            }
        });
        if (!p.stepwise) {
            const double step2 = step * (1.0 - std::clamp(p.drift, 1, 100) / 1000.0);
            eachStep(step2, from, to, 0, [&](long k, double t) {
                if (const int v = f[size_t(k % len)]; v >= 0) add(t, gate, p.root + v, p.velocity2, p.channel2, Phasing, 1);
            });
        }
    }
    // ---- Cellular: step k is cell (k % width) of generation (k / width)
    for (int n = 0; n < kCellLanes; ++n) {
        const auto& l = s.cell[size_t(n)];
        if (!l.on) continue;
        const int w = std::clamp(l.width, 4, 32);
        const double step = stepTicks(l.division);
        int steps[12];
        const int ns = NoteFx::scaleSteps(l.scale, steps);
        if (l.life) {
            const int rows = std::clamp(l.rows, 3, 16);
            long gridGen = -1; std::vector<uint32_t> grid;
            eachStep(step, from, to, 0, [&](long k, double t) {
                const long g = k / w;
                if (g != gridGen) { gridGen = g; grid = lifeGrid(l, g); }
                const int c = int(k % w);
                const double gate = step * std::clamp(l.gatePercent, 1, 100) / 100.0;
                if (l.scaleNotes) {
                    for (int r = 0; r < rows; ++r) {
                        if (!((grid[size_t(r)] >> c) & 1u)) continue;
                        const int d = rows - 1 - r;                    // the bottom row lowest
                        add(t, gate, l.note + 12 * (d / ns) + steps[d % ns], l.velocity, l.channel, Cellular, n);
                    }
                } else {
                    int alive = 0;
                    for (int r = 0; r < rows; ++r) alive += (grid[size_t(r)] >> c) & 1u;
                    if (alive > 0) add(t, gate, l.note, std::clamp(int(l.velocity * (0.6 + 0.4 * alive / double(rows))), 1, 127), l.channel, Cellular, n);
                }
            });
            continue;
        }
        long rowGen = -1; uint32_t row = 0;
        eachStep(step, from, to, 0, [&](long k, double t) {
            const long g = k / w;
            if (g != rowGen) { rowGen = g; row = cellRow(l, g); }
            const int c = int(k % w);
            if (!((row >> c) & 1u)) return;
            const int note = l.scaleNotes ? l.note + 12 * (c / ns) + steps[c % ns] : l.note;
            add(t, step * std::clamp(l.gatePercent, 1, 100) / 100.0, note, l.velocity, l.channel, Cellular, n);
        });
    }
    // ---- Markov melody: the source's rhythm (or every step), the notes a walk through its which-note-follows odds
    for (int n = 0; n < kMarkovLanes; ++n) {
        const auto& l = s.markov[size_t(n)];
        if (!l.on || l.source == nullptr || l.source->notes.empty() || l.source->length == 0) continue;
        const auto& src = *l.source;
        const double step = stepTicks(l.division);
        const long stepsPer = std::max(1L, long(std::llround(double(src.length) / step)));
        // which steps play (the source's onsets on this lane's grid), and each one's velocity
        uint64_t used[4] = {};
        int vels[256] = {};
        for (const auto& x : src.notes) {
            const long k = std::min(stepsPer - 1, long(std::llround(x.tick / step))) & 255;
            used[k >> 6] |= uint64_t(1) << (k & 63);
            vels[k] = x.velocity;
        }
        auto plays = [&](long k) { if (!l.ownRhythm) return true; const long i = k % stepsPer; return i < 256 && ((used[i >> 6] >> (i & 63)) & 1u) != 0; };
        long perCycle = 0;
        for (long i = 0; i < std::min(stepsPer, 256L); ++i) perCycle += plays(i);
        if (perCycle == 0) continue;
        auto walk = [&](long count) {                   // the note after `count` moves from the source's first
            int note = src.notes.front().note;
            const double e = 1.0 / (0.05 + std::clamp(l.wild, 0, 100) / 100.0);
            for (long i = 0; i < count; ++i) {
                const auto& nx = src.next[size_t(note)];
                const double r = rand01(l.seed, i, 7);
                if (nx.empty()) { note = src.notes[size_t(r * double(src.notes.size())) % src.notes.size()].note; continue; }
                double total = 0;
                for (auto& [to2, c] : nx) total += std::pow(double(c), e);
                double pick = r * total;
                for (auto& [to2, c] : nx) { pick -= std::pow(double(c), e); if (pick <= 0) { note = to2; break; } }
            }
            return note;
        };
        eachStep(step, from, to, 0, [&](long k, double t) {
            if (!plays(k)) return;
            long before = (k / stepsPer) * perCycle;
            for (long i = 0; i < k % stepsPer; ++i) before += plays(i);
            const int vel = l.velocity > 0 ? l.velocity : (l.ownRhythm && (k % stepsPer) < 256 && vels[k % stepsPer] > 0 ? vels[k % stepsPer] : 96);
            add(t, step * std::clamp(l.gatePercent, 1, 100) / 100.0, walk(before) + l.transpose, vel, l.channel, Markov, n);
        });
    }
    // ---- Metamorph: A's notes drop away as the morph goes on (weakest first), B's arrive (strongest first)
    if (s.morph.on && s.morph.a != nullptr && s.morph.b != nullptr) {
        const auto& m = s.morph;
        const uint32_t L = std::max(m.a->length, m.b->length);
        if (L > 0) {
            auto strength = [](uint32_t tick) { const uint32_t i = tick % 384; return i == 0 ? 1.0 : i % 96 == 0 ? 0.75 : i % 48 == 0 ? 0.5 : 0.25; };
            for (long q = std::max(0L, long(std::floor(from / L))); double(q) * L < to; ++q) {
                for (int which = 0; which < 2; ++which) {
                    const ClipData& c = which == 0 ? *m.a : *m.b;
                    if (c.length == 0) continue;
                    for (uint32_t rep = 0; rep * c.length < L; ++rep)           // a shorter clip repeats to fill the longer one
                        for (size_t i = 0; i < c.notes.size(); ++i) {
                            const auto& x = c.notes[i];
                            const uint32_t inLoop = rep * c.length + x.tick;
                            if (inLoop >= L) continue;
                            const double t = double(q) * L + inLoop;
                            if (t < from || t >= to) continue;
                            const double amt = morphAmount(m, t);
                            const double r = 0.6 * strength(inLoop) + 0.4 * rand01(m.seed, long(i), 20 + which);
                            const bool play = which == 0 ? amt < 0.05 + 0.95 * r : amt > 0.95 * (1.0 - r);
                            if (!play) continue;
                            const double vel = x.velocity * (which == 0 ? 1.0 - 0.3 * amt : 0.7 + 0.3 * amt);
                            add(t, x.gate, x.note, int(std::lround(vel)), m.channel, Metamorph, which);
                        }
                }
            }
        }
    }
}

uint32_t cellRow(const CellLane& l, long g) {
    const int w = std::clamp(l.width, 4, 32);
    const uint32_t all = w >= 32 ? 0xFFFFFFFFu : ((1u << w) - 1u);
    if (l.restart > 0) g %= l.restart;
    uint32_t row = l.randomStart ? uint32_t(mix(uint64_t(uint32_t(l.seed)) * 2654435761u + 99)) & all : (1u << (w / 2));
    if (row == 0) row = 1u << (w / 2);
    for (long i = 0; i < g; ++i) {
        uint32_t nextRow = 0;
        for (int c = 0; c < w; ++c) {
            const int left = (row >> ((c + 1) % w)) & 1u, self = (row >> c) & 1u, right = (row >> ((c + w - 1) % w)) & 1u;
            const int idx = (left << 2) | (self << 1) | right;
            if ((l.rule >> idx) & 1) nextRow |= 1u << c;
        }
        row = nextRow & all;
    }
    return row;
}

std::vector<uint32_t> lifeGrid(const CellLane& l, long g) {
    const int w = std::clamp(l.width, 4, 32), rows = std::clamp(l.rows, 3, 16);
    const uint32_t all = w >= 32 ? 0xFFFFFFFFu : ((1u << w) - 1u);
    if (l.restart > 0) g %= l.restart;
    auto start = [&] {
        std::vector<uint32_t> s(size_t(rows), 0);
        if (l.randomStart) {
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < w; ++c)
                    if (rand01(l.seed, r * 32 + c, 11) < 0.35) s[size_t(r)] |= 1u << c;
        } else {                                        // a glider, gliding down and across forever on the wrapped grid
            s[0] = 1u << 1; s[1] = 1u << 2; s[2] = (1u << 0) | (1u << 1) | (1u << 2);
        }
        return s;
    };
    // the generations are worked out in order, so the last one asked for is kept (per thread, per lane's settings)
    struct Cache { int w = 0, rows = 0, seed = 0, restart = 0; bool random = false; long gen = -1; std::vector<uint32_t> grid; };
    thread_local Cache cache[4];
    Cache* c = nullptr;
    for (auto& x : cache)
        if (x.w == w && x.rows == rows && x.seed == l.seed && x.random == l.randomStart && x.restart == l.restart && x.gen >= 0 && x.gen <= g) { c = &x; break; }
    if (c == nullptr) {
        thread_local int next = 0;
        c = &cache[(next++) & 3];
        *c = Cache{w, rows, l.seed, l.restart, l.randomStart, 0, start()};
    }
    auto& grid = c->grid;
    for (; c->gen < g; ++c->gen) {
        std::vector<uint32_t> nx(size_t(rows), 0);
        for (int r = 0; r < rows; ++r)
            for (int x = 0; x < w; ++x) {
                int nb = 0;
                for (int dr = -1; dr <= 1; ++dr)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dr == 0 && dx == 0) continue;
                        nb += (grid[size_t((r + dr + rows) % rows)] >> ((x + dx + w) % w)) & 1u;
                    }
                const bool alive = (grid[size_t(r)] >> x) & 1u;
                if (nb == 3 || (alive && nb == 2)) nx[size_t(r)] |= 1u << x;
            }
        bool any = false;
        for (auto& v : nx) { v &= all; any = any || v != 0; }
        grid = any ? nx : start();                      // died out: from the start again
    }
    return grid;
}

const std::vector<Figure>& phasingFigures() {
    static const std::vector<Figure> f {
        { "Twelve, bright", { 0, 4, 7, 11, 12, 7, 4, 11, 7, 12, 4, 7 } },
        { "Pentatonic ten", { 0, 3, 5, 7, 10, 12, 10, 7, 5, 3 } },
        { "Minor sixteen", { 0, 3, 7, 10, 12, 10, 7, 3, 0, 5, 8, 12, 8, 5, 3, 2 } },
        { "Pulse eight", { 0, -1, 7, -1, 12, -1, 7, 5 } },
        { "Claps (one note, twelve steps)", { 0, 0, -1, 0, -1, 0, 0, -1, 0, -1, 0, -1 } },
        { "Two notes, nine steps", { 0, 7, -1, 0, -1, 7, 0, -1, -1 } },
    };
    return f;
}

double morphAmount(const MetamorphSettings& m, double tick) {
    if (m.mode == 2) return std::clamp(double(m.amount), 0.0, 1.0);
    const double phase = tick / (kBar * std::clamp(m.bars, 1, 64));
    if (m.mode == 1) return std::min(1.0, phase);
    const double f = phase - 2.0 * std::floor(phase / 2.0);     // there and back: 0 -> 1 -> 0 every 2 x bars
    return f <= 1.0 ? f : 2.0 - f;
}

ClipData ClipData::from(const Pattern& p) {
    ClipData d;
    d.length = uint32_t(std::max(0, p.bars)) * Sequence::ticksPerBar(p.beatsPerBar, p.beatUnit);
    for (const auto& e : p.events)
        if (e.kind == TrackEvent::Note && e.tick < d.length) d.notes.push_back({ e.tick, e.a, e.b, std::max<uint32_t>(1, e.gate) });
    std::stable_sort(d.notes.begin(), d.notes.end(), [](const ClipNote& a, const ClipNote& b) { return a.tick < b.tick; });
    // which note follows which (the highest of a chord stands for it), round the loop
    std::vector<uint8_t> line;
    for (size_t i = 0; i < d.notes.size(); ++i) {
        if (i + 1 < d.notes.size() && d.notes[i + 1].tick == d.notes[i].tick) continue;
        line.push_back(d.notes[i].note);
    }
    for (size_t i = 0; i < line.size() && line.size() > 1; ++i) {
        auto& v = d.next[line[i]];
        const uint8_t to = line[(i + 1) % line.size()];
        auto it = std::find_if(v.begin(), v.end(), [&](const auto& x) { return x.first == to; });
        if (it != v.end()) ++it->second; else v.push_back({ to, 1 });
    }
    return d;
}

} // namespace evk::clockwork
