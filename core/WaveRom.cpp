// SPDX-License-Identifier: AGPL-3.0-or-later
#include "WaveRom.h"
#include "WmWaves.h"
#include "WaveShape.h"
#include "Utf8Path.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace evk::rom {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSr = kRate;
double hz(double note) { return 440.0 * std::exp2((note - 69.0) / 12.0); }

// ---------------------------------------------------------------- small DSP kit
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 1u) {}
    uint32_t u() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double uni() { return (u() >> 8) * (1.0 / 16777216.0); }        // 0..1
    double bi() { return uni() * 2.0 - 1.0; }                      // -1..1
};

struct SineTable {                                                // fast sine for additive synthesis
    static constexpr int N = 8192;
    float t[N + 1];
    SineTable() { for (int i = 0; i <= N; ++i) t[i] = float(std::sin(2.0 * kPi * i / N)); }
    float operator()(double phase) const {                         // phase in cycles
        const double p = (phase - std::floor(phase)) * N;
        const int i = int(p);
        const float f = float(p - i);
        return t[i] + (t[i + 1] - t[i]) * f;
    }
};
const SineTable& sine() { static const SineTable s; return s; }

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    static Biquad make(int type, double f, double q) {   // 0 band-pass (peak 1), 1 high-pass, 2 low-pass
        Biquad b; const double w = 2 * kPi * std::min(f, kSr * 0.45) / kSr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al;
        if (type == 0) { b.b0 = al / a0; b.b1 = 0; b.b2 = -al / a0; }
        else if (type == 1) { b.b0 = (1 + c) / 2 / a0; b.b1 = -(1 + c) / a0; b.b2 = (1 + c) / 2 / a0; }
        else { b.b0 = (1 - c) / 2 / a0; b.b1 = (1 - c) / a0; b.b2 = (1 - c) / 2 / a0; }
        b.a1 = -2 * c / a0; b.a2 = (1 - al) / a0;
        return b;
    }
};

// smooth random wobble: two slow sines with random rates and phases, -1..1
struct Wobble {
    double r1, r2, p1, p2;
    Wobble(Rng& r, double lo, double hi) : r1(lo + (hi - lo) * r.uni()), r2(lo + (hi - lo) * r.uni()), p1(r.uni()), p2(r.uni()) {}
    double at(double t) const { return 0.6 * sine()(p1 + r1 * t) + 0.4 * sine()(p2 + r2 * t); }
};

size_t secs(double s) { return size_t(std::max(1.0, s * kSr)); }

// Adds amp * (mix e^(-t/tau1) + (1-mix) e^(-t/tau2)) * sin(2 pi f t + phase) to `out`, with a 0.5 ms fade-in.
// A rotating phasor and multiplicative envelopes: far cheaper than calling sin and exp per sample.
void addPartial(std::vector<float>& out, double f, double amp, double tau1, double tau2, double mix, double phase) {
    if (f <= 0 || f >= kSr * 0.47) return;
    const double w = 2 * kPi * f / kSr, c = std::cos(w), sn = std::sin(w);
    double re = std::cos(2 * kPi * phase), im = std::sin(2 * kPi * phase);
    double e1 = amp * mix, e2 = amp * (1 - mix);
    const double d1 = std::exp(-1.0 / (tau1 * kSr)), d2 = std::exp(-1.0 / (tau2 * kSr));
    const size_t fadeN = size_t(0.0005 * kSr);
    for (size_t i = 0; i < out.size(); ++i) {
        double v = (e1 + e2) * im;
        if (i < fadeN) v *= double(i) / double(fadeN);
        out[i] += float(v);
        const double r2 = re * c - im * sn; im = re * sn + im * c; re = r2;
        e1 *= d1; e2 *= d2;
        if ((i & 4095) == 4095) { const double m = 1.0 / std::sqrt(re * re + im * im); re *= m; im *= m; if (e1 + e2 < amp * 1e-5) break; }
    }
}

void peakNormalise(std::vector<float>& d, float peak = 0.89f) {
    float m = 0;
    for (auto& x : d) { if (!std::isfinite(x)) x = 0; m = std::max(m, std::abs(x)); }
    if (m > 1e-9f) for (auto& x : d) x *= peak / m;
}

void fadeOut(std::vector<float>& d, double seconds) {
    const size_t n = std::min(d.size(), secs(seconds));
    for (size_t i = 0; i < n; ++i) { const double g = 0.5 - 0.5 * std::cos(kPi * double(i) / double(n)); d[d.size() - 1 - i] *= float(g); }
}

void fadeIn(std::vector<float>& d, double seconds) {
    const size_t n = std::min(d.size(), secs(seconds));
    for (size_t i = 0; i < n; ++i) d[i] *= float(double(i) / double(n));
}

// Makes [ls, le) loop seamlessly: the last `fade` samples of the loop blend into what precedes ls, so the jump from
// le-1 back to ls continues smoothly. Equal-power for uncorrelated material. Trims the data at le.
void bakeLoop(Zone& z, size_t ls, size_t le, size_t fade, size_t search = 0) {
    auto& d = z.data;
    le = std::min(le, d.size());
    if (search > 0 && le > ls + search + 2 * fade) {
        // move the end back (by up to `search` samples) to where the waveform best matches what precedes the start
        const size_t win = std::min(fade, ls);
        double best = -2; size_t bestLe = le;
        for (size_t e = le - search; e <= le; ++e) {
            double xy = 0, xx = 0, yy = 0;
            for (size_t i = 0; i < win; i += 2) { const double x = d[e - win + i], y = d[ls - win + i]; xy += x * y; xx += x * x; yy += y * y; }
            const double r = xy / std::sqrt(xx * yy + 1e-20);
            if (r > best) { best = r; bestLe = e; }
        }
        le = bestLe;
    }
    fade = std::min({fade, ls, (le - ls) / 2});
    // crossfade law from how alike the two stretches are: linear when alike (no level bump), equal-power when not
    double xy = 0, xx = 0, yy = 0;
    for (size_t i = 0; i < fade; ++i) { const double x = d[le - fade + i], y = d[ls - fade + i]; xy += x * y; xx += x * x; yy += y * y; }
    const double r = std::clamp(xy / std::sqrt(xx * yy + 1e-20), 0.0, 1.0);
    for (size_t i = 0; i < fade; ++i) {
        const double x = (i + 0.5) / double(fade);
        const double a = r * (1.0 - x) + (1.0 - r) * std::cos(0.5 * kPi * x);
        const double b = r * x + (1.0 - r) * std::sin(0.5 * kPi * x);
        d[le - fade + i] = float(a * d[le - fade + i] + b * d[ls - fade + i]);
    }
    d.resize(le);
    z.loopStart = int(ls);
    z.loopEnd = int(le);
}

// For perfectly periodic sounds: a loop length that holds a whole number of cycles (within a fraction of a cent).
size_t periodicLoop(double f0, double minSeconds) {
    size_t best = secs(minSeconds); double bestErr = 1e9;
    for (int cycles = std::max(1, int(minSeconds * f0)); cycles < int(minSeconds * f0) + 400; ++cycles) {
        const double len = cycles * kSr / f0, err = std::abs(len - std::round(len));
        if (err < bestErr) { bestErr = err; best = size_t(std::round(len)); if (err < 0.002) break; }
    }
    return best;
}

std::vector<int> roots(int lo, int hi, int step) {
    std::vector<int> r;
    for (int n = lo; n <= hi; n += step) r.push_back(n);
    return r;
}

// ---------------------------------------------------------------- 1. sustained tones (bowed, blown, organ, voice)
struct Formant { double f, gain, bw; };
struct Sustain {
    double tilt = 1.0;              // harmonic amplitude ~ k^-tilt
    double evenGain = 1.0;          // < 1: hollow, clarinet-like
    std::vector<Formant> formants;  // resonances (body, bore, vocal tract)
    double cutoff = 9000;           // gentle top roll-off
    int voices = 1;                 // ensemble size
    double spreadCents = 0;
    double vibRate = 0, vibCents = 0, vibDelay = 0;
    double jitter = 0.06;           // slow random movement of each harmonic's level
    double attack = 0.05;           // seconds for the fundamental
    double bloom = 0;               // higher harmonics arrive later by this many seconds per harmonic (brass)
    double noise = 0, noiseHz = 2000, noiseQ = 0.8, noiseAttack = 0;   // breath / bow noise; extra noise at the start
    double loopSeconds = 0.6;
    double releaseSeconds = 0;      // (unused for loops)
    double brightBoost = 0;         // extra brightness at the very start (decays over the attack)
    double pulse = -1;              // >0: pulse-like spectrum with this width (synth)
    std::vector<double> harmonics;  // if set: these harmonic levels exactly (organ drawbars)
};

double formantGain(const Sustain& s, double f) {
    double g = 1.0;
    for (const auto& fm : s.formants) { const double x = (f - fm.f) / fm.bw; g += fm.gain / (1.0 + x * x); }
    const double c = f / s.cutoff;
    return g / (1.0 + c * c * c * c);
}

