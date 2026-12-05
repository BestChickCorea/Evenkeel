// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - tests for Echo, the send delay: timing, feedback per repeat, ping-pong, the rhythm taps, reverse,
// shimmer's pitch, freeze, ducking, staying bounded past 100% feedback, and cost. --wav DIR writes each preset.
#include "../core/Echo.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); fails += !ok; }
static const double sr = 48000;
struct Out { std::vector<float> l, r; };
static Out run(const EchoSettings& s, const std::vector<float>& inL, const std::vector<float>& inR, int total) {
    Echo e; e.prepare(sr, 512); e.set(s); e.reset(); e.prepare(sr, 512); e.set(s);
    Out o; o.l.assign(size_t(total), 0); o.r.assign(size_t(total), 0);
    std::vector<float> a(512), b(512);
    for (int p = 0; p < total; p += 512) {
        const int n = std::min(512, total - p);
        for (int i = 0; i < n; ++i) { a[size_t(i)] = size_t(p + i) < inL.size() ? inL[size_t(p + i)] : 0.f; b[size_t(i)] = size_t(p + i) < inR.size() ? inR[size_t(p + i)] : 0.f; }
        e.process(a.data(), b.data(), o.l.data() + p, o.r.data() + p, n);
    }
    return o;
}
static Out run1(const EchoSettings& s, const std::vector<float>& in, int total) { return run(s, in, in, total); }
static std::vector<float> click() { std::vector<float> x(4, 0.f); x[0] = 1.f; return x; }
static size_t peakIn(const std::vector<float>& x, size_t a, size_t b, float* v = nullptr) {
    size_t at = a; float pk = 0;
    for (size_t i = a; i < b && i < x.size(); ++i) if (std::fabs(x[i]) > pk) { pk = std::fabs(x[i]); at = i; }
    if (v) *v = pk;
    return at;
}
static double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i]; return std::sqrt(s / double(b - a)); }
static double freqOf(const std::vector<float>& x, size_t a, size_t b) {     // zero crossings
    int zc = 0; for (size_t i = a + 1; i < b; ++i) zc += (x[i - 1] < 0) != (x[i] < 0);
    return zc / 2.0 / (double(b - a) / sr);
}
static void writeWav(const std::string& path, const Out& o) {
    std::ofstream f(path, std::ios::binary);
    const uint32_t n = uint32_t(o.l.size()), bytes = n * 4;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(uint32_t(sr)); u32(uint32_t(sr) * 4); u16(4); u16(16);
    f.write("data", 4); u32(bytes);
    float peak = 1e-9f; for (size_t i = 0; i < n; ++i) peak = std::max(peak, std::max(std::fabs(o.l[i]), std::fabs(o.r[i])));
    for (size_t i = 0; i < n; ++i) { u16(uint16_t(int16_t(o.l[i] / peak * 30000))); u16(uint16_t(int16_t(o.r[i] / peak * 30000))); }
}

