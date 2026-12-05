// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - tests for the FX buses: every effect type's controls are well described, each effect does what it says,
// a slot's mix, chains in series, empty buses, going idle when silent (and not cutting tails or a freeze), and presets.
#include "../core/FxRack.h"
#include "../core/Dynamics.h"
#include "../core/Mastering.h"
#include <cmath>
#include <algorithm>
#include <complex>
#include <random>
#include <cstdio>
#include <string>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); fails += !ok; }
static const double sr = 48000;
static std::array<float, kFxValues> defaults(int t) { std::array<float, kFxValues> a{}; const auto& p = fxParams(t); for (size_t i = 0; i < p.size(); ++i) a[i] = p[i].def; return a; }
struct Out { std::vector<float> l, r; };
static Out runBus(FxBus& b, const std::vector<float>& in, int total) {
    Out o; o.l.assign(size_t(total), 0); o.r.assign(size_t(total), 0);
    for (int p = 0; p < total; p += 256) {
        const int n = std::min(256, total - p);
        for (int i = 0; i < n; ++i) o.l[size_t(p + i)] = o.r[size_t(p + i)] = size_t(p + i) < in.size() ? in[size_t(p + i)] : 0.f;
        b.process(o.l.data() + p, o.r.data() + p, n);
    }
    return o;
}
static double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i]; return std::sqrt(s / double(b - a)); }
static std::vector<float> noise(double secs, float amp = 0.3f) { std::vector<float> x(size_t(secs * sr)); uint32_t z = 3; for (auto& v : x) { z = z * 1664525 + 1013904223; v = float(int32_t(z)) / 2.147e9f * amp; } return x; }
// level in a band (Goertzel over a window)
static double band(const std::vector<float>& x, size_t a, size_t n, double f) {
    const double w = 2 * M_PI * f / sr; double s1 = 0, s2 = 0;
    for (size_t i = a; i < a + n; ++i) { const double s0 = x[i] + 2 * std::cos(w) * s1 - s2; s2 = s1; s1 = s0; }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - 2 * std::cos(w) * s1 * s2)) / double(n);
}