Zone renderSustain(const Sustain& s, int root, uint32_t seed) {
    Zone z; z.root = root;
    const double f0 = hz(root);
    const double headSeconds = std::max(0.35, s.attack * 3 + s.bloom * 12 + s.vibDelay + 0.15);
    const bool periodic = !(s.voices > 1 || s.vibCents > 0 || s.jitter > 0 || s.noise > 0);
    double loopSec = s.loopSeconds;
    if (s.voices == 1 && s.vibCents > 0 && s.vibRate > 0) loopSec = std::max(1.0, std::round(loopSec * s.vibRate)) / s.vibRate;   // whole vibrato cycles
    const size_t loopLen = periodic ? periodicLoop(f0, 0.25) : secs(loopSec);
    const size_t searchLen = periodic ? 0 : size_t(1.5 * kSr / f0) + 1;
    const size_t ls = secs(headSeconds), total = ls + loopLen + searchLen;
    z.data.assign(total, 0.0f);
    Rng rng(seed);
    const int maxK = std::max(1, int(kSr * 0.45 / f0));
    std::vector<double> amp(size_t(maxK) + 1, 0.0);
    for (int k = 1; k <= maxK; ++k) {
        double a = std::pow(double(k), -s.tilt) * formantGain(s, k * f0);
        if (k % 2 == 0) a *= s.evenGain;
        if (s.pulse > 0) a = std::abs(std::sin(kPi * k * s.pulse)) / k;
        if (!s.harmonics.empty()) a = size_t(k) <= s.harmonics.size() ? s.harmonics[size_t(k) - 1] : 0.0;
        amp[size_t(k)] = a;
    }
    const auto& sn = sine();
    for (int v = 0; v < s.voices; ++v) {
        const double cents = s.voices > 1 ? s.spreadCents * (2.0 * v / (s.voices - 1) - 1.0) + rng.bi() * s.spreadCents * 0.15 : 0.0;
        const double fv = f0 * std::exp2(cents / 1200.0);
        const double vibPhase = rng.uni(), vibRate = s.voices > 1 ? s.vibRate * (1.0 + 0.08 * rng.bi()) : s.vibRate;
        const double delayV = s.voices > 1 ? 0.03 * rng.uni() : 0.0;
        std::vector<Wobble> wob;
        for (int k = 0; k <= maxK; ++k) wob.emplace_back(rng, 0.3, 4.0);
        std::vector<double> ph(size_t(maxK) + 1);
        for (auto& p : ph) p = rng.uni();
        double vibPh = 0;   // integrated vibrato (in cycles of f0)
        std::vector<double> gain(size_t(maxK) + 1, 0.0), gainStep(size_t(maxK) + 1, 0.0);
        const size_t block = 32;
        const int topK = std::max(1, int(kSr * 0.46 / (fv * std::exp2(s.vibCents / 1200.0))));   // stays under Nyquist through the vibrato
        for (size_t i = 0; i < total; ++i) {
            const double t = double(i) / kSr - delayV;
            if (t < 0) continue;
            if (i % block == 0) {                    // levels move slowly: compute them every 32 samples, ramp between
                const double tn = t + block / kSr;
                for (int k = 1; k <= std::min(maxK, topK); ++k) {
                    const double onset = s.attack + s.bloom * (k - 1);
                    double env = tn >= onset * 2 ? 1.0 : std::sin(0.5 * kPi * std::min(1.0, tn / (onset * 2)));
                    env *= env;
                    double a = amp[size_t(k)] * env * (1.0 + s.jitter * wob[size_t(k)].at(tn));
                    if (s.brightBoost > 0) a *= 1.0 + s.brightBoost * std::exp(-tn / std::max(0.01, s.attack)) * std::min(1.0, k / 6.0);
                    gainStep[size_t(k)] = (a - gain[size_t(k)]) / double(block);
                }
            }
            const double vibAmt = s.vibCents > 0 ? s.vibCents * std::min(1.0, std::max(0.0, (t - s.vibDelay) / 0.4)) : 0.0;
            const double inst = vibAmt > 0 ? fv * std::exp2(vibAmt * sn(vibPhase + vibRate * t) / 1200.0) : fv;
            vibPh += inst / kSr;
            double acc = 0;
            for (int k = 1; k <= std::min(maxK, topK); ++k) {
                gain[size_t(k)] += gainStep[size_t(k)];
                acc += gain[size_t(k)] * sn(ph[size_t(k)] + k * vibPh);
            }
            z.data[i] += float(acc / std::sqrt(double(s.voices)));
        }
    }
    if (s.noise > 0) {
        auto bp = Biquad::make(0, s.noiseHz, s.noiseQ);
        Wobble w(rng, 2, 9);
        double peak = 0;
        for (float x : z.data) peak = std::max(peak, double(std::abs(x)));
        for (size_t i = 0; i < total; ++i) {
            const double t = double(i) / kSr;
            const double env = std::min(1.0, t / 0.02) * (1.0 + s.noiseAttack * std::exp(-t / 0.08)) * (1.0 + 0.3 * w.at(t));
            z.data[i] += float(bp.run(rng.bi()) * s.noise * env * peak * 2.0);
        }
    }
    bakeLoop(z, ls, total, std::min(loopLen / 3, secs(0.15)), searchLen);
    peakNormalise(z.data);
    return z;
}

// ---------------------------------------------------------------- 2. plucked strings (Karplus-Strong, extended)
struct Pluck {
    double t60Low = 4.0, t60High = 1.5;      // decay of the fundamental at the lowest / highest zone
    double brightness = 0.6;                 // loop filter: 0 dull ... 1 bright
    double pickPos = 0.18;                   // where along the string it's plucked (comb in the excitation)
    double pickSoft = 0.3;                   // excitation low-pass: 0 hard pick ... 1 soft finger
    double pickup = 0;                       // electric: pickup position comb on the output
    double drive = 0;                        // electric: soft saturation
    std::vector<Formant> body;               // acoustic body resonances
    double bodyMix = 0;
    double octaveString = 0;                 // 12-string: a second string an octave up
    double buzz = 0;                         // sitar / shamisen: bridge buzz in the loop
    double seconds = 3.0;                    // maximum length
    double damp = 0;                         // extra damping (muted, pizzicato): multiplies the decay rate
    bool tailLoop = true;
};

std::vector<float> ksString(double f0, double t60, const Pluck& p, double seconds, Rng& rng) {
    const size_t total = secs(seconds);
    std::vector<float> out(total, 0.0f);
    const double N = kSr / f0;
    // loop filter: one-pole low-pass y = (1-b) x + b y1; brightness sets b
    const double b = std::clamp(0.05 + 0.6 * (1.0 - p.brightness) * std::min(1.0, 200.0 / f0 + 0.3), 0.0, 0.85);
    // tune exactly: line delay (D+1 samples) + the low-pass's phase delay at f0 + the allpass's = one period
    const double wf = 2 * kPi * f0 / kSr;
    const double lpDelay = std::atan2(b * std::sin(wf), 1.0 - b * std::cos(wf)) / wf;
    const int D = std::max(2, int(std::floor(N - lpDelay - 0.6)) - 1);
    const double want = N - lpDelay - (D + 1);                          // what the allpass must add (0.6 .. 1.6)
    auto apDelay = [&](double a) {                                       // phase delay of (a + z^-1) / (1 + a z^-1) at f0
        const double re = a + std::cos(wf), im = -std::sin(wf), re2 = 1 + a * std::cos(wf), im2 = -a * std::sin(wf);
        return -(std::atan2(im, re) - std::atan2(im2, re2)) / wf;
    };
    double lo = -0.95, hi = 0.95;                                        // the delay falls as a rises
    for (int it = 0; it < 60; ++it) { const double mid = 0.5 * (lo + hi); if (apDelay(mid) > want) lo = mid; else hi = mid; }
    const double ac = 0.5 * (lo + hi);
    const double g = std::pow(10.0, -3.0 / (std::max(0.05, t60) * f0)) ;   // per round trip
    std::vector<double> line(size_t(D) + 1, 0.0);
    // excitation: noise, softened, combed at the pick position
    const size_t exN = size_t(N);
    std::vector<double> ex(exN);
    double lp = 0;
    const double soft = 0.1 + 0.85 * p.pickSoft;
    for (auto& x : ex) { lp = lp * soft + rng.bi() * (1.0 - soft); x = lp; }
    const size_t pd = std::max<size_t>(1, size_t(p.pickPos * N));
    std::vector<double> ex2(exN);
    for (size_t i = 0; i < exN; ++i) ex2[i] = ex[i] - (i >= pd ? ex[i - pd] : 0.0);
    double mean = 0; for (double x : ex2) mean += x; mean /= double(exN);
    for (size_t i = 0; i < exN && i < line.size(); ++i) line[i] = ex2[i] - mean;
    size_t w = 0;
    double y1 = 0, apX1 = 0, apY1 = 0;
    for (size_t i = 0; i < total; ++i) {
        const double x = line[w];
        double y = (1.0 - b) * x + b * y1; y1 = y;
        const double ap = ac * y + apX1 - ac * apY1; apX1 = y; apY1 = ap;
        double fb = ap * g;
        if (p.damp > 0) fb *= std::pow(10.0, -3.0 * p.damp / (t60 * f0));
        if (p.buzz > 0) {                                     // the bridge clips the string's swing: loses energy, adds buzz
            const double th = 0.12, c = std::clamp(fb, -th, th);
            fb = c + (fb - c) * (1.0 - p.buzz);
        }
        line[w] = fb;
        w = (w + 1) % line.size();
        out[i] = float(x);
    }
    return out;
}

