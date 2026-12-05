// SPDX-License-Identifier: AGPL-3.0-or-later
#include "WmWaves.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace evk {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kSr = 44100.0;
constexpr int kCycle = 512;                 // samples per cycle in looped single-cycle stand-ins

const char* kNames[WaveBank::kPresets] = {
    "Piano", "Trumpet", "MuteTp", "Horn", "Flugel", "Trombone", "Brass", "Flute", "Clarinet", "Tenor Sax",
    "Alto Sax", "GtrSteel", "EGSngl", "EGHumbk", "EG Harmo", "EG mute", "E.Bass", "Thumping", "Popping", "Fretless",
    "Wood Bass", "Shamisen", "Koto", "Violin", "Pizz", "Strings", "AnlgBass", "Anlg Brs", "Chorus", "Texture 1",
    "Vib 1", "Marimba", "Tubular", "CeleWv", "HarpsiWv", "E.P. Wv", "PipeWv", "Organ Wv", "TubaWv", "PiccoWv",
    "S.SaxWv", "BassonWv", "RecoWv", "MuteTpWv", "GutWv", "12StrWv", "Bass Wv", "Cello Wv", "ContraWv", "Xylo Wv",
    "GlockWv", "Harp Wv", "SitarWv", "StlDrmWv", "MtReedWv", "Vox Attack", "AnlgSaw 1", "AnlgSaw 2", "Digital 1", "Digital 2",
    "Digital 3", "Pulse 10", "Pulse 25", "Pulse 50", "Tri", "Piano Np", "E.P. Np", "Vibe Np", "DmpPiano", "Bottle 1",
    "Bottle 2", "Bottle 3", "Tube", "Vocal Ga", "Vocal Ba", "Sax trans", "Bow trans", "Texture 5", "Texture 6", "Bamboo",
    "Cup Echo", "Digi Atk", "Texture 3", "Texture 4", "Water", "Steam", "Narrow", "Airy", "Texture 2", "Noise",
    "Bell mix", "Breath Vox", "BD1", "BD2", "BD3", "BD4", "SD1", "SD2", "SD3", "SD roll",
    "Rim", "Tom 1", "Tom 2", "HH closed", "HH open", "Crash", "Ride", "Claps", "Cowbell", "Tambrn",
    "Shaker", "Analg Perc"};

double noteHz(double note) { return 440.0 * std::exp2((note - 69.0) / 12.0); }

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 12345u) {}
    float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 8388608.f - 1.f; }   // -1..1
};

void normalise(std::vector<float>& d, float peak = 0.8f) {
    float m = 0;
    for (float x : d) m = std::max(m, std::fabs(x));
    if (m > 1e-9f && std::isfinite(m)) for (float& x : d) x *= peak / m;
}

// ---- spectra for looped (sustained) waves: amplitude of harmonic k (1-based) at frequency f Hz ----
enum class Spec { Saw, Square, Tri, Sine, Pulse, Brass, Reed, Flute, String, Organ, Pipe, Vowel, Digital, Nasal };
struct Vowel { double f[3], g[3]; };
const Vowel kAh{{730, 1090, 2440}, {1, 0.5, 0.25}}, kOh{{570, 840, 2410}, {1, 0.45, 0.12}},
            kOo{{300, 870, 2240}, {1, 0.3, 0.08}}, kEe{{270, 2290, 3010}, {1, 0.35, 0.3}};

struct LoopRecipe {
    Spec spec = Spec::Saw;
    double bright = 30;                 // roll-off: harmonics fade around this number
    double pulseWidth = 0.5;
    const Vowel* vowel = nullptr;
    int maxHarm = 120;
    double attackMs = 0, chiff = 0;     // noise burst at the start (breath, bow, consonant)
    double chiffHz = 3000;              // where the burst sits
    int unison = 1; float unisonCents = 0;
    bool zeroPhase = false;             // keep the classic shape (oscillator waves)
};

double specAmp(const LoopRecipe& r, int k, double f) {
    const double roll = std::exp(-double(k - 1) / std::max(1.0, r.bright));
    switch (r.spec) {
        case Spec::Saw: return 1.0 / k * (r.bright >= 200 ? 1.0 : roll);
        case Spec::Square: return (k & 1) ? 1.0 / k * (r.bright >= 200 ? 1.0 : roll) : 0.0;
        case Spec::Tri: return (k & 1) ? 1.0 / (double(k) * k) : 0.0;
        case Spec::Sine: return k == 1 ? 1.0 : 0.0;
        case Spec::Pulse: return std::fabs(std::sin(kPi * k * r.pulseWidth)) / k;
        case Spec::Brass: return std::pow(double(k), -0.7) * roll;
        case Spec::Reed: return ((k & 1) ? 1.0 : 0.25) / std::pow(double(k), 0.8) * roll;
        case Spec::Flute: { static const double a[] = {1, 0.32, 0.12, 0.05, 0.025, 0.012}; return k <= 6 ? a[k - 1] : 0.0; }
        case Spec::String: return 1.0 / std::pow(double(k), 0.9) * roll * (1.0 + 0.3 * std::sin(k * 1.7));
        case Spec::Organ: { static const int h[] = {1, 2, 3, 4, 6, 8}; static const double a[] = {1, 0.7, 0.5, 0.45, 0.3, 0.25};
                            for (int i = 0; i < 6; ++i) if (h[i] == k) return a[i]; return 0.0; }
        case Spec::Pipe: return ((k & 1) ? 1.0 : 0.5) / (double(k) * std::sqrt(double(k))) * roll;
        case Spec::Nasal: return 1.0 / std::sqrt(double(k)) * roll * (1.0 + 2.0 * std::exp(-std::pow((f - 1500) / 500, 2)));
        case Spec::Digital: return (k % 3 == 1 ? 1.0 : 0.15) / std::sqrt(double(k)) * (k > 24 ? 0.0 : 1.0);
        case Spec::Vowel: {
            const Vowel& v = r.vowel ? *r.vowel : kAh;
            double a = 0.15 / k;
            for (int i = 0; i < 3; ++i) { const double bw = 70 + 30 * i, x = (f - v.f[i]) / bw; a += v.g[i] / (1.0 + x * x); }
            return a / std::sqrt(double(k));
        }
    }
    return 0.0;
}

