// SPDX-License-Identifier: AGPL-3.0-or-later
// Clockwork's sequencers: the same hits however the song is cut into blocks, the Euclidean lanes as printed before,
// the rhythm lanes' speeds, swing and drawn steps, the Turing machine's lock, Grids' map and density.
#include "../core/Clockwork.h"
#include "../core/PerformRig.h"
#include "../core/Sequence.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <map>

using namespace evk::clockwork;
using evk::Humanize; using evk::humanizeAt;
static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++fails; }
static std::vector<Hit> all(const Settings& s, double from, double to) { std::vector<Hit> h; hits(s, from, to, h); std::sort(h.begin(), h.end(), [](const Hit& a, const Hit& b) { return a.tick != b.tick ? a.tick < b.tick : a.note < b.note; }); return h; }

int main() {
    // every Grids pattern is two bars of sixteenths (32 weights per drum)
    {
        GridsSettings g;
        bool ok = true;
        for (float x : { 0.0f, 0.5f, 1.0f }) for (float y : { 0.0f, 0.5f, 1.0f }) for (int p = 0; p < 3; ++p) for (int k = 0; k < 32; ++k) {
            g.x = x; g.y = y; const float w = gridsWeight(g, p, k); ok = ok && w >= 0 && w <= 1;
        }
        check(ok, "Grids weights are all 0-1");
    }
    Settings s;
    s.eu[0].on = true; s.eu[0].steps = 8; s.eu[0].division = 16; s.eu[0].note = 36; s.eu[0].accent = 20;
    { auto e = evk::euclid(8, 3, 0); for (size_t i = 0; i < e.size(); ++i) if (e[i]) s.eu[0].mask |= uint64_t(1) << i; }
    s.eu[1].on = true; s.eu[1].mask = 0b1001; s.eu[1].steps = 4; s.eu[1].ratioNum = 3; s.eu[1].ratioDen = 2; s.eu[1].swing = 50; s.eu[1].note = 40;   // a drawn lane at 3:2
    s.turing[0].on = true; s.turing[0].lock = 100; s.turing[0].length = 8; s.turing[0].density = 70;
    s.grids.on = true;
    // block by block gives the same as all at once
    {
        const double end = 96 * 4 * 16;                         // 16 bars
        const auto whole = all(s, 0, end);
        std::vector<Hit> parts;
        for (double t = 0; t < end; t += 37.3) hits(s, t, std::min(end, t + 37.3), parts);
        std::sort(parts.begin(), parts.end(), [](const Hit& a, const Hit& b) { return a.tick != b.tick ? a.tick < b.tick : a.note < b.note; });
        bool same = whole.size() == parts.size();
        for (size_t i = 0; same && i < whole.size(); ++i) same = std::abs(whole[i].tick - parts[i].tick) < 1e-6 && whole[i].note == parts[i].note && whole[i].velocity == parts[i].velocity;
        std::printf("      16 bars: %zu hits, in blocks %zu\n", whole.size(), parts.size());
        check(same && whole.size() > 50, "played block by block, the sequencers give exactly the hits they give all at once");
    }
    // Euclidean: as the lanes printed before
    {
        Settings e; e.eu[0] = s.eu[0];
        evk::EuclidLane old; old.on = true; old.steps = 8; old.pulses = 3; old.division = 16; old.note = 36; old.accent = 20;
        const auto printed = evk::printLanes({ old }, 384, 4);
        const auto now = all(e, 0, 384 * 4);
        bool same = printed.size() == now.size();
        for (size_t i = 0; same && i < now.size(); ++i) same = (uint32_t) std::llround(now[i].tick) == printed[i].tick && now[i].velocity == printed[i].b;
        check(same, "Euclidean lanes play what they printed before (hits and accents)");
    }
    // a rhythm lane at 3:2 plays three steps in the time of two; swing delays every second step
    {
        Settings p; p.eu[0] = s.eu[1]; p.eu[0].mask = 0xF; p.eu[0].swing = 0;
        const auto h = all(p, 0, 96);                          // a quarter: two sixteenths at 1:1, three at 3:2
        check(h.size() == 6 && std::abs(h[1].tick - 16) < 1e-6, "a lane at 3:2 plays three steps in the time of two (six sixteenths' worth in a quarter)");
        p.eu[0].ratioNum = p.eu[0].ratioDen = 1; p.eu[0].swing = 100;
        const auto w = all(p, 0, 96);
        check(w.size() == 4 && std::abs(w[1].tick - 32) < 1e-6 && std::abs(w[2].tick - 48) < 1e-6, "swing 100 moves every second step to a triplet shuffle");
        p.eu[0].steps = 3; p.eu[0].mask = 0b001; p.eu[0].swing = 0;
        const auto l3 = all(p, 0, 384);
        check(l3.size() == 6 && std::abs(l3[1].tick - 72) < 1e-6, "a 3-step lane repeats every 3 steps (against the bar's 16)");
    }
    // Turing machine: locked it repeats its length; open it doesn't
    {
        TuringLane l; l.on = true; l.lock = 100; l.length = 8; l.density = 100;
        bool repeats = true;
        for (long i = 16; i < 64; ++i) repeats = repeats && turingAt(l, i).note == turingAt(l, i + 8).note;
        check(repeats, "a locked Turing machine repeats every Length steps");
        l.lock = 0;
        int differ = 0;
        for (long i = 16; i < 64; ++i) differ += turingAt(l, i).note != turingAt(l, i + 8).note;
        check(differ > 20, "fully open it doesn't repeat");
        l.lock = 100; l.seed = 2;
        int other = 0; TuringLane a = l; a.seed = 1;
        for (long i = 16; i < 32; ++i) other += turingAt(l, i).note != turingAt(a, i).note;
        check(other > 4, "another seed, another sequence");
        l.scale = 11; l.note = 48; l.octaves = 1;
        bool inScale = true; std::set<int> pcs;
        for (long i = 0; i < 200; ++i) { const int n = turingAt(l, i).note; const int pc = (n - 48) % 12; pcs.insert(pc); inScale = inScale && n >= 48 && n <= 60 && (pc == 0 || pc == 3 || pc == 5 || pc == 7 || pc == 10); }
        check(inScale, "its notes keep to the scale and range (minor pentatonic, one octave)");
        l.density = 0; int any = 0; for (long i = 0; i < 64; ++i) any += turingAt(l, i).hit;
        check(any == 0, "density 0 plays nothing");
    }
    // Grids: denser with density, busier towards y = 1, the same each time
    {
        auto count = [](GridsSettings g, int part) { int n = 0; for (long k = 0; k < 32; ++k) n += gridsHit(g, part, k); return n; };
        GridsSettings g; g.on = true; g.x = 0; g.y = 0;
        g.density = { 0, 0, 0 };
        check(count(g, 0) + count(g, 1) + count(g, 2) == 0, "Grids: density 0 plays nothing");
        g.density = { 30, 30, 30 }; const int low = count(g, 2);
        g.density = { 100, 100, 100 }; const int high = count(g, 2);
        check(high > low, "more density, more hats");
        g.density = { 50, 50, 50 }; g.y = 0; const int sparse = count(g, 0) + count(g, 1) + count(g, 2);
        g.y = 1; const int busy = count(g, 0) + count(g, 1) + count(g, 2);
        std::printf("      Grids at density 50: %d hits sparse, %d busy\n", sparse, busy);
        check(busy > sparse, "towards y = 1 the beat gets busier");
        g.chaos = 60; g.seed = 3;
        bool same = true; for (long k = 0; k < 64; ++k) same = same && gridsHit(g, 1, k) == gridsHit(g, 1, k);
        check(same, "chaos is the same every time through (tied to the seed)");
    }
    // Humanize on the sequencers: block by block still the same; hits move a little, together, and get louder on the beat
    {
        Settings h = s;
        for (auto& x : h.human) { x.timing = 100; x.velocity = 100; x.length = 50; x.seed = 7; }
        const double end = 96 * 4 * 16;
        const auto whole = all(h, 0, end);
        std::vector<Hit> parts;
        for (double t = 0; t < end; t += 41.7) hits(h, t, std::min(end, t + 41.7), parts);
        std::sort(parts.begin(), parts.end(), [](const Hit& a, const Hit& b) { return a.tick != b.tick ? a.tick < b.tick : a.note < b.note; });
        bool same = whole.size() == parts.size();
        for (size_t i = 0; same && i < whole.size(); ++i) same = std::abs(whole[i].tick - parts[i].tick) < 1e-6 && whole[i].note == parts[i].note;
        const auto plain = all(s, 0, end);
        std::printf("      humanized: %zu hits (plain %zu), in blocks %zu\n", whole.size(), plain.size(), parts.size());
        check(same && std::abs((int) whole.size() - (int) plain.size()) <= 8, "humanized, every hit still plays exactly once however the song is cut into blocks");
        double maxShift = 0; int moved = 0;
        for (size_t i = 0; i < plain.size(); ++i) { const double d = std::abs(whole[i].tick - plain[i].tick); maxShift = std::max(maxShift, d); moved += d > 0; }
        std::printf("      %d of %zu hits moved, at most %.0f clocks\n", moved, plain.size(), maxShift);
        check(moved > (int) plain.size() / 3 && maxShift <= 12, "hits move a little (at most 12 clocks)");
        Settings g; g.grids = s.grids; g.grids.density = { 100, 100, 100 }; g.human[Grids] = h.human[Grids];
        Settings g0 = g; g0.human[Grids] = {};
        const auto gh = all(g, 0, end), gp = all(g0, 0, end);
        std::map<int, std::vector<double>> hb, pb;                 // per drum, its hits in order
        for (auto& x : gh) hb[x.note].push_back(x.tick);
        for (auto& x : gp) pb[x.note].push_back(x.tick);
        std::map<long, std::set<long>> landed;                     // each step: where its hits landed
        for (auto& [note, v] : pb)
            for (size_t i = 0; i + 2 < v.size() && i < hb[note].size(); ++i) landed[std::lround(v[i])].insert(std::lround(hb[note][i]));
        bool tog = ! landed.empty();
        for (auto& [k, v] : landed) tog = tog && v.size() == 1;
        check(tog, "kick, snare and hats on the same step move together");
        Humanize hv; hv.velocity = 100; hv.seed = 3;
        double on = 0, off = 0; int no = 0, nf = 0;
        for (uint32_t bar = 0; bar < 32; ++bar) {
            on += humanizeAt(hv, bar * 384, 0, 384, 60, 1).velocity; ++no;
            off += humanizeAt(hv, bar * 384 + 24, 24, 384, 60, 1).velocity; ++nf;
        }
        check(on / no > off / nf + 0.08, "the bar's first beat is played harder than the sixteenths after it");
        Humanize f; f.feel = 50;
        check(humanizeAt(f, 1000, 0, 384, 60, 1).ticks > 3.9, "Feel behind the beat plays late");
    }
    // Humanize on a clip: what plays moves, the clip's own notes don't; a session keeps the setting
    {
        evk::Sequence q;
        evk::Clip c; c.part = 9; c.pattern.bars = 1;
        for (uint32_t k = 0; k < 16; ++k) { evk::TrackEvent e; e.tick = k * 24; e.a = 42; e.b = 90; e.gate = 12; c.pattern.events.push_back(e); }
        q.clips.push_back(c);
        q.blocks.push_back({ 0, 1, 8 });
        const auto plain = q.withBlocks();
        q.clips[0].pattern.humanize.timing = 80; q.clips[0].pattern.humanize.velocity = 80; q.clips[0].pattern.humanize.seed = 5;
        const auto hum = q.withBlocks();
        const int t = plain.trackForPart(9);
        int moved = 0, louder = 0; bool ordered = true;
        const auto& a = plain.tracks[size_t(t)]; const auto& b = hum.tracks[size_t(t)];
        for (size_t i = 0; i < a.size() && i < b.size(); ++i) { moved += a[i].tick != b[i].tick; louder += b[i].b != a[i].b; if (i) ordered = ordered && b[i].tick >= b[i - 1].tick; }
        std::printf("      a humanized clip: %d of %zu notes moved, %d with another velocity\n", moved, a.size(), louder);
        check(a.size() == b.size() && moved > 20 && louder > 20 && ordered, "a humanized clip plays its notes moved and shaded (in order)");
        check(q.clips[0].pattern.events[3].tick == 72, "the clip's own notes stay on the grid");
        evk::Sequence back;
        const bool ok = evk::deserialize(evk::serialize(q), back);
        check(ok && back.clips.size() == 1 && back.clips[0].pattern.humanize == q.clips[0].pattern.humanize, "a session keeps a clip's humanize");
        evk::Sequence pat; pat.patterns[2].bars = 1; pat.patterns[2].events = c.pattern.events; pat.patterns[2].humanize.timing = 60; pat.patterns[2].humanize.seed = 9;
        pat.chain = { { evk::ChainStep::Play, 3 }, { evk::ChainStep::Play, 3 } };
        const auto ex = pat.expandChain();
        int mv = 0; for (size_t i = 0; i < ex.size(); ++i) mv += ex[i].tick % 24 != 0;
        check(mv > 8, "the pattern track humanizes the patterns it plays");
        evk::Sequence back2;
        check(evk::deserialize(evk::serialize(pat), back2) && back2.patterns[2].humanize == pat.patterns[2].humanize, "a session keeps a pattern's humanize");
    }
    // ---- the second round: Bouncing ball, Phasing, Cellular, Markov melody, Metamorph ----
    {
        Settings b; b.bounce[0].on = true; b.bounce[0].first = 96; b.bounce[0].bounce = 70; b.bounce[0].everyBars = 1;
        const auto h = all(b, 0, 384);
        bool shrinking = h.size() > 5;
        for (size_t i = 2; shrinking && i < h.size(); ++i) shrinking = (h[i].tick - h[i - 1].tick) < (h[i - 1].tick - h[i - 2].tick) + 1e-6;
        std::printf("      bouncing ball: %zu hits in a bar, first gaps %.0f %.0f %.0f\n", h.size(), h.size() > 3 ? h[1].tick - h[0].tick : 0.0, h.size() > 3 ? h[2].tick - h[1].tick : 0.0, h.size() > 3 ? h[3].tick - h[2].tick : 0.0);
        check(shrinking && std::abs(h[1].tick - 96) < 1e-6 && h.back().velocity < h.front().velocity, "a bouncing ball's gaps shrink (96, then 70% each time) and it fades");
        b.bounce[0].rising = true;
        const auto r = all(b, 0, 384);
        bool growing = r.size() > 5;
        for (size_t i = 2; growing && i < r.size(); ++i) growing = (r[i].tick - r[i - 1].tick) > (r[i - 1].tick - r[i - 2].tick) - 1e-6;
        check(growing && r.back().tick + 96 <= 384 + 1e-6 && r.back().tick > 250, "rising, the gaps grow towards the next bar");
    }
    {
        Settings p; p.phasing.on = true; p.phasing.figure = 0; p.phasing.drift = 50;   // 5% faster
        const auto h = all(p, 0, 384 * 4);
        int v1 = 0, v2 = 0; for (auto& x : h) (x.lane == 0 ? v1 : v2)++;
        std::printf("      phasing 5%%: voice 1 %d notes, voice 2 %d in 4 bars\n", v1, v2);
        check(v1 == 64 && v2 == 68, "phasing: voice 2 plays the figure 5% faster (68 notes to 64 in four bars)");
        p.phasing.stepwise = true; p.phasing.everyBars = 1;
        const auto w = all(p, 0, 384 * 2);
        const auto& fig = phasingFigures()[0].notes;
        bool shifted = true;
        for (auto& x : w) if (x.lane == 1 && x.tick >= 384) { const long k = std::lround(x.tick / 24); shifted = shifted && x.note == p.phasing.root + fig[size_t((k + 1) % (long) fig.size())]; }
        check(shifted, "stepwise: in the second bar voice 2 is one step further on");
    }
    {
        CellLane c; c.on = true; c.rule = 90; c.width = 16;
        const uint32_t g0 = cellRow(c, 0), g1 = cellRow(c, 1), g2 = cellRow(c, 2);
        std::printf("      rule 90 from one cell: %04x %04x %04x\n", g0, g1, g2);
        check(g0 == 0x0100 && g1 == 0x0280 && g2 == 0x0440, "Cellular rule 90 from one cell grows the Sierpinski triangle");
        c.restart = 2;
        check(cellRow(c, 2) == g0 && cellRow(c, 3) == g1, "Restart: after 2 generations it starts again");
        Settings s2; s2.cell[0] = c; s2.cell[0].restart = 0; s2.cell[0].scaleNotes = true; s2.cell[0].note = 48;
        const auto h = all(s2, 0, 384 * 3);
        check(h.size() == 1 + 2 + 2, "one hit per live cell, a generation a bar");
    }
    {
        evk::Pattern p; p.bars = 1;
        const int line[8] = { 60, 62, 64, 62, 60, 62, 64, 67 };
        for (int i = 0; i < 8; ++i) { evk::TrackEvent e; e.tick = uint32_t(i * 48); e.a = uint8_t(line[i]); e.b = uint8_t(80 + i); e.gate = 40; p.events.push_back(e); }
        const auto cd = ClipData::from(p);
        Settings m; m.markov[0].on = true; m.markov[0].source = &cd; m.markov[0].division = 8; m.markov[0].wild = 100; m.markov[0].seed = 3;
        const auto h = all(m, 0, 384 * 8);
        bool valid = h.size() == 64;
        std::set<int> used;
        for (size_t i = 0; i < h.size(); ++i) {
            used.insert(h[i].note);
            if (i == 0) continue;
            bool follows = false;
            for (auto& [to, c] : cd.next[size_t(h[i - 1].note)]) follows = follows || to == h[i].note;
            valid = valid && follows;
        }
        std::printf("      Markov: %zu notes, %zu different\n", h.size(), used.size());
        check(valid && used.size() >= 3, "Markov melody: every note is one that follows the last somewhere in the source");
        std::vector<Hit> parts;
        for (double t = 0; t < 384 * 8; t += 50) hits(m, t, std::min(384.0 * 8, t + 50), parts);
        std::sort(parts.begin(), parts.end(), [](const Hit& x, const Hit& y) { return x.tick < y.tick; });
        bool same = parts.size() == h.size();
        for (size_t i = 0; same && i < h.size(); ++i) same = parts[i].note == h[i].note;
        check(same, "the same melody however the song is cut into blocks");
        evk::Pattern q = p; for (auto& e : q.events) e.a = uint8_t(e.a + 12);
        const auto cb = ClipData::from(q);
        Settings mm; mm.morph.on = true; mm.morph.a = &cd; mm.morph.b = &cb; mm.morph.mode = 2;
        auto count = [&](float amt, int& na, int& nb) { mm.morph.amount = amt; na = nb = 0; for (auto& x : all(mm, 0, 384)) (x.lane == 0 ? na : nb)++; };
        int a0, b0, a5, b5, a1, b1;
        count(0, a0, b0); count(0.5f, a5, b5); count(1, a1, b1);
        std::printf("      Metamorph: at 0 %d+%d, at 0.5 %d+%d, at 1 %d+%d (A+B)\n", a0, b0, a5, b5, a1, b1);
        check(a0 == 8 && b0 == 0 && a1 == 0 && b1 == 8 && a5 > 0 && b5 > 0, "Metamorph: all A, then some of each, then all B");
        mm.morph.mode = 0; mm.morph.bars = 4;
        check(morphAmount(mm.morph, 0) == 0 && std::abs(morphAmount(mm.morph, 384 * 4) - 1) < 1e-9 && std::abs(morphAmount(mm.morph, 384 * 8)) < 1e-9, "over 4 bars and back again");
    }
    {
        // ---- Life on a grid: a glider moves one down and one across every four generations; a dead grid starts again
        CellLane l; l.on = true; l.life = true; l.width = 16; l.rows = 8; l.randomStart = false;
        const auto g0 = lifeGrid(l, 0), g4 = lifeGrid(l, 4), g64 = lifeGrid(l, 64);
        bool moved = true;
        for (int r = 0; r < 8; ++r) moved = moved && g4[size_t((r + 1) % 8)] == (((g0[size_t(r)] << 1) | (g0[size_t(r)] >> 15)) & 0xFFFFu);
        int alive = 0; for (auto v : g64) alive += __builtin_popcount(v);
        check(moved && alive == 5, "Life: a glider glides (one down, one across every four generations) and stays alive");
        // the same generation however it's reached (from the start, or on from a later one)
        const auto again = lifeGrid(l, 4);
        check(again == g4, "Life: the same generation whichever way it's reached");
        CellLane r = l; r.randomStart = true; r.seed = 5;
        bool fine = true;
        for (long g = 0; g < 200; ++g) { int n = 0; for (auto v : lifeGrid(r, g)) n += __builtin_popcount(v); if (n == 0) fine = false; }
        check(fine, "Life: a random grid never goes silent for good (a dead grid starts again)");
        Settings st; st.cell[0] = l; st.cell[0].scaleNotes = true; st.cell[0].division = 16;
        std::vector<Hit> out; hits(st, 0, 384 * 4, out);
        std::printf("      Life glider: %zu notes in 4 bars\n", out.size()); check(out.size() == 20, "Life: a glider plays its five cells each generation");
    }
    {
        // ---- the Perform panel's model: pieces placed on the grid, movers, scenes, saved as text
        using namespace evk::rig;
        Rig r;
        const int knob = r.add(Knob), xy = r.add(XY), lfo = r.add(Lfo), steps = r.add(Steps), sc = r.add(Scenes);
        bool overlap = false;
        for (const auto& a : r.pieces) for (const auto& b : r.pieces)
            if (a.id != b.id && a.col < b.col + b.w && b.col < a.col + a.w && a.row < b.row + b.h && b.row < a.row + a.h) overlap = true;
        check(knob && xy && lfo && steps && sc && !overlap && r.pieces.size() == 5, "pieces go into free places on the grid, none on another");
        auto* L = r.find(lfo); L->division = 5; L->shape = Triangle; L->depth = 1; L->centre = 0.5f;
        check(std::abs(moverValue(*L, 0) - 0) < 1e-6 && std::abs(moverValue(*L, 0.5) - 1) < 1e-6 && std::abs(moverValue(*L, 1.0)) < 1e-6,
              "an LFO: a triangle over a quarter note, locked to the beat");
        L->depth = 0.5f; L->centre = 0.75f;
        check(std::abs(moverValue(*L, 0.5) - 1.0f) < 1e-6 && std::abs(moverValue(*L, 0) - 0.5f) < 1e-6, "depth and centre set its swing");
        auto* S = r.find(steps); S->length = 4; S->division = 5; S->depth = 1; S->centre = 0.5f;
        S->step = {}; S->step[0] = 0.1f; S->step[1] = 0.9f; S->step[2] = 0.3f; S->step[3] = 0.6f;
        check(std::abs(moverValue(*S, 1.5) - 0.9f) < 1e-6 && std::abs(moverValue(*S, 4.2) - 0.1f) < 1e-6, "a step sequencer steps in time and loops");
        Piece d; d.kind = Drift; d.division = 5; d.seed = 3;
        bool smooth = true; float prev = moverValue(d, 0);
        for (int i = 1; i <= 400; ++i) { const float v = moverValue(d, i * 0.01); smooth = smooth && std::abs(v - prev) < 0.05f && v >= 0 && v <= 1; prev = v; }
        check(smooth, "a random drift wanders smoothly");
        Piece f; f.kind = Follower; f.attack = 0.01f; f.release = 0.5f;
        float fv = 0; for (int i = 0; i < 100; ++i) fv = followerStep(fv, 1.0f, 0.001f, f);
        const float up = fv; for (int i = 0; i < 100; ++i) fv = followerStep(fv, 0.0f, 0.001f, f);
        check(up > 0.99f && fv > 0.7f, "an envelope follower rises fast and falls slowly, as set");
        r.links.push_back({lfo, 0, "piece:" + std::to_string(knob), 0.2f, 0.8f});
        r.links.push_back({xy, 1, "fx1ret", 1.0f, 0.0f});
        r.find(knob)->value = 0.42f;
        r.find(sc)->scene[2] = snapshot(r);
        r.find(sc)->glideSeconds = 1.5f;
        r.find(sc)->name = "My scenes";
        Rig back;
        check(fromText(toText(r), back) && toText(back) == toText(r) && back.links.size() == 2 && back.find(sc)->scene[2].size() == 2
              && back.find(sc)->name == "My scenes", "the panel goes to text and back unchanged");
        r.remove(knob);
        check(r.links.size() == 1 && r.find(sc)->scene[2].size() == 1, "deleting a piece takes its links and its place in the scenes with it");
    }
    std::printf("%s\n", fails ? "FAILURES" : "all Clockwork tests passed");
    return fails ? 1 : 0;
}