Zone renderPluck(const Pluck& p, int root, int lo, int hi, uint32_t seed) {
    Zone z; z.root = root;
    Rng rng(seed);
    const double f0 = hz(root), pos = hi > lo ? double(root - lo) / double(hi - lo) : 0.5;
    const double t60 = p.t60Low * std::pow(p.t60High / p.t60Low, pos);
    const double seconds = std::min({p.seconds, 2.0, t60 * 0.7 + 0.3});     // the tail loop carries it on
    auto d = ksString(f0, t60, p, seconds, rng);
    if (p.octaveString > 0) {
        Pluck q = p; q.pickPos = p.pickPos * 1.3;
        auto o = ksString(f0 * 2.0 * std::exp2(3.0 / 1200.0), t60 * 0.8, q, seconds, rng);
        auto u = ksString(f0 * std::exp2(-2.0 / 1200.0), t60, p, seconds, rng);
        for (size_t i = 0; i < d.size(); ++i) d[i] += float(p.octaveString * o[i] + 0.7 * u[i]);
    }
    if (p.pickup > 0) {
        const size_t pd = std::max<size_t>(1, size_t(p.pickup * kSr / f0));
        for (size_t i = d.size(); i-- > pd;) d[i] = d[i] - 0.8f * d[i - pd];
    }
    if (p.drive > 0) {
        float m = 1e-9f; for (float x : d) m = std::max(m, std::abs(x));
        for (auto& x : d) x = float(std::tanh(p.drive * x / m) / std::tanh(p.drive));
    }
    if (!p.body.empty() && p.bodyMix > 0) {
        std::vector<Biquad> bs;
        for (auto& f : p.body) bs.push_back(Biquad::make(0, f.f, f.f / f.bw));
        for (auto& x : d) { double r = 0; for (size_t k = 0; k < bs.size(); ++k) r += p.body[k].gain * bs[k].run(x); x = float(x * (1.0 - p.bodyMix) + r * p.bodyMix * 3.0); }
    }
    z.data = std::move(d);
    peakNormalise(z.data);
    if (p.tailLoop && z.data.size() > secs(0.8)) {
        const size_t loopLen = std::max<size_t>(secs(0.12), size_t(std::round(8 * kSr / f0)));
        const size_t le = z.data.size() - secs(0.05), ls = le - loopLen;
        bakeLoop(z, ls, le, loopLen / 2);
    } else fadeOut(z.data, 0.05);
    return z;
}

// ---------------------------------------------------------------- 3. struck: modes (bars, bells, tines, piano)
struct Mode { double ratio, amp, t60; };
struct Struck {
    std::vector<Mode> modes;
    double strikeNoise = 0.05, strikeHz = 3000, strikeDecay = 0.01;
    double decayScaleHigh = 0.5;             // highest zone decays this much faster
    double seconds = 3.0;
    bool tailLoop = false;
    double drive = 0;                        // tine asymmetry (adds even harmonics)
    double detuneCents = 0;                  // beating copies
    double tremoloHz = 0, tremoloDepth = 0;
};

Zone renderStruck(const Struck& s, int root, int lo, int hi, uint32_t seed) {
    Zone z; z.root = root;
    Rng rng(seed);
    const double f0 = hz(root), pos = hi > lo ? double(root - lo) / double(hi - lo) : 0.5;
    const double scale = std::pow(s.decayScaleHigh, pos);
    double longest = 0;
    for (auto& m : s.modes) longest = std::max(longest, m.t60 * scale);
    const double seconds = std::min({s.seconds, 2.5, longest * 0.7 + 0.2});
    const size_t total = secs(seconds);
    z.data.assign(total, 0.0f);
    for (const auto& m : s.modes) {
        const double f = f0 * m.ratio;
        if (f > kSr * 0.45) continue;
        const int copies = s.detuneCents > 0 ? 2 : 1;
        for (int c = 0; c < copies; ++c) {
            const double fc = f * std::exp2((c == 0 ? 0.0 : s.detuneCents) / 1200.0);
            const double tau = std::max(0.01, m.t60 * scale) / std::log(1000.0);
            addPartial(z.data, fc, m.amp / copies, tau, tau, 1.0, rng.uni());
        }
    }
    if (s.strikeNoise > 0) {
        auto bp = Biquad::make(0, std::min(s.strikeHz, kSr * 0.4), 1.2);
        float m = 1e-9f; for (float x : z.data) m = std::max(m, std::abs(x));
        for (size_t i = 0; i < std::min(total, secs(s.strikeDecay * 8)); ++i)
            z.data[i] += float(bp.run(rng.bi()) * s.strikeNoise * m * 4.0 * std::exp(-double(i) / kSr / s.strikeDecay));
    }
    if (s.drive > 0) {
        float m = 1e-9f; for (float x : z.data) m = std::max(m, std::abs(x));
        for (auto& x : z.data) { const double v = x / m; x = float((v + s.drive * v * v - s.drive * 0.25 * v * v * v) * m); }
        // remove the DC the asymmetry adds
        double dc = 0, prevX = 0; for (auto& x : z.data) { const double y = x - prevX + 0.999 * dc; prevX = x; dc = y; x = float(y); }
    }
    if (s.tremoloDepth > 0)
        for (size_t i = 0; i < total; ++i) z.data[i] *= float(1.0 - s.tremoloDepth * (0.5 + 0.5 * std::sin(2 * kPi * s.tremoloHz * i / kSr)));
    peakNormalise(z.data);
    if (s.tailLoop && total > secs(1.0)) {
        const size_t loopLen = std::max<size_t>(secs(0.15), size_t(std::round(10 * kSr / f0)));
        const size_t le = total - secs(0.05), ls = le - loopLen;
        bakeLoop(z, ls, le, loopLen / 2);
    } else fadeOut(z.data, 0.03);
    return z;
}

// The piano: three strings per note with stretched (inharmonic) partials, a strike-position comb, two-stage decay
// (prompt sound and aftersound), and the hammer's thump.
Zone renderPiano(int root, uint32_t seed, double seconds, double dampFactor) {
    Zone z; z.root = root;
    Rng rng(seed);
    const double f0 = hz(root);
    const double pos = std::clamp((root - 21) / 87.0, 0.0, 1.0);
    const double B = 0.00006 * std::pow(30.0, pos);                       // inharmonicity grows up the keyboard
    const double len = std::min(seconds, (3.4 - 2.4 * pos) * dampFactor + 0.3);
    const size_t total = secs(len);
    z.data.assign(total, 0.0f);
    const int strings = root < 34 ? 1 : root < 46 ? 2 : 3;
    const double hardness = 0.75 + 0.5 * pos;
    for (int k = 1; k <= 60; ++k) {
        const double fk = k * f0 * std::sqrt(1.0 + B * k * k);
        if (fk > kSr * 0.45) break;
        const double strike = std::abs(std::sin(kPi * k / 7.3)) + 0.05;
        const double a = strike * std::pow(double(k), -hardness) * (1.0 / (1.0 + std::pow(fk / (5500.0 + 3000 * pos), 2.0)));
        const double tau1 = (0.9 - 0.75 * pos) / (1.0 + 0.12 * k) * dampFactor;   // prompt sound
        const double tau2 = (5.0 - 4.2 * pos) / (1.0 + 0.05 * k) * dampFactor;     // aftersound
        const double mix = 0.75;
        for (int st = 0; st < strings; ++st) {
            const double det = strings == 1 ? 0.0 : (st - (strings - 1) / 2.0) * (0.35 + 0.25 * rng.uni());
            addPartial(z.data, fk * std::exp2(det / 1200.0), a / strings, tau1, tau2, mix, rng.uni());
        }
    }
    // hammer thump and soundboard knock
    auto lp = Biquad::make(2, 600 + 2500 * pos, 0.7);
    float m = 1e-9f; for (float x : z.data) m = std::max(m, std::abs(x));
    for (size_t i = 0; i < std::min(total, secs(0.06)); ++i) {
        const double t = double(i) / kSr;
        z.data[i] += float(lp.run(rng.bi()) * 0.35 * m * std::exp(-t / 0.012));
    }
    for (size_t i = 0; i < std::min<size_t>(total, 40); ++i) z.data[i] *= float(i / 40.0);
    peakNormalise(z.data);
    if (total > secs(1.2)) {
        const size_t loopLen = std::max<size_t>(secs(0.2), size_t(std::round(12 * kSr / f0)));
        const size_t le = total - secs(0.05), ls = le - loopLen;
        bakeLoop(z, ls, le, loopLen / 2);
    } else fadeOut(z.data, 0.05);
    return z;
}

// ---------------------------------------------------------------- 4. one-shots: drums and effects
std::vector<float> buf(double s) { return std::vector<float>(secs(s), 0.0f); }

std::vector<float> kick(double f1, double f2, double pitchTau, double decay, double click, double drive, uint32_t seed) {
    auto d = buf(decay * 1.4 + 0.1); Rng r(seed);
    double ph = 0; auto hp = Biquad::make(1, 2500, 0.7);
    for (size_t i = 0; i < d.size(); ++i) {
        const double t = double(i) / kSr;
        const double f = f2 + (f1 - f2) * std::exp(-t / pitchTau);
        ph += f / kSr;
        double v = (std::sin(2 * kPi * ph) + 0.18 * std::sin(2 * kPi * ph * 1.6) * std::exp(-t / 0.03)) * std::exp(-t * 4.6 / decay);
        v += click * hp.run(r.bi()) * std::exp(-t / 0.003);
        v += click * 0.6 * (t < 0.0015 ? 1.0 : 0.0);
        d[i] = float(std::tanh(v * (1 + drive)) / std::tanh(1 + drive));
    }
    return d;
}

std::vector<float> snare(double f, double tone, double wires, double decay, double bright, uint32_t seed) {
    auto d = buf(decay * 1.6 + 0.05); Rng r(seed);
    auto hp = Biquad::make(1, bright * 0.4, 0.7); auto bp = Biquad::make(0, bright, 0.6);
    double p1 = 0, p2 = 0;
    for (size_t i = 0; i < d.size(); ++i) {
        const double t = double(i) / kSr;
        p1 += f * (1 + 0.5 * std::exp(-t / 0.01)) / kSr; p2 += f * 1.62 / kSr;
        const double body = (std::sin(2 * kPi * p1) + 0.6 * std::sin(2 * kPi * p2)) * std::exp(-t / 0.045) * tone;
        const double n = r.bi();
        const double wire = (hp.run(n) * 0.6 + bp.run(n) * 0.8) * std::exp(-t * 4.6 / decay) * wires;
        d[i] = float(body + wire + (t < 0.002 ? r.bi() * 0.8 : 0.0));
    }
    return d;
}

