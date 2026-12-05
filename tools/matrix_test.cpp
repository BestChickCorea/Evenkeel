// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks Evenkeel's mod matrix: every destination moves the sound the way it says, driven by mod wheel 1 (and the
// other sources by what they follow); an empty matrix changes nothing; routes only reach the element they name.
#include "../core/FmEngine.h"
#include "../core/Modulation.h"
#include "../core/MatrixPresets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++fails; }

// one FM element, operator 1 a sine carrier; operator 2 a modulator into it (silent unless given level)
static Voice baseVoice() {
    Voice v; v.name = "test"; v.mode = 3; v.decoded = true; v.volume = 127;
    Element e; e.type = Element::Type::FM;
    for (int i = 0; i < 6; ++i) {
        Operator& o = e.fm.ops[i]; o.op = 6 - i;
        for (int k = 0; k < 4; ++k) { o.R[k] = 63; o.L[k] = 63; }
        o.RR[0] = o.RR[1] = 63; o.SLP = 3; o.fpc = 1; o.bp[3] = 127;
        o.tl = o.op == 1 ? 127 : 0; o.oac0 = o.op == 1 ? 1 : 0; o.fmlpms = 7; o.FAMS = 7;
    }
    Operator& op1 = e.fm.ops[5];                // input 1 from the operator before (operator 2)
    op1.src0 = 1; op1.shift0 = 7;
    e.fm.lfoSpeed = 60;
    v.elements.push_back(e);
    return v;
}
struct Out { std::vector<float> l, r; };
static FmSynth::Perform gPerf;
static double gBpm = 120;
static Out run(const Voice& v, int wheel, int note = 69, int vel = 100) {
    FmSynth s; s.setSampleRate(48000); s.setVoice(&v);
    s.setPerform(gPerf); s.setClock(gBpm, 0);
    s.controller(1, wheel);
    s.noteOn(note, vel);
    Out o; o.l.assign(48000, 0); o.r.assign(48000, 0);
    std::vector<float> g(4 * 256);
    for (int p = 0; p < 48000; p += 256) {
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
        s.render(bus, 256);
        for (int i = 0; i < 256 && p + i < 48000; ++i) { o.l[size_t(p + i)] = bus[0][i] + bus[2][i]; o.r[size_t(p + i)] = bus[1][i] + bus[3][i]; }
    }
    return o;
}
static double rms(const std::vector<float>& x, int a = 9600, int b = 48000) { double s = 0; for (int i = a; i < b; ++i) s += double(x[size_t(i)]) * x[size_t(i)]; return std::sqrt(s / (b - a)); }
static double freq(const std::vector<float>& x, int a = 9600, int b = 48000) {
    int c = 0, first = -1, last = -1;
    for (int i = a + 1; i < b; ++i) if (x[size_t(i - 1)] < 0 && x[size_t(i)] >= 0) { if (first < 0) first = i; last = i; ++c; }
    return c > 1 ? 48000.0 * (c - 1) / (last - first) : 0;
}
static double brightness(const std::vector<float>& x) {       // rms of the slope over rms: rises with high partials
    double s0 = 0, s1 = 0;
    for (int i = 9601; i < 48000; ++i) { s0 += double(x[size_t(i)]) * x[size_t(i)]; const double d = x[size_t(i)] - x[size_t(i - 1)]; s1 += d * d; }
    return std::sqrt(s1 / std::max(s0, 1e-20));
}
static double wobble(const std::vector<float>& x) {           // how much the level moves (tremolo): spread of 10 ms rms
    double lo = 1e9, hi = 0;
    for (int a = 9600; a + 480 <= 48000; a += 480) { const double r = rms(x, a, a + 480); lo = std::min(lo, r); hi = std::max(hi, r); }
    return hi / std::max(lo, 1e-9);
}
static double pitchSpread(const std::vector<float>& x) {      // vibrato: spread of 20 ms frequency readings
    double lo = 1e9, hi = 0;
    for (int a = 9600; a + 960 <= 48000; a += 960) { const double f = freq(x, a, a + 960); if (f > 0) { lo = std::min(lo, f); hi = std::max(hi, f); } }
    return hi - lo;
}
static Voice with(ModSlot::Dest d, int amount, int op = 0, int element = 0, ModSlot::Source src = ModSlot::ModWheel1) {
    Voice v = baseVoice();
    v.matrix.slot[0].source = src; v.matrix.slot[0].dest = d; v.matrix.slot[0].amount = amount;
    v.matrix.slot[0].op = op; v.matrix.slot[0].element = element;
    return v;
}