// Looped single-cycle wave, one zone per octave so high notes don't alias.
WaveSet makeLooped(const std::string& name, const LoopRecipe& r, uint32_t seed) {
    WaveSet w; w.name = name; w.unison = r.unison; w.unisonCents = r.unisonCents;
    Rng rng(seed);
    std::vector<double> phase(kCycle / 2);
    for (auto& p : phase) p = r.zeroPhase ? 0.0 : (rng.next() + 1.0) * kPi;
    for (int lo = 0; lo < 128; lo += 24) {            // a zone per two octaves keeps high notes free of aliasing
        const int hi = std::min(127, lo + 23);
        const double root = lo + 12, f0 = noteHz(root), fTop = noteHz(hi + 0.5);
        int N = 64;                                       // cycle length: zone sample rate stays near 88 kHz
        while (N < 2048 && f0 * N * 2 <= 88200) N *= 2;
        const int kmax = std::min({r.maxHarm, N / 2 - 1, int(18000.0 / fTop)});
        std::vector<float> cyc(size_t(N), 0.f);
        for (int k = 1; k <= std::max(1, kmax); ++k) {
            const double a = specAmp(r, k, k * f0);
            if (a < 1e-5) continue;
            const double ph = phase[size_t(std::min(k, kCycle / 2 - 1))];
            for (int n = 0; n < N; ++n) cyc[size_t(n)] += float(a * std::sin(2 * kPi * k * n / N + ph));
        }
        WaveZone z; z.rate = f0 * N; z.rootNote = float(root); z.keyLo = lo; z.keyHi = hi;
        const int attackCycles = r.attackMs > 0 ? std::max(1, int(std::min(r.attackMs, 200.0) / 1000.0 * f0)) : 0;
        z.data.reserve(size_t((attackCycles + 1) * N));
        // breath / bow noise burst over the first cycles, band-limited around chiffHz (two one-pole filters)
        double lp = 0, lp2 = 0;
        const double cLp = 1 - std::exp(-2 * kPi * std::min(r.chiffHz * 1.6, 0.45 * z.rate) / z.rate);
        const double cHp = 1 - std::exp(-2 * kPi * std::min(r.chiffHz * 0.4, 0.2 * z.rate) / z.rate);
        float cycPeak = 0;
        for (float x : cyc) cycPeak = std::max(cycPeak, std::fabs(x));
        const int total = attackCycles * N;
        for (int n = 0; n < total; ++n) {
            const double t = double(n) / total;
            lp += cLp * (rng.next() - lp); lp2 += cHp * (lp - lp2);
            const double noise = (lp - lp2) * 3.0 * r.chiff * cycPeak * std::exp(-4.0 * t) * std::min(1.0, n / (0.002 * z.rate));
            z.data.push_back(float(cyc[size_t(n % N)] * std::min(1.0, 0.25 + t * 1.5) + noise));
        }
        z.loopStart = int(z.data.size());
        z.data.insert(z.data.end(), cyc.begin(), cyc.end());
        z.loopEnd = int(z.data.size());
        w.zones.push_back(std::move(z));
    }
    // one gain for all zones: the lowest (fullest) zone's sustained part sits at 0.8, nothing exceeds 0.95
    float loopPeak = 0, allPeak = 0;
    for (size_t k = size_t(w.zones[0].loopStart); k < w.zones[0].data.size(); ++k) loopPeak = std::max(loopPeak, std::fabs(w.zones[0].data[k]));
    for (auto& z : w.zones) for (float x : z.data) allPeak = std::max(allPeak, std::fabs(x));
    float g = loopPeak > 0 ? 0.8f / loopPeak : 1.f;
    if (allPeak * g > 0.95f) g = 0.95f / allPeak;
    for (auto& z : w.zones) for (float& x : z.data) x *= g;
    return w;
}

// ---- decaying pitched one-shots (plucked, struck): additive partials with their own decay ----
struct Partial { double ratio, amp, decay; };
struct PluckRecipe {
    std::vector<Partial> partials;      // if empty: harmonic series from the fields below
    int harmonics = 30;
    double tilt = 1.0;                  // amplitude ~ 1/k^tilt
    double decay = 1.5, decaySlope = 0.6;    // per second, + slope * (k-1)
    double inharm = 0;                  // stiffness: ratio k*sqrt(1+B k^2)
    double seconds = 2.5;
    double noise = 0, noiseDecay = 40, noiseHz = 3000;   // attack noise
    double pluckPos = 0;                // 0..0.5: comb notch (harmonics at multiples of 1/pos are weak)
    double loopTail = 0;                // >0: loop the last part (sustaining instruments built from a decay)
};

WaveSet makePluck(const std::string& name, const PluckRecipe& r, uint32_t seed) {
    WaveSet w; w.name = name;
    Rng rng(seed);
    for (int zi = 0; zi < 2; ++zi) {
        const double root = zi == 0 ? 48 : 72, f0 = noteHz(root);
        const int len = int(r.seconds * kSr);
        std::vector<double> acc(size_t(len), 0.0);
        auto addPartial = [&](double ratio, double amp, double decay) {
            const double f = ratio * f0;
            if (f > 14000.0 || amp <= 0) return;
            const double w0 = 2 * kPi * f / kSr, dec = std::exp(-decay / kSr);
            double c = std::cos(w0), s = std::sin(w0), re = 0, im = 1, g = amp;   // rotating phasor
            const double ph = (rng.next() + 1) * kPi;
            re = std::cos(ph); im = std::sin(ph);
            for (int n = 0; n < len; ++n) {
                acc[size_t(n)] += g * im;
                const double nr = re * c - im * s; im = re * s + im * c; re = nr;
                g *= dec;
                if (g < 1e-6) break;
            }
        };
        if (!r.partials.empty())
            for (auto& p : r.partials) addPartial(p.ratio, p.amp, p.decay);
        else
            for (int k = 1; k <= r.harmonics; ++k) {
                double amp = 1.0 / std::pow(double(k), r.tilt);
                if (r.pluckPos > 0) amp *= std::fabs(std::sin(kPi * k * r.pluckPos)) + 0.05;
                addPartial(k * std::sqrt(1 + r.inharm * k * k), amp, r.decay + r.decaySlope * (k - 1));
            }
        if (r.noise > 0) {
            double lp = 0, lp2 = 0;
            const double cLp = 1 - std::exp(-2 * kPi * std::min(r.noiseHz * 2, 18000.0) / kSr), cHp = 1 - std::exp(-2 * kPi * r.noiseHz * 0.3 / kSr);
            for (int n = 0; n < len; ++n) {
                lp += cLp * (rng.next() - lp); lp2 += cHp * (lp - lp2);
                const double e = std::exp(-r.noiseDecay * n / kSr);
                if (e < 1e-5) break;
                acc[size_t(n)] += (lp - lp2) * r.noise * e;
            }
        }
        WaveZone z; z.rate = kSr; z.rootNote = float(root); z.keyLo = zi == 0 ? 0 : 60; z.keyHi = zi == 0 ? 59 : 127;
        z.data.resize(size_t(len));
        for (int n = 0; n < len; ++n) z.data[size_t(n)] = float(acc[size_t(n)] * std::min(1.0, n / (0.0015 * kSr)));
        if (r.loopTail > 0) {               // whole cycles at the end, so a held note sustains quietly
            const int cyc = std::max(1, int(std::round(r.loopTail * f0)));
            const int loopLen = int(std::round(cyc * kSr / f0));
            z.loopEnd = len; z.loopStart = std::max(0, len - loopLen);
        }
        w.zones.push_back(std::move(z));
    }
    // one normalisation across both zones keeps them at the same loudness
    float m = 0;
    for (auto& z : w.zones) for (float x : z.data) m = std::max(m, std::fabs(x));
    if (m > 0) for (auto& z : w.zones) for (float& x : z.data) x *= 0.8f / m;
    return w;
}

