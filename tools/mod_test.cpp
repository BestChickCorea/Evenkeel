// SPDX-License-Identifier: AGPL-3.0-or-later
// Self-test for the modulation blocks: filter slope, LFO waves, segment EG timing.
#include "../core/Modulation.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace evk;
static double toneGainDb(bool hp, double fc, double f, double sr) {
    Svf s; s.set(fc, sr, 1.414); double in = 0, out = 0;
    for (int n = 0; n < 48000; ++n) { float x = float(std::sin(2 * 3.14159265358979 * f * n / sr)); float y = hp ? s.highpass(x) : s.lowpass(x); if (n > 8000) { in += x * x; out += y * y; } }
    return 10 * std::log10(out / in);
}
int main() {
    int fails = 0; const double sr = 48000;
    const double at1 = toneGainDb(false, 1000, 1000, sr), at2 = toneGainDb(false, 1000, 2000, sr), at4 = toneGainDb(false, 1000, 4000, sr), pass = toneGainDb(false, 1000, 100, sr);
    std::printf("LPF 1 kHz: 100 Hz %.1f dB, 1 kHz %.1f dB, 2 kHz %.1f dB, 4 kHz %.1f dB (slope %.1f dB/oct)\n", pass, at1, at2, at4, at2 - at4);
    if (std::fabs(pass) > 0.5 || std::fabs(at1 + 3) > 0.6 || std::fabs((at2 - at4) - 12) > 1.5) { std::puts("FAIL lowpass"); ++fails; }
    const double hpLow = toneGainDb(true, 1000, 250, sr), hpHigh = toneGainDb(true, 1000, 8000, sr);
    std::printf("HPF 1 kHz: 250 Hz %.1f dB, 8 kHz %.1f dB\n", hpLow, hpHigh);
    if (hpLow > -20 || std::fabs(hpHigh) > 0.5) { std::puts("FAIL highpass"); ++fails; }
    std::printf("cutoff curve: 0 -> %.0f Hz, 64 -> %.0f Hz, 114 -> %.0f Hz, 127 -> %.0f Hz\n", filterCutoffHz(0), filterCutoffHz(64), filterCutoffHz(114), filterCutoffHz(127));
    // measured on the hardware (0.27): 576 Hz at 64, 3.16 kHz at 96, 13.6 kHz at 112
    if (std::fabs(filterCutoffHz(64) - 576) > 2 || std::fabs(filterCutoffHz(96) - 3161) > 5 || std::fabs(filterCutoffHz(112) - 13556) > 20
        || std::fabs(filterCutoffHz(127) - 22430) > 1) { std::puts("FAIL cutoff curve"); ++fails; }
    // LFO speeds: the measured points (Janen, SY Programming 9.7)
    struct { bool sub; int s; double hz; } pts[] = {{false, 0, 1 / 32.5}, {false, 13, 1}, {false, 51, 4}, {false, 75, 10}, {false, 99, 24.4},
                                                    {true, 1, 1 / 174.0}, {true, 43, 1}, {true, 98, 15}, {true, 102, 20}, {true, 127, 175}};
    for (auto& p : pts) {
        const double hz = p.sub ? subLfoHz(p.s) : lfoHz(p.s) / 1.035;   // (the hardware capture, 0.27: main LFO 3.5% faster than Janen's points)
        if (std::fabs(hz / p.hz - 1) > 0.01) { std::printf("FAIL %s LFO speed %d: %.4f Hz, measured %.4f\n", p.sub ? "sub" : "main", p.s, hz, p.hz); ++fails; }
    }
    std::printf("LFO speeds: main 0 %.3f, 13 %.2f, 65 %.2f, 99 %.1f Hz; sub 1 %.4f, 43 %.2f, 127 %.0f Hz\n", lfoHz(0), lfoHz(13), lfoHz(65), lfoHz(99), subLfoHz(1), subLfoHz(43), subLfoHz(127));
    // LFO: triangle at speed 65; count zero crossings over 2 s
    for (int w = 0; w < 6; ++w) {
        Lfo l; l.start(w, lfoHz(65), 0.0, 0.0, false, sr, 7); int zc = 0; float prev = l.advance(1), mn = 9, mx = -9;
        for (int n = 0; n < 2 * 48000 / 32; ++n) { float v = l.advance(32); if ((prev < 0) != (v < 0)) ++zc; prev = v; mn = std::min(mn, v); mx = std::max(mx, v); }
        std::printf("LFO wave %d: %.2f Hz (expected %.2f), range %.2f..%.2f\n", w, zc / 4.0, lfoHz(65), mn, mx);
        if (w < 5 && (std::fabs(zc / 4.0 - lfoHz(65)) > 0.6 || mx > 1.001f || mn < -1.001f)) { std::puts("FAIL lfo"); ++fails; }
    }
    // Segment EG: 0 -> 63 at rate 63 should be (nearly) instant; then holds
    int L[4] = {-63, 0, 20, 0}, R[3] = {63, 40, 30}, RR = 50, RL = -10;
    SegmentEg eg; eg.start(L, 4, R, &RR, &RL, 1, 0, sr);
    float a = eg.advance(32), b = 0; for (int i = 0; i < 2000; ++i) b = eg.advance(32);
    eg.release(); float c = 0; for (int i = 0; i < 4000; ++i) c = eg.advance(32);
    std::printf("EG: after 32 samples %.1f, held %.1f (expect 0), released %.1f (expect -10)\n", a, b, c);
    if (std::fabs(b) > 0.01 || std::fabs(c + 10) > 0.01) { std::puts("FAIL eg"); ++fails; }
    std::printf(fails ? "%d FAILED\n" : "all modulation tests passed\n", fails);
    return fails ? 1 : 0;
}
