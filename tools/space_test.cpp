// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - tests for Space, the send reverb: decay time matches its setting, the tail is dense (no flutter),
// it's stereo, freeze holds, nothing blows up at extreme settings, Bloom swells, Echo wash echoes on time, and it's
// cheap enough to run. Usage: space_test [--wav DIR] (writes impulse responses of every preset).
#include "../core/Space.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); fails += !ok; }
static const double sr = 48000;

struct Out { std::vector<float> l, r; };
static Out run(const SpaceSettings& s, const std::vector<float>& in, int total) {
    Space sp; sp.prepare(sr, 512); sp.set(s);
    Out o; o.l.assign(size_t(total), 0); o.r.assign(size_t(total), 0);
    std::vector<float> zl(512), zr(512);
    for (int p = 0; p < total; p += 512) {
        const int n = std::min(512, total - p);
        for (int i = 0; i < n; ++i) zl[size_t(i)] = zr[size_t(i)] = (size_t(p + i) < in.size()) ? in[size_t(p + i)] : 0.f;
        sp.process(zl.data(), zr.data(), o.l.data() + p, o.r.data() + p, n);
    }
    return o;
}
static std::vector<float> impulse() { std::vector<float> x(1, 1.0f); return x; }
// T60 from the Schroeder integral: the slope between -5 and -25 dB, extrapolated
static double t60(const Out& o) {
    const size_t n = o.l.size();
    std::vector<double> e(n);
    double acc = 0;
    for (size_t i = n; i-- > 0;) { acc += double(o.l[i]) * o.l[i] + double(o.r[i]) * o.r[i]; e[i] = acc; }
    const double e0 = e[0];
    size_t a = 0, b = 0;
    for (size_t i = 0; i < n; ++i) { const double db = 10 * std::log10(e[i] / e0 + 1e-30); if (!a && db < -5) a = i; if (db < -25) { b = i; break; } }
    if (!a || !b) return -1;
    return double(b - a) / sr * 60.0 / 20.0;
}
// normalized echo density (Abel and Huang): 1 = Gaussian-like noise, low = sparse clicks
static double echoDensity(const std::vector<float>& x, size_t from, size_t win) {
    double m = 0; for (size_t i = from; i < from + win; ++i) m += double(x[i]) * x[i];
    const double sd = std::sqrt(m / double(win));
    int out = 0; for (size_t i = from; i < from + win; ++i) out += std::fabs(x[i]) > sd;
    return (double(out) / double(win)) / 0.3173;
}
static double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i]; return std::sqrt(s / double(b - a)); }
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
    // ---- decay time follows the setting ----
    for (float want : {1.0f, 3.0f, 8.0f}) {
        SpaceSettings s; s.decay = want; s.predelayMs = 0; s.highCut = 20000; s.lowCut = 10;
        const auto o = run(s, impulse(), int(sr * (want * 1.5 + 1)));
        const double got = t60(o);
        char b[160]; std::snprintf(b, sizeof b, "Hall decay %.0f s measures %.2f s (within 25%%)", want, got);
        check(got > want * 0.75 && got < want * 1.25, b);
    }
    // ---- the presets' own tone controls don't cut the decay short (mid frequencies ring the full decay) ----
    for (const char* name : {"Concert hall", "Cathedral", "Ghost choir"}) {
        for (const auto& p : spacePresets()) if (p.name == name) {
            std::vector<float> tone(static_cast<size_t>(0.3 * sr));
            for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(std::sin(2 * M_PI * 700 * double(i) / sr) * 0.3);
            auto s2 = p.s; s2.predelayMs = 0;
            const auto o = run(s2, tone, int(sr * (p.s.decay * 1.4 + 1)));
            const double got = t60(o);
            char b[200]; std::snprintf(b, sizeof b, "%s: a 700 Hz note rings %.1f s (decay set to %.1f s, with the preset's low and high cut)", name, got, p.s.decay);
            check(got > p.s.decay * 0.7 && got < p.s.decay * 1.3, b);
        }
    }
    // ---- a dense tail, from early on ----
    {
        SpaceSettings s; s.decay = 3; s.predelayMs = 0;
        const auto o = run(s, impulse(), int(sr * 1));
        const double d1 = echoDensity(o.l, size_t(0.1 * sr), 2048), d2 = echoDensity(o.l, size_t(0.3 * sr), 2048);
        char b[160]; std::snprintf(b, sizeof b, "echo density 1.0 = noise-like: %.2f at 100 ms, %.2f at 300 ms", d1, d2);
        check(d1 > 0.8 && d2 > 0.9, b);
    }
    // ---- stereo, and width 0 = mono ----
    {
        std::vector<float> noise(static_cast<size_t>(sr)); uint32_t z = 1; for (auto& v : noise) { z = z * 1664525 + 1013904223; v = float(int32_t(z)) / 2.147e9f; }
        SpaceSettings s; s.decay = 2;
        auto corr = [&](const Out& o) { double lr = 0, ll = 0, rr = 0; for (size_t i = size_t(0.5 * sr); i < size_t(1.5 * sr); ++i) { lr += double(o.l[i]) * o.r[i]; ll += double(o.l[i]) * o.l[i]; rr += double(o.r[i]) * o.r[i]; } return lr / std::sqrt(ll * rr + 1e-30); };
        const double c1 = corr(run(s, noise, int(2 * sr)));
        s.width = 0;
        const double c0 = corr(run(s, noise, int(2 * sr)));
        char b[160]; std::snprintf(b, sizeof b, "stereo: left/right correlation %.2f at full width, %.2f at width 0", c1, c0);
        check(std::fabs(c1) < 0.4 && c0 > 0.99, b);
    }
    // ---- every mode stays bounded at extreme settings, with loud input ----
    {
        bool ok = true;
        for (int m = 0; m < SpaceSettings::NumModes; ++m) {
            SpaceSettings s; s.mode = m; s.size = 1; s.decay = 100; s.density = 1; s.modDepth = 1; s.modRate = 1; s.echoFeedback = 0.95f;
            s.highCut = 20000; s.lowCut = 10; s.echoMs = 30;
            std::vector<float> loud(size_t(10 * sr)); uint32_t z = 7; for (auto& v : loud) { z = z * 1664525 + 1013904223; v = float(int32_t(z)) / 2.147e9f; }
            const auto o = run(s, loud, int(20 * sr));
            float peak = 0; bool fin = true;
            for (size_t i = 0; i < o.l.size(); ++i) { fin = fin && std::isfinite(o.l[i]) && std::isfinite(o.r[i]); peak = std::max(peak, std::fabs(o.l[i])); }
            std::printf("      %-10s peak %.1f over 20 s of full-scale noise at decay 100 s\n", spaceModeName(m), peak);
            ok = ok && fin && peak < 40;
        }
        check(ok, "every mode stays finite and bounded at the most extreme settings");
    }
    // ---- freeze holds the tail ----
    {
        std::vector<float> noise(static_cast<size_t>(sr)); uint32_t z = 3; for (auto& v : noise) { z = z * 1664525 + 1013904223; v = float(int32_t(z)) / 2.147e9f * 0.3f; }
        Space sp; sp.prepare(sr, 512); SpaceSettings s; s.decay = 4; sp.set(s);
        std::vector<float> l(size_t(12 * sr)), r(size_t(12 * sr)), zl(512), zr(512);
        for (int p = 0; p < int(l.size()); p += 512) {
            if (p >= int(sr)) { s.freeze = true; sp.set(s); }
            for (int i = 0; i < 512; ++i) zl[size_t(i)] = zr[size_t(i)] = size_t(p + i) < noise.size() ? noise[size_t(p + i)] : 0.f;
            sp.process(zl.data(), zr.data(), l.data() + p, r.data() + p, 512);
        }
        const double a = rms(l, size_t(1.5 * sr), size_t(2.5 * sr)), b = rms(l, size_t(10.5 * sr), size_t(11.5 * sr));
        char t[160]; std::snprintf(t, sizeof t, "freeze holds the tail: %.1f dB after 9 s (a 4 s decay would be -135 dB)", 20 * std::log10(b / a));
        check(b > a * 0.5 && b < a * 2, t);
    }
    // ---- Bloom swells; Echo wash echoes on time ----
    {
        auto peakTime = [](const Out& o) { size_t w = size_t(0.02 * sr), best = 0; double bv = 0; for (size_t i = 0; i + w < o.l.size(); i += w) { const double v = rms(o.l, i, i + w); if (v > bv) { bv = v; best = i; } } return double(best) / sr; };
        SpaceSettings h; h.decay = 4; h.predelayMs = 0;
        SpaceSettings bl = h; bl.mode = SpaceSettings::Bloom; bl.size = 0.8f;
        const double th = peakTime(run(h, impulse(), int(2 * sr))), tb = peakTime(run(bl, impulse(), int(2 * sr)));
        char b[160]; std::snprintf(b, sizeof b, "Bloom swells: loudest at %.0f ms (Hall at %.0f ms)", tb * 1000, th * 1000);
        check(tb > th + 0.08, b);
        SpaceSettings e; e.mode = SpaceSettings::EchoWash; e.echoMs = 300; e.predelayMs = 0; e.decay = 0.5f; e.echoFeedback = 0.5f; e.density = 0;
        const auto o = run(e, impulse(), int(1 * sr));
        size_t at = 0; float pk = 0;
        for (size_t i = size_t(0.2 * sr); i < size_t(0.45 * sr); ++i) if (std::fabs(o.l[i]) + std::fabs(o.r[i]) > pk) { pk = std::fabs(o.l[i]) + std::fabs(o.r[i]); at = i; }
        std::snprintf(b, sizeof b, "Echo wash: the first echo at %.0f ms (set to 300)", double(at) / sr * 1000);
        check(std::fabs(double(at) / sr - 0.3) < 0.01, b);
    }
    // ---- Shimmer adds the octave above ----
    {
        std::vector<float> tone(static_cast<size_t>(0.5 * sr));
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(std::sin(2 * M_PI * 330 * double(i) / sr) * 0.3);
        auto band = [&](const Out& o, double f) {                // energy near f in 3-4 s (Goertzel)
            const double w = 2 * M_PI * f / sr; double s0, s1 = 0, s2 = 0;
            for (size_t i = size_t(3 * sr); i < size_t(4 * sr); ++i) { s0 = o.l[i] + 2 * std::cos(w) * s1 - s2; s2 = s1; s1 = s0; }
            return s1 * s1 + s2 * s2 - 2 * std::cos(w) * s1 * s2;
        };
        SpaceSettings h; h.mode = SpaceSettings::Bloom; h.decay = 10; h.highCut = 12000;
        SpaceSettings sh = h; sh.mode = SpaceSettings::Shimmer; sh.echoFeedback = 0.6f;
        const auto oh = run(h, tone, int(4 * sr)), os = run(sh, tone, int(4 * sr));
        const double rh = band(oh, 660) / band(oh, 330), rs = band(os, 660) / band(os, 330);
        char b[160]; std::snprintf(b, sizeof b, "Shimmer: the octave above (660 Hz) is %.0f dB stronger relative to the note than without", 10 * std::log10(rs / rh));
        check(rs > rh * 10, b);
    }
    // ---- the return at 100% comes back near the level sent ----
    {
        std::vector<float> burst(static_cast<size_t>(6 * sr)); uint32_t z = 11; float lp = 0;
        for (size_t i = 0; i < burst.size(); ++i) { z = z * 1664525 + 1013904223; lp = 0.9f * lp + 0.1f * float(int32_t(z)) / 2.147e9f; burst[i] = (i / size_t(sr / 2)) % 2 ? 0.f : lp * 3; }
        double lo = 99, hi = -99;
        for (const auto& p : spacePresets()) {
            const auto o = run(p.s, burst, int(burst.size()));
            const double db = 20 * std::log10(rms(o.l, size_t(sr), burst.size()) / rms(burst, 0, burst.size()));
            lo = std::min(lo, db); hi = std::max(hi, db);
        }
        char b[160]; std::snprintf(b, sizeof b, "every preset at return 100%% comes back between %.1f and %+.1f dB of the level sent", lo, hi);
        check(lo > -9 && hi < 9, b);
    }
    // ---- cost ----
    {
        SpaceSettings s; s.mode = SpaceSettings::Abyss; s.decay = 30;
        std::vector<float> noise(size_t(10 * sr), 0.1f);
        const auto t0 = std::chrono::steady_clock::now();
        run(s, noise, int(10 * sr));
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        char b[160]; std::snprintf(b, sizeof b, "10 s of the heaviest mode renders in %.2f s (%.0fx real time)", secs, 10 / secs);
        check(secs < 2.0, b);
    }
    // ---- presets ----
    {
        int ok = 0;
        for (const auto& p : spacePresets()) ok += !p.name.empty() && p.description.size() > 15 && p.mix > 0;
        check(ok == int(spacePresets().size()) && ok >= 12, std::to_string(ok) + " presets, each named and described");
    }
    if (argc > 2 && std::string(argv[1]) == "--wav") {
        for (const auto& p : spacePresets()) {
            std::vector<float> x(size_t(0.3 * sr));                            // a short chord-ish burst
            for (size_t i = 0; i < x.size(); ++i) { const double t = double(i) / sr; x[i] = float((std::sin(2 * M_PI * 220 * t) + std::sin(2 * M_PI * 277.2 * t) + std::sin(2 * M_PI * 329.6 * t)) * 0.2 * std::exp(-t * 6)); }
            const auto o = run(p.s, x, int(sr * std::min(12.0, 2.0 + p.s.decay * 0.6)));
            std::string fn = std::string(argv[2]) + "/" + p.name + ".wav";
            writeWav(fn, o);
        }
        std::printf("      wrote %d renders to %s\n", int(spacePresets().size()), argv[2]);
    }
    std::printf("%s\n", fails ? "FAILURES" : "all Space tests passed");
    return fails ? 1 : 0;
}