// ---- unpitched / procedural one-shots and loops (drums, noises, transients) ----
struct Biquad {   // band-pass / high-pass / low-pass (RBJ)
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    static Biquad make(int type, double f, double q) {
        Biquad b; const double w = 2 * kPi * std::min(f, 0.45 * kSr) / kSr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al;
        if (type == 0) { b.b0 = al / a0; b.b1 = 0; b.b2 = -al / a0; }                                    // band-pass
        else if (type == 1) { b.b0 = (1 + c) / 2 / a0; b.b1 = -(1 + c) / a0; b.b2 = (1 + c) / 2 / a0; }  // high-pass
        else { b.b0 = (1 - c) / 2 / a0; b.b1 = (1 - c) / a0; b.b2 = (1 - c) / 2 / a0; }                 // low-pass
        b.a1 = -2 * c / a0; b.a2 = (1 - al) / a0;
        return b;
    }
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

WaveSet oneShot(const std::string& name, std::vector<float> d, int loopStart = -1) {
    WaveSet w; w.name = name;
    normalise(d);
    WaveZone z; z.rate = kSr; z.rootNote = 60; z.data = std::move(d);
    if (loopStart >= 0) { z.loopStart = loopStart; z.loopEnd = int(z.data.size()); }
    w.zones.push_back(std::move(z));
    return w;
}

std::vector<float> kick(double fStart, double fEnd, double sweep, double decay, double click, uint32_t seed) {
    Rng rng(seed); const int len = int(0.8 * kSr); std::vector<float> d((size_t(len)));
    double ph = 0;
    for (int n = 0; n < len; ++n) {
        const double t = n / kSr, f = fEnd + (fStart - fEnd) * std::exp(-t * sweep);
        ph += 2 * kPi * f / kSr;
        d[size_t(n)] = float(std::sin(ph) * std::exp(-t * decay) + click * rng.next() * std::exp(-t * 300));
    }
    return d;
}

std::vector<float> snare(double tone, double toneMix, double noiseDecay, double bright, uint32_t seed) {
    Rng rng(seed); const int len = int(0.6 * kSr); std::vector<float> d((size_t(len)));
    auto bp = Biquad::make(0, bright, 0.7);
    double ph = 0, ph2 = 0;
    for (int n = 0; n < len; ++n) {
        const double t = n / kSr;
        ph += 2 * kPi * tone * (1 + 0.5 * std::exp(-t * 60)) / kSr; ph2 += 2 * kPi * tone * 1.6 / kSr;
        const double body = (std::sin(ph) + 0.5 * std::sin(ph2)) * std::exp(-t * 25) * toneMix;
        d[size_t(n)] = float(body + bp.run(rng.next()) * 2.5 * std::exp(-t * noiseDecay));
    }
    return d;
}

std::vector<float> metal(double seconds, double decay, double hpHz, double noiseMix, uint32_t seed) {
    // six detuned square waves (the classic analog cymbal) plus noise, high-passed
    static const double fr[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
    Rng rng(seed); const int len = int(seconds * kSr); std::vector<float> d((size_t(len)));
    double ph[6] = {}; auto hp = Biquad::make(1, hpHz, 0.7), hp2 = Biquad::make(1, hpHz, 0.7);
    for (int n = 0; n < len; ++n) {
        double s = 0;
        for (int i = 0; i < 6; ++i) { ph[i] += fr[i] * 1.8 / kSr; s += (ph[i] - std::floor(ph[i]) < 0.5) ? 1 : -1; }
        const double t = n / kSr;
        d[size_t(n)] = float(hp2.run(hp.run(s / 6 + noiseMix * rng.next())) * std::exp(-t * decay) * std::min(1.0, n / 30.0));
    }
    return d;
}

std::vector<float> noiseLoop(double seconds, int type, double f, double q, uint32_t seed, double wobble = 0) {
    Rng rng(seed); const int len = int(seconds * kSr); std::vector<float> d((size_t(len)));
    for (int n = 0; n < len; ++n) d[size_t(n)] = rng.next();
    if (type >= 0) {
        // filter twice around the loop so the start and end join without a click
        auto b = Biquad::make(type, f, q);
        for (int pass = 0; pass < 2; ++pass)
            for (int n = 0; n < len; ++n) {
                const double y = b.run(d[size_t(n)]);
                if (pass == 1) d[size_t(n)] = float(y);
            }
    }
    if (wobble > 0)
        for (int n = 0; n < len; ++n) d[size_t(n)] *= float(0.6 + 0.4 * std::sin(2 * kPi * n / len * 5));
    return d;
}

std::vector<float> envelope(std::vector<float> d, double attackS, double decayPerS) {
    for (size_t n = 0; n < d.size(); ++n) {
        const double t = n / kSr;
        d[n] *= float(std::min(1.0, t / std::max(1e-4, attackS)) * std::exp(-t * decayPerS));
    }
    return d;
}

WaveSet takeHead(WaveSet w, double seconds, double fadeS) {    // a transient: the first part of a longer sound
    for (auto& z : w.zones) {
        const size_t len = std::min(z.data.size(), size_t(seconds * z.rate));
        z.data.resize(len);
        const size_t fade = size_t(fadeS * z.rate);
        for (size_t i = 0; i < fade && i < len; ++i) z.data[len - 1 - i] *= float(i) / fade;
        z.loopStart = z.loopEnd = -1;
    }
    w.unison = 1;
    return w;
}

WaveSet build(int i) {
    const std::string name = kNames[i];
    const uint32_t seed = uint32_t(i * 7919 + 17);
    LoopRecipe L; PluckRecipe P;
    auto loop = [&](Spec s, double bright, int unison = 1, float cents = 0, double attackMs = 0, double chiff = 0, double chiffHz = 3000) {
        L = LoopRecipe{}; L.spec = s; L.bright = bright; L.unison = unison; L.unisonCents = cents; L.attackMs = attackMs; L.chiff = chiff; L.chiffHz = chiffHz;
        return makeLooped(name, L, seed);
    };
    auto vowel = [&](const Vowel& v, int unison, float cents, double attackMs, double chiff) {
        L = LoopRecipe{}; L.spec = Spec::Vowel; L.vowel = &v; L.bright = 60; L.unison = unison; L.unisonCents = cents; L.attackMs = attackMs; L.chiff = chiff; L.chiffHz = 2500;
        return makeLooped(name, L, seed);
    };
    auto pluck = [&](int harm, double tilt, double decay, double slope, double seconds, double inharm = 0, double noise = 0, double pos = 0, double loopTail = 0) {
        P = PluckRecipe{}; P.harmonics = harm; P.tilt = tilt; P.decay = decay; P.decaySlope = slope; P.seconds = seconds; P.inharm = inharm;
        P.noise = noise; P.pluckPos = pos; P.loopTail = loopTail;
        return makePluck(name, P, seed);
    };
    auto partials = [&](std::vector<Partial> ps, double seconds, double noise = 0, double noiseDecay = 60) {
        P = PluckRecipe{}; P.partials = std::move(ps); P.seconds = seconds; P.noise = noise; P.noiseDecay = noiseDecay;
        return makePluck(name, P, seed);
    };
    const int n = i + 1;   // the manual's wave number
    switch (n) {
        // ---- multi-sampled instruments ----
        case 1:  return pluck(40, 1.1, 0.9, 0.35, 3.0, 0.0004, 0.15, 0.12);                       // Piano
        case 2:  return loop(Spec::Brass, 28, 1, 0, 60, 0.2, 1500);                               // Trumpet
        case 3:  return loop(Spec::Nasal, 14, 1, 0, 40, 0.15, 2000);                              // MuteTp
        case 4:  return loop(Spec::Brass, 7, 1, 0, 80, 0.1, 800);                                 // Horn
        case 5:  return loop(Spec::Brass, 9, 1, 0, 60, 0.15, 1200);                               // Flugel
        case 6:  return loop(Spec::Brass, 18, 1, 0, 70, 0.2, 1000);                               // Trombone
        case 7:  return loop(Spec::Brass, 22, 3, 9, 70, 0.2, 1500);                               // Brass section
        case 8:  return loop(Spec::Flute, 99, 1, 0, 90, 0.6, 2500);                               // Flute
        case 9:  return loop(Spec::Reed, 14, 1, 0, 50, 0.15, 2000);                               // Clarinet
        case 10: return loop(Spec::Reed, 22, 1, 0, 50, 0.3, 1800);                                // Tenor Sax
        case 11: return loop(Spec::Reed, 30, 1, 0, 45, 0.3, 2400);                                // Alto Sax
        case 12: return pluck(40, 0.9, 1.6, 0.5, 2.5, 0.00005, 0.1, 0.18);                        // GtrSteel
        case 13: return pluck(30, 1.0, 0.7, 0.25, 2.5, 0, 0.05, 0.1, 0.08);                       // EGSngl
        case 14: return pluck(24, 1.3, 0.6, 0.3, 2.5, 0, 0.05, 0.2, 0.08);                        // EGHumbk
        case 15: return partials({{1, 0.3, 1.2}, {2, 1, 0.8}, {4, 0.5, 1.2}, {6, 0.15, 2}}, 2.5);  // EG Harmo
        case 16: return pluck(20, 1.2, 9, 2, 0.6, 0, 0.1, 0.2);                                   // EG mute
        case 17: return pluck(18, 1.2, 1.0, 0.5, 2.5, 0, 0.05, 0.15, 0.1);                        // E.Bass
        case 18: return pluck(16, 1.4, 1.6, 0.8, 2.0, 0, 0.15, 0.25, 0.1);                        // Thumping
        case 19: return pluck(40, 0.8, 1.4, 0.4, 2.0, 0.0001, 0.3, 0.05, 0.1);                    // Popping
        case 20: return pluck(16, 1.3, 0.4, 0.2, 2.5, 0, 0.0, 0.25, 0.2);                         // Fretless
        case 21: return pluck(14, 1.5, 1.8, 0.8, 2.0, 0, 0.08, 0.2, 0.1);                         // Wood Bass
        case 22: return pluck(40, 0.7, 4, 0.8, 1.5, 0.0001, 0.3, 0.05);                           // Shamisen
        case 23: return pluck(35, 0.8, 2.2, 0.5, 2.0, 0.0001, 0.15, 0.08);                        // Koto
        case 24: return loop(Spec::String, 35, 1, 0, 120, 0.25, 3500);                            // Violin
        case 25: return pluck(20, 1.2, 8, 1.5, 0.8, 0, 0.05, 0.3);                                // Pizz
        case 26: return loop(Spec::String, 30, 3, 11, 150, 0.12, 3500);                           // Strings
        case 27: { LoopRecipe r; r.spec = Spec::Saw; r.bright = 10; r.zeroPhase = true; return makeLooped(name, r, seed); }   // AnlgBass
        case 28: return loop(Spec::Saw, 40, 2, 8, 0, 0);                                          // Anlg Brs
        case 29: return vowel(kAh, 3, 12, 120, 0.15);                                             // Chorus
        case 30: { auto w = vowel(kOo, 3, 14, 200, 0.4); return w; }                              // Texture 1 (airy choir pad)
        case 31: return partials({{1, 1, 0.5}, {4, 0.35, 1.6}, {10, 0.08, 4}}, 3.0, 0.05, 150);    // Vib 1
        case 32: return partials({{1, 1, 3}, {3.9, 0.4, 9}, {10.2, 0.1, 25}}, 1.2, 0.08, 200);    // Marimba
        case 33: return partials({{1, 0.4, 0.6}, {2.76, 0.8, 0.5}, {5.4, 0.6, 0.7}, {8.93, 0.3, 1}, {13.3, 0.15, 1.5}}, 3.5, 0.1, 100);   // Tubular
        // ---- waves ----
        case 34: return partials({{1, 1, 1.2}, {3, 0.25, 3}, {4.02, 0.1, 5}}, 2.0, 0.03, 200);    // CeleWv
        case 35: return pluck(45, 0.7, 2.0, 0.25, 2.0, 0, 0.2, 0.08);                              // HarpsiWv
        case 36: return partials({{1, 1, 0.9}, {2, 0.15, 1.5}, {7.03, 0.25, 6}, {14.1, 0.08, 10}}, 2.5, 0.04, 200);   // E.P. Wv
        case 37: return loop(Spec::Pipe, 12, 1, 0, 60, 0.3, 1500);                                // PipeWv
        case 38: return loop(Spec::Organ, 99);                                                    // Organ Wv
        case 39: return loop(Spec::Brass, 5, 1, 0, 80, 0.1, 500);                                 // TubaWv
        case 40: return loop(Spec::Flute, 99, 1, 0, 60, 0.5, 4500);                               // PiccoWv
        case 41: return loop(Spec::Reed, 26, 1, 0, 40, 0.2, 2800);                                // S.SaxWv
        case 42: return loop(Spec::Reed, 10, 1, 0, 60, 0.2, 900);                                 // BassonWv
        case 43: return loop(Spec::Flute, 99, 1, 0, 50, 0.3, 2000);                               // RecoWv
        case 44: return loop(Spec::Nasal, 12, 1, 0, 40, 0.15, 2000);                              // MuteTpWv
        case 45: return pluck(25, 1.2, 1.5, 0.6, 2.0, 0, 0.08, 0.15);                             // GutWv
        case 46: { P = PluckRecipe{}; for (int k = 1; k <= 24; ++k) { P.partials.push_back({double(k), 1.0 / k, 1.4 + 0.5 * k}); P.partials.push_back({2.0 * k * 1.002, 0.6 / k, 1.6 + 0.6 * k}); }
                   P.seconds = 2.2; P.noise = 0.12; return makePluck(name, P, seed); }             // 12StrWv
        case 47: return pluck(14, 1.4, 1.2, 0.6, 2.0, 0, 0.05, 0.2, 0.1);                         // Bass Wv
        case 48: return loop(Spec::String, 22, 1, 0, 120, 0.3, 2000);                             // Cello Wv
        case 49: return loop(Spec::String, 14, 1, 0, 140, 0.3, 1200);                             // ContraWv
        case 50: return partials({{1, 1, 6}, {3.0, 0.5, 14}, {6.0, 0.2, 25}}, 0.8, 0.2, 300);     // Xylo Wv
        case 51: return partials({{1, 1, 1.0}, {2.7, 0.4, 2.5}, {5.4, 0.2, 4}}, 2.5, 0.05, 300);  // GlockWv
        case 52: return pluck(20, 1.4, 1.0, 0.4, 2.5, 0, 0.02, 0.4);                              // Harp Wv
        case 53: { P = PluckRecipe{}; P.harmonics = 60; P.tilt = 0.5; P.decay = 0.8; P.decaySlope = 0.08; P.seconds = 2.5; P.noise = 0.2;
                   return makePluck(name, P, seed); }                                              // SitarWv
        case 54: return partials({{1, 1, 1.4}, {2, 0.6, 1.8}, {3.0, 0.3, 2.5}, {4.4, 0.2, 4}, {5.8, 0.1, 6}}, 2.0, 0.1, 150);   // StlDrmWv
        case 55: return loop(Spec::Reed, 40, 1, 0, 30, 0.1, 3000);                                // MtReedWv
        case 56: return vowel(kOh, 2, 8, 180, 0.6);                                               // Vox Attack
        // ---- oscillators ----
        case 57: { LoopRecipe r; r.spec = Spec::Saw; r.bright = 999; r.zeroPhase = true; return makeLooped(name, r, seed); }
        case 58: { LoopRecipe r; r.spec = Spec::Saw; r.bright = 999; r.zeroPhase = true; r.unison = 2; r.unisonCents = 7; return makeLooped(name, r, seed); }
        case 59: { LoopRecipe r; r.spec = Spec::Digital; r.bright = 999; return makeLooped(name, r, seed); }
        case 60: { LoopRecipe r; r.spec = Spec::Pulse; r.pulseWidth = 0.18; r.bright = 40; return makeLooped(name, r, seed); }
        case 61: { LoopRecipe r; r.spec = Spec::Nasal; r.bright = 50; return makeLooped(name, r, seed); }
        case 62: { LoopRecipe r; r.spec = Spec::Pulse; r.pulseWidth = 0.10; r.bright = 999; r.zeroPhase = true; return makeLooped(name, r, seed); }
        case 63: { LoopRecipe r; r.spec = Spec::Pulse; r.pulseWidth = 0.25; r.bright = 999; r.zeroPhase = true; return makeLooped(name, r, seed); }
        case 64: { LoopRecipe r; r.spec = Spec::Square; r.bright = 999; r.zeroPhase = true; return makeLooped(name, r, seed); }
        case 65: { LoopRecipe r; r.spec = Spec::Tri; r.zeroPhase = true; return makeLooped(name, r, seed); }
        // ---- transients ----
        case 66: return takeHead(build(0), 0.18, 0.08);                                            // Piano Np
        case 67: return takeHead(build(35), 0.15, 0.08);                                           // E.P. Np
        case 68: return takeHead(build(30), 0.2, 0.1);                                             // Vibe Np
        case 69: return pluck(30, 1.2, 9, 1.5, 0.5, 0.0004, 0.2, 0.12);                           // DmpPiano
        case 70: case 71: case 72: { const double f = n == 70 ? 600 : n == 71 ? 900 : 1300;       // Bottles: blown, breathy
                   std::vector<float> d(size_t(0.5 * kSr)); Rng r(seed); auto bp = Biquad::make(0, f, 12);
                   for (size_t k = 0; k < d.size(); ++k) { const double t = k / kSr; d[k] = float((std::sin(2 * kPi * f * t) * 0.6 + bp.run(r.next()) * 4) * std::min(1.0, t / 0.03) * std::exp(-t * 6)); }
                   return oneShot(name, d); }
        case 73: return oneShot(name, kick(500, 180, 40, 18, 0.1, seed));                         // Tube
        case 74: return takeHead(vowel(kAh, 1, 0, 60, 1.0), 0.25, 0.1);                           // Vocal Ga
        case 75: return takeHead(vowel(kOh, 1, 0, 40, 0.6), 0.25, 0.1);                           // Vocal Ba
        case 76: return takeHead(loop(Spec::Reed, 30, 1, 0, 80, 0.8, 2400), 0.15, 0.06);          // Sax trans
        case 77: return takeHead(loop(Spec::String, 30, 1, 0, 120, 1.0, 4000), 0.2, 0.08);        // Bow trans
        // ---- other ----
        case 78: { std::vector<float> d(size_t(0.25 * kSr)); double ph = 0;                         // Texture 5: a bubble
                   for (size_t k = 0; k < d.size(); ++k) { const double t = k / kSr; ph += 2 * kPi * (400 + 1600 * t * 4) / kSr; d[k] = float(std::sin(ph) * std::sin(kPi * std::min(1.0, t / 0.25))); }
                   return oneShot(name, d); }
        case 79: return oneShot(name, envelope(noiseLoop(0.6, 0, 2500, 0.8, seed), 0.02, 6));   // Texture 6
        case 80: return partials({{1, 1, 18}, {2.7, 0.6, 30}, {5.4, 0.3, 45}}, 0.4, 0.3, 200);   // Bamboo
        case 81: { auto w = partials({{1, 1, 8}, {2.4, 0.3, 12}}, 1.0, 0.1, 200);                  // Cup Echo: a ping with echoes
                   for (auto& z : w.zones) { const size_t dl = size_t(0.12 * kSr); for (size_t k = z.data.size(); k-- > dl;) z.data[k] += 0.5f * z.data[k - dl]; }
                   return w; }
        case 82: return takeHead(loop(Spec::Digital, 999, 1, 0, 30, 0.5, 6000), 0.12, 0.05);     // Digi Atk
        case 83: return partials({{1, 1, 0.4}, {1.48, 0.7, 0.5}, {2.03, 0.5, 0.6}, {2.9, 0.3, 0.8}, {4.1, 0.2, 1.2}}, 4.0, 0.1, 50);   // Texture 3 (gong-like)
        case 84: return vowel(kEe, 1, 0, 60, 0.2);                                                 // Texture 4
        case 85: return oneShot(name, noiseLoop(2.0, 0, 1200, 3, seed, 0.6), 0);                  // Water (loop)
        case 86: return oneShot(name, noiseLoop(1.5, 1, 4000, 0.7, seed), 0);                     // Steam (loop)
        case 87: return oneShot(name, noiseLoop(1.5, 0, 1000, 20, seed), 0);                      // Narrow (loop)
        case 88: { auto w = vowel(kOo, 2, 10, 300, 0.8); return w; }                               // Airy
        case 89: return oneShot(name, noiseLoop(1.0, 0, 1800, 8, seed, 0.8), 0);                  // Texture 2 (loop)
        case 90: return oneShot(name, noiseLoop(1.0, -1, 0, 0, seed), 0);                         // Noise (white, loop)
        case 91: return partials({{1, 1, 0.5}, {2.0, 0.5, 0.7}, {3.01, 0.4, 0.9}, {4.2, 0.3, 1.1}, {5.4, 0.25, 1.4}, {6.8, 0.15, 2}}, 3.5, 0.05, 200);   // Bell mix
        case 92: return vowel(kAh, 3, 10, 150, 0.5);                                               // Breath Vox
        // ---- drums ----
        case 93:  return oneShot(name, kick(160, 50, 30, 7, 0.3, seed));
        case 94:  return oneShot(name, kick(200, 55, 40, 10, 0.5, seed));
        case 95:  return oneShot(name, kick(120, 45, 20, 5, 0.15, seed));
        case 96:  return oneShot(name, kick(260, 60, 55, 12, 0.6, seed));
        case 97:  return oneShot(name, snare(190, 0.8, 18, 3500, seed));
        case 98:  return oneShot(name, snare(230, 0.6, 14, 5000, seed));
        case 99:  return oneShot(name, snare(170, 1.0, 22, 2500, seed));
        case 100: { auto s = snare(200, 0.3, 4, 4000, seed);                                       // SD roll (loop)
                    for (size_t k = 0; k < s.size(); ++k) s[k] *= float(0.6 + 0.4 * std::sin(2 * kPi * 28 * k / kSr));
                    return oneShot(name, s, int(s.size() / 3)); }
        case 101: return partials({{1, 1, 60}, {3.4, 0.6, 80}}, 0.12, 0.6, 250);                  // Rim
        case 102: return oneShot(name, kick(220, 140, 12, 6, 0.15, seed));                        // Tom 1
        case 103: return oneShot(name, kick(160, 100, 12, 5, 0.15, seed));                        // Tom 2
        case 104: return oneShot(name, metal(0.3, 30, 7000, 0.6, seed));                          // HH closed
        case 105: return oneShot(name, metal(1.2, 3.5, 7000, 0.6, seed));                         // HH open
        case 106: return oneShot(name, metal(2.5, 1.2, 4000, 1.0, seed));                         // Crash
        case 107: { auto d = metal(2.5, 1.0, 5000, 0.3, seed); double ph = 0;                     // Ride: plus a ping
                    for (size_t k = 0; k < d.size(); ++k) { ph += 2 * kPi * 3100 / kSr; d[k] += float(0.25 * std::sin(ph) * std::exp(-double(k) / kSr * 2)); }
                    return oneShot(name, d); }
        case 108: { std::vector<float> d(size_t(0.4 * kSr)); Rng r(seed); auto bp = Biquad::make(0, 1200, 1.5);   // Claps
                    for (size_t k = 0; k < d.size(); ++k) { const double t = k / kSr; double e = std::exp(-t * 12);
                        for (double b : {0.0, 0.011, 0.022}) if (t >= b && t < b + 0.01) e = std::max(e, std::exp(-(t - b) * 200));
                        d[k] = float(bp.run(r.next()) * e); }
                    return oneShot(name, d); }
        case 109: { std::vector<float> d(size_t(0.5 * kSr)); double a = 0, b = 0; auto bp = Biquad::make(0, 700, 2);   // Cowbell
                    for (size_t k = 0; k < d.size(); ++k) { a += 540 / kSr; b += 800 / kSr; const double s = ((a - std::floor(a)) < 0.5 ? 1 : -1) + ((b - std::floor(b)) < 0.5 ? 1 : -1);
                        d[k] = float(bp.run(s) * std::exp(-double(k) / kSr * 9)); }
                    return oneShot(name, d); }
        case 110: return oneShot(name, envelope(metal(0.5, 1, 8000, 2.0, seed), 0.002, 9));      // Tambourine
        case 111: return oneShot(name, envelope(noiseLoop(0.3, 0, 6000, 1.2, seed), 0.06, 14));  // Shaker
        case 112: { std::vector<float> d(size_t(0.3 * kSr)); double ph = 0;                       // Analog perc
                    for (size_t k = 0; k < d.size(); ++k) { const double t = k / kSr; ph += 2 * kPi * (600 + 900 * std::exp(-t * 40)) / kSr; d[k] = float(std::sin(ph) * std::exp(-t * 14)); }
                    return oneShot(name, d); }
    }
    return loop(Spec::Tri, 99);
}

// ---- WAV reading ----
uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// "C3", "f#2", "Bb-1" (Yamaha octave numbering: C3 = 60). Returns -1 if not a note name.
int parseNoteName(const std::string& t) {
    if (t.size() < 2 || t.size() > 4) return -1;
    static const int pc[7] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
    const char c = char(std::toupper(static_cast<unsigned char>(t[0])));
    if (c < 'A' || c > 'G') return -1;
    int note = pc[c - 'A'];
    size_t i = 1;
    if (i < t.size() && (t[i] == '#' || t[i] == 's')) { ++note; ++i; }
    else if (i < t.size() && t[i] == 'b' && i + 1 < t.size()) { --note; ++i; }
    if (i >= t.size()) return -1;
    char* end = nullptr;
    const long oct = std::strtol(t.c_str() + i, &end, 10);
    if (end == t.c_str() + i || *end != 0 || oct < -2 || oct > 8) return -1;
    const int midi = note + 12 * int(oct + 2);
    return midi >= 0 && midi <= 127 ? midi : -1;
}
}

const WaveZone* WaveSet::zoneFor(int note) const {
    if (zones.empty()) return nullptr;
    for (auto& z : zones) if (note >= z.keyLo && note <= z.keyHi) return &z;
    return note < zones.front().keyLo ? &zones.front() : &zones.back();
}

bool readWav(const std::string& path, WaveZone& out, int& rootFromFile, std::string& error) {
    rootFromFile = -1;
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) { error = "can't open"; return false; }
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) { error = "not a WAV file"; return false; }
    int fmt = 0, ch = 0, bits = 0; uint32_t rate = 0;
    const uint8_t* data = nullptr; size_t dataLen = 0;
    int loopS = -1, loopE = -1;
    for (size_t p = 12; p + 8 <= b.size();) {
        const uint32_t len = u32(b.data() + p + 4);
        const uint8_t* c = b.data() + p + 8;
        const size_t avail = std::min<size_t>(len, b.size() - p - 8);
        if (!std::memcmp(b.data() + p, "fmt ", 4) && avail >= 16) {
            fmt = u16(c); ch = u16(c + 2); rate = u32(c + 4); bits = u16(c + 14);
            if (fmt == 0xFFFE && avail >= 26) fmt = u16(c + 24);     // WAVE_FORMAT_EXTENSIBLE: sub-format
        } else if (!std::memcmp(b.data() + p, "data", 4)) { data = c; dataLen = avail; }
        else if (!std::memcmp(b.data() + p, "smpl", 4) && avail >= 36) {
            rootFromFile = int(u32(c + 12));
            if (u32(c + 28) > 0 && avail >= 36 + 24) { loopS = int(u32(c + 36 + 8)); loopE = int(u32(c + 36 + 12)) + 1; }
        }
        p += 8 + len + (len & 1);
    }
    if (!data || ch <= 0 || rate == 0) { error = "no audio data"; return false; }
    if (!((fmt == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && bits == 32))) { error = "unsupported format (use PCM or 32-bit float)"; return false; }
    const int bps = bits / 8;
    const size_t frames = dataLen / size_t(bps * ch);
    out.data.assign(frames, 0.f);
    for (size_t i = 0; i < frames; ++i) {
        float sum = 0;
        for (int c = 0; c < ch; ++c) {
            const uint8_t* s = data + (i * size_t(ch) + size_t(c)) * size_t(bps);
            float v = 0;
            if (fmt == 3) { float x; std::memcpy(&x, s, 4); v = x; }
            else if (bits == 8) v = (s[0] - 128) / 128.f;
            else if (bits == 16) v = int16_t(u16(s)) / 32768.f;
            else if (bits == 24) v = float(int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24) >> 8) / 8388608.f;
            else v = float(int32_t(u32(s))) / 2147483648.f;
            sum += v;
        }
        out.data[i] = sum / float(ch);
    }
    out.rate = rate;
    if (loopS >= 0 && loopE > loopS + 1 && size_t(loopE) <= frames) { out.loopStart = loopS; out.loopEnd = loopE; }
    else { out.loopStart = out.loopEnd = -1; }
    return true;
}