// TR-style metal: six square waves at inharmonic ratios, band-passed and high-passed
std::vector<float> metal(double seconds, double decay, double hpHz, double noise, double scale, uint32_t seed) {
    auto d = buf(seconds); Rng r(seed);
    const double fs[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
    double ph[6] = {};
    auto bp = Biquad::make(0, 9000, 0.9), hp1 = Biquad::make(1, hpHz, 0.7), hp2 = Biquad::make(1, hpHz, 0.7);
    for (size_t i = 0; i < d.size(); ++i) {
        const double t = double(i) / kSr;
        double s = 0;
        for (int k = 0; k < 6; ++k) { ph[k] += fs[k] * scale / kSr; s += (ph[k] - std::floor(ph[k])) < 0.5 ? 1 : -1; }
        s = s / 6 + noise * r.bi();
        d[i] = float(hp2.run(hp1.run(bp.run(s))) * std::exp(-t * 4.6 / decay) * std::min(1.0, t * 3000));
    }
    return d;
}

std::vector<float> noiseBand(double seconds, double f, double q, uint32_t seed, double wobble = 0, int type = 0) {
    auto d = buf(seconds); Rng r(seed); Wobble w(r, 0.3, 3);
    auto bp = Biquad::make(type, f, q);
    for (size_t i = 0; i < d.size(); ++i) {
        if (wobble > 0 && i % 256 == 0) bp = [&] { auto b = Biquad::make(type, f * std::exp2(wobble * w.at(double(i) / kSr)), q); b.z1 = bp.z1; b.z2 = bp.z2; return b; }();
        d[i] = float(type < 0 ? r.bi() : bp.run(r.bi()));
    }
    return d;
}

std::vector<float> modes(std::initializer_list<Mode> ms, double f0, double seconds, double noise, uint32_t seed) {
    Struck s; s.modes = ms; s.seconds = seconds; s.strikeNoise = noise; s.strikeHz = 4000;
    return renderStruck(s, 60 + int(std::round(12 * std::log2(f0 / hz(60)))), 60, 60, seed).data;
}

Zone shot(std::vector<float> d, int root = 60, double loopFromSeconds = -1) {
    Zone z; z.root = root; z.data = std::move(d);
    if (loopFromSeconds >= 0 && z.data.size() > secs(loopFromSeconds + 0.3)) {
        const size_t le = z.data.size(), ls = secs(loopFromSeconds);
        bakeLoop(z, ls, le, std::min(secs(0.2), (le - ls) / 3));
    } else fadeOut(z.data, 0.01);
    peakNormalise(z.data);
    return z;
}

Zone head(Zone z, double seconds, double fade) {      // a transient: the start of a longer sound
    z.data.resize(std::min(z.data.size(), secs(seconds)));
    z.loopStart = z.loopEnd = -1;
    fadeOut(z.data, fade);
    peakNormalise(z.data);
    return z;
}

// vowel formants (F1-F4, bandwidths) for voices
const std::vector<Formant> kAh = {{730, 9, 90}, {1090, 5, 110}, {2440, 2.5, 160}, {3400, 1.2, 250}};
const std::vector<Formant> kOo = {{300, 9, 60}, {870, 3, 90}, {2240, 0.8, 150}, {3300, 0.4, 250}};
const std::vector<Formant> kOh = {{570, 9, 80}, {840, 5, 100}, {2410, 1.2, 150}, {3300, 0.5, 250}};
const std::vector<Formant> kEe = {{270, 7, 60}, {2290, 5, 120}, {3010, 3, 170}, {3700, 1.2, 250}};

std::vector<Zone> pitched(const std::vector<int>& rs, const std::function<Zone(int, uint32_t)>& f, uint32_t seed) {
    std::vector<Zone> zs;
    for (size_t i = 0; i < rs.size(); ++i) zs.push_back(f(rs[i], seed + uint32_t(i) * 101u));
    return zs;
}

// ---------------------------------------------------------------- the 112 waves
// An acoustic tom: a struck membrane (its circular-plate overtones), a pitch that drops as the head relaxes,
// and the stick.
std::vector<float> acousticTom(double f0, double decay, uint32_t seed) {
    auto d = buf(decay * 1.5 + 0.05); Rng r(seed);
    const double ratios[8] = {1.0, 1.59, 2.14, 2.30, 2.65, 2.92, 3.16, 3.50}, amps[8] = {1.0, 0.8, 0.6, 0.5, 0.4, 0.3, 0.22, 0.15};
    double ph[8] = {};
    for (auto& p : ph) p = r.uni();
    auto lp = Biquad::make(2, 3500, 0.7), skin = Biquad::make(0, f0 * 2.5, 1.2), skin2 = Biquad::make(0, f0 * 5.5, 1.5);
    for (size_t i = 0; i < d.size(); ++i) {
        const double t = double(i) / kSr, bend = 1.0 + 0.18 * std::exp(-t / 0.05);
        double v = 0;
        for (int k = 0; k < 8; ++k) { ph[k] += f0 * ratios[k] * bend / kSr; v += amps[k] * std::sin(2 * kPi * ph[k]) * std::exp(-t * 4.6 / (decay / (1 + 0.3 * k))); }
        const double n = r.bi();
        v += (skin.run(n) * 2.0 + skin2.run(n) * 1.2) * std::exp(-t / (decay * 0.25));   // the head's noisy ring
        v += lp.run(n) * 0.9 * std::exp(-t / 0.005);                                     // stick
        d[i] = float(std::tanh(v * 0.7));
    }
    return d;
}

// tuned against the measurements (see above)
constexpr double KICK_DECAY = 0.85, KICK_CLICK = 1.5, KICK_BEATER = 4.0, KICK_DARK = 8000;
constexpr double SN_DARK = 4500, SN_LEN = 1.35, TOM_DARK = 0, HH_DARK = 3800, HH_HP = 2000;
// The card's samples are darker than the internal waves (a lower sample rate): a gentle 2-pole low-pass, twice.
void darken(std::vector<float>& d, double hz) {
    auto a = Biquad::make(2, hz, 0.6), b = Biquad::make(2, hz * 1.3, 0.6);
    for (auto& x : d) x = float(b.run(a.run(x)));
}

// The 12 waves of Yamaha's Drums 1 card (S7702/W7702), as Evenkeel's own acoustic kit. Pitch, length and brightness
// follow measurements of a recording of the real card (body pitch, time to -40 dB, spectral centroid); the sounds
// themselves are synthesised here.
Wave buildCard(int c) {
    static const char* names[12] = {"Kick", "SD 1 Dry", "SD 1 Rim", "SD 2", "SD 3", "Tom 1", "Tom 2", "HH Light", "HH Mid", "HH Heavy", "HH Open", "HH Pedal"};
    Wave w; w.number = 112 + c; w.name = names[c - 1];
    const uint32_t seed = uint32_t(c) * 104729u + 7u;
    auto one = [&](std::vector<float> d, double dark) { if (dark > 0) darken(d, dark); w.zones = {shot(std::move(d))}; };
    switch (c) {
        case 1: { auto d = kick(110, 40, 0.025, KICK_DECAY, KICK_CLICK, 0.4, seed);           // a deep acoustic kick: beater, long low body
                  auto lp = Biquad::make(2, 1600, 0.8); Rng r(seed + 1);
                  for (size_t i = 0; i < std::min(d.size(), secs(0.03)); ++i) d[i] += float(lp.run(r.bi()) * KICK_BEATER * std::exp(-double(i) / kSr / 0.004));
                  one (d, KICK_DARK); break; }
        case 2: one (snare(200, 0.8, 0.8, 0.42 * SN_LEN, 3000, seed), SN_DARK); break;            // SD 1 Dry
        case 3: { auto d = snare(215, 0.8, 0.7, 0.48 * SN_LEN, 3200, seed);                       // SD 1 Rim: rimshot crack on top
                  auto c2 = modes ({{1, 1, 0.05}, {2.3, 0.7, 0.04}, {3.9, 0.4, 0.03}}, 1500, 0.15, 0.4, seed + 2);
                  for (size_t i = 0; i < std::min(d.size(), c2.size()); ++i) d[i] += 0.9f * c2[i];
                  one (d, SN_DARK); break; }
        case 4: one (snare(190, 0.6, 1.0, 0.52 * SN_LEN, 3600, seed), SN_DARK); break;            // SD 2: more wires
        case 5: one (snare(150, 1.2, 0.8, 0.95 * SN_LEN * 1.25, 2200, seed), SN_DARK * 0.45); break;       // SD 3: deep, fat, ringing
        case 6: one (acousticTom(275, 0.6, seed), 0); break;                 // Tom 1 (high)
        case 7: one (acousticTom(58, 1.25, seed), TOM_DARK); break;                       // Tom 2 (floor, very low)
        case 8: one (metal(0.9, 0.3, HH_HP, 1.4, 1.1, seed), HH_DARK); break;           // HH Light: closed, tight
        case 9: one (metal(0.6, 0.5, HH_HP, 1.3, 1.05, seed), HH_DARK); break;            // HH Mid
        case 10: one (metal(1.0, 0.9, HH_HP, 1.1, 0.95, seed), HH_DARK); break;           // HH Heavy: half-open
        case 11: one (metal(3.6, 3.3, HH_HP, 1.2, 1.0, seed), HH_DARK); break;            // HH Open: a long wash
        case 12: { auto d = metal(0.55, 0.4, HH_HP, 0.8, 0.9, seed);                     // HH Pedal: the chick of closing
                   auto bp = Biquad::make(0, 1500, 2.0); Rng r(seed + 3);
                   for (size_t i = 0; i < d.size(); ++i) d[i] += float(bp.run(r.bi()) * 0.4 * std::exp(-double(i) / kSr / 0.012));
                   one (d, HH_DARK); break; }
        default: break;
    }
    return w;
}

Wave build(int n) {
    if (n > 112) return buildCard(n - 112);
    Wave w; w.number = n; w.name = WaveBank::presetName(n - 1);
    const uint32_t seed = uint32_t(n) * 7919u + 99u;
    auto sus = [&](const Sustain& s, int lo, int hi, int step = 6) {
        w.zones = pitched(roots(lo, hi, step), [&](int r, uint32_t sd) { return renderSustain(s, r, sd); }, seed);
    };
    auto pl = [&](const Pluck& p, int lo, int hi, int step = 6) {
        w.zones = pitched(roots(lo, hi, step), [&](int r, uint32_t sd) { return renderPluck(p, r, lo, hi, sd); }, seed);
    };
    auto st = [&](const Struck& s, int lo, int hi, int step = 6) {
        w.zones = pitched(roots(lo, hi, step), [&](int r, uint32_t sd) { return renderStruck(s, r, lo, hi, sd); }, seed);
    };
    auto one = [&](std::vector<float> d, double loopFrom = -1, int root = 60) { w.zones = {shot(std::move(d), root, loopFrom)}; };

    // shared recipes
    Sustain brass; brass.tilt = 0.55; brass.formants = {{1200, 3, 500}, {2600, 1.2, 800}}; brass.cutoff = 6000; brass.attack = 0.04;
    brass.bloom = 0.006; brass.jitter = 0.05; brass.vibRate = 5.2; brass.vibCents = 6; brass.vibDelay = 0.5; brass.noise = 0.004; brass.noiseHz = 1800;
    brass.brightBoost = 0;
    Sustain reed; reed.tilt = 0.9; reed.formants = {{1400, 2.5, 400}, {2800, 1.5, 700}}; reed.cutoff = 5500; reed.attack = 0.03;
    reed.jitter = 0.07; reed.vibRate = 5.0; reed.vibCents = 7; reed.vibDelay = 0.4; reed.noise = 0.012; reed.noiseHz = 2500; reed.noiseAttack = 2;
    Sustain flute; flute.tilt = 2.2; flute.cutoff = 4000; flute.attack = 0.06; flute.jitter = 0.08; flute.vibRate = 5.0; flute.vibCents = 8;
    flute.vibDelay = 0.35; flute.noise = 0.05; flute.noiseHz = 2500; flute.noiseQ = 0.7; flute.noiseAttack = 3;
    Sustain bowed; bowed.tilt = 0.85; bowed.formants = {{290, 3, 60}, {450, 2, 100}, {1000, 2.5, 250}, {2500, 3, 500}, {3200, 2, 600}};
    bowed.cutoff = 7000; bowed.attack = 0.08; bowed.jitter = 0.08; bowed.vibRate = 5.5; bowed.vibCents = 12; bowed.vibDelay = 0.3;
    bowed.noise = 0.01; bowed.noiseHz = 3000; bowed.noiseQ = 0.5; bowed.noiseAttack = 3;
    Pluck guitar; guitar.t60Low = 6; guitar.t60High = 2; guitar.brightness = 0.7; guitar.pickPos = 0.2; guitar.pickSoft = 0.2;
    guitar.body = {{100, 1.0, 20}, {210, 0.8, 40}, {400, 0.5, 120}}; guitar.bodyMix = 0.25; guitar.seconds = 4;
    Pluck ebass; ebass.t60Low = 7; ebass.t60High = 3; ebass.brightness = 0.45; ebass.pickPos = 0.25; ebass.pickSoft = 0.5; ebass.pickup = 0.12; ebass.seconds = 3.5;

    switch (n) {
        // ---- multi-sampled instruments ----
        case 1: w.zones = pitched(roots(24, 108, 6), [](int r, uint32_t sd) { return renderPiano(r, sd, 6.0, 1.0); }, seed); break;   // Piano
        case 2: { auto s = brass; s.tilt = 0.45; s.formants = {{1300, 4, 500}, {2800, 2, 700}}; s.cutoff = 7500; sus(s, 52, 88); break; }  // Trumpet
        case 3: { auto s = brass; s.tilt = 0.6; s.formants = {{1800, 6, 300}, {3500, 3, 500}}; s.evenGain = 0.7; s.cutoff = 5000; s.vibCents = 4; sus(s, 52, 88); break; }   // MuteTp
        case 4: { auto s = brass; s.tilt = 1.4; s.formants = {{450, 4, 150}, {900, 1.5, 300}}; s.cutoff = 2200; s.bloom = 0.01; sus(s, 36, 76); break; }  // Horn
        case 5: { auto s = brass; s.tilt = 1.1; s.formants = {{900, 3, 300}}; s.cutoff = 3500; sus(s, 48, 84); break; }                      // Flugel
        case 6: { auto s = brass; s.tilt = 0.6; s.formants = {{500, 3, 200}, {1200, 2, 400}}; s.cutoff = 5000; s.bloom = 0.008; sus(s, 34, 72); break; }   // Trombone
        case 7: { auto s = brass; s.voices = 5; s.spreadCents = 9; s.vibCents = 4; s.loopSeconds = 0.9; sus(s, 36, 84); break; }               // Brass section
        case 8: { auto s = flute; sus(s, 60, 96); break; }                                                                                      // Flute
        case 9: { auto s = reed; s.evenGain = 0.15; s.tilt = 0.7; s.formants = {{1500, 1.5, 500}}; s.cutoff = 3500; s.noise = 0.008; sus(s, 50, 90); break; }   // Clarinet
        case 10: { auto s = reed; s.tilt = 0.75; s.formants = {{550, 3, 150}, {1600, 2.5, 400}, {2900, 1.5, 600}}; s.noise = 0.02; s.cutoff = 5000; sus(s, 44, 80); break; }   // Tenor Sax
        case 11: { auto s = reed; s.tilt = 0.7; s.formants = {{750, 3, 200}, {1900, 2.5, 500}, {3200, 1.5, 700}}; s.noise = 0.018; s.cutoff = 6000; sus(s, 49, 85); break; }  // Alto Sax
        case 12: { auto p = guitar; p.brightness = 0.85; p.pickSoft = 0.1; p.bodyMix = 0.3; pl(p, 40, 88); break; }                          // GtrSteel
        case 13: { auto p = guitar; p.body = {}; p.pickup = 0.08; p.brightness = 0.75; p.t60Low = 7; p.t60High = 3; pl(p, 40, 88); break; }  // EGSngl (single-coil)
        case 14: { auto p = guitar; p.body = {}; p.pickup = 0.2; p.brightness = 0.6; p.drive = 1.2; p.t60Low = 7; p.t60High = 3; pl(p, 40, 88); break; }  // EGHumbk
        case 15: { Struck s; s.modes = {{1, 0.25, 1.2}, {2, 1.0, 2.2}, {4, 0.35, 1.6}, {6, 0.1, 1.0}}; s.strikeNoise = 0.02; s.seconds = 2.5; s.tailLoop = true; st(s, 40, 88); break; }  // EG Harmo(nics)
        case 16: { auto p = guitar; p.body = {}; p.pickup = 0.12; p.damp = 6; p.brightness = 0.4; p.seconds = 0.7; p.tailLoop = false; pl(p, 40, 88); break; }   // EG mute
        case 17: { auto p = ebass; pl(p, 28, 64); break; }                                                                                    // E.Bass
        case 18: { auto p = ebass; p.pickSoft = 0.85; p.brightness = 0.35; p.pickPos = 0.12; p.drive = 0.6; pl(p, 28, 64); break; }        // Thumping
        case 19: { auto p = ebass; p.pickSoft = 0.0; p.brightness = 0.9; p.pickPos = 0.07; p.drive = 0.8; pl(p, 28, 64); break; }          // Popping (slap)
        case 20: { auto p = ebass; p.pickSoft = 0.9; p.brightness = 0.3; p.pickPos = 0.4; p.t60Low = 9; pl(p, 28, 64); break; }            // Fretless
        case 21: { auto p = ebass; p.pickup = 0; p.body = {{80, 1, 20}, {160, 0.8, 50}, {320, 0.5, 120}}; p.bodyMix = 0.4; p.pickSoft = 0.7; p.t60Low = 4; p.t60High = 1.5; pl(p, 28, 64); break; }   // Wood Bass
        case 22: { Pluck p; p.brightness = 0.95; p.pickSoft = 0.0; p.pickPos = 0.1; p.buzz = 0.3; p.t60Low = 2.5; p.t60High = 1.0; p.body = {{450, 1, 80}, {1100, 1, 200}}; p.bodyMix = 0.35; pl(p, 50, 86); break; }   // Shamisen
        case 23: { Pluck p; p.brightness = 0.8; p.pickSoft = 0.15; p.pickPos = 0.15; p.t60Low = 4; p.t60High = 1.5; p.body = {{300, 1, 60}, {800, 0.8, 200}}; p.bodyMix = 0.3; pl(p, 50, 92); break; }    // Koto
        case 24: { auto s = bowed; sus(s, 55, 96); break; }                                                                                   // Violin
        case 25: { Pluck p; p.brightness = 0.35; p.pickSoft = 0.8; p.pickPos = 0.3; p.t60Low = 0.9; p.t60High = 0.35; p.body = bowed.formants; p.bodyMix = 0.35; p.tailLoop = false; p.seconds = 1.2; pl(p, 36, 96); break; }   // Pizz
        case 26: { auto s = bowed; s.voices = 8; s.spreadCents = 8; s.vibCents = 9; s.attack = 0.15; s.loopSeconds = 1.0; s.noise = 0.004; sus(s, 36, 96); break; }   // Strings
        case 27: { Sustain s; s.tilt = 1.0; s.cutoff = 2500; s.jitter = 0; s.attack = 0.003; sus(s, 24, 72, 12); break; }                 // AnlgBass
        case 28: { Sustain s; s.tilt = 1.0; s.cutoff = 5000; s.voices = 2; s.spreadCents = 7; s.jitter = 0.01; s.attack = 0.03; s.loopSeconds = 1.0; sus(s, 36, 96, 12); break; }   // Anlg Brs
        case 29: { Sustain s; s.tilt = 1.1; s.formants = kAh; s.cutoff = 5000; s.voices = 8; s.spreadCents = 8; s.vibRate = 5; s.vibCents = 10; s.attack = 0.12;
                   s.noise = 0.015; s.noiseHz = 1200; s.loopSeconds = 1.0; sus(s, 43, 84); break; }                                         // Chorus
        case 30: { Sustain s; s.tilt = 1.4; s.formants = kOo; s.cutoff = 3500; s.voices = 6; s.spreadCents = 14; s.vibRate = 4.5; s.vibCents = 8; s.attack = 0.25;
                   s.noise = 0.04; s.noiseHz = 900; s.loopSeconds = 1.1; sus(s, 43, 84); break; }                                           // Texture 1 (airy choir)
        case 31: { Struck s; s.modes = {{1, 1, 3.5}, {4.0, 0.3, 1.2}, {10.0, 0.06, 0.4}}; s.strikeNoise = 0.03; s.seconds = 4; s.tailLoop = true; st(s, 53, 89); break; }   // Vib 1
        case 32: { Struck s; s.modes = {{1, 1, 1.2}, {3.9, 0.35, 0.35}, {9.2, 0.08, 0.12}}; s.strikeNoise = 0.06; s.strikeHz = 2000; s.seconds = 1.6; st(s, 45, 96); break; }   // Marimba
        case 33: { Struck s; s.modes = {{1, 0.5, 5}, {2.76, 0.9, 4}, {5.40, 0.7, 3}, {8.93, 0.4, 2}, {13.34, 0.2, 1.4}, {18.64, 0.1, 1}}; s.strikeNoise = 0.03; s.seconds = 5; s.tailLoop = true; s.decayScaleHigh = 0.7; st(s, 60, 84); break; }   // Tubular
        case 34: { Struck s; s.modes = {{1, 1, 2.0}, {3.0, 0.15, 0.6}, {4.1, 0.06, 0.4}}; s.strikeNoise = 0.03; s.seconds = 2.5; s.tailLoop = true; st(s, 60, 108); break; }   // CeleWv
        case 35: { Pluck p; p.brightness = 0.95; p.pickSoft = 0.0; p.pickPos = 0.08; p.t60Low = 5; p.t60High = 1.2; p.body = {{220, 0.7, 60}, {600, 0.6, 200}}; p.bodyMix = 0.2; pl(p, 36, 96); break; }   // HarpsiWv
        case 36: { Struck s; s.modes = {{1, 1, 3.5}, {2.0, 0.12, 1.5}, {7.1, 0.35, 0.15}, {14.3, 0.08, 0.06}}; s.strikeNoise = 0.02; s.drive = 0.25; s.seconds = 4; s.tailLoop = true; st(s, 36, 96); break; }   // E.P. Wv
        case 37: { Sustain s; s.tilt = 1.3; s.evenGain = 0.6; s.formants = {{800, 1, 300}}; s.cutoff = 4500; s.jitter = 0.02; s.attack = 0.06; s.noise = 0.02; s.noiseHz = 3000; s.noiseAttack = 4; sus(s, 36, 96); break; }   // PipeWv
        case 38: { Sustain s; s.jitter = 0; s.attack = 0.005; s.cutoff = 12000;                                                          // Organ Wv: drawbars 8', 4', 2 2/3', 2', 1 3/5', 1'
                   s.harmonics = {1.0, 0.7, 0.5, 0.45, 0.0, 0.3, 0.0, 0.25, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.12};
                   sus(s, 36, 96, 12); break; }
        case 39: { auto s = brass; s.tilt = 1.2; s.formants = {{300, 3, 120}, {700, 1.5, 250}}; s.cutoff = 1800; sus(s, 28, 62); break; }  // TubaWv
        case 40: { auto s = flute; s.cutoff = 6000; s.noise = 0.03; sus(s, 72, 108); break; }                                                // PiccoWv
        case 41: { auto s = reed; s.tilt = 0.6; s.formants = {{1100, 3, 300}, {2600, 2, 600}}; s.cutoff = 7000; sus(s, 56, 92); break; }    // S.SaxWv
        case 42: { auto s = reed; s.tilt = 0.8; s.formants = {{450, 4, 120}, {1150, 2, 300}}; s.cutoff = 3000; s.vibCents = 4; sus(s, 34, 72); break; }   // BassonWv
        case 43: { auto s = flute; s.tilt = 1.8; s.noise = 0.035; s.vibCents = 3; s.formants = {{1500, 1, 500}}; sus(s, 60, 96); break; }    // RecoWv
        case 44: { auto s = brass; s.tilt = 0.6; s.formants = {{1700, 7, 250}, {3300, 3, 400}}; s.evenGain = 0.6; s.cutoff = 4500; sus(s, 52, 88); break; }   // MuteTpWv
        case 45: { auto p = guitar; p.brightness = 0.5; p.pickSoft = 0.6; p.t60Low = 4; p.t60High = 1.5; pl(p, 40, 88); break; }              // GutWv (nylon)
        case 46: { auto p = guitar; p.octaveString = 0.6; p.brightness = 0.85; pl(p, 40, 88); break; }                                       // 12StrWv
        case 47: { auto p = ebass; p.pickup = 0.08; pl(p, 28, 64); break; }                                                                   // Bass Wv
        case 48: { auto s = bowed; s.formants = {{220, 3, 60}, {400, 2, 100}, {900, 2, 250}, {2000, 2, 500}}; s.cutoff = 5000; sus(s, 36, 76); break; }   // Cello Wv
        case 49: { auto s = bowed; s.formants = {{120, 3, 40}, {300, 2, 100}, {700, 1.5, 250}}; s.cutoff = 3000; s.vibCents = 8; sus(s, 28, 62); break; }   // ContraWv
        case 50: { Struck s; s.modes = {{1, 1, 0.5}, {3.0, 0.5, 0.2}, {6.0, 0.2, 0.08}, {9.8, 0.08, 0.05}}; s.strikeNoise = 0.15; s.strikeHz = 5000; s.seconds = 0.8; st(s, 65, 108); break; }   // Xylo Wv
        case 51: { Struck s; s.modes = {{1, 1, 2.5}, {2.71, 0.4, 1.2}, {5.15, 0.2, 0.6}, {8.43, 0.08, 0.3}}; s.strikeNoise = 0.08; s.strikeHz = 7000; s.seconds = 3; s.tailLoop = true; st(s, 72, 108); break; }   // GlockWv
        case 52: { Pluck p; p.brightness = 0.6; p.pickSoft = 0.55; p.pickPos = 0.5; p.t60Low = 6; p.t60High = 1.5; p.body = {{250, 0.8, 80}, {700, 0.5, 250}}; p.bodyMix = 0.25; pl(p, 36, 96); break; }   // Harp Wv
        case 53: { Pluck p; p.brightness = 0.95; p.pickSoft = 0.0; p.pickPos = 0.06; p.buzz = 0.5; p.t60Low = 5; p.t60High = 2; p.body = {{180, 1, 50}, {600, 0.8, 150}}; p.bodyMix = 0.3; pl(p, 48, 84); break; }   // SitarWv
        case 54: { Struck s; s.modes = {{1, 1, 1.6}, {2.0, 0.6, 1.2}, {2.98, 0.35, 0.9}, {3.96, 0.2, 0.6}, {5.1, 0.1, 0.4}}; s.strikeNoise = 0.05; s.seconds = 2.5; s.tailLoop = true; st(s, 52, 88); break; }   // StlDrmWv
        case 55: { auto s = reed; s.tilt = 0.5; s.evenGain = 1.0; s.formants = {{2200, 3, 600}}; s.cutoff = 7000; s.vibCents = 0; s.jitter = 0.03; s.noise = 0.006; sus(s, 48, 96); break; }   // MtReedWv (harmonica / accordion reed)
        case 56: { Sustain s; s.tilt = 1.2; s.formants = kOh; s.cutoff = 4000; s.attack = 0.05; s.vibRate = 5; s.vibCents = 9; s.noise = 0.02; s.noiseHz = 800; s.noiseAttack = 3; sus(s, 43, 84); break; }   // Vox Attack
        // ---- synth waves: band-limited, perfect loops ----
        case 57: { Sustain s; s.tilt = 1.0; s.jitter = 0; s.attack = 0.002; s.cutoff = 12000; sus(s, 24, 108, 12); break; }                // AnlgSaw 1
        case 58: { Sustain s; s.tilt = 1.0; s.jitter = 0; s.attack = 0.002; s.cutoff = 12000; s.voices = 2; s.spreadCents = 8; s.loopSeconds = 1.0; sus(s, 24, 108, 12); break; }   // AnlgSaw 2
        case 59: { Sustain s; s.tilt = 0.3; s.jitter = 0; s.attack = 0.002; s.formants = {{1800, 6, 200}, {4200, 4, 300}}; s.cutoff = 9000; s.evenGain = 0.3; sus(s, 24, 108, 12); break; }   // Digital 1
        case 60: { Sustain s; s.tilt = 0.6; s.jitter = 0; s.attack = 0.002; s.formants = {{900, 8, 100}, {2900, 5, 200}}; s.cutoff = 8000; sus(s, 24, 108, 12); break; }   // Digital 2
        case 61: { Sustain s; s.tilt = 0.2; s.jitter = 0; s.attack = 0.002; s.evenGain = 0.0; s.formants = {{3000, 10, 400}}; s.cutoff = 6000; sus(s, 24, 108, 12); break; }   // Digital 3
        case 62: { Sustain s; s.pulse = 0.10; s.jitter = 0; s.attack = 0.002; s.cutoff = 12000; sus(s, 24, 108, 12); break; }               // Pulse 10
        case 63: { Sustain s; s.pulse = 0.25; s.jitter = 0; s.attack = 0.002; s.cutoff = 12000; sus(s, 24, 108, 12); break; }               // Pulse 25
        case 64: { Sustain s; s.pulse = 0.50; s.jitter = 0; s.attack = 0.002; s.cutoff = 12000; sus(s, 24, 108, 12); break; }               // Pulse 50 (square)
        case 65: { Sustain s; s.tilt = 2.0; s.evenGain = 0.0; s.jitter = 0; s.attack = 0.002; sus(s, 24, 108, 12); break; }               // Tri
        // ---- transients ----
        case 66: w.zones = {head(renderPiano(60, seed, 1.0, 1.0), 0.45, 0.15)}; break;                                                       // Piano Np
        case 67: { Struck s; s.modes = {{1, 1, 3.5}, {2.0, 0.12, 1.5}, {7.1, 0.5, 0.15}, {14.3, 0.15, 0.06}}; s.strikeNoise = 0.05; s.drive = 0.3; s.seconds = 1;
                   w.zones = {head(renderStruck(s, 60, 60, 60, seed), 0.40, 0.12)}; break; }                                                 // E.P. Np
        case 68: { Struck s; s.modes = {{1, 1, 3.5}, {4.0, 0.4, 1.2}, {10.0, 0.15, 0.4}}; s.strikeNoise = 0.08; s.seconds = 1;
                   w.zones = {head(renderStruck(s, 72, 72, 72, seed), 0.35, 0.1)}; break; }                                                  // Vibe Np
        case 69: w.zones = pitched(roots(24, 108, 12), [](int r, uint32_t sd) { return renderPiano(r, sd, 0.9, 0.12); }, seed); break;    // DmpPiano
        case 70: case 71: case 72: {                                                                                                          // Bottles: blown
            const int r = n == 70 ? 72 : n == 71 ? 79 : 86;
            Sustain s; s.tilt = 3.5; s.jitter = 0.05; s.attack = 0.05; s.noise = 0.12; s.noiseHz = hz(r); s.noiseQ = 8; s.noiseAttack = 2;
            w.zones = {head(renderSustain(s, r, seed), 0.6, 0.35)}; break; }
        case 73: one (modes ({{1, 1, 0.5}, {2.63, 0.5, 0.3}, {4.5, 0.25, 0.15}}, 520, 0.7, 0.1, seed)); break;                              // Tube (struck)
        case 74: { Sustain s; s.tilt = 1.1; s.formants = kAh; s.cutoff = 4000; s.attack = 0.02; s.noise = 0.05; s.noiseHz = 2500; s.noiseAttack = 8;
                   w.zones = {head(renderSustain(s, 55, seed), 0.3, 0.12)}; break; }                                                         // Vocal Ga
        case 75: { Sustain s; s.tilt = 1.3; s.formants = kOh; s.cutoff = 3000; s.attack = 0.015; s.noise = 0.02; s.noiseHz = 500; s.noiseAttack = 6;
                   w.zones = {head(renderSustain(s, 55, seed), 0.3, 0.12)}; break; }                                                         // Vocal Ba
        case 76: { auto s = reed; s.noise = 0.05; s.noiseAttack = 5; w.zones = {head(renderSustain(s, 62, seed), 0.30, 0.1)}; break; }    // Sax trans
        case 77: { auto s = bowed; s.noise = 0.05; s.noiseAttack = 5; w.zones = {head(renderSustain(s, 67, seed), 0.22, 0.1)}; break; }   // Bow trans
        // ---- other ----
        case 78: { auto d = buf(0.25); double ph = 0;                                                                                         // Texture 5: a bubble
                   for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; ph += (350 + 2400 * t * t * 16) / kSr; d[k] = float(std::sin(2 * kPi * ph) * std::sin(kPi * std::min(1.0, t / 0.25)) * std::exp(-t * 6)); }
                   one (d); break; }
        case 79: { auto d = noiseBand(0.7, 2500, 0.8, seed); Rng r(seed);                                                                    // Texture 6: crackling paper
                   for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; d[k] *= float((0.3 + (r.uni() < 0.02 ? 3.0 : 0.0)) * std::min(1.0, t / 0.02) * std::exp(-t * 3)); }
                   one (d); break; }
        case 80: one (modes ({{1, 1, 0.25}, {2.75, 0.5, 0.12}, {5.6, 0.25, 0.06}}, 800, 0.4, 0.3, seed)); break;                            // Bamboo
        case 81: { auto d = modes ({{1, 1, 0.5}, {2.4, 0.3, 0.3}}, 1500, 1.4, 0.2, seed);                                                  // Cup Echo
                   const size_t dl = secs(0.14); for (size_t k = d.size(); k-- > dl;) d[k] += 0.55f * d[k - dl];
                   one (d); break; }
        case 82: { Sustain s; s.tilt = 0.2; s.jitter = 0; s.attack = 0.001; s.formants = {{3000, 8, 500}}; s.cutoff = 10000; s.noise = 0.2; s.noiseHz = 6000; s.noiseAttack = 6;
                   w.zones = {head(renderSustain(s, 72, seed), 0.70, 0.2)}; break; }                                                        // Digi Atk
        case 83: { Struck s; s.modes = {{1, 1, 6}, {1.48, 0.6, 5}, {2.03, 0.5, 4}, {2.92, 0.35, 3}, {4.12, 0.2, 2}, {5.4, 0.1, 1.5}}; s.detuneCents = 2.5;
                   s.strikeNoise = 0.05; s.strikeHz = 1500; s.seconds = 6; s.tailLoop = true; w.zones = {renderStruck(s, 55, 55, 55, seed)}; break; }   // Texture 3 (temple bell)
        case 84: { Sustain s; s.tilt = 0.9; s.formants = kEe; s.cutoff = 6000; s.vibRate = 6; s.vibCents = 15; s.attack = 0.04; s.noise = 0.02; s.noiseHz = 3000; sus(s, 55, 91, 12); break; }   // Texture 4
        case 85: { auto d = noiseBand(2.5, 900, 4, seed, 1.2); Rng r(seed + 1);                                                              // Water: bubbling, looped
                   for (size_t k = 0; k < d.size(); ++k) d[k] *= float(0.5 + 0.5 * std::abs(std::sin(2 * kPi * (3 + 2 * r.uni() * 0.01) * double(k) / kSr)));
                   one (d, 0.2); break; }
        case 86: one (noiseBand(2.0, 4000, 0.5, seed, 0.2, 1), 0.2); break;                                                                   // Steam
        case 87: one (noiseBand(2.0, 1000, 25, seed), 0.2); break;                                                                            // Narrow
        case 88: { Sustain s; s.tilt = 1.6; s.formants = kOo; s.cutoff = 3000; s.voices = 4; s.spreadCents = 12; s.vibRate = 4; s.vibCents = 6; s.attack = 0.3;
                   s.noise = 0.12; s.noiseHz = 1200; s.noiseQ = 0.6; s.loopSeconds = 1.1; sus(s, 48, 84, 12); break; }                     // Airy
        case 89: { auto d = noiseBand(1.5, 1800, 10, seed, 0.9); one (d, 0.2); break; }                                                      // Texture 2
        case 90: one (noiseBand(1.5, 0, 0, seed, 0, -1), 0.05); break;                                                                       // Noise (white)
        case 91: { Struck s; s.modes = {{1, 1, 3}, {2.0, 0.5, 2.5}, {3.01, 0.45, 2}, {4.17, 0.35, 1.5}, {5.43, 0.3, 1.2}, {6.8, 0.2, 0.9}, {8.21, 0.1, 0.6}}; s.detuneCents = 1.5;
                   s.strikeNoise = 0.04; s.seconds = 4; s.tailLoop = true; st(s, 60, 96, 12); break; }                                       // Bell mix
        case 92: { Sustain s; s.tilt = 1.0; s.formants = kAh; s.cutoff = 5000; s.voices = 4; s.spreadCents = 10; s.vibRate = 5; s.vibCents = 9; s.attack = 0.2;
                   s.noise = 0.08; s.noiseHz = 1500; s.loopSeconds = 1.0; sus(s, 43, 84); break; }                                           // Breath Vox
        // ---- drums ----
        case 93:  one (kick(150, 48, 0.035, 0.45, 0.3, 0.6, seed)); break;          // BD1: round
        case 94:  one (kick(210, 52, 0.025, 0.35, 0.6, 1.2, seed)); break;          // BD2: punchy
        case 95:  one (kick(110, 42, 0.05, 0.8, 0.15, 0.3, seed)); break;           // BD3: long, boomy
        case 96:  one (kick(300, 58, 0.015, 0.25, 0.8, 2.0, seed)); break;          // BD4: tight, clicky
        case 97:  one (snare(185, 0.8, 0.9, 0.22, 4000, seed)); break;              // SD1
        case 98:  one (snare(230, 0.6, 1.0, 0.18, 6000, seed)); break;              // SD2: bright
        case 99:  one (snare(165, 1.0, 0.7, 0.30, 3000, seed)); break;              // SD3: fat
        case 100: { auto d = buf(1.5); Rng r(seed);                                 // SD roll: fast strokes, looped
                    const auto stroke = snare(200, 0.4, 1.0, 0.08, 4500, seed + 5);
                    for (double t = 0; t < 1.5; t += 1.0 / 28.0) { const size_t at = secs(t); const float g = float(0.7 + 0.3 * r.uni());
                        for (size_t k = 0; k < stroke.size() && at + k < d.size(); ++k) d[at + k] += g * stroke[k]; }
                    one (d, 0.3); break; }
        case 101: one (modes ({{1, 1, 0.06}, {2.3, 0.6, 0.04}, {4.1, 0.3, 0.02}}, 1700, 0.15, 0.6, seed)); break;   // Rim
        case 102: one (acousticTom(190, 0.5, seed)); break;                       // Tom 1 (high)
        case 103: one (acousticTom(120, 0.7, seed)); break;                       // Tom 2 (low)
        case 104: one (metal(0.25, 0.06, 7000, 0.4, 1.0, seed)); break;              // HH closed
        case 105: one (metal(1.0, 0.7, 7000, 0.4, 1.0, seed)); break;                // HH open
        case 106: { auto d = metal(3.0, 2.5, 3500, 1.2, 1.3, seed); fadeIn(d, 0.002); one (d); break; }   // Crash
        case 107: { auto d = metal(3.0, 2.8, 4500, 0.3, 0.9, seed);                  // Ride: shimmer plus bell
                    auto b = modes ({{1, 1, 2.0}, {1.48, 0.6, 1.5}, {2.13, 0.4, 1.0}}, 3100, 3.0, 0.1, seed);
                    for (size_t k = 0; k < std::min(d.size(), b.size()); ++k) d[k] += 0.2f * b[k];
                    one (d); break; }
        case 108: { auto d = buf(0.45); Rng r(seed); auto bp = Biquad::make(0, 1100, 1.6), bp2 = Biquad::make(0, 2400, 1.0);   // Claps
                    for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; double e = 0.6 * std::exp(-t * 14) * (t > 0.033 ? 1 : 0);
                        for (double b : {0.0, 0.010, 0.021, 0.033}) if (t >= b && t < b + 0.012) e = std::max(e, std::exp(-(t - b) * 220));
                        const double nz = r.bi(); d[k] = float((bp.run(nz) + 0.4 * bp2.run(nz)) * e); }
                    one (d); break; }
        case 109: { auto d = buf(0.6); double a = 0, b = 0; auto bp = Biquad::make(0, 800, 1.8);   // Cowbell
                    for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; a += 545 / kSr; b += 815 / kSr;
                        const double s = ((a - std::floor(a)) < 0.5 ? 1 : -1) + ((b - std::floor(b)) < 0.5 ? 1 : -1);
                        d[k] = float(bp.run(s) * (0.35 * std::exp(-t * 40) + 0.65 * std::exp(-t * 7))); }
                    one (d); break; }
        case 110: { auto d = metal(0.6, 0.35, 6000, 1.5, 1.8, seed); auto e = metal(0.6, 0.25, 6000, 1.5, 2.1, seed + 3);   // Tambourine: two shakes of jingles
                    const size_t off = secs(0.07); for (size_t k = off; k < d.size(); ++k) d[k] += 0.6f * e[k - off];
                    one (d); break; }
        case 111: { auto d = noiseBand(0.35, 6500, 1.5, seed); Rng r(seed);                                                     // Shaker: beads
                    for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; d[k] *= float(std::sin(kPi * std::min(1.0, t / 0.35)) * (0.6 + 0.4 * r.uni())); }
                    one (d); break; }
        case 112: { auto d = buf(0.7); double ph = 0;                                                                            // Analog perc: a synth blip
                    for (size_t k = 0; k < d.size(); ++k) { const double t = double(k) / kSr; ph += (550 + 1100 * std::exp(-t * 45)) / kSr;
                        const double tri = 4 * std::abs(ph - std::floor(ph) - 0.5) - 1; d[k] = float(tri * std::exp(-t * 7)); }
                    one (d); break; }
        default: break;
    }
    return w;
}