int main(int argc, char** argv) {
    char b[200];
    // ---- timing and feedback ----
    {
        EchoSettings s; s.mode = EchoSettings::Digital; s.timeMs = 250; s.feedback = 0.5f; s.mod = 0; s.lowCut = 10; s.highCut = 20000;
        const auto o = run1(s, click(), int(sr));
        float v1, v2;
        const size_t a = peakIn(o.l, 0, size_t(0.4 * sr), &v1), c = peakIn(o.l, size_t(0.4 * sr), size_t(0.65 * sr), &v2);
        std::snprintf(b, sizeof b, "Digital 250 ms: repeats at %.1f and %.1f ms, the second at %.2f of the first (feedback 0.5)",
                      a / sr * 1000, c / sr * 1000, v2 / v1);
        check(std::fabs(a / sr - 0.25) < 0.0005 && std::fabs(c / sr - 0.5) < 0.001 && std::fabs(v2 / v1 - 0.5) < 0.08, b);
        s.spread = 0.5f;
        const auto o2 = run1(s, click(), int(sr * 0.6));
        const size_t r = peakIn(o2.r, 0, size_t(0.45 * sr));
        std::snprintf(b, sizeof b, "spread +50%%: the right side repeats at %.1f ms (left 250)", r / sr * 1000);
        check(std::fabs(r / sr - 0.3125) < 0.001, b);
    }
    // ---- ping-pong alternates ----
    {
        EchoSettings s; s.mode = EchoSettings::PingPong; s.timeMs = 200; s.feedback = 0.7f; s.mod = 0;
        const auto o = run1(s, click(), int(sr));
        auto side = [&](double at) { const size_t a = size_t((at - 0.02) * sr), z = size_t((at + 0.02) * sr); return rms(o.l, a, z) > rms(o.r, a, z) ? 'L' : 'R'; };
        std::string seq; for (int k = 1; k <= 4; ++k) seq += side(0.2 * k);
        check(seq == "LRLR", "ping-pong: repeats go " + seq);
    }
    // ---- rhythm taps land on the pattern ----
    {
        EchoSettings s; s.mode = EchoSettings::Rhythm; s.pattern = 1; s.timeMs = 600; s.feedback = 0; s.mod = 0;   // triplets
        const auto o = run1(s, click(), int(sr * 0.7));
        std::vector<float> m(o.l.size()); for (size_t i = 0; i < m.size(); ++i) m[i] = o.l[i] + o.r[i];
        const size_t t1 = peakIn(m, size_t(0.1 * sr), size_t(0.3 * sr)), t2 = peakIn(m, size_t(0.3 * sr), size_t(0.5 * sr)), t3 = peakIn(m, size_t(0.5 * sr), size_t(0.7 * sr));
        std::snprintf(b, sizeof b, "Rhythm 'Triplets' over 600 ms: taps at %.0f, %.0f, %.0f ms (200, 400, 600)", t1 / sr * 1000, t2 / sr * 1000, t3 / sr * 1000);
        check(std::fabs(t1 / sr - 0.2) < 0.002 && std::fabs(t2 / sr - 0.4) < 0.002 && std::fabs(t3 / sr - 0.6) < 0.002, b);
    }
    // ---- reverse plays backwards: a rising sweep comes back falling ----
    {
        std::vector<float> sweep(size_t(0.3 * sr));
        double ph = 0;
        for (size_t i = 0; i < sweep.size(); ++i) { const double f = 300 + 2700 * double(i) / double(sweep.size()); ph += 2 * M_PI * f / sr; sweep[i] = float(std::sin(ph) * 0.5); }
        EchoSettings s; s.mode = EchoSettings::Reverse; s.timeMs = 400; s.feedback = 0; s.mod = 0; s.lowCut = 10; s.highCut = 20000;
        const auto o = run1(s, sweep, int(sr * 1.4));
        // where the wet is loudest, compare the pitch early and late in it
        size_t a = 0; double best = 0;
        for (size_t i = 0; i + 4800 < o.l.size(); i += 2400) { const double v = rms(o.l, i, i + 4800); if (v > best) { best = v; a = i; } }
        // the longest unbroken loud stretch of the wet signal (one reversed grain): its pitch early and late
        size_t bestOn = 0, bestLen = 0, on = 0;
        for (size_t i = 0; i + 480 < o.l.size(); i += 480) {
            const bool loud = rms(o.l, i, i + 480) > best * 0.25;
            if (loud && !on) on = i;
            if (!loud && on) { if (i - on > bestLen) { bestLen = i - on; bestOn = on; } on = 0; }
        }
        const size_t q = bestLen / 4;
        const double f1 = freqOf(o.l, bestOn + q / 2, bestOn + q * 3 / 2), f2 = freqOf(o.l, bestOn + bestLen - q * 3 / 2, bestOn + bestLen - q / 2);
        std::snprintf(b, sizeof b, "Reverse: a rising sweep comes back falling (%.0f Hz then %.0f Hz)", f1, f2);
        check(f1 > f2 * 1.1, b);
    }
    // ---- shimmer: each repeat an octave up ----
    {
        std::vector<float> tone(size_t(0.15 * sr));
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(std::sin(2 * M_PI * 220 * double(i) / sr) * 0.5 * std::sin(M_PI * double(i) / double(tone.size())));
        EchoSettings s; s.mode = EchoSettings::Shimmer; s.timeMs = 300; s.feedback = 0.9f; s.mod = 0; s.pitch = 12; s.lowCut = 10; s.highCut = 20000;
        const auto o = run1(s, tone, int(sr * 1.2));
        const double f1 = freqOf(o.l, size_t(0.33 * sr), size_t(0.42 * sr)), f2 = freqOf(o.l, size_t(0.63 * sr), size_t(0.72 * sr));
        std::snprintf(b, sizeof b, "Shimmer +12: the first repeat %.0f Hz, the next %.0f Hz (220 then 440)", f1, f2);
        check(std::fabs(f1 - 220) < 15 && std::fabs(f2 - 440) < 30, b);
    }
    // ---- freeze holds; ducking dips; past 100% stays bounded ----
    {
        std::vector<float> burst(size_t(0.5 * sr)); uint32_t z = 5; for (auto& v : burst) { z = z * 1664525 + 1013904223; v = float(int32_t(z)) / 2.147e9f * 0.3f; }
        Echo e; e.prepare(sr, 512); EchoSettings s; s.mode = EchoSettings::Digital; s.timeMs = 300; s.feedback = 0.5f; s.mod = 0; e.set(s);
        std::vector<float> l(size_t(8 * sr)), r(size_t(8 * sr)), a(512), c(512);
        for (int p = 0; p < int(l.size()); p += 512) {
            if (p >= int(0.6 * sr)) { s.freeze = true; e.set(s); }
            for (int i = 0; i < 512; ++i) a[size_t(i)] = c[size_t(i)] = size_t(p + i) < burst.size() ? burst[size_t(p + i)] : 0.f;
            e.process(a.data(), c.data(), l.data() + p, r.data() + p, 512);
        }
        const double x = rms(l, size_t(1 * sr), size_t(2 * sr)), y = rms(l, size_t(7 * sr), size_t(8 * sr));
        std::snprintf(b, sizeof b, "freeze holds the loop: %.1f dB after 6 s (feedback 0.5 would be -120 dB)", 20 * std::log10(y / x));
        check(y > x * 0.5 && y < x * 2, b);

        std::vector<float> held(size_t(2 * sr)); z = 9; for (size_t i = 0; i < held.size(); ++i) { z = z * 1664525 + 1013904223; held[i] = i < size_t(1.5 * sr) ? float(int32_t(z)) / 2.147e9f * 0.3f : 0.f; }
        EchoSettings d; d.mode = EchoSettings::Digital; d.timeMs = 200; d.feedback = 0.5f; d.mod = 0;
        const auto o0 = run1(d, held, int(2.5 * sr));
        d.duck = 1;
        const auto o1 = run1(d, held, int(2.5 * sr));
        const double during0 = rms(o0.l, size_t(0.5 * sr), size_t(1.4 * sr)), during1 = rms(o1.l, size_t(0.5 * sr), size_t(1.4 * sr));
        const double after0 = rms(o0.l, size_t(1.8 * sr), size_t(2.2 * sr)), after1 = rms(o1.l, size_t(1.8 * sr), size_t(2.2 * sr));
        std::snprintf(b, sizeof b, "ducking: echoes %.1f dB while playing, %.1f dB once it stops", 20 * std::log10(during1 / during0), 20 * std::log10(after1 / after0));
        check(during1 < during0 * 0.3 && after1 > after0 * 0.6, b);

        bool ok = true; float worst = 0;
        for (int m = 0; m < EchoSettings::NumModes; ++m) {
            EchoSettings w; w.mode = m; w.timeMs = 40; w.feedback = 1.1f; w.drive = 1; w.mod = 1; w.diffusion = 1; w.lowCut = 10; w.highCut = 20000;
            const auto o = run1(w, burst, int(15 * sr));
            for (size_t i = 0; i < o.l.size(); ++i) { ok = ok && std::isfinite(o.l[i]) && std::isfinite(o.r[i]); worst = std::max(worst, std::fabs(o.l[i])); }
        }
        std::snprintf(b, sizeof b, "feedback 110%%, full drive, every mode, 15 s: finite, peak %.1f", worst);
        check(ok && worst < 20, b);
    }
    // ---- tape glides when the time changes (pitch bends, no clicks) ----
    {
        std::vector<float> tone(size_t(3 * sr));
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(std::sin(2 * M_PI * 440 * double(i) / sr) * 0.3);
        Echo e; e.prepare(sr, 512); EchoSettings s; s.mode = EchoSettings::Tape; s.timeMs = 300; s.feedback = 0; s.mod = 0; s.drive = 0; e.set(s);
        std::vector<float> l(tone.size()), r(tone.size()), a(512);
        for (int p = 0; p < int(tone.size()); p += 512) {
            if (p >= int(1.0 * sr)) { s.timeMs = 600; e.set(s); }
            const int n = std::min(512, int(tone.size()) - p);
            for (int i = 0; i < n; ++i) a[size_t(i)] = tone[size_t(p + i)];
            e.process(a.data(), a.data(), l.data() + p, r.data() + p, n);
        }
        const double f = freqOf(l, size_t(1.05 * sr), size_t(1.25 * sr));
        float jump = 0; for (size_t i = size_t(0.9 * sr); i < size_t(1.5 * sr); ++i) jump = std::max(jump, std::fabs(l[i] - l[i - 1]));
        std::snprintf(b, sizeof b, "Tape: lengthening the time bends the pitch down (%.0f Hz from 440) with no click (largest step %.3f)", f, jump);
        check(f < 430 && jump < 0.06, b);
    }
    // ---- cost; presets ----
    {
        EchoSettings s; s.mode = EchoSettings::Shimmer; s.diffusion = 1; s.feedback = 0.8f;
        std::vector<float> x(size_t(10 * sr), 0.1f);
        const auto t0 = std::chrono::steady_clock::now();
        run1(s, x, int(10 * sr));
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::snprintf(b, sizeof b, "10 s of the heaviest mode renders in %.2f s (%.0fx real time)", secs, 10 / secs);
        check(secs < 1.5, b);
        int ok = 0;
        for (const auto& p : echoPresets()) ok += !p.name.empty() && p.description.size() > 15;
        check(ok == int(echoPresets().size()) && ok >= 16, std::to_string(ok) + " presets, each named and described");
    }
    if (argc > 2 && std::string(argv[1]) == "--wav") {
        for (const auto& p : echoPresets()) {
            std::vector<float> x(size_t(0.25 * sr));
            for (size_t i = 0; i < x.size(); ++i) { const double t = double(i) / sr; x[i] = float((std::sin(2 * M_PI * 330 * t) + 0.5 * std::sin(2 * M_PI * 495 * t)) * 0.3 * std::exp(-t * 12)); }
            EchoSettings s = p.s;
            if (p.sync) s.timeMs = float(echoDivisionBeats(p.division) * 500.0);   // at 120 bpm
            writeWav(std::string(argv[2]) + "/" + p.name + ".wav", run1(s, x, int(sr * 5)));
        }
        std::printf("      wrote %d renders\n", int(echoPresets().size()));
    }
    std::printf("%s\n", fails ? "FAILURES" : "all Echo tests passed");
    return fails ? 1 : 0;
}