WaveBank::WaveBank() {
    presets.reserve(kPresets);
    for (int i = 0; i < kPresets; ++i) {
        presets.push_back(build(i));
        for (auto& z : presets.back().zones) z.rootNote -= float(12 * presetOctave(i));
    }
    LoopRecipe r; r.spec = Spec::String; r.bright = 12; r.unison = 2; r.unisonCents = 6;
    cardStandIn = makeLooped("Card wave (stand-in)", r, 99);
}

const WaveSet* WaveBank::preset(int i) const { return i >= 0 && i < kPresets ? &presets[size_t(i)] : nullptr; }

const WaveSet* WaveBank::card(int i) const {
    if (i >= 0 && i < int(cards.size()) && !cards[size_t(i)].zones.empty()) return &cards[size_t(i)];
    // no card wave loaded: the Drums 1 card's waves fall back to the nearest internal drum wave
    static const int drums1Preset[kDrumsCardWaves] = {93, 97, 101, 98, 99, 102, 103, 104, 104, 104, 105, 104};   // 1-based
    if (i >= 0 && i < kDrumsCardWaves) return preset(drums1Preset[i] - 1);
    return &cardStandIn;
}

std::string WaveBank::cardName(int i) {
    static const char* names[kDrumsCardWaves] = {"Kick", "SD 1 Dry", "SD 1 Rim", "SD 2", "SD 3", "Tom 1", "Tom 2",
                                                 "HH Light", "HH Mid", "HH Heavy", "HH Open", "HH Pedal"};
    return i >= 0 && i < kDrumsCardWaves ? std::string("(Drums 1) ") + names[i] : std::string();
}