void put16(std::ofstream& o, uint16_t v) { o.put(char(v & 0xFF)); o.put(char(v >> 8)); }
void put32(std::ofstream& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.put(char((v >> (8 * i)) & 0xFF)); }

std::string noteText(int n) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[n % 12]) + std::to_string(n / 12 - 2);    // Yamaha: C3 = 60
}

} // namespace

Wave make(int number) {
    Wave w = build(number);
    if (!w.card()) for (auto& z : w.zones) z.root -= 12 * WaveBank::presetOctave(number - 1);   // sounding an octave off the key, as the original
    shape(w);
    return w;
}

std::string fileName(const Wave& w, const Zone& z) {
    char num[16];
    if (w.card()) std::snprintf(num, sizeof num, "c%03d", w.number - 112);
    else std::snprintf(num, sizeof num, "%03d", w.number);
    std::string name = w.name;
    for (auto& c : name) if (c == '/' || c == '\\' || c == ':') c = '-';
    return std::string(num) + " " + name + " " + noteText(z.root) + ".wav";
}

bool writeWav(const std::string& path, const Zone& z, std::string& error) {
    std::ofstream o(u8path(path), std::ios::binary);
    if (!o) { error = "can't write " + path; return false; }
    const uint32_t frames = uint32_t(z.data.size()), dataBytes = frames * 2;
    const bool loop = z.loopStart >= 0 && z.loopEnd > z.loopStart;
    const uint32_t smplBytes = 36 + (loop ? 24 : 0);
    o.write("RIFF", 4); put32(o, 4 + (8 + 16) + (8 + smplBytes) + (8 + dataBytes)); o.write("WAVE", 4);
    o.write("fmt ", 4); put32(o, 16); put16(o, 1); put16(o, 1); put32(o, uint32_t(kRate)); put32(o, uint32_t(kRate) * 2); put16(o, 2); put16(o, 16);
    o.write("smpl", 4); put32(o, smplBytes);
    put32(o, 0); put32(o, 0); put32(o, uint32_t(1e9 / kRate)); put32(o, uint32_t(z.root)); put32(o, 0); put32(o, 0); put32(o, 0);
    put32(o, loop ? 1 : 0); put32(o, 0);
    if (loop) { put32(o, 0); put32(o, 0); put32(o, uint32_t(z.loopStart)); put32(o, uint32_t(z.loopEnd - 1)); put32(o, 0); put32(o, 0); }
    o.write("data", 4); put32(o, dataBytes);
    for (float x : z.data) {
        const int v = int(std::lround(std::clamp(double(x), -1.0, 1.0) * 32767.0));
        put16(o, uint16_t(int16_t(v)));
    }
    if (!o) { error = "write failed: " + path; return false; }
    return true;
}