int main() {
    const Voice plain = baseVoice();
    const Out p0 = run(plain, 127);
    // an empty matrix changes nothing
    { Voice v = baseVoice(); v.matrix.slot[3].source = ModSlot::ModWheel1; v.matrix.slot[3].dest = ModSlot::Pitch; v.matrix.slot[3].amount = 0;
      check(run(v, 127).l == p0.l, "a route at amount 0 changes nothing"); }
    // pitch: +100% = an octave up
    { const double f = freq(run(with(ModSlot::Pitch, 100), 127).l); std::printf("      pitch +100%%: %.1f Hz (440 plain)\n", f);
      check(std::fabs(f - 880) < 3, "Pitch +100% with the wheel full: one octave up"); }
    { const double f = freq(run(with(ModSlot::Pitch, 100), 0).l); check(std::fabs(f - 440) < 2, "... and nothing with the wheel down"); }
    { const double f = freq(run(with(ModSlot::Pitch, -50), 127).l); check(std::fabs(f - 311.1) < 2, "Pitch -50%: six semitones down"); }
    // operator level: operator 2 (a modulator) brightens operator 1; operator 1 itself gets louder / quieter
    { const double b0 = brightness(p0.l), b1 = brightness(run(with(ModSlot::OpLevel, 100, 2), 127).l);
      std::printf("      operator 2 level +100%%: brightness %.3f -> %.3f\n", b0, b1);
      check(b1 == b0, "operator 2 at level 0 stays silent (+24 dB of nothing)"); }
    { const double r0 = rms(p0.l), r1 = rms(run(with(ModSlot::OpLevel, -50, 1), 127).l);
      std::printf("      operator 1 level -50%%: %.1f dB\n", 20 * std::log10(r1 / r0));
      check(std::fabs(20 * std::log10(r1 / r0) + 12) < 1, "Operator 1 level -50%: 12 dB down"); }
    { Voice v = with(ModSlot::OpLevel, 100, 2); v.elements[0].fm.ops[4].tl = 90;      // a modulator with some level
      Voice q = baseVoice(); q.elements[0].fm.ops[4].tl = 90;
      const double b0 = brightness(run(q, 127).l), b1 = brightness(run(v, 127).l);
      std::printf("      modulator level +100%%: brightness %.3f -> %.3f\n", b0, b1);
      check(b1 > b0 * 1.3, "Operator 2 (a modulator) level up: brighter"); }
    // element level, pan
    { const double r1 = rms(run(with(ModSlot::ElementLevel, -25), 127).l); check(std::fabs(20 * std::log10(r1 / rms(p0.l)) + 6) < 1, "Element level -25%: 6 dB down"); }
    { const Out o = run(with(ModSlot::Pan, 100), 127); std::printf("      pan +100%%: L %.4f R %.4f\n", rms(o.l), rms(o.r));
      check(rms(o.r) > 10 * rms(o.l), "Pan +100%: hard right"); }
    // vibrato and tremolo depth, LFO speed
    { const double s0 = pitchSpread(p0.l), s1 = pitchSpread(run(with(ModSlot::VibratoDepth, 100), 127).l);
      std::printf("      vibrato depth: spread %.1f -> %.1f Hz\n", s0, s1); check(s1 > s0 + 20, "Vibrato depth +100%: vibrato"); }
    { const double w0 = wobble(p0.l), w1 = wobble(run(with(ModSlot::TremoloDepth, 100), 127).l);
      std::printf("      tremolo depth: level swing x%.2f -> x%.2f\n", w0, w1); check(w1 > w0 * 1.5, "Tremolo depth +100%: tremolo"); }
    { Voice slow = with(ModSlot::LfoSpeed, -100); Voice fast = with(ModSlot::LfoSpeed, 100);
      for (Voice* v : {&slow, &fast}) { v->matrix.slot[1].source = ModSlot::ModWheel1; v->matrix.slot[1].dest = ModSlot::TremoloDepth; v->matrix.slot[1].amount = 100; }
      // count tremolo cycles: the peak of each carrier period is the level; count its rises through the middle
      auto cycles = [](const std::vector<float>& x) { std::vector<double> pk; double m = 0;
          for (int i = 9601, start = 9600; i < 48000; ++i) if (x[size_t(i - 1)] < 0 && x[size_t(i)] >= 0) {
              for (int j = start; j < i; ++j) m = std::max(m, double(std::fabs(x[size_t(j)]))); pk.push_back(m); m = 0; start = i; }
          double lo = 1e9, hi = 0; for (double v : pk) { lo = std::min(lo, v); hi = std::max(hi, v); }
          const double up = lo + 0.6 * (hi - lo), down = lo + 0.4 * (hi - lo); int c = 0; bool high = true;
          for (double v : pk) { if (high && v < down) high = false; else if (!high && v > up) { high = true; ++c; } }
          return c * 48000.0 / 38400.0; };
      const double cs = cycles(run(slow, 127).l), cf = cycles(run(fast, 127).l);
      std::printf("      LFO speed -100%% / +100%%: %.1f / %.1f tremolo cycles a second (%.1f plain)\n", cs, cf, lfoHz(60)); check(cs < lfoHz(60) / 2 && cf > lfoHz(60) * 2.5, "LFO speed: 4x slower vs 4x faster"); }
    // feedback: operator 1 feeding itself
    { Voice q = baseVoice(); Operator& o = q.elements[0].fm.ops[5]; o.dst = 1; o.src1 = 6; o.shift1 = 4;
      Voice v = q; v.matrix.slot[0].source = ModSlot::ModWheel1; v.matrix.slot[0].dest = ModSlot::Feedback; v.matrix.slot[0].amount = 100;
      const double b0 = brightness(run(q, 127).l), b1 = brightness(run(v, 127).l);
      std::printf("      feedback x2: brightness %.3f -> %.3f\n", b0, b1); check(b1 > b0 * 1.1, "Feedback +100%: brighter"); }
    // cutoff and resonance (a low-pass at 1 kHz on a bright tone)
    { Voice q = baseVoice(); q.elements[0].fm.ops[4].tl = 110; q.elements[0].fm.filter[0].mode = FilterParams::LowPass; q.elements[0].fm.filter[0].cutoff = 60;
      Voice up = q; up.matrix.slot[0] = with(ModSlot::Cutoff, 100).matrix.slot[0];
      Voice res = q; res.matrix.slot[0] = with(ModSlot::Resonance, 100).matrix.slot[0];
      const double b0 = brightness(run(q, 127).l), b1 = brightness(run(up, 127).l), b2 = brightness(run(res, 127).l);
      std::printf("      cutoff +100%%: brightness %.3f -> %.3f; resonance +100%%: %.3f\n", b0, b1, b2);
      check(b1 > b0 * 1.5, "Cutoff +100%: the filter opens");
      check(std::fabs(b2 - b0) > b0 * 0.05, "Resonance +100%: the tone changes at the cutoff"); }
    // sources: velocity, key, random
    { const double f1 = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::Velocity), 0, 69, 127).l), f2 = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::Velocity), 0, 69, 1).l);
      std::printf("      velocity -> pitch: %.1f Hz at 127, %.1f Hz at 1\n", f1, f2); check(f1 > 870 && f2 < 450, "Velocity as a source"); }
    { const double f = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::Random), 0).l), g = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::Random), 0).l);
      check(f > 200 && f < 900 && g > 200 && g < 900, "Random per note stays within its range"); }
    // element targeting: a route for element 2 leaves element 1 alone
    { const double f = freq(run(with(ModSlot::Pitch, 100, 0, 2), 127).l); check(std::fabs(f - 440) < 2, "a route for element 2 doesn't touch element 1"); }
    // ---- the Perform tab's sources, curves, smoothing, synced LFOs, step lanes ----
    gPerf = FmSynth::Perform{}; gPerf.macro[2] = 1.f;
    { const double f = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::Macro3), 0).l); check(std::fabs(f - 880) < 3, "Macro 3 full: pitch +100% an octave up"); }
    gPerf = FmSynth::Perform{}; gPerf.padX = -1.f;
    { const double f = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::PadX), 0).l); check(std::fabs(f - 220) < 2, "XY pad hard left: an octave down"); }
    gPerf = FmSynth::Perform{};
    { const double f = freq(run(with(ModSlot::Pitch, 100, 0, 0, ModSlot::PadY), 0).l); check(std::fabs(f - 440) < 2, "XY pad centred: no change"); }
    // curves: macro at half
    gPerf.macro[0] = 0.5f;
    for (int c = 0; c < ModSlot::NumCurves; ++c) {
        Voice v = with(ModSlot::Pitch, 100, 0, 0, ModSlot::Macro1); v.matrix.slot[0].curve = c;
        const double cents = 1200 * std::log2(freq(run(v, 0).l) / 440);
        const double want[] = {600, 150, 1050, 600, 600};
        std::printf("      curve %s at half travel: %.0f cents\n", modCurveName(c), cents);
        check(std::fabs(cents - want[c]) < 15, std::string("curve ") + modCurveName(c));
    }
    gPerf.macro[0] = 0.3f;
    { Voice v = with(ModSlot::Pitch, 100, 0, 0, ModSlot::Macro1); v.matrix.slot[0].curve = ModSlot::Stepped;
      const double cents = 1200 * std::log2(freq(run(v, 0).l) / 440); check(std::fabs(cents - 300) < 15, "stepped: 0.3 lands on the step at 0.25"); }
    gPerf = FmSynth::Perform{};
    // smoothing: a macro jump during the note glides
    { Voice v = with(ModSlot::Pitch, 100, 0, 0, ModSlot::Macro1); v.matrix.slot[0].smooth = 500;
      FmSynth s; s.setSampleRate(48000); s.setVoice(&v); s.setClock(120, 0); s.noteOn(69, 100);
      std::vector<float> g(4 * 4800), x;
      for (int blk = 0; blk < 20; ++blk) {
          if (blk == 2) { FmSynth::Perform p; p.macro[0] = 1.f; s.setPerform(p); }
          std::fill(g.begin(), g.end(), 0.f); float* bus[4] = {g.data(), g.data() + 4800, g.data() + 9600, g.data() + 14400};
          s.render(bus, 4800); for (int i = 0; i < 4800; ++i) x.push_back(bus[0][i] + bus[2][i]); }
      const double f1 = freq(x, 9600 + 2400, 9600 + 4800), f2 = freq(x, 9600 + 24000, 9600 + 28800), f3 = freq(x, 80000, 96000);
      std::printf("      smoothing 500 ms: %.0f Hz just after the jump, %.0f Hz 0.5 s on, %.0f Hz settled\n", f1, f2, f3);
      check(f1 < 640 && f2 > 820 && f2 < 875 && std::fabs(f3 - 880) < 4, "smoothing 500 ms: the jump glides, 95% there after half a second"); }
    // LFO 3 at 1/4 and 120 bpm: 2 cycles a second (square, on pitch: count the jumps)
    auto pitchSteps = [](const std::vector<float>& x, double lo, double hi) {   // 10 ms readings: how often it crosses from lo to hi
        int c = 0; bool high = false; bool first = true;
        for (int a = 0; a + 480 <= 48000; a += 480) { const double f = freq(x, a, a + 480); if (f <= 0) continue;
            const bool h = f > (lo + hi) / 2; if (!first && h && !high) ++c; high = h; first = false; }
        return c; };
    { Voice v = with(ModSlot::Pitch, 100, 0, 0, ModSlot::Lfo3); v.matrix.lfo[0].shape = SyncLfo::Square; v.matrix.lfo[0].division = 5;
      const int c = pitchSteps(run(v, 0).l, 440, 880); std::printf("      LFO 3 square 1/4 at 120 bpm: %d rises a second\n", c);
      check(c == 1, "LFO 3 runs at the tempo (1/4 at 120 bpm: 2 Hz; it starts high, so 1 rise in the second)");
      v.matrix.lfo[0].division = 8; gBpm = 90;
      const int c2 = pitchSteps(run(v, 0).l, 440, 880); gBpm = 120;
      std::printf("      LFO 3 square 1/8 at 90 bpm: %d rises a second\n", c2); check(c2 == 2, "... and follows the division and tempo (1/8 at 90 bpm: 3 Hz, 2 rises)"); }
    // a step lane: 1/16 at 120 bpm = 8 steps a second; steps 0 / +100 alternate on pitch
    { Voice v = with(ModSlot::Pitch, 100, 0, 0, ModSlot::LaneA); auto& l = v.matrix.lane[0]; l.length = 2; l.step[1] = 100;
      const int c = pitchSteps(run(v, 0).l, 440, 880); std::printf("      lane A 0/+100 at 1/16, 120 bpm: %d rises a second\n", c);
      check(c == 4, "step lane: 1/16 steps at the tempo, its length repeating");
      l.length = 4; l.step = {}; l.step[0] = 0; l.step[1] = 25; l.step[2] = 50; l.step[3] = 100;
      const Out o = run(v, 0); const double f0 = freq(o.l, 0, 2880), f1 = freq(o.l, 3000 + 2880, 6000 + 2880 - 300);
      std::printf("      lane steps: %.0f Hz then %.0f Hz\n", f0, f1); check(std::fabs(f0 - 440) < 5 && std::fabs(f1 - 523.3) < 6, "each step is its own value (+25% = 3 semitones)"); }
    // text: everything round-trips; an old text reads; a newer section an old reader ignores
    { ModMatrix m; m.slot[1] = ModSlot{ModSlot::LaneB, ModSlot::Cutoff, -40, 2, 0, ModSlot::SCurve, 120};
      m.lfo[1] = SyncLfo{8, SyncLfo::SampleHold, true}; m.lane[0].length = 5; m.lane[0].glide = true; m.lane[0].step[4] = -77;
      ModMatrix back; check(matrixFromText(matrixToText(m), back) && back == m, "the text form keeps routes, curves, smoothing, LFOs and lanes: " + matrixToText(m));
      ModMatrix old; check(matrixFromText("7,1,50,0,0", old) && old.slot[0].amount == 50 && old.slot[0].curve == 0, "a matrix saved by 0.22 reads");
      ModMatrix part; check(matrixFromText("7,1,50,0,0|Z=1,2|A=99", part) && part.slot[0].source == 7 && part.lane[0] == StepLane{}, "unknown or bad sections are skipped"); }
    // ---- the ready-made matrices: each reads back from its text, and each audibly changes the test voice when its
    // sources move (macros and pad pushed, aftertouch and wheel 2 pressed, a hard key) ----
    {
        int heard = 0, roundTrip = 0, named = 0;
        const auto& presets = matrixPresets();
        for (const auto& p : presets) {
            ModMatrix back; roundTrip += matrixFromText(matrixToText(p.matrix), back) && back == p.matrix && p.matrix.any();
            named += !p.name.empty() && p.description.size() > 20;
            auto play = [&](const ModMatrix& m) {
                Voice v = baseVoice();
                v.elements[0].fm.ops[4].tl = 104;      // (a gentle modulator: 0.6 dB a level step since 0.27)           // a bright tone through a low-pass, like most voices
                v.elements[0].fm.filter[0].mode = FilterParams::LowPass; v.elements[0].fm.filter[0].cutoff = 60;
                v.matrix = m;
                FmSynth s; s.setSampleRate(48000); s.setVoice(&v);
                FmSynth::Perform pf; pf.macro[0] = pf.macro[1] = pf.macro[2] = pf.macro[3] = 1.f; pf.padX = 0.8f; pf.padY = 0.8f;
                s.setPerform(pf); s.setClock(120, 0);
                s.controller(13, 127); s.controller(1, 127); s.channelPressure(127);
                s.noteOn(57, 127); s.noteOn(88, 127); s.noteOn(64, 127);   // low, high and middle (key and random sources differ per note)
                std::vector<float> outL(48000 * 2);                   // the output, then what went to the send effects
                std::vector<float> g(16 * 256);
                for (int q = 0; q < 48000; q += 256) {
                    std::fill(g.begin(), g.end(), 0.f);
                    float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
                    float* snd[12]; for (int k = 0; k < 12; ++k) snd[k] = g.data() + 1024 + 256 * k;
                    s.setSendOut(snd);
                    s.render(bus, 256);
                    for (int i = 0; i < 256 && q + i < 48000; ++i) {
                        outL[size_t(q + i)] = bus[0][i] + bus[2][i];
                        outL[size_t(48000 + q + i)] = snd[0][i] + snd[2][i];
                    }
                }
                return outL;
            };
            const auto a = play(ModMatrix{}), b = play(p.matrix);
            double d = 0, e = 0;
            for (size_t i = 4800; i < a.size(); ++i) { d += double(a[i] - b[i]) * (a[i] - b[i]); if (i < 48000) e += double(a[i]) * a[i]; }
            const bool ok = d > 0.01 * e;
            heard += ok;
            if (!ok) std::printf("     %s: no audible change (%.4f)\n", p.name.c_str(), d / std::max(e, 1e-12));
        }
        check(presets.size() >= 8 && roundTrip == int(presets.size()), "every ready-made matrix has routes and reads back from its saved text");
        check(named == int(presets.size()), "every ready-made matrix has a name and a description");
        check(heard == int(presets.size()), "every ready-made matrix audibly changes a voice when its sources move");
    }
    // ---- parameter locks: a note's own offsets, with or without a matrix ----
    {
        Voice v = baseVoice();
        v.elements[0].fm.ops[4].tl = 104;      // (a gentle modulator: 0.6 dB a level step since 0.27)
        v.elements[0].fm.filter[0].mode = FilterParams::LowPass; v.elements[0].fm.filter[0].cutoff = 60;
        auto render = [&](bool lockFirst, std::vector<float>& second) {
            FmSynth s; s.setSampleRate(48000); s.setVoice(&v); s.setClock(120, 0);
            NoteLocks l{}; l[0] = {uint8_t(ModSlot::Cutoff), 60}; l[1] = {uint8_t(ModSlot::Pitch), 100};
            if (lockFirst) s.setNextNoteLocks(l);
            s.noteOn(57, 100);
            std::vector<float> first(24000), g(4 * 256);
            second.assign(24000, 0);
            for (int pass = 0; pass < 2; ++pass) {
                auto& dst = pass == 0 ? first : second;
                if (pass == 1) { s.noteOff(57); s.allNotesOff(); s.noteOn(57, 100); }
                for (int q = 0; q < 24000; q += 256) {
                    std::fill(g.begin(), g.end(), 0.f);
                    float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
                    s.render(bus, 256);
                    for (int i = 0; i < 256 && q + i < 24000; ++i) dst[size_t(q + i)] = bus[0][i] + bus[2][i];
                }
            }
            return first;
        };
        std::vector<float> plainSecond, lockedSecond;
        const auto plain = render(false, plainSecond), locked = render(true, lockedSecond);
        const double f0 = freq(plain, 4800, 24000), f1 = freq(locked, 4800, 24000);
        std::printf("      a note locked to pitch +12 semitones and cutoff +60%%: %.1f Hz (plain %.1f Hz); the next note %.1f Hz (plain %.1f Hz)\n", f1, f0,
                    freq(lockedSecond, 4800, 24000), freq(plainSecond, 4800, 24000));
        check(std::fabs(f1 / f0 - 2.0) < 0.02, "a parameter lock moves its note (pitch +100% = an octave), with no matrix on the voice");
        check(std::fabs(freq(lockedSecond, 4800, 24000) / freq(plainSecond, 4800, 24000) - 1.0) < 0.01, "... and only that note: the next one plays as set");
    }
    // ---- the notes' own sends to Space and Echo ----
    {
        auto sendEnergy = [&](int dest, int amount, double& dry, double& sp, double& ec) {
            Voice v = baseVoice();
            if (dest) { v.matrix.slot[0].source = ModSlot::Velocity; v.matrix.slot[0].dest = dest; v.matrix.slot[0].amount = amount; }
            FmSynth s; s.setSampleRate(48000); s.setVoice(&v); s.setClock(120, 0);
            s.noteOn(57, 127);
            std::vector<float> g(16 * 256);
            dry = sp = ec = 0;
            for (int q = 0; q < 24000; q += 256) {
                std::fill(g.begin(), g.end(), 0.f);
                float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
                float* snd[12]; for (int k = 0; k < 12; ++k) snd[k] = g.data() + 1024 + 256 * k;
                s.setSendOut(snd);
                s.render(bus, 256);
                for (int i = 0; i < 256; ++i) {
                    dry += double(bus[0][i] + bus[2][i]) * (bus[0][i] + bus[2][i]);
                    sp += double(snd[0][i]) * snd[0][i]; ec += double(snd[2][i]) * snd[2][i];
                }
            }
        };
        double d0, s0, e0, d1, s1, e1, d2, s2, e2;
        sendEnergy(0, 0, d0, s0, e0);
        sendEnergy(ModSlot::Send1, 100, d1, s1, e1);
        sendEnergy(ModSlot::Send2, 50, d2, s2, e2);
        std::printf("      sends: none %.3g/%.3g; Space send 100%% at full velocity %.2f of the dry; Echo send 50%% %.2f of the dry\n",
                    s0, e0, s1 / d1, e2 / d2);
        check(s0 == 0 && e0 == 0 && std::fabs(s1 / d1 - 1.0) < 0.05 && e1 == 0 && std::fabs(e2 / d2 - 0.25) < 0.03 && s2 == 0,
              "the matrix's FX 1 send and FX 2 send put the note into those buses by the route's amount (and nothing else)");
    }
    // ---- the starter patterns ----
    {
        const auto& sp = starterPatterns();
        int fit = 0, drums = 0, lines = 0, chance = 0, ratchet = 0;
        for (const auto& s : sp) {
            const uint32_t len = uint32_t(s.pattern.bars) * Sequence::ticksPerBar(s.pattern.beatsPerBar, s.pattern.beatUnit);
            bool ok = s.pattern.bars >= 1 && !s.pattern.events.empty() && !s.pattern.name.empty();
            for (const auto& e : s.pattern.events) {
                ok = ok && e.tick < len && e.tick + e.gate <= len && e.kind == TrackEvent::Note && e.gate > 0;
                chance += e.chance < 100; ratchet += e.ratchet > 1;
            }
            for (size_t i = 1; i < s.pattern.events.size(); ++i) ok = ok && s.pattern.events[i - 1].tick <= s.pattern.events[i].tick;
            fit += ok; (s.drums ? drums : lines)++;
        }
        check(fit == int(sp.size()) && drums >= 3 && lines >= 2, "starter patterns: drums and lines, every note inside the pattern, in order");
        check(chance > 0 && ratchet > 0, "starter patterns show off chance and ratchets");
        int cats = 0; std::string last;
        for (const auto& s : sp) { cats += s.category != last; last = s.category; }
        std::printf("      %d starter patterns in %d sections, %d ready-made matrices\n", int(sp.size()), cats, int(matrixPresets().size()));
        check(sp.size() >= 40 && matrixPresets().size() >= 30, "plenty of starters and matrices");
    }
    // ---- the randomizers: same seed, same result; every note inside its pattern; matrices that do something ----
    {
        int ok = 0, n = 0;
        auto inside = [](const Pattern& p) {
            const uint32_t len = uint32_t(p.bars) * Sequence::ticksPerBar(p.beatsPerBar, p.beatUnit);
            bool good = p.bars >= 1 && !p.events.empty();
            for (size_t i = 0; i < p.events.size(); ++i) {
                const auto& e = p.events[i];
                good = good && e.tick < len && e.tick + e.gate <= len && e.gate > 0 && e.b > 0 && e.a < 128;
                if (i) good = good && p.events[i - 1].tick <= e.tick;
            }
            return good;
        };
        for (uint32_t seed = 1; seed <= 60; ++seed) {
            const Pattern d = randomDrums(seed, 1 + int(seed % 4), int(seed % 3));
            const Pattern l = randomLine(seed, 1 + int(seed % 3), int(seed % 12), int(seed % randomScaleNames().size()), int(seed % 4));
            Pattern m = d; mutatePattern(m, seed, 40); sprinklePattern(m, seed);
            const Pattern d2 = randomDrums(seed, 1 + int(seed % 4), int(seed % 3));
            ok += inside(d) && inside(l) && inside(m) && d2.events.size() == d.events.size(); n++;
        }
        check(ok == n, "random grooves, lines and mutations: repeatable, every note inside its pattern");
        int any = 0, round = 0;
        for (uint32_t seed = 1; seed <= 60; ++seed) {
            const ModMatrix m = randomMatrix(seed, int(seed % 3));
            any += m.any();
            ModMatrix back; round += matrixFromText(matrixToText(m), back) && back == m;
        }
        check(any == 60 && round == 60, "random matrices always route something, and save and load");
    }
    std::printf("%s\n", fails ? "FAILURES" : "all matrix tests passed");
    return fails ? 1 : 0;
}