bool WaveBank::hasCard(int i) const { return i >= 0 && i < int(cards.size()) && !cards[size_t(i)].zones.empty(); }

int WaveBank::userWaveCount() const {
    int n = 0;
    for (auto& w : presets) n += !w.standIn;
    for (auto& w : cards) n += !w.zones.empty();
    return n;
}

std::string WaveBank::presetName(int i) { return i >= 0 && i < kPresets ? kNames[i] : "?"; }

int WaveBank::presetOctave(int i) {
    switch (i + 1) {
        case 7: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21:   // Brass, guitars, basses
        case 27: case 28: case 29: case 30:                         // AntgBass, Anlg Brs, Chorus, Texture 1
        case 46: case 47: case 48: case 49: case 53: return -1;     // 12StrWv, Bass Wv, Cello Wv, ContraWv, SitarWv
        case 40: case 50: case 51: return 1;                        // PiccoWv, Xylo Wv, GlockWv
        default: return 0;
    }
}

std::string WaveBank::waveLabel(int source, int index) {
    char buf[48];
    if (source == 2) return "FM element";
    if (source == 1) { std::snprintf(buf, sizeof buf, "Card wave %d", index + 1); return buf; }
    std::snprintf(buf, sizeof buf, "P%03d %s", index + 1, presetName(index).c_str());
    return buf;
}