int writeRom(const std::string& folder, std::string& report, const std::function<bool(int)>& progress) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(u8path(folder), ec);
    if (ec) { report = "can't create " + folder + ": " + ec.message(); return 0; }
    fs::remove(u8path(folder) / "ROM VERSION.txt", ec);
    // waves are independent: build them on every core, report progress from this thread
    std::atomic<int> next { 1 }, done { 0 }, written { 0 };
    std::atomic<bool> stop { false };
    std::mutex m;
    std::string problems;
    auto work = [&] {
        for (int n = next++; n <= kWaves && !stop; n = next++) {
            const Wave w = make(n);
            for (const auto& z : w.zones) {
                std::string err;
                if (writeWav(u8str(u8path(folder) / fileName(w, z)), z, err)) ++written;
                else { std::lock_guard<std::mutex> l(m); problems += err + "\n"; }
            }
            ++done;
        }
    };
    const unsigned threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back(work);
    int shown = 0;
    while (shown < kWaves && !stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const int d = done.load();
        if (d != shown) { shown = d; if (progress && !progress(d)) stop = true; }
        if (d >= kWaves) break;
    }
    for (auto& t : pool) t.join();
    const int files = written.load();
    report += problems;
    if (stop) { report += "stopped\n"; return files; }
    std::ofstream readme(u8path(folder) / "README.txt");
    readme << "Evenkeel wave ROM " << kVersion << "\n\n"
           << "112 waves that follow the original preset wave list, and the 12 waves of the Drums 1 card (S7702,\n"
           << "files c001-c012), made by Evenkeel (synthesised, not sampled from\n"
           << "the original), then shaped towards the broad character of the original's waves (brightness over\n"
           << "the attack and the sustain, level over time) as measured on recordings of them. File names: wave number, name, root note (C3 = middle C). Loops and root notes are\n"
           << "also in each file's sampler chunk. To replace a wave with your own recording, put a file with the same\n"
           << "number in your sample folder (File > Sample folder...); it takes priority over this ROM.\n";
    {   // the files sit under the level the original plays its waves at (room for peaks); this puts them back
        std::ofstream gain(u8path(folder) / "gain.txt");
        char g[16]; std::snprintf(g, sizeof g, "%+.1f", kFileGainDb);
        gain << g << "\n";
    }
    std::ofstream stamp(u8path(folder) / "ROM VERSION.txt");
    stamp << kVersion << "\n" << files << "\n";
    return files;
}

bool isInstalled(const std::string& folder) {
    std::ifstream in(u8path(folder) / "ROM VERSION.txt");
    std::string v;
    return in && std::getline(in, v) && v == kVersion;
}

} // namespace evk::rom