int main() {
    char b[200];
    // ---- every type describes its controls ----
    {
        bool ok = true; std::string bad;
        for (int t = 1; t < FxNumTypes; ++t) {
            const auto& p = fxParams(t);
            const auto m = fxMainParams(t);
            ok = ok && p.size() <= size_t(kFxValues) && m[0] >= 0 && m[1] >= 0 && m[2] >= 0;
            for (const auto& d : p) {
                const float n = fxToNorm(d, d.def), back = fxToValue(d, n);
                const bool rt = std::fabs(back - d.def) <= 1e-3f * std::max(1.f, std::fabs(d.hi - d.lo));
                if (!rt || d.name.empty() || d.tip.size() < 10 || fxValueText(d, d.def).empty()) { ok = false; bad += std::string(fxTypeName(t)) + "." + d.id + " "; }
                if (d.centre > 0 && std::fabs(fxToValue(d, 0.5f) - d.centre) > 0.01f * d.centre) { ok = false; bad += d.id + "(centre) "; }
            }
        }
        check(ok, "every effect type: up to 20 controls, three main ones, each named, explained, and its value round-trips " + bad);
    }
    // ---- each effect is heard, and stays finite at its extremes ----
    {
        bool ok = true;
        for (int t = 1; t < FxNumTypes; ++t) {
            FxBus bus; bus.prepare(sr, 256);
            auto v = defaults(t);
            bus.setSlot(0, t, v.data(), 1.f, 120);
            const auto in = noise(1.0);
            const auto o = runBus(bus, in, int(2 * sr));
            const double level = rms(o.l, size_t(0.2 * sr), size_t(0.9 * sr));
            // extremes: every control at its top
            FxBus hot; hot.prepare(sr, 256);
            std::array<float, kFxValues> hi{};
            const auto& p = fxParams(t);
            for (size_t i = 0; i < p.size(); ++i) hi[i] = p[i].unit == FxParamDef::Toggle ? p[i].lo : p[i].hi;   // (freeze off: let sound in)
            hot.setSlot(0, t, hi.data(), 1.f, 120);
            const auto oh = runBus(hot, noise(3.0, 0.9f), int(8 * sr));
            float pk = 0; bool fin = true;
            for (size_t i = 0; i < oh.l.size(); ++i) { fin = fin && std::isfinite(oh.l[i]) && std::isfinite(oh.r[i]); pk = std::max(pk, std::fabs(oh.l[i])); }
            std::printf("      %-8s wet level %.3f (noise in at 0.17); every control at its top: peak %.1f\n", fxTypeName(t), level, pk);
            ok = ok && level > 0.02 && fin && pk < 40;
        }
        check(ok, "every effect type is heard, and stays finite and bounded with every control at its top");
    }
    // ---- chorus, flanger and phaser move: the spectrum changes over time ----
    for (int t : {FxChorus, FxFlanger, FxPhaser}) {
        FxBus bus; bus.prepare(sr, 256);
        auto v = defaults(t);
        v[0] = 1.0f;                                                        // 1 Hz, so a second shows a full sweep
        bus.setSlot(0, t, v.data(), 0.5f, 120);
        const auto o = runBus(bus, noise(2.0), int(2 * sr));
        // the level at 1.5 kHz in short windows across a second: a moving notch or comb makes it swing
        double lo = 1e9, hi = 0;
        for (int k = 0; k < 20; ++k) { const double e = band(o.l, size_t(0.5 * sr) + size_t(k) * 2400, 2048, 1500); lo = std::min(lo, e); hi = std::max(hi, e); }
        std::snprintf(b, sizeof b, "%s moves: the level at 1.5 kHz swings %.1f dB across one sweep", fxTypeName(t), 20 * std::log10(hi / lo));
        check(hi / lo > 2.0, b);
    }
    // ---- a slot's mix; an empty bus; chains in series ----
    {
        FxBus dry; dry.prepare(sr, 256);
        auto v = defaults(FxEcho);
        dry.setSlot(0, FxEcho, v.data(), 0.f, 120);
        const auto in = noise(0.5);
        const auto o = runBus(dry, in, int(0.5 * sr));
        double diff = 0; for (size_t i = 0; i < in.size(); ++i) diff = std::max(diff, double(std::fabs(o.l[i] - in[i])));
        check(diff < 1e-6, "a slot at mix 0 passes the sound through untouched");
        FxBus empty; empty.prepare(sr, 256);
        const auto oe = runBus(empty, in, int(0.5 * sr));
        check(rms(oe.l, 0, oe.l.size()) == 0, "an empty bus returns nothing (it doesn't double the dry sound)");
        auto e = defaults(FxEcho), s = defaults(FxSpace);
        e[4] = 0; e[5] = 250; e[0] = 0.3f;                                  // echo: 250 ms, free
        FxBus a1; a1.prepare(sr, 256); a1.setSlot(0, FxEcho, e.data(), 1.f, 120); a1.setSlot(1, FxSpace, s.data(), 1.f, 120);
        FxBus a2; a2.prepare(sr, 256); a2.setSlot(0, FxSpace, s.data(), 1.f, 120); a2.setSlot(1, FxEcho, e.data(), 1.f, 120);
        FxBus a3; a3.prepare(sr, 256); a3.setSlot(1, FxEcho, e.data(), 1.f, 120);   // in the middle slot, alone
        std::vector<float> click(4, 0.f); click[0] = 1;
        const auto o1 = runBus(a1, click, int(sr)), o2 = runBus(a2, click, int(sr)), o3 = runBus(a3, click, int(sr));
        double d12 = 0; for (size_t i = 0; i < o1.l.size(); ++i) d12 += std::fabs(o1.l[i] - o2.l[i]);
        size_t at = 0; float pk = 0; for (size_t i = 0; i < size_t(0.4 * sr); ++i) if (std::fabs(o3.l[i]) > pk) { pk = std::fabs(o3.l[i]); at = i; }
        std::snprintf(b, sizeof b, "chains: Echo then Space differs from Space then Echo; an Echo alone in slot 2 repeats at %.0f ms (250)", at / sr * 1000);
        check(d12 > 1 && std::fabs(at / sr - 0.25) < 0.002, b);
    }
    // ---- idle when silent, without cutting a long tail or a freeze ----
    {
        auto s = defaults(FxSpace); s[0] = 20;                              // a 20 s decay
        FxBus bus; bus.prepare(sr, 256); bus.setSlot(0, FxSpace, s.data(), 1.f, 120);
        const auto o = runBus(bus, noise(0.5), int(12 * sr));
        const double tail8 = rms(o.l, size_t(8 * sr), size_t(9 * sr));
        std::snprintf(b, sizeof b, "a 20 s tail still rings 8 s after the input stops (%.1f dB under the input), not cut by idling", 20 * std::log10(tail8 / 0.17));
        check(tail8 > 1e-3, b);
        auto e = defaults(FxEcho); e[0] = 0.3f;
        FxBus short1; short1.prepare(sr, 256); short1.setSlot(0, FxEcho, e.data(), 1.f, 120);
        runBus(short1, noise(0.3), int(10 * sr));
        check(short1.idle(), "a bus goes idle (stops working) a few seconds after its echoes have died");
        auto f = defaults(FxSpace); f[12] = 1;                              // frozen
        FxBus fr; fr.prepare(sr, 256); fr.setSlot(0, FxSpace, s.data(), 1.f, 120);
        std::vector<float> buf(size_t(12 * sr));
        auto in = noise(1.0);
        for (int p = 0; p < int(buf.size()); p += 256) {
            if (p >= int(sr) && p < int(sr) + 256) fr.setSlot(0, FxSpace, f.data(), 1.f, 120);
            std::vector<float> l(256), r(256);
            for (int i = 0; i < 256; ++i) l[size_t(i)] = r[size_t(i)] = size_t(p + i) < in.size() ? in[size_t(p + i)] : 0.f;
            fr.process(l.data(), r.data(), 256);
            for (int i = 0; i < 256 && p + i < int(buf.size()); ++i) buf[size_t(p + i)] = l[size_t(i)];
        }
        const double held = rms(buf, size_t(10 * sr), size_t(11 * sr)), start = rms(buf, size_t(1.5 * sr), size_t(2.5 * sr));
        std::snprintf(b, sizeof b, "a frozen tail never idles: %.1f dB after 9 s", 20 * std::log10(held / start));
        check(!fr.idle() && held > start * 0.4, b);
    }
    // ---- presets ----
    {
        bool ok = true; int count[FxNumTypes]{};
        for (const auto& p : fxPresets()) {
            ++count[p.type];
            const auto& d = fxParams(p.type);
            for (size_t i = 0; i < d.size(); ++i) ok = ok && p.v[i] >= d[i].lo - 1e-4f && p.v[i] <= d[i].hi + 1e-4f;
            ok = ok && !p.name.empty() && p.description.size() > 10;
        }
        std::snprintf(b, sizeof b, "presets: %d Space, %d Echo, %d Chorus, %d Flanger, %d Phaser; every value within its control's range",
                      count[FxSpace], count[FxEcho], count[FxChorus], count[FxFlanger], count[FxPhaser]);
        check(ok && count[FxChorus] >= 3 && count[FxFlanger] >= 3 && count[FxPhaser] >= 3, b);
    }
    {
        // ---- on a send, chorus / flanger / phaser start at 100% wet: the dry is already in the mix. Measured as it plays
        // there (dry + return x bus), on noise, as how far a 1.5 kHz band swings: 100% wet sweeps clearly deeper than half ----
        auto swing = [] (int preset, float mix, float ret) {
            FxBus b; b.prepare (48000, 256);
            const auto& pr = fxPresets()[size_t (preset)];
            b.setSlot (0, pr.type, pr.v.data(), mix, 120);
            std::mt19937 rng (1); std::normal_distribution<float> nd (0, 0.1f);
            const double w0 = 2 * M_PI * 1500 / 48000, al = std::sin (w0) / 8, a0 = 1 + al;
            const double b0 = al / a0, b2 = -al / a0, a1 = -2 * std::cos (w0) / a0, a2 = (1 - al) / a0;
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0, lo = 1e9, hi = -1e9, e = 0;
            float L[256], R[256], D[256];
            for (int blk = 0, cnt = 0; blk < 48000 * 8 / 256; ++blk) {
                for (int i = 0; i < 256; ++i) { D[i] = nd (rng); L[i] = R[i] = D[i]; }
                b.process (L, R, 256);
                for (int i = 0; i < 256; ++i) { const double x = D[i] + ret * L[i], y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x; y2 = y1; y1 = y; e += y * y; }
                if (++cnt == 8) { if (blk > 48000 * 2 / 256) { const double db = 10 * std::log10 (e + 1e-12); lo = std::min (lo, db); hi = std::max (hi, db); } e = 0; cnt = 0; }
            }
            return hi - lo;
        };
        for (const char* name : { "Jet plane", "Classic swirl", "Metallic", "Deep twelve" }) {
            int k = -1;
            for (int i = 0; i < int (fxPresets().size()); ++i) if (fxPresets()[size_t (i)].name == name) k = i;
            const double half = swing (k, 0.5f, 0.5f), full = swing (k, 1.0f, 1.0f);
            std::printf ("      %-14s band swing: half mix at return 50%% %.1f dB, 100%% wet at return 100%% %.1f dB\n", name, half, full);
            check (full > half + 3.0, (std::string (name) + ": the send way's starting settings sweep deeper").c_str());
        }
        check (fxTypeDefaultMix (FxFlanger, false) == 1.0f && fxTypeDefaultMix (FxFlanger, true) == 0.5f
               && fxTypeDefaultMix (FxSpace, true) < 0.5f, "starting mixes: 100% on a send; half (modulation) or 30% (reverb, delay) on an insert");
    }
    {
        // ---- dynamics: the compressor, the limiter, the master meter ----
        const double sr = 48000;
        auto sine = [&](float amp, int n, std::vector<float>& l, std::vector<float>& r) {
            l.resize(size_t(n)); r.resize(size_t(n));
            for (int i = 0; i < n; ++i) l[size_t(i)] = r[size_t(i)] = amp * float(std::sin(2 * 3.14159265358979 * 997.0 * i / sr));
        };
        auto peakDb = [](const std::vector<float>& x, size_t from) { float p = 0; for (size_t i = from; i < x.size(); ++i) p = std::max(p, std::fabs(x[i])); return 20 * std::log10(std::max(p, 1e-9f)); };
        std::vector<float> l, r;
        // compressor: -6 dBFS into -18 dB at 4:1, hard knee: settles at -18 + 12 / 4 = -15 dBFS
        {
            evk::Compressor c; c.prepare(sr);
            evk::CompSettings cs; cs.threshold = -18; cs.ratio = 4; cs.knee = 0; cs.attack = 5; cs.release = 100; c.set(cs);
            sine(std::pow(10.f, -6.f / 20.f), 48000, l, r);
            c.process(l.data(), r.data(), int(l.size()));
            const float out = peakDb(l, 36000);
            std::printf("      compressor: -6 dBFS in, -18 dB 4:1 -> %.2f dBFS out (want -15), reducing %.2f dB\n", out, c.reduction());
            check(std::abs(out - (-15.f)) < 0.6f && std::abs(c.reduction() - 9.f) < 0.6f, "the compressor turns -6 dBFS down to -15 at a -18 dB threshold, 4:1");
            evk::CompSettings quiet = cs; quiet.threshold = 0; c.set(quiet); c.reset();
            sine(0.25f, 24000, l, r);
            c.process(l.data(), r.data(), int(l.size()));
            check(std::abs(peakDb(l, 12000) - 20 * std::log10(0.25f)) < 0.05f, "below its threshold it leaves the sound alone");
        }
        // limiter: +12 dB into a -1 dB ceiling: nothing over the ceiling, the level held there
        {
            evk::Limiter lim; lim.prepare(sr);
            evk::LimiterSettings ls; ls.drive = 12; ls.ceiling = -1; ls.release = 50; lim.set(ls);
            sine(0.7f, 48000, l, r);
            // with a sudden jump halfway (the lookahead must catch it)
            for (size_t i = 24000; i < l.size(); ++i) { l[i] *= 1.4f; r[i] *= 1.4f; }
            lim.process(l.data(), r.data(), int(l.size()));
            const float over = peakDb(l, 0), held = peakDb(l, 40000);
            std::printf("      limiter: +12 dB drive, -1 dB ceiling -> peak %.3f dBFS, settled %.2f dBFS, reducing %.1f dB\n", over, held, lim.reduction());
            check(over <= -1.0f + 1e-4f && held > -1.6f, "the limiter never goes over its ceiling and holds the level just under it");
        }
        // the master meter: a 997 Hz sine at -20 dBFS in both sides reads -20.0 LUFS (BS.1770's calibration: 0 dBFS in both sides is 0 LUFS)
        {
            evk::MasterMeter m; m.prepare(sr);
            sine(0.1f, 48000 * 4, l, r);
            for (size_t i = 0; i < l.size(); i += 512) m.process(l.data() + i, r.data() + i, int(std::min<size_t>(512, l.size() - i)));
            std::printf("      meter: -20 dBFS sine -> peak %.2f dBFS, RMS %.2f dBFS, momentary %.2f LUFS, short-term %.2f LUFS\n",
                        20 * std::log10(m.peak[0].load()), 20 * std::log10(m.rms[0].load()), m.momentary.load(), m.shortTerm.load());
            check(std::abs(m.shortTerm.load() + 20.f) < 0.3f && std::abs(m.momentary.load() + 20.f) < 0.3f, "loudness: a -20 dBFS 1 kHz sine reads -20 LUFS");
            check(std::abs(20 * std::log10(m.rms[0].load()) - (-23.01f)) < 0.2f && std::abs(20 * std::log10(m.peak[0].load()) + 20) < 0.3f, "peak -20 dBFS, RMS 3 dB under it");
            check(m.overs[0].load() == 0, "no clip at -20 dBFS");
            sine(1.2f, 4800, l, r);
            m.process(l.data(), r.data(), 4800);
            check(m.overs[0].load() > 0 && m.overs[1].load() > 0, "the clip lights count samples at full scale");
        }
        // the Compressor effect on an FX bus
        {
            evk::FxBus bus; bus.prepare(sr, 512);
            float v[evk::kFxValues]{};
            const auto& d = evk::fxParams(evk::FxCompressor);
            for (size_t i = 0; i < d.size(); ++i) v[i] = d[i].def;
            v[0] = -30; v[1] = 10;
            bus.setSlot(0, evk::FxCompressor, v, 1.0f, 120);
            sine(0.5f, 48000, l, r);
            for (size_t i = 0; i < l.size(); i += 512) bus.process(l.data() + i, r.data() + i, 512);
            const float out = peakDb(l, 40000);
            std::printf("      Compressor effect: -6 dBFS through -30 dB 10:1 -> %.1f dBFS\n", out);
            check(out < -20 && out > -32 && std::string(evk::fxTypeName(evk::FxCompressor)) == "Compressor", "the FX buses have a Compressor that turns loud sound down");
        }
        // keyed on a part (a sidechain): a steady pad through it ducks when the key (a kick on part 10) hits
        {
            evk::FxBus bus; bus.prepare(sr, 512);
            float v[evk::kFxValues]{};
            const auto& d = evk::fxParams(evk::FxCompressor);
            for (size_t i = 0; i < d.size(); ++i) v[i] = d[i].def;
            v[0] = -30; v[1] = 10; v[2] = 0.5f; v[3] = 150; v[5] = 0; v[6] = 10; v[7] = 1;      // key: part 10's lows
            bus.setSlot(0, evk::FxCompressor, v, 1.0f, 120);
            std::vector<float> kick(512, 0.f), none(512, 0.f);
            for (int i = 0; i < 512; ++i) kick[size_t(i)] = 0.8f * float(std::sin(2 * 3.14159265358979 * 55.0 * i / sr));   // a low thump
            const float* keysOn[16]{}; const float* keysOff[16]{};
            for (int c = 0; c < 16; ++c) { keysOn[c] = none.data(); keysOff[c] = none.data(); }
            keysOn[9] = kick.data();
            auto level = [&](const float* const* keys) {
                float pk = 0;
                for (int b = 0; b < 20; ++b) {
                    std::vector<float> L(512), R(512);
                    for (int i = 0; i < 512; ++i) L[size_t(i)] = R[size_t(i)] = 0.25f * float(std::sin(2 * 3.14159265358979 * 440.0 * (b * 512 + i) / sr));
                    bus.setKeys(keys); bus.process(L.data(), R.data(), 512); bus.setKeys(nullptr);
                    if (b >= 10) for (float x : L) pk = std::max(pk, std::fabs(x));
                }
                return 20 * std::log10(std::max(pk, 1e-9f));
            };
            const float free = level(keysOff), ducked = level(keysOn);
            std::printf("      Compressor keyed on part 10's lows: a -12 dBFS pad stays at %.1f dBFS with the key quiet, %.1f dBFS while the kick plays\n", free, ducked);
            check(free > -13 && ducked < free - 6, "the Compressor effect can listen to a part (a sidechain): the pad ducks under the kick");
        }
    }
    {
        // ---- mastering: loudness (EBU R128), true peak, correlation, EQ, stereo, saturation ----
        const double sr = 48000;
        const double tau = 2 * 3.14159265358979;
        auto feed = [&](evk::MasterMeter& m, float amp, double seconds, bool opposite = false, double hz = 997) {
            const int n = int(seconds * sr);
            std::vector<float> l(512), r(512);
            for (int done = 0; done < n; done += 512) {
                for (int i = 0; i < 512; ++i) { l[size_t(i)] = amp * float(std::sin(tau * hz * (done + i) / sr)); r[size_t(i)] = opposite ? -l[size_t(i)] : l[size_t(i)]; }
                m.process(l.data(), r.data(), 512);
            }
        };
        const float a20 = 0.1f, a30 = 0.0316228f, a40 = 0.01f;
        {
            evk::MasterMeter m; m.prepare(sr);
            feed(m, a20, 10); feed(m, a40, 10);
            std::printf("      loudness: 10 s at -20 then 10 s at -40 -> integrated %.2f LUFS (the quiet part gated out), range %.1f LU\n", m.integrated.load(), m.range.load());
            check(std::abs(m.integrated.load() + 20.f) < 0.2f, "integrated loudness gates out what's 10 LU under the rest (EBU R128): -20 LUFS");
        }
        {
            evk::MasterMeter m; m.prepare(sr);
            feed(m, a20, 20); feed(m, a30, 20);
            std::printf("      loudness: 20 s at -20 then 20 s at -30 -> integrated %.2f LUFS, range %.1f LU\n", m.integrated.load(), m.range.load());
            check(std::abs(m.range.load() - 10.f) < 1.0f, "loudness range: a song 10 dB apart in two halves reads about 10 LU");
            check(std::abs(m.integrated.load() - float(-0.691 + 10 * std::log10((std::pow(10, (-20 + 0.691) / 10) * 1 + std::pow(10, (-30 + 0.691) / 10)) / 2))) < 0.4f,
                  "and its integrated loudness is the energy average of the two halves");
            m.resetLoudness = true;
            feed(m, a40, 5);
            check(std::abs(m.integrated.load() + 40.f) < 0.3f, "Reset starts the integrated measure again");
        }
        {
            // a sine at a quarter of the sample rate, its peaks between the samples: the samples read -3 dB, true peak 0 dB
            evk::MasterMeter m; m.prepare(sr);
            std::vector<float> l(4800), r(4800);
            for (int i = 0; i < 4800; ++i) l[size_t(i)] = r[size_t(i)] = float(std::sin(tau * 0.25 * i + tau / 8));
            m.process(l.data(), r.data(), 4800);
            const float sp = 20 * std::log10(m.peak[0].load()), tp = 20 * std::log10(m.truePeakMax.load());
            std::printf("      true peak: a sine at fs/4 between its samples: sample peak %.2f dBFS, true peak %.2f dBTP\n", sp, tp);
            check(sp < -2.8f && std::abs(tp) < 0.4f, "true peak finds the peak between the samples (BS.1770 annex 2)");
            evk::Limiter lim; lim.prepare(sr);
            evk::LimiterSettings ls; ls.ceiling = -1; ls.drive = 3; ls.truePeak = true; lim.set(ls);
            for (int i = 0; i < 4800; ++i) l[size_t(i)] = r[size_t(i)] = 0.7f * float(std::sin(tau * 0.25 * i + tau / 8));
            lim.process(l.data(), r.data(), 4800);
            evk::MasterMeter m2; m2.prepare(sr); m2.process(l.data() + 480, r.data() + 480, 4320);
            const float tp2 = 20 * std::log10(m2.truePeakMax.load());
            std::printf("      true-peak limiter at -1 dBTP: out %.2f dBTP\n", tp2);
            check(tp2 < -0.8f, "the limiter in true-peak mode keeps the true peak under its ceiling");
        }
        {
            evk::MasterMeter m; m.prepare(sr);
            feed(m, a20, 1);
            const float same = m.correlation.load();
            feed(m, a20, 2, true);
            const float opp = m.correlation.load();
            std::printf("      correlation: left = right %.2f, left = -right %.2f\n", same, opp);
            check(same > 0.99f && opp < -0.99f, "correlation: +1 for the same both sides, -1 for opposed");
        }
        {
            evk::EqSettings e; e.lowCut = 30; e.lowFreq = 100; e.lowGain = 6; e.bell1Freq = 1000; e.bell1Gain = -4; e.bell1Q = 1; e.highFreq = 10000; e.highGain = 3;
            const double at10 = evk::MasterEq::responseDb(e, 10, sr), at1k = evk::MasterEq::responseDb(e, 1000, sr), at60 = evk::MasterEq::responseDb(e, 60, sr),
                         at18k = evk::MasterEq::responseDb(e, 18000, sr);
            std::printf("      EQ: 10 Hz %.1f dB, 60 Hz %.1f, 1 kHz %.1f, 18 kHz %.1f\n", at10, at60, at1k, at18k);
            check(at10 < -30 && std::abs(at1k + 4) < 0.6 && at60 > 3 && std::abs(at18k - 3) < 0.8, "the master EQ: low cut, shelves and a bell where they're set");
            evk::MasterEq q; q.prepare(sr); q.set(e);
            std::vector<float> l(48000), r(48000);
            for (int i = 0; i < 48000; ++i) l[size_t(i)] = r[size_t(i)] = 0.1f * float(std::sin(tau * 1000 * i / sr));
            q.process(l.data(), r.data(), 48000);
            float pk = 0; for (int i = 24000; i < 48000; ++i) pk = std::max(pk, std::fabs(l[size_t(i)]));
            check(std::abs(20 * std::log10(pk / 0.1f) - float(at1k)) < 0.3f, "and the sound through it matches its curve");
        }
        {
            evk::StereoTool st; st.prepare(sr);
            std::vector<float> l(48000), r(48000);
            for (int i = 0; i < 48000; ++i) { l[size_t(i)] = 0.3f * float(std::sin(tau * 300 * i / sr)); r[size_t(i)] = 0.3f * float(std::sin(tau * 300 * i / sr + 1.0)); }
            auto L = l, R = r;
            evk::StereoSettings ss; ss.width = 0; st.set(ss); st.process(L.data(), R.data(), 48000);
            float diff = 0; for (int i = 0; i < 48000; ++i) diff = std::max(diff, std::fabs(L[size_t(i)] - R[size_t(i)]));
            check(diff < 1e-5f, "width 0: mono");
            evk::StereoTool st2; st2.prepare(sr);
            for (int i = 0; i < 48000; ++i) { L[size_t(i)] = 0.3f * float(std::sin(tau * 40 * i / sr)); R[size_t(i)] = -L[size_t(i)]; }
            evk::StereoSettings bm; bm.bassMono = 120; st2.set(bm); st2.process(L.data(), R.data(), 48000);
            float rest = 0; for (int i = 24000; i < 48000; ++i) rest = std::max(rest, std::fabs(L[size_t(i)]));
            std::printf("      bass mono at 120 Hz: a 40 Hz side signal of 0.3 comes out at %.3f\n", rest);
            check(rest < 0.06f, "bass mono: the lows taken out of the sides");
        }
        {
            evk::Saturator sat; sat.prepare(sr);
            evk::SatSettings s1; s1.type = 1; s1.drive = 0.6f; sat.set(s1);
            std::vector<float> l(4800), r(4800);
            for (int i = 0; i < 4800; ++i) l[size_t(i)] = r[size_t(i)] = 0.5f * float(std::sin(tau * 100 * i / sr));
            sat.process(l.data(), r.data(), 4800);
            double mean = 0; for (float x : l) mean += x; mean /= 4800;
            float pk = 0; for (float x : l) pk = std::max(pk, std::fabs(x));
            std::printf("      tube saturation: a 0.5 sine comes out peaking %.3f, offset %.4f (even harmonics)\n", pk, mean);
            check(pk < 0.5f && pk > 0.05f && std::abs(mean) > 1e-4, "saturation rounds the peaks; tube's is lopsided");
        }
    }
    std::printf("%s\n", fails ? "FAILURES" : "all FX tests passed");
    return fails ? 1 : 0;
}