int WaveBank::loadFolder(const std::string& folder, std::string& report) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(u8path(folder), ec)) { report = "Not a folder: " + folder; return 0; }
    struct Found { WaveZone z; int root; std::string file; };
    std::vector<std::vector<Found>> pre(kPresets), card(256);
    std::string problems;
    int files = 0;
    for (auto& entry : fs::directory_iterator(u8path(folder), ec)) {
        if (!entry.is_regular_file()) continue;
        std::string stem = u8str(entry.path().stem()), ext = u8str(entry.path().extension());
        for (auto& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".wav") continue;
        // number: "026 ...", "P026 ...", "c003 ..." (card)
        bool isCard = false;
        size_t i = 0;
        if (i < stem.size() && (stem[i] == 'c' || stem[i] == 'C')) { isCard = true; ++i; if (stem.compare(i, 3, "ard") == 0) i += 3; while (i < stem.size() && stem[i] == ' ') ++i; }
        else if (i < stem.size() && (stem[i] == 'p' || stem[i] == 'P')) ++i;
        size_t j = i;
        while (j < stem.size() && std::isdigit(static_cast<unsigned char>(stem[j]))) ++j;
        if (j == i) continue;
        const int num = std::atoi(stem.substr(i, j - i).c_str());
        if (num < 1 || (!isCard && num > kPresets) || (isCard && num > 256)) { problems += u8str(entry.path().filename()) + ": no wave " + std::to_string(num) + "\n"; continue; }
        // a note name anywhere after the number sets the root
        int root = -1;
        std::string tok;
        for (size_t k = j; k <= stem.size(); ++k) {
            const char c = k < stem.size() ? stem[k] : ' ';
            if (c == ' ' || c == '_' || c == '.' || c == '(' || c == ')') { if (root < 0) root = parseNoteName(tok); tok.clear(); }
            else tok += c;
        }
        Found fnd; std::string err; int smplRoot = -1;
        if (!readWav(u8str(entry.path()), fnd.z, smplRoot, err)) { problems += u8str(entry.path().filename()) + ": " + err + "\n"; continue; }
        fnd.root = root >= 0 ? root : smplRoot >= 0 && smplRoot <= 127 ? smplRoot : 60;
        fnd.file = u8str(entry.path());
        (isCard ? card : pre)[size_t(num - 1)].push_back(std::move(fnd));
        ++files;
    }
    auto assemble = [](std::vector<Found>& v, WaveSet& w) {
        std::sort(v.begin(), v.end(), [](const Found& a, const Found& b) { return a.root < b.root; });
        w.zones.clear(); w.standIn = false; w.unison = 1; w.unisonCents = 0; w.file = v.front().file;
        for (size_t k = 0; k < v.size(); ++k) {
            WaveZone z = std::move(v[k].z);
            z.rootNote = float(v[k].root);
            z.keyLo = k == 0 ? 0 : (v[k - 1].root + v[k].root) / 2 + 1;
            z.keyHi = k + 1 == v.size() ? 127 : (v[k].root + v[k + 1].root) / 2;
            w.zones.push_back(std::move(z));
        }
    };
    // an optional "gain.txt" in the folder ("+4.0" dB): one level for every file in it (a set of recordings made at
    // their own level, kept in 16-bit files, can then sit where the original synth put them against FM elements)
    {
        std::ifstream g(u8path(folder) / "gain.txt");
        double db = 0;
        if (g && (g >> db) && std::isfinite(db) && db != 0 && std::fabs(db) < 40) {
            const float k = float(std::pow(10.0, db / 20.0));
            for (auto* vv : {&pre, &card})
                for (auto& v : *vv) for (auto& f : v) for (auto& x : f.z.data) x *= k;
        }
    }
    int replaced = 0;
    for (int k = 0; k < kPresets; ++k) if (!pre[size_t(k)].empty()) { assemble(pre[size_t(k)], presets[size_t(k)]); ++replaced; }
    for (int k = 0; k < 256; ++k)
        if (!card[size_t(k)].empty()) {
            if (cards.size() <= size_t(k)) cards.resize(size_t(k + 1));
            assemble(card[size_t(k)], cards[size_t(k)]);
            cards[size_t(k)].name = "Card wave " + std::to_string(k + 1);
            ++replaced;
        }
    report = std::to_string(files) + " files, " + std::to_string(replaced) + " waves." + (problems.empty() ? "" : "\n" + problems);
    return replaced;
}

std::shared_ptr<const WaveBank> WaveBank::standard() {
    static std::mutex m;
    static std::shared_ptr<const WaveBank> bank;
    std::lock_guard<std::mutex> lock(m);
    if (!bank) bank = std::make_shared<const WaveBank>();
    return bank;
}

} // namespace evk
