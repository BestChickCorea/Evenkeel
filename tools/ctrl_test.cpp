// SPDX-License-Identifier: AGPL-3.0-or-later
// Self-test for controller routing: pitch wheel range, mod wheel -> vibrato, volume controller, mono + portamento.
#include "../core/FmEngine.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace evk;

static Voice sineVoice() {
    Voice v; v.name = "test"; v.mode = 3; v.decoded = true;
    Element e; e.type = Element::Type::FM;
    for (int i = 0; i < 6; ++i) {
        Operator& o = e.fm.ops[i]; o.op = 6 - i;
        for (int k = 0; k < 4; ++k) { o.R[k] = 63; o.L[k] = 63; }
        o.RR[0] = o.RR[1] = 63; o.RL[0] = o.RL[1] = 0; o.SLP = 3;
        o.tl = (o.op == 1) ? 127 : 0;            // only OP1 sounds
        o.oac0 = (o.op == 1) ? 1 : 0; o.oac1 = 0;
        o.fpc = 1; o.fmlpms = 3; o.pes = 0; o.bp[3] = 127;
    }
    e.fm.lfoSpeed = 65; e.fm.lfoPmd = 0;   // vibrato only from the controller
    v.elements.push_back(e);
    v.controllers.bendRange = 2; v.controllers.pitchModAssign = 1; v.controllers.pitchModDepth = 64;
    v.controllers.volumeAssign = 14; v.controllers.volumeLowLimit = 0;
    return v;
}
// average frequency and its spread (from zero crossings) over a window
static void measure(const std::vector<float>& x, int from, int to, double sr, double& mean, double& spread) {
    std::vector<double> per; int last = -1;
    for (int i = from + 1; i < to; ++i) if (x[i - 1] < 0 && x[i] >= 0) { if (last >= 0) per.push_back(sr / (i - last)); last = i; }
    mean = 0; for (double p : per) mean += p; mean /= per.size();
    double mn = 1e9, mx = 0; for (double p : per) { mn = std::min(mn, p); mx = std::max(mx, p); } spread = mx - mn;
}
static double rms(const std::vector<float>& x, int a, int b) { double s = 0; for (int i = a; i < b; ++i) s += x[i] * x[i]; return std::sqrt(s / (b - a)); }

int main() {
    int fails = 0; const double sr = 48000; Voice v = sineVoice();
    auto run = [&](auto&& setup) { FmSynth s; s.setSampleRate(sr); s.setVoice(&v); setup(s); std::vector<float> b(48000, 0.f); s.noteOn(69, 100); s.render(b.data(), 48000); return b; };
    double m, sp;
    auto plain = run([](FmSynth&) {});           measure(plain, 4800, 48000, sr, m, sp);
    std::printf("A3 plain: %.1f Hz (spread %.1f)\n", m, sp);   if (std::fabs(m - 440) > 1 || sp > 6) { std::puts("FAIL plain"); ++fails; }
    auto up = run([](FmSynth& s) { s.pitchBend(16383); }); measure(up, 4800, 48000, sr, m, sp);
    std::printf("wheel up (range 2): %.1f Hz (expect %.1f)\n", m, 440 * std::pow(2, 2 / 12.0)); if (std::fabs(m - 493.9) > 1.5) { std::puts("FAIL bend"); ++fails; }
    auto vib = run([](FmSynth& s) { s.controller(1, 127); }); measure(vib, 4800, 48000, sr, m, sp);
    std::printf("mod wheel full -> vibrato spread %.1f Hz\n", sp); if (sp < 20 || sp > 120) { std::puts("FAIL vibrato"); ++fails; }
    auto cc0 = run([](FmSynth& s) { s.controller(0, 127); }); measure(cc0, 4800, 48000, sr, m, sp);
    if (sp > 6) { std::puts("FAIL cc0 must not route"); ++fails; }
    const double full = rms(plain, 4800, 48000);
    auto half = run([](FmSynth& s) { s.controller(14, 64); });
    std::printf("volume CC14 at 64: %.2f of full (expect ~0.25)\n", rms(half, 4800, 48000) / full);
    if (std::fabs(rms(half, 4800, 48000) / full - 0.254) > 0.03) { std::puts("FAIL volume"); ++fails; }
    // controller 7 is always the volume (MIDI data format 2.2.2.2), whatever the voice assigns
    auto cc7 = run([](FmSynth& s) { s.controller(7, 64); });
    std::printf("volume CC7 at 64: %.2f of full (expect ~0.25)\n", rms(cc7, 4800, 48000) / full);
    if (std::fabs(rms(cc7, 4800, 48000) / full - 0.254) > 0.03) { std::puts("FAIL CC7 volume"); ++fails; }
    auto cc7out = run([](FmSynth& s) { s.setChannelVolumeHandledOutside(true); s.controller(7, 64); });
    if (std::fabs(rms(cc7out, 4800, 48000) / full - 1.0) > 0.02) { std::puts("FAIL CC7 must not apply twice in the multi parts"); ++fails; }
    // mono + portamento: second note glides from the first
    v.mode = 0; v.controllers.portamentoTime = 60; v.controllers.portamentoMode = 1;
    { FmSynth s; s.setSampleRate(sr); s.setVoice(&v); std::vector<float> b(144000, 0.f);    // (time 60 glides for about a second, as measured)
      s.noteOn(57, 100); s.render(b.data(), 12000); s.noteOn(69, 100); s.render(b.data() + 12000, 132000);
      double early, late, d; measure(b, 12500, 14500, sr, early, d); measure(b, 136000, 144000, sr, late, d);
      std::printf("portamento A2->A3: just after %.1f Hz, later %.1f Hz\n", early, late);
      if (!(early < 400 && std::fabs(late - 440) < 2)) { std::puts("FAIL portamento"); ++fails; } }
    // controller 65 off: portamento switched off, the second note starts at its own pitch
    { FmSynth s; s.setSampleRate(sr); s.setVoice(&v); s.controller(65, 0); std::vector<float> b(48000, 0.f);
      s.noteOn(57, 100); s.render(b.data(), 12000); s.noteOn(69, 100); s.render(b.data() + 12000, 36000);
      double early, d; measure(b, 12500, 14500, sr, early, d);
      std::printf("portamento switch (CC65) off: just after %.1f Hz\n", early);
      if (std::fabs(early - 440) > 3) { std::puts("FAIL portamento switch"); ++fails; } }
    std::printf(fails ? "%d FAILED\n" : "all controller tests passed\n", fails);
    return fails ? 1 : 0;
}
