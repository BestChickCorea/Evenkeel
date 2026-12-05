// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the model engines (see Models.h). The arithmetic is Evenkeel FM1's (engine/evkp_models.c), in the
// desktop's precision; the inputs are new here.
#include "Models.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace evk {

namespace {
constexpr float PI_F = 3.14159265f, TWO_PI_F = 6.2831853f;
inline float dbAmp(float db) { return std::exp2(db * 0.16609640f); }
inline float u8(const std::array<uint8_t, 12>& s, int i) { return float(s[size_t(i)]) * (1.f / 255.f); }
inline float wrap1(float p) { return p - std::floor(p); }
float kWheel[257], kPipe[257];
bool tablesMade = false;
void makeTables() {
    if (tablesMade) return;
    for (int i = 0; i <= 256; ++i) {
        const float p = TWO_PI_F * float(i) / 256.f;
        kWheel[i] = std::sin(p) + 0.012f * std::sin(3.f * p);            // a wheel is near a sine, a trace of the 3rd
        kPipe[i] = (std::sin(p) + 0.32f * std::sin(2.f * p) + 0.14f * std::sin(3.f * p) + 0.06f * std::sin(4.f * p)
                    + 0.03f * std::sin(5.f * p)) * 0.72f;
    }
    tablesMade = true;
}
inline float tbl(const float* t, float ph) { const float x = ph * 256.f; const int i = int(x); const float f = x - float(i); return t[i] + (t[i + 1] - t[i]) * f; }
constexpr int8_t kTwFoot[9] = {-12, 7, 0, 12, 19, 24, 28, 31, 36};    // 16' 5 1/3' 8' 4' 2 2/3' 2' 1 3/5' 1 1/3' 1'
// the wheels' tuning: the gear ratios put each pitch class a little off equal temperament (cents, about)
constexpr float kTwCents[12] = {0.f, -0.36f, 0.27f, -0.16f, 0.46f, -0.08f, 0.04f, 0.19f, -0.49f, 0.12f, 0.38f, -0.27f};
// the modes' frequency ratios of eight objects (physics: bars, plates, membranes, strings)
constexpr float kModeRatio[8][10] = {
    {1.f, 3.98f, 9.38f, 15.6f, 23.4f, 32.8f, 43.6f, 56.0f, 70.0f, 85.5f},              // marimba bar (tuned)
    {1.f, 2.756f, 5.404f, 8.933f, 13.34f, 18.64f, 24.81f, 31.87f, 39.81f, 48.63f},     // free bar
    {0.5f, 1.f, 1.183f, 1.506f, 2.f, 2.514f, 2.662f, 3.011f, 4.166f, 5.433f},          // bell
    {1.f, 2.32f, 4.25f, 6.63f, 9.38f, 12.6f, 16.1f, 20.0f, 24.3f, 29.0f},              // glass
    {1.f, 6.267f, 17.55f, 34.39f, 56.84f, 84.91f, 118.6f, 157.9f, 202.8f, 253.3f},     // tine (a clamped bar)
    {1.f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f, 3.6f, 3.652f},       // drum head
    {1.f, 1.62f, 2.21f, 2.67f, 3.16f, 3.6f, 4.04f, 4.5f, 4.94f, 5.37f},                // plate
    {1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f, 9.f, 10.f},                               // string
};
// five formants of five vowels (a e i o u) for four voices: frequency (Hz), level (dB), bandwidth (Hz); the
// classic measured values of sung vowels (as in the FOF literature)
constexpr int16_t kFormant[4][5][15] = {
    {{600, 1040, 2250, 2450, 2750, 0, -7, -9, -9, -20, 60, 70, 110, 120, 130},
     {400, 1620, 2400, 2800, 3100, 0, -12, -9, -12, -18, 40, 80, 100, 120, 120},
     {250, 1750, 2600, 3050, 3340, 0, -30, -16, -22, -28, 60, 90, 100, 120, 120},
     {400, 750, 2400, 2600, 2900, 0, -11, -21, -20, -40, 40, 80, 100, 120, 120},
     {350, 600, 2400, 2675, 2950, 0, -20, -32, -28, -36, 40, 80, 100, 120, 120}},
    {{650, 1080, 2650, 2900, 3250, 0, -6, -7, -8, -22, 80, 90, 120, 130, 140},
     {400, 1700, 2600, 3200, 3580, 0, -14, -12, -14, -20, 70, 80, 100, 120, 120},
     {290, 1870, 2800, 3250, 3540, 0, -15, -18, -20, -30, 40, 90, 100, 120, 120},
     {400, 800, 2600, 2800, 3000, 0, -10, -12, -12, -26, 40, 80, 100, 120, 120},
     {350, 600, 2700, 2900, 3300, 0, -20, -17, -14, -26, 40, 60, 100, 120, 120}},
    {{800, 1150, 2800, 3500, 4950, 0, -4, -20, -36, -60, 80, 90, 120, 130, 140},
     {400, 1600, 2700, 3300, 4950, 0, -24, -30, -35, -60, 60, 80, 120, 150, 200},
     {350, 1700, 2700, 3700, 4950, 0, -20, -30, -36, -60, 50, 100, 120, 150, 200},
     {450, 800, 2830, 3500, 4950, 0, -9, -16, -28, -55, 70, 80, 100, 130, 135},
     {325, 700, 2530, 3500, 4950, 0, -12, -30, -40, -64, 50, 60, 170, 180, 200}},
    {{800, 1150, 2900, 3900, 4950, 0, -6, -32, -20, -50, 80, 90, 120, 130, 140},
     {350, 2000, 2800, 3600, 4950, 0, -20, -15, -40, -56, 60, 100, 120, 150, 200},
     {270, 2140, 2950, 3900, 4950, 0, -12, -26, -26, -44, 60, 90, 100, 120, 120},
     {450, 800, 2830, 3800, 4950, 0, -11, -22, -22, -50, 40, 80, 100, 120, 120},
     {325, 700, 2700, 3800, 4950, 0, -16, -35, -40, -60, 50, 60, 170, 180, 200}},
};
} // namespace

const char* modelName(int t) {
    static const char* n[] = {"Off", "Pluck", "Tonewheel", "Modal", "Scanned", "Formant", "Analog", "Morph", "Drum"};
    return t >= 0 && t <= kModelTypes ? n[t] : "?";
}
const char* modelTitle(int t) {
    static const char* n[] = {"Off", "Plucked string", "Tonewheel organ", "Struck modes", "Scanned string", "Formant voice",
                              "Analog oscillators", "Wave morph", "Synth drum"};
    return t >= 0 && t <= kModelTypes ? n[t] : "?";
}

// ---------------------------------------------------------------- Morph's single cycles
// Evenkeel's own: each made from its harmonics (an amplitude and a phase for each, up to the 256th), in nine
// band-limited copies (256, 128 ... 1 harmonics) so a note plays the fullest copy that stays under the Nyquist limit.
namespace {
constexpr int CYC_N = 2048, CYC_LEVELS = 9, CYC_TOP = 256;
const char* const kCycleNames[kMorphCycles] = {
    "Sine", "Triangle", "Saw", "Square", "Pulse 25%", "Pulse 10%", "Soft saw", "Bright saw",
    "Hollow", "Organ", "Full organ", "Reed", "Brass", "Ah", "Oo", "Ee",
    "Nasal", "Glass", "Octaves", "Fifths", "Comb 3", "Comb 4", "Round bass", "Clav",
    "Tine", "Strings", "Sync peak", "Soft square", "Thin pulse", "Bell steps", "Buzz", "Rough"};
inline float gauss(float h, float c, float w) { const float d = (h - c) / w; return std::exp(-d * d); }
// harmonic h (1..256) of cycle i: its amplitude, and its phase (0 sine, 1 cosine)
void harmonic(int i, int h, float& a, int& cosine) {
    const float H = float(h);
    const bool odd = (h & 1) != 0;
    auto pulse = [&](float d) { a = 2.f / (PI_F * H) * std::sin(PI_F * H * d); cosine = 1; };
    cosine = 0; a = 0.f;
    switch (i) {
        case 0: a = h == 1 ? 1.f : 0.f; break;
        case 1: a = odd ? (((h - 1) / 2) % 2 ? -1.f : 1.f) / (H * H) : 0.f; break;
        case 2: a = 1.f / H; break;
        case 3: a = odd ? 1.f / H : 0.f; break;
        case 4: pulse(0.25f); break;
        case 5: pulse(0.10f); break;
        case 6: a = std::pow(H, -1.6f); break;
        case 7: a = std::pow(H, -0.7f) * (H > 64.f ? 64.f / H : 1.f); break;
        case 8: a = odd ? std::pow(H, -1.5f) : 0.f; break;
        case 9: { static const float o[9] = {0, 1.f, .8f, .6f, .5f, 0, .4f, 0, .3f}; a = h <= 8 ? o[h] : 0.f; break; }
        case 10: a = h <= 16 && (h <= 6 || h == 8 || h == 10 || h == 12 || h == 16) ? 0.8f / std::sqrt(H) : 0.f; break;
        case 11: a = (odd ? 1.f : 0.3f) / H; break;
        case 12: a = std::pow(H, -0.9f) * (1.f + 1.5f * gauss(H, 6.f, 3.f)); break;
        case 13: a = std::pow(H, -1.2f) * (0.3f + 2.f * gauss(H, 3.2f, 1.f) + 1.4f * gauss(H, 5.5f, 1.2f) + 0.6f * gauss(H, 12.f, 2.f)); break;
        case 14: a = std::pow(H, -1.2f) * (0.3f + 2.f * gauss(H, 1.6f, 0.8f) + 1.0f * gauss(H, 3.5f, 1.f)); break;
        case 15: a = std::pow(H, -1.f) * (0.2f + 2.f * gauss(H, 1.2f, 0.6f) + 2.5f * gauss(H, 10.f, 2.f) + 1.2f * gauss(H, 14.f, 2.f)); break;
        case 16: a = (0.15f + gauss(H, 6.5f, 2.f)) / std::sqrt(H); break;
        case 17: a = h == 1 ? 1.f : (h >= 7 && h <= 14 ? 0.35f : 0.f); break;
        case 18: a = (h & (h - 1)) == 0 && h <= 32 ? 1.f / std::sqrt(H) : 0.f; break;
        case 19: a = (h == 1 || h == 3 || h == 6 || h == 12 || h == 24) ? 1.f / std::sqrt(H) : 0.f; break;
        case 20: a = h % 3 ? 1.f / H : 0.f; break;
        case 21: a = h % 4 ? 1.f / H : 0.f; break;
        case 22: { static const float o[5] = {0, 1.f, .6f, .25f, .1f}; a = h <= 4 ? o[h] : 0.f; break; }
        case 23: pulse(0.15f); a *= std::pow(H, 0.2f); break;
        case 24: a = h == 1 ? 1.f : h == 2 ? 0.15f : (h >= 13 && h <= 15 ? 0.08f : 0.f); break;
        case 25: a = 1.f / H / (1.f + (H / 12.f) * (H / 12.f)) * (1.f + 0.6f * gauss(H, 4.f, 1.5f)); break;
        case 26: a = 1.f / H + 1.2f * gauss(H, 5.f, 1.2f) / H * 5.f * 0.25f; break;
        case 27: a = odd ? std::pow(H, -1.5f) : 0.f; cosine = 1; break;
        case 28: pulse(0.05f); break;
        case 29: a = (h == 1 || h == 2 || h == 3 || h == 5 || h == 8 || h == 13 || h == 21) ? 1.f / std::sqrt(H) : 0.f; break;
        case 30: a = h <= 32 ? 1.f / std::sqrt(H) : 0.f; cosine = 1; break;
        default: {                                       // fixed random amplitudes and phases under a 1/h slope
            uint32_t r = uint32_t(h) * 2654435761u ^ 0x5bd1e995u; r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
            a = (0.3f + 0.7f * float(r & 1023) / 1023.f) / H; cosine = int(r >> 20) & 1; if ((r >> 21) & 1) a = -a; break;
        }
    }
}
struct CycleTables {
    std::vector<float> t;                                // [cycle][level][CYC_N + 1]
    CycleTables() : t(size_t(kMorphCycles) * CYC_LEVELS * (CYC_N + 1)) {
        std::vector<float> sn(CYC_N);
        for (int k = 0; k < CYC_N; ++k) sn[size_t(k)] = std::sin(TWO_PI_F * float(k) / float(CYC_N));
        std::vector<double> acc(CYC_N);
        for (int c = 0; c < kMorphCycles; ++c) {
            float a[CYC_TOP + 1]; int cs[CYC_TOP + 1];
            for (int h = 1; h <= CYC_TOP; ++h) harmonic(c, h, a[h], cs[h]);
            float norm = 1.f;
            for (int l = 0; l < CYC_LEVELS; ++l) {
                const int H = CYC_TOP >> l;
                std::fill(acc.begin(), acc.end(), 0.0);
                for (int h = 1; h <= H; ++h) {
                    if (a[h] == 0.f) continue;
                    const int off = cs[h] ? CYC_N / 4 : 0;
                    for (int k = 0; k < CYC_N; ++k) acc[size_t(k)] += double(a[h]) * sn[size_t((k * h + off) & (CYC_N - 1))];
                }
                if (l == 0) { double pk = 1e-9; for (double v : acc) pk = std::max(pk, std::fabs(v)); norm = float(1.0 / pk); }
                float* o = &t[(size_t(c) * CYC_LEVELS + size_t(l)) * (CYC_N + 1)];
                for (int k = 0; k < CYC_N; ++k) o[k] = float(acc[size_t(k)]) * norm;
                o[CYC_N] = o[0];
            }
        }
    }
    const float* at(int c, int l) const { return &t[(size_t(c) * CYC_LEVELS + size_t(l)) * (CYC_N + 1)]; }
};
const CycleTables& cycles() { static const CycleTables c; return c; }   // (made once, on first use)
} // namespace
const char* morphCycleName(int i) { return i >= 0 && i < kMorphCycles ? kCycleNames[i] : "?"; }
std::vector<float> morphCycleShape(int i, int n) {
    std::vector<float> y(size_t(std::max(n, 1)));
    const float* t = cycles().at(std::clamp(i, 0, kMorphCycles - 1), 0);
    for (int k = 0; k < n; ++k) y[size_t(k)] = t[size_t(k) * CYC_N / size_t(n)];
    return y;
}

float ModelVoice::rnd() { rng = rng * 1664525u + 1013904223u; return float(int32_t(rng)) * (1.f / 2147483648.f); }

// ---------------------------------------------------------------- Pluck
void ModelVoice::ksTune(float hz) {
    const float period = sr / hz;
    int div = 1;
    while (period / float(div) > float(KS - 8) && div < 8) div *= 2;
    ks.div = div;
    const float L = period / float(div);                 // the loop's delay, in string samples
    float d = L - ks.damp;                               // the two-point loss filter delays by damp
    if (d < 2.f) d = 2.f;
    int N = int(d - 0.2f);
    float fr = d - float(N);                             // 0.2 .. 1.2: the allpass's share
    if (N > KS - 2) { N = KS - 2; fr = 0.5f; }
    ks.n = N;
    ks.ap = (1.f - fr) / (1.f + fr);
    ks.step = 1.f / float(div);
    float t60 = float(set[3] | set[4] << 8) * 0.001f;    // the decay: 60 dB in its time
    if (t60 < 0.05f) t60 = 0.05f;
    ks.gain = dbAmp(-60.f * (period / sr) / t60);
    ks.drive = 0.6f * (1.f - ks.gain) + 0.0015f;         // a driven string settles near the drive's level
    f0 = hz;
}
void ModelVoice::ksStart() {
    ks.damp = 0.03f + 0.62f * u8(set, 1);
    ks.buzz = u8(set, 5);                                // the bridge's buzz: how much, from what swing
    ks.buzzFrom = 0.05f + 0.95f * u8(set, 6);
    ksTune(f0);
    const int N = ks.n;
    const float bright = std::clamp(u8(set, 0) * 0.75f + float(vel) / 127.f * 0.25f, 0.f, 1.f);
    const float pick = 0.02f + 0.48f * u8(set, 2);       // 100%: the middle of the string
    float tmp[KS], out[KS];
    for (int i = 0; i < N; ++i) {                        // the string bent at the pick, and some noise
        const float t = float(i) / float(N);
        const float tri = t < pick ? t / pick : (1.f - t) / (1.f - pick);
        tmp[i] = bright * rnd() + (1.f - bright) * (2.f * tri - 1.f);
    }
    const float a = 0.1f + 0.9f * std::sqrt(bright + 1e-4f);   // a lowpass on it, once round: the brightness
    { float z = tmp[N - 1]; for (int i = 0; i < N; ++i) { z += a * (tmp[i] - z); tmp[i] = z; } }
    const int D = std::max(1, int(pick * float(N)));     // the pick's comb: what reflects back cancels
    float mean = 0.f, peak = 1e-6f;
    for (int i = 0; i < N; ++i) mean += tmp[i];
    mean /= float(N);
    for (int i = 0; i < N; ++i) { out[i] = (tmp[i] - mean) - 0.5f * (tmp[(i + N - D) % N] - mean); peak = std::max(peak, std::fabs(out[i])); }
    for (int i = 0; i < KS; ++i) ks.buf[i] = 0.f;
    for (int i = 0; i < N; ++i) ks.buf[i] = out[i] / peak * 0.9765625f;   // (FM1 keeps it in 16 bits: 16000 / 16384)
    ks.w = N; ks.apZ = ks.lpZ = ks.last = ks.prev = ks.frac = ks.held = 0.f; ks.quiet = 1.f;
}
float ModelVoice::ksStep(float in) {
    const int r = (ks.w - ks.n) & (KS - 1);
    const float x = ks.buf[r];
    float y = (1.f - ks.damp) * x + ks.damp * ks.lpZ;    // the loss
    ks.lpZ = x;
    if (ks.buzz > 0.f) {                                  // the string meets the bridge past a swing: it buzzes
        const float ay = std::fabs(y);
        if (ay > ks.buzzFrom) { const float c = ks.buzzFrom + (ay - ks.buzzFrom) * (1.f - ks.buzz); y = y < 0.f ? -c : c; }
    }
    const float o = ks.ap * y + ks.apZ; ks.apZ = y - ks.ap * o;   // the fractional delay
    ks.buf[ks.w] = std::clamp(o * ks.gain + in * ks.drive, -2.f, 2.f);
    ks.w = (ks.w + 1) & (KS - 1);
    return x;
}
float ModelVoice::ksNext(float in) {
    if (ks.div == 1) {
        const float y = ksStep(in) * 0.9f;
        ks.quiet *= 0.9995f; ks.quiet = std::max(ks.quiet, std::fabs(y));
        return y;
    }
    ks.held = in;                                         // a low note: the string runs at sr / div, read between
    ks.frac += ks.step;
    if (ks.frac >= 1.f) {
        ks.frac -= 1.f; ks.prev = ks.last; ks.last = ksStep(ks.held);
        ks.quiet *= 0.999f; ks.quiet = std::max(ks.quiet, std::fabs(ks.last));
    }
    return (ks.prev + (ks.last - ks.prev) * ks.frac) * 0.9f;
}

// ---------------------------------------------------------------- Tonewheel and pipes
static float twWheelHz(float hz, int k, bool pipes, bool& ok, float sr) {
    float f = hz * std::exp2(float(kTwFoot[k]) / 12.f);
    float note = 69.f + 12.f * std::log2(f / 440.f);
    ok = true;
    if (!pipes) {
        while (note > 102.5f) { note -= 12.f; f *= 0.5f; }   // foldback: no wheel above F#7, none below C1
        while (note < 23.5f) { note += 12.f; f *= 2.f; }
        int pc = int(note + 0.5f) % 12; if (pc < 0) pc += 12;
        f *= std::exp2(kTwCents[pc] / 1200.f);
    }
    if (f > sr * 0.45f) ok = false;
    return f;
}
static int twBar(const std::array<uint8_t, 12>& s, int k) { const int v = (s[size_t(k >> 1)] >> ((k & 1) * 4)) & 15; return std::min(v, 8); }
void ModelVoice::twTune(float hz) {
    for (int k = 0; k < 9; ++k) { bool ok; const float f = twWheelHz(hz, k, tw.pipes != 0, ok, sr); tw.inc[k] = ok ? f / sr : 0.f; }
    bool ok; const float pf = twWheelHz(hz, tw.percHarm, tw.pipes != 0, ok, sr);
    tw.percInc = ok ? pf / sr : 0.f;
    f0 = hz;
}
void ModelVoice::twStart(uint32_t clock) {
    makeTables();
    const uint8_t f = set[5];                             // bits 0-1 percussion (1 second, 2 third), 2 fast, 3 soft, 4 pipes
    tw.pipes = (f >> 4) & 1;
    const int perc = f & 3;
    tw.percHarm = perc == 2 ? 4 : 3;                      // third: 2 2/3'; second: 4'
    twTune(f0);
    const float window = float(clock % uint32_t(sr * 8.f)) / sr;   // phase-locked: where the wheel is now
    float sum = 0.f;
    for (int k = 0; k < 9; ++k) {
        const int d = twBar(set, k);
        tw.amp[k] = d ? std::exp2(-float(8 - d) * 0.4983f) : 0.f;   // 3 dB a step
        sum += tw.amp[k];
        tw.ph[k] = tw.pipes ? rnd() * 0.5f + 0.5f : wrap1(tw.inc[k] * sr * window);
        tw.h3[k] = tw.pipes ? 1.f + rnd() * 0.0009f : 1.f;          // pipes are each a hair off
    }
    if (perc && !(f & 8)) for (float& a : tw.amp) a *= 0.7f;        // full percussion takes 3 dB off
    const float norm = 1.f / std::max(sum, 1.5f) * 0.9f;
    for (float& a : tw.amp) a *= norm;
    tw.leak = u8(set, 7) * 0.02f * norm;
    tw.perc = perc ? ((f & 8) ? 0.5f : 1.f) * norm * 1.5f : 0.f;
    tw.percMul = dbAmp(-60.f / (((f & 4) ? 0.3f : 1.2f) * sr));
    tw.percPh = tw.ph[tw.percHarm];
    tw.click = u8(set, 6) * (tw.pipes ? 0.25f : 0.5f);
    tw.clickMul = dbAmp(-60.f / ((tw.pipes ? 0.06f : 0.004f) * sr));
    tw.clickLp = 0.f;
    tw.speak = tw.pipes ? 0.f : 1.f;
    tw.speakMul = dbAmp(-60.f / (0.09f * sr));            // a pipe speaks over about 90 ms
    tw.chiffBp[0] = tw.chiffBp[1] = 0.f;
    tw.chiffK = 2.f * std::sin(PI_F * std::clamp(f0 * 3.f / sr, 0.001f, 0.45f));
}
float ModelVoice::twNext(float in) {
    const float* w = tw.pipes ? kPipe : kWheel;
    // phase modulation moves the whole organ in time: each wheel by its own pitch (turns of the fundamental)
    const float shift = in != 0.f ? in * (1.f / TWO_PI_F) * sr / f0 : 0.f;
    float y = 0.f;
    for (int k = 0; k < 9; ++k) {
        if (tw.inc[k] <= 0.f) continue;
        const float a = tw.amp[k] + tw.leak;
        if (a > 0.f) y += a * tbl(w, shift != 0.f ? wrap1(tw.ph[k] + shift * tw.inc[k]) : tw.ph[k]);
        tw.ph[k] += tw.inc[k] * tw.h3[k]; if (tw.ph[k] >= 1.f) tw.ph[k] -= 1.f;
    }
    if (tw.perc > 1e-5f && tw.percInc > 0.f) {
        y += tw.perc * tbl(kWheel, shift != 0.f ? wrap1(tw.percPh + shift * tw.percInc) : tw.percPh);
        tw.percPh += tw.percInc; if (tw.percPh >= 1.f) tw.percPh -= 1.f;
        tw.perc *= tw.percMul;
    }
    if (tw.pipes) {                                       // the speech: the pipe's tone grows, the chiff fades
        tw.speak = 1.f - (1.f - tw.speak) * tw.speakMul;
        y *= tw.speak;
        if (tw.click > 1e-5f) {                           // the chiff: noise rung at the 3rd harmonic
            const float n = rnd();
            tw.chiffBp[0] += tw.chiffK * tw.chiffBp[1];
            tw.chiffBp[1] += tw.chiffK * (n - tw.chiffBp[0] - 0.3f * tw.chiffBp[1]);
            y += tw.click * tw.chiffBp[0] * 0.5f;
            tw.click *= tw.clickMul;
        }
    } else if (tw.click > 1e-5f) {                        // the key click: the contacts closing
        tw.clickLp += 0.5f * (rnd() - tw.clickLp);
        y += tw.click * tw.clickLp;
        tw.click *= tw.clickMul;
    }
    return y;
}

// ---------------------------------------------------------------- Modal
void ModelVoice::mdTune(float hz) {
    for (int i = 0; i < MODES; ++i) {
        const float f = hz * md.ratio[i];
        if (f >= sr * 0.45f) { md.b1[i] = md.b2[i] = 0.f; continue; }
        md.b1[i] = 2.f * md.r[i] * std::cos(TWO_PI_F * f / sr);
        md.b2[i] = -md.r[i] * md.r[i];
    }
    f0 = hz;
}
void ModelVoice::mdStart() {
    const int body = set[0] & 7;
    const float hard = std::clamp(u8(set, 1) * 0.8f + float(vel) / 127.f * 0.2f, 0.f, 1.f);
    const float t60 = std::max(0.03f, float(set[2]) * 0.05f);      // in 50 ms steps
    const float damping = u8(set, 3) * 1.5f;              // high modes die sooner
    const float stretch = 1.f + (float(set[4]) - 128.f) / 1280.f;
    const float pos = 0.02f + 0.48f * u8(set, 5);
    float sum = 0.f;
    for (int i = 0; i < MODES; ++i) {
        const float ratio = std::exp2(std::log2(kModeRatio[body][i]) * stretch);
        md.ratio[i] = ratio;
        const float t = t60 / (1.f + damping * std::max(0.f, ratio - 1.f));
        md.r[i] = dbAmp(-60.f / (t * sr));
        float g = std::max(0.08f, std::fabs(std::sin(PI_F * float(i + 1) * pos)));   // where it's struck: nodes
        g *= std::exp2(-std::log2(std::max(ratio, 0.5f)) * (1.f - hard) * 1.6f);       // a soft mallet: fewer highs
        md.g[i] = g; sum += g;
        md.y1[i] = md.y2[i] = 0.f;
    }
    mdTune(f0);
    for (int i = 0; i < MODES; ++i) {
        const float f = f0 * md.ratio[i];
        const float sw = std::sin(TWO_PI_F * std::min(f, sr * 0.45f) / sr);
        md.g[i] = md.g[i] / sum * std::max(sw, 0.01f) * 6.f;   // an impulse then rings at about g
        md.drive[i] = md.g[i] / sum * (1.f - md.r[i]) * 3.f;   // a steady drive at a mode's pitch rings it at about this
    }
    md.exc = 1.f; md.excMul = dbAmp(-60.f / (0.012f * sr));   // the strike's noise: about 12 ms
    md.bow = u8(set, 6) * 0.5f; md.bowLp = 0.f; md.quiet = 1.f;
}
float ModelVoice::mdNext(float in) {
    float x = md.exc >= 1.f ? 1.f : 0.f;                  // the strike,
    if (md.bow > 0.f && md.exc > 1e-4f) { md.bowLp += 0.5f * (rnd() - md.bowLp); x += md.bow * md.bowLp * md.exc; }   // and its noise
    md.exc *= md.excMul;
    float y = 0.f;
    for (int i = 0; i < MODES; ++i) {
        if (md.b2[i] == 0.f) continue;
        const float v = md.b1[i] * md.y1[i] + md.b2[i] * md.y2[i] + md.g[i] * x + md.drive[i] * in;
        md.y2[i] = md.y1[i]; md.y1[i] = v;
        y += v;
    }
    md.quiet *= 0.9998f; md.quiet = std::max(md.quiet, std::fabs(y));
    return y * 0.22f;                                     // (the strike sums every mode at once: about 1 at its peak)
}

// ---------------------------------------------------------------- Scanned
void ModelVoice::scTune(float hz) { sc.inc = hz / sr * float(SCAN); f0 = hz; }
void ModelVoice::scStart() {
    const int shape = set[0];                             // 0 pluck, 1 hammer, 2 sine, 3 saw, 4 square, 5 noise
    sc.k = 0.02f + 0.43f * u8(set, 1);                    // tension
    sc.center = 0.0002f + 0.03f * u8(set, 2);             // centring
    sc.damp = 0.002f + 0.05f * u8(set, 3);
    const float width = 0.04f + 0.5f * u8(set, 4);        // the hammer's width
    static const int kStride[4] = {1, 3, 5, 7};           // the scan path: round, or skipping masses
    sc.stride = kStride[set[5] & 3];
    uint32_t r = uint32_t(vel) * 7919u + 17u;
    float peak = 1e-6f;
    for (int i = 0; i < SCAN; ++i) {
        const float u = float(i) / float(SCAN);
        float v;
        switch (shape) {
            case 0: { const float p = 0.3f; v = u < p ? u / p : (1.f - u) / (1.f - p); break; }
            case 1: { const float t = (u - 0.3f) / width; v = 1.f - t * t; v = v > 0.f ? v * v : 0.f; break; }
            case 2: v = std::sin(TWO_PI_F * u); break;
            case 3: v = 2.f * u - 1.f; break;
            case 4: v = u < 0.5f ? 1.f : -1.f; break;
            default: r = r * 1664525u + 1013904223u; v = float(int32_t(r)) * (1.f / 2147483648.f); break;
        }
        if (shape >= 2 && shape != 5 && width < 0.5f) {   // a narrower hammer: the shape only where it struck
            const float t = (u - 0.3f) / (width * 2.f); const float w = 1.f - t * t; v *= w > 0.f ? w : 0.f;
        }
        sc.x[i] = v * (0.8f + 0.2f * float(vel) / 127.f); sc.v[i] = 0.f;
        peak = std::max(peak, std::fabs(sc.x[i]));
    }
    sc.norm = 1.f / peak;
    float mean = 0.f;
    for (int i = 0; i < SCAN; ++i) mean += sc.x[i];
    mean /= float(SCAN);
    for (int i = 0; i < SCAN; ++i) sc.xp[i] = sc.x0[i] = sc.x[i] - mean;
    sc.phase = 0.f; sc.tick = 0.f;
    sc.tickStep = 30.f * std::exp2(u8(set, 6) * 6.5f) / sr;   // motion: 30 .. 2700 steps a second
    scTune(f0);
}
void ModelVoice::scStepString() {
    for (int i = 0; i < SCAN; ++i) {
        const int a = i == 0 ? SCAN - 1 : i - 1, b = i == SCAN - 1 ? 0 : i + 1;
        sc.v[i] += sc.k * (sc.x[a] + sc.x[b] - 2.f * sc.x[i]) - sc.center * sc.x[i] - sc.damp * sc.v[i];
    }
    float mean = 0.f;
    for (int i = 0; i < SCAN; ++i) { sc.x[i] += sc.v[i]; mean += sc.x[i]; }
    mean /= float(SCAN);
    for (int i = 0; i < SCAN; ++i) { sc.xp[i] = sc.x0[i]; sc.x0[i] = sc.x[i] - mean; }
}
static float scRead(const float* t, int i, float f, int st, int n) {   // cubic (Catmull-Rom) along the scan path
    const float y0 = t[((i + n - 1) * st) % n], y1 = t[(i * st) % n], y2 = t[((i + 1) * st) % n], y3 = t[((i + 2) * st) % n];
    return y1 + 0.5f * f * (y2 - y0 + f * (2.f * y0 - 5.f * y1 + 4.f * y2 - y3 + f * (3.f * (y1 - y2) + y3 - y0)));
}
float ModelVoice::scNext(float in) {
    sc.tick += sc.tickStep;
    if (sc.tick >= 1.f) { sc.tick -= std::floor(sc.tick); scStepString(); }
    float p = sc.phase;
    if (in != 0.f) { p += in * (1.f / TWO_PI_F) * float(SCAN); p -= std::floor(p / float(SCAN)) * float(SCAN); }
    const int i = std::min(int(p), SCAN - 1); const float f = p - float(i);
    const float a = scRead(sc.xp, i, f, sc.stride, SCAN), b = scRead(sc.x0, i, f, sc.stride, SCAN);
    const float y = a + (b - a) * sc.tick;                // from the shape before to the shape now, smoothly
    sc.phase += sc.inc; while (sc.phase >= float(SCAN)) sc.phase -= float(SCAN);
    return y * sc.norm * 0.9f;
}

// ---------------------------------------------------------------- Formant
void ModelVoice::foTune(float hz) { fo.inc = hz / sr; f0 = hz; }
void ModelVoice::foStart() {
    const int voice = set[1] & 3;
    const float vpos = u8(set, 0) * 4.f;                  // a e i o u, and between
    const int v0 = std::min(int(vpos), 3); const float vf = vpos - float(v0);
    const float bwScale = std::exp2((float(set[3]) - 128.f) / 64.f);    // width
    const float shift = std::exp2((float(set[4]) - 128.f) / 256.f);     // formant shift
    for (int k = 0; k < 5; ++k) {
        const int16_t* a = kFormant[voice][v0]; const int16_t* b = kFormant[voice][v0 + 1];
        const float hz = (float(a[k]) + (float(b[k]) - float(a[k])) * vf) * shift;
        const float db = float(a[5 + k]) + (float(b[5 + k]) - float(a[5 + k])) * vf;
        const float bw = (float(a[10 + k]) + (float(b[10 + k]) - float(a[10 + k])) * vf) * bwScale;
        fo.z1[k] = fo.z2[k] = 0.f;
        if (hz >= sr * 0.45f) { fo.b1[k] = fo.b2[k] = fo.g[k] = 0.f; continue; }
        const float r = std::exp(-PI_F * bw / sr);
        fo.b1[k] = 2.f * r * std::cos(TWO_PI_F * hz / sr);
        fo.b2[k] = -r * r;
        fo.g[k] = dbAmp(db) * (1.f - r) * 2.2f;
    }
    fo.open = 0.9f - 0.4f * u8(set, 5);                   // brightness: the pulse's open share, smaller brighter
    fo.breath = u8(set, 2) * 0.5f;
    fo.jitter = 0.004f;
    fo.phase = 0.f; fo.lp = 0.f; fo.gain = 1.f;
    foTune(f0);
    // the vowels differ by 15 dB and more through their resonators: run the voice a moment (then start again) to sing
    // every vowel at about the same level (Evenkeel FM1 sets each model wave's level by hand instead)
    const auto keep = fo; const uint32_t keepRng = rng;
    const int n = std::clamp(int(sr * 0.03f), 256, 4096);
    double e = 0;
    for (int i = 0; i < n; ++i) { const float y = foNext(0.f); if (i >= n / 3) e += double(y) * y; }
    const float r = float(std::sqrt(e / double(n - n / 3)));
    fo = keep; rng = keepRng;
    fo.gain = r > 1e-6f ? std::clamp(0.3f / r, 0.05f, 4.f) : 1.f;
}
float ModelVoice::foNext(float in) {
    const float off = in != 0.f ? in * (1.f / TWO_PI_F) : 0.f;   // phase modulation moves the pulse in time
    const float p0 = wrap1(fo.phase + off);
    fo.phase += fo.inc;
    if (fo.phase >= 1.f) { fo.phase -= 1.f; fo.phase = std::max(0.f, fo.phase + fo.jitter * rnd() * 0.2f); }
    const float p1 = wrap1(fo.phase + off);
    // the glottal flow, sin^2 over the open share; its slope excites the tract (the closing is the bright part)
    const float g0 = p0 < fo.open ? std::sin(PI_F * p0 / fo.open) : 0.f, g1 = p1 < fo.open ? std::sin(PI_F * p1 / fo.open) : 0.f;
    float x = (g1 * g1 - g0 * g0) / (fo.inc * PI_F * 2.f / fo.open + 1e-6f);
    x = std::clamp(x, -4.f, 4.f);                         // (a jump of the modulated phase is one sample's step)
    if (fo.breath > 0.f) { fo.lp += 0.5f * (rnd() - fo.lp); x += fo.breath * fo.lp * (0.3f + g1 * g1); }
    float y = 0.f;
    for (int k = 0; k < 5; ++k) {
        if (fo.g[k] == 0.f) continue;
        const float v = fo.b1[k] * fo.z1[k] + fo.b2[k] * fo.z2[k] + fo.g[k] * x;
        fo.z2[k] = fo.z1[k]; fo.z1[k] = v; y += v;
    }
    return y * 1.35f * fo.gain;
}

// ---------------------------------------------------------------- Analog (Evenkeel FM1's evkp_models.c)
namespace {
// PolyBLEP: a step's band-limited correction over the sample either side of it (t: the phase, dt: its step)
inline float blep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.f; }
    if (t > 1.f - dt) { t = (t - 1.f) / dt; return t * t + t + t + 1.f; }
    return 0.f;
}
inline float vaSaw(float p, float dt) { return 2.f * p - 1.f - blep(p, dt); }
inline float vaPulse(float p, float dt, float pw) {
    float q = p - pw; if (q < 0.f) q += 1.f;
    return (p < pw ? 1.f : -1.f) + blep(p, dt) - blep(q, dt) - (2.f * pw - 1.f);   // (less its mean: centred)
}
inline float vaTri(float p) { return 4.f * std::fabs(p - 0.5f) - 1.f; }
} // namespace
void ModelVoice::vaTune(float hz) {
    f0 = hz;
    va.base = hz / sr;
    va.inc1 = va.base * (1.f + va.driftV);
    va.inc2 = va.inc1 * va.ratio2;
}
void ModelVoice::vaStart() {
    static const float kInterval[5] = {1.f, 1.4983071f, 2.f, 0.5f, 4.f};
    // (each wave's level, so every wave plays about as loud as the others: the loudest 100 ms near the other models')
    static const float kWaveGain[5] = {0.75f, 0.6f, 0.45f, 1.2f, 0.95f};
    va.wave = set[0] < 5 ? set[0] : 0;
    va.pw = 0.5f - 0.45f * u8(set, 1);                   // (stack: spread, read below)
    va.spread = u8(set, 1) * 0.0289f;                    // (stack: up to 50 cents either way)
    va.pwmDepth = 0.45f * u8(set, 2);
    va.pwmInc = 0.1f * std::exp2(u8(set, 3) * 6.6f) / sr;    // 0.1-10 Hz
    va.lvl2 = u8(set, 4);
    const float cents = 50.f * u8(set, 5);
    va.sync = set[7] > 0 ? 1.f + 3.f * u8(set, 7) : 0.f;
    va.ratio2 = va.sync > 0.f ? va.sync : kInterval[set[6] < 5 ? set[6] : 0] * std::exp2(cents / 1200.f);
    va.sub = u8(set, 8); va.noise = u8(set, 9); va.drift = u8(set, 10) * 0.006f;   // (drift: to 10 cents)
    va.driftV = 0.f; va.tick = 0;
    va.p1 = va.p2 = va.ps = va.pwmPh = 0.f;
    va.ss[0] = 0.f; va.ss[1] = 0.33f; va.ss[2] = 0.67f;
    va.gain = 0.45f * kWaveGain[va.wave];
    vaTune(f0);
}
float ModelVoice::vaNext(float in) {
    if (va.drift > 0.f && ++va.tick >= 64) {              // (a slow random walk of the pitch)
        va.tick = 0;
        va.driftV = std::clamp(va.driftV * 0.995f + va.drift * 0.02f * rnd(), -va.drift, va.drift);
        va.inc1 = va.base * (1.f + va.driftV); va.inc2 = va.inc1 * va.ratio2;
    }
    const float dt = va.inc1;
    float pw = va.pw;
    if (va.pwmDepth > 0.f) {
        va.pwmPh += va.pwmInc; if (va.pwmPh >= 1.f) va.pwmPh -= 1.f;
        const float tri = va.pwmPh < 0.5f ? 4.f * va.pwmPh - 1.f : 3.f - 4.f * va.pwmPh;
        pw = std::clamp(pw + va.pwmDepth * tri, 0.05f, 0.95f);
    }
    va.p1 += dt;
    bool wrapped = false;
    if (va.p1 >= 1.f) { va.p1 -= 1.f; wrapped = true; }
    const float off = in != 0.f ? in * (1.f / TWO_PI_F) : 0.f;   // (the input: phase modulation, as a sine takes it)
    const float q1 = off != 0.f ? wrap1(va.p1 + off) : va.p1;
    float y;
    switch (va.wave) {
        case 1: y = vaPulse(q1, dt, 0.5f); break;
        case 2: y = vaPulse(q1, dt, pw); break;
        case 3: y = vaTri(q1); break;                     // (a triangle's partials fall fast: plain is clean)
        case 4: {
            y = 0.f;
            const float d[3] = {1.f, 1.f + va.spread, 1.f - va.spread};
            for (int k = 0; k < 3; ++k) {
                const float dk = dt * d[k];
                va.ss[k] += dk; if (va.ss[k] >= 1.f) va.ss[k] -= 1.f;
                y += vaSaw(off != 0.f ? wrap1(va.ss[k] + off) : va.ss[k], dk);
            }
            y *= 0.6f;
            break;
        }
        default: y = vaSaw(q1, dt); break;
    }
    if (va.lvl2 > 0.f) {
        const float dt2 = va.inc2;
        va.p2 += dt2;
        if (va.sync > 0.f && wrapped) va.p2 = va.p1 * va.ratio2;   // hard sync: restarts with oscillator 1
        while (va.p2 >= 1.f) va.p2 -= 1.f;
        const float q2 = off != 0.f ? wrap1(va.p2 + off * va.ratio2) : va.p2;
        const float y2 = va.wave == 1 ? vaPulse(q2, dt2, 0.5f) : va.wave == 2 ? vaPulse(q2, dt2, pw)
                       : va.wave == 3 ? vaTri(q2) : vaSaw(q2, dt2);
        y += va.lvl2 * y2;
    }
    if (va.sub > 0.f) {
        const float ds = 0.5f * dt;
        va.ps += ds; if (va.ps >= 1.f) va.ps -= 1.f;
        y += va.sub * vaPulse(va.ps, ds, 0.5f);
    }
    if (va.noise > 0.f) y += va.noise * rnd();
    return y * va.gain;
}

// ---------------------------------------------------------------- Morph (as Evenkeel FM1 plays it, on these cycles)
void ModelVoice::moTune(float hz) {
    f0 = hz;
    mo.inc = hz / sr;
    // the fullest copy whose top harmonic stays under 0.45 of the rate
    const float room = 0.45f * sr / std::max(hz, 1.f);
    int l = 0;
    while (l < CYC_LEVELS - 1 && float(CYC_TOP >> l) > room) ++l;
    mo.level = l;
}
void ModelVoice::moStart() {
    (void) cycles();
    mo.a = set[0] & 31; mo.b = set[1] & 31;
    const float vel01 = float(vel) / 127.f;
    mo.base = float(set[2]) / 255.f + float(set[7]) / 255.f * vel01;
    mo.sweepAmt = (float(set[3]) - 128.f) / 127.f;
    const float T = 0.05f * float(set[4] ? set[4] : 1);
    mo.sweep = 0.f; mo.sweepInc = 32.f / (T * sr);
    mo.lfoDepth = 0.5f * float(set[5]) / 255.f;
    mo.lfoInc = 0.05f * std::exp2(8.f * float(set[6]) / 255.f) * 32.f / sr;
    mo.lfoPh = 0.f;
    mo.pos = std::clamp(mo.base, 0.f, 1.f); mo.step = 0.f; mo.ctrl = 0;
    mo.phase = 0.f;
    moTune(f0);
}
float ModelVoice::moNext(float in) {
    if (mo.ctrl-- <= 0) {                                 // every 32 samples: where the blend heads next
        mo.ctrl = 31;
        mo.sweep = std::min(1.f, mo.sweep + mo.sweepInc);
        mo.lfoPh += mo.lfoInc; if (mo.lfoPh >= 1.f) mo.lfoPh -= 1.f;
        const float tri = mo.lfoPh < 0.5f ? 4.f * mo.lfoPh - 1.f : 3.f - 4.f * mo.lfoPh;
        const float target = std::clamp(mo.base + mo.sweepAmt * mo.sweep + mo.lfoDepth * tri, 0.f, 1.f);
        mo.step = (target - mo.pos) / 32.f;
    }
    float p = mo.phase;
    if (in != 0.f) p = wrap1(p + in * (1.f / TWO_PI_F));
    const float x = p * float(CYC_N);
    const int i = std::min(int(x), CYC_N - 1); const float f = x - float(i);
    const auto& c = cycles();
    const float* A = c.at(mo.a, mo.level), *B = c.at(mo.b, mo.level);
    const float ya = A[i] + (A[i + 1] - A[i]) * f, yb = B[i] + (B[i + 1] - B[i]) * f;
    mo.pos += mo.step;
    mo.phase += mo.inc; if (mo.phase >= 1.f) mo.phase -= 1.f;
    return (ya + (yb - ya) * mo.pos) * 0.45f;
}

// ---------------------------------------------------------------- Drum (Evenkeel FM1's evkp_models.c)
void ModelVoice::drBand(float hz, float q) {          // a two-pole band-pass's coefficients (gain 1 at hz)
    hz = std::min(hz, sr * 0.45f);
    const float r = 1.f - PI_F * hz / (q * sr);
    dr.b1 = 2.f * r * std::cos(TWO_PI_F * hz / sr); dr.b2 = -r * r; dr.bg = 1.f - r;
    dr.z1 = dr.z2 = 0.f;
}
float ModelVoice::drBandRun(float x) {
    const float y = dr.b1 * dr.z1 + dr.b2 * dr.z2 + dr.bg * x;
    dr.z2 = dr.z1; dr.z1 = y;
    return y;
}
namespace { inline float drMul(float seconds, float sr) { return std::exp2(-1.442695f / (seconds * sr)); } }   // to 1/e in seconds
void ModelVoice::drTune(float hz) {
    static const float kBase[8] = {52.f, 185.f, 115.f, 1.f, 1.f, 1.f, 1650.f, 540.f};
    const float tune = std::exp2((float(set[1]) - 128.f) / 128.f);
    const float follow = u8(set, 6);
    const float key = follow > 0.f ? std::exp2(follow * std::log2(hz / 261.63f)) : 1.f;
    f0 = hz;
    dr.f0 = kBase[dr.kind] * tune * key;
    static const float kHat[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.f, 800.f};   // the metallic squares' ratios
    if (dr.kind == 3 || dr.kind == 4) for (int k = 0; k < 6; ++k) dr.inc[k] = kHat[k] * 2.f * tune * key / sr;
    if (dr.kind == 7) { dr.inc[0] = dr.f0 / sr; dr.inc[1] = dr.f0 * 1.4815f / sr; }
}
void ModelVoice::drStart() {
    dr.kind = set[0] < 8 ? set[0] : 0;
    dr.claps = 3;                                         // (the clap's bursts: 0-2 while they come)
    for (int k = 0; k < 6; ++k) dr.ph[k] = 0.f;
    drTune(f0);
    const float decay = std::exp2(u8(set, 2) * 6.f);     // 1-64 times the drum's own
    static const float kDecay[8] = {0.09f, 0.05f, 0.08f, 0.012f, 0.10f, 0.05f, 0.012f, 0.03f};
    // (each drum's level, so they play about as loud as each other: Evenkeel FM1 sets its drum waves' levels so)
    static const float kGain[8] = {1.26f, 1.88f, 1.12f, 8.9f, 4.0f, 0.71f, 2.37f, 0.33f};
    const float v = float(vel) / 127.f;
    dr.env = 0.6f + 0.4f * v; dr.envMul = drMul(kDecay[dr.kind] * decay, sr);
    dr.sw = dr.kind == 0 ? 6.f * u8(set, 5) : dr.kind == 2 ? 2.f * u8(set, 5) : 0.f;
    dr.swMul = drMul(dr.kind == 0 ? 0.035f : 0.06f, sr);
    dr.click = u8(set, 4); dr.clickMul = drMul(0.004f, sr);
    dr.noise = u8(set, 7);
    const float tone = u8(set, 3);
    dr.hp = dr.lp = 0.f;
    dr.hpA = std::exp2(-TWO_PI_F * (2000.f + 6000.f * tone) / sr * 1.442695f);
    dr.gain = 0.5f * kGain[dr.kind];
    switch (dr.kind) {
        case 1: drBand(1800.f + 4000.f * tone, 0.7f); break;                 // the snare's wires
        case 3: case 4: drBand(7000.f + 3000.f * tone, 1.2f); break;          // the hats' ring
        case 5: drBand(900.f + 1200.f * tone, 2.f); dr.clapT = 0.f; dr.claps = 0; break;
        case 7: drBand(2000.f + 1500.f * tone, 1.5f); break;
        default: drBand(3000.f, 1.f); break;
    }
}
float ModelVoice::drNext(float in) {
    const float off = in != 0.f ? in : 0.f;               // (radians: added to the pitched drums' sines)
    float y = 0.f;
    const float n = rnd();
    switch (dr.kind) {
        case 0: case 2: {                                 // kick, tom: a sine falling to its pitch
            dr.ph[0] += dr.f0 * (1.f + dr.sw) / sr; if (dr.ph[0] >= 1.f) dr.ph[0] -= 1.f;
            dr.sw *= dr.swMul;
            y = std::sin(TWO_PI_F * dr.ph[0] - PI_F + off) * dr.env;
            if (dr.noise > 0.f) y += 0.3f * dr.noise * drBandRun(n) * dr.env;
            break;
        }
        case 1: {                                         // snare: two body tones and the wires
            dr.ph[0] += dr.f0 / sr; if (dr.ph[0] >= 1.f) dr.ph[0] -= 1.f;
            dr.ph[1] += dr.f0 * 1.83f / sr; if (dr.ph[1] >= 1.f) dr.ph[1] -= 1.f;
            const float body = 0.6f * std::sin(TWO_PI_F * dr.ph[0] - PI_F + off) + 0.4f * std::sin(TWO_PI_F * dr.ph[1] - PI_F + off);
            const float bodyEnv = dr.env * dr.env;        // (the body dies twice as fast as the wires)
            y = (1.f - 0.5f * dr.noise) * body * bodyEnv + (0.3f + 1.2f * dr.noise) * drBandRun(n) * dr.env;
            break;
        }
        case 3: case 4: {                                 // hats: six squares, rung through a band
            float sq = 0.f;
            for (int k = 0; k < 6; ++k) { dr.ph[k] += dr.inc[k]; if (dr.ph[k] >= 1.f) dr.ph[k] -= 1.f; sq += dr.ph[k] < 0.5f ? 1.f : -1.f; }
            const float x = (1.f - dr.noise) * sq * 0.17f + dr.noise * n;
            dr.hp = dr.hpA * (dr.hp + x - dr.lp); dr.lp = x;   // (a one-pole high-pass: hp its output, lp the input)
            y = 2.5f * drBandRun(dr.hp) * dr.env;
            break;
        }
        case 5: {                                         // clap: three quick bursts, then the room
            dr.clapT += 1.f / sr;
            if (dr.claps < 3 && dr.clapT >= 0.011f) { dr.clapT = 0.f; dr.claps++; dr.click = 1.f; }
            const float burst = dr.claps < 3 ? dr.click : 0.f;
            y = 3.f * drBandRun(n) * (burst + (dr.claps >= 3 ? dr.env : 0.f));
            if (dr.claps < 3) { dr.click *= drMul(0.006f, sr); return y * 0.7f * dr.gain; }
            break;
        }
        case 6: {                                         // rim: a high knock
            dr.ph[0] += dr.f0 / sr; if (dr.ph[0] >= 1.f) dr.ph[0] -= 1.f;
            dr.ph[1] += dr.f0 * 0.3f / sr; if (dr.ph[1] >= 1.f) dr.ph[1] -= 1.f;
            y = (0.7f * std::sin(TWO_PI_F * dr.ph[0] - PI_F + off) + 0.5f * std::sin(TWO_PI_F * dr.ph[1] - PI_F + off)) * dr.env;
            break;
        }
        default: {                                        // cowbell: two squares through a band
            for (int k = 0; k < 2; ++k) { dr.ph[k] += dr.inc[k]; if (dr.ph[k] >= 1.f) dr.ph[k] -= 1.f; }
            const float x = (dr.ph[0] < 0.5f ? 1.f : -1.f) + (dr.ph[1] < 0.5f ? 1.f : -1.f);
            y = 1.6f * drBandRun(x) * dr.env;
            break;
        }
    }
    if (dr.click > 0.001f && dr.kind != 5) { y += dr.click * n * 0.8f; dr.click *= dr.clickMul; }
    dr.env *= dr.envMul;
    return y * dr.gain;
}

// ---------------------------------------------------------------- the dispatch
void ModelVoice::start(const ModelSlot& s, float sampleRate, float hz, int velocity, uint32_t clock) {
    kind = s.on() ? s.type : int(ModelType::Formant);
    set = s.set;
    sr = sampleRate; f0 = std::max(hz, 1.f); vel = std::clamp(velocity, 1, 127);
    rng = clock * 2654435761u + 12345u;
    switch (ModelType(kind)) {
        case ModelType::Pluck: ksStart(); break;
        case ModelType::Tonewheel: twStart(clock); break;
        case ModelType::Modal: mdStart(); break;
        case ModelType::Scanned: scStart(); break;
        case ModelType::Analog: vaStart(); break;
        case ModelType::Morph: moStart(); break;
        case ModelType::Drum: drStart(); break;
        default: foStart(); break;
    }
}
void ModelVoice::pitch(float hz) {
    hz = std::max(hz, 1.f);
    const float d = hz / f0;
    if (d > 0.9995f && d < 1.0005f) return;               // (no change worth the work)
    switch (ModelType(kind)) {
        case ModelType::Pluck: ksTune(hz); break;
        case ModelType::Tonewheel: twTune(hz); break;
        case ModelType::Modal: mdTune(hz); break;
        case ModelType::Scanned: scTune(hz); break;
        case ModelType::Analog: vaTune(hz); break;
        case ModelType::Morph: moTune(hz); break;
        case ModelType::Drum: drTune(hz); break;
        default: foTune(hz); break;
    }
}
float ModelVoice::next(float in) {
    switch (ModelType(kind)) {
        case ModelType::Pluck: return ksNext(in);
        case ModelType::Tonewheel: return twNext(in);
        case ModelType::Modal: return mdNext(in);
        case ModelType::Scanned: return scNext(in);
        case ModelType::Analog: return vaNext(in);
        case ModelType::Morph: return moNext(in);
        case ModelType::Drum: return drNext(in);
        default: return foNext(in);
    }
}
bool ModelVoice::silent() const {
    if (kind == int(ModelType::Pluck)) return ks.quiet < 1e-5f;
    if (kind == int(ModelType::Modal)) return md.exc < 1e-4f && md.quiet < 1e-5f;
    if (kind == int(ModelType::Drum)) return dr.env < 1e-5f && dr.claps >= 3 && dr.click < 1e-3f;
    return false;
}

// ---------------------------------------------------------------- the panels' settings
const std::vector<ModelParam>& modelParams(int type) {
    using K = ModelParam::Kind;
    static const std::vector<ModelParam> none;
    static const std::vector<ModelParam> pluck = {
        {"Brightness", 0, 0, 0, K::Share, 0, 255, {}, "How sharp and noisy the pluck is: a soft finger to a hard pick. Harder notes are brighter too."},
        {"Damping", 1, 0, 0, K::Share, 0, 255, {}, "How fast the string loses its highs: a bright steel string to a dull, muted one."},
        {"Pick point", 2, 0, 0, K::Share, 0, 255, {}, "Where along the string it's plucked: near the bridge is thin and nasal, the middle is round and hollow."},
        {"Decay", 3, 0, 16, K::Millis, 20, 20000, {}, "How long the string rings, to 60 dB down."},
        {"Buzz", 5, 0, 0, K::Share, 0, 255, {}, "The string touching a flat bridge as it swings: the sitar-like buzz."},
        {"Buzz from", 6, 0, 0, K::Share, 0, 255, {}, "How wide the swing must be before the string buzzes; it buzzes at the start and clears as it fades."},
    };
    static const std::vector<ModelParam> organ = {
        {"16'", 0, 0, 4, K::Drawbar, 0, 8, {}, "Sub-octave drawbar."},
        {"5 1/3'", 0, 4, 4, K::Drawbar, 0, 8, {}, "The fifth above the fundamental, an octave down."},
        {"8'", 1, 0, 4, K::Drawbar, 0, 8, {}, "The fundamental."},
        {"4'", 1, 4, 4, K::Drawbar, 0, 8, {}, "An octave up."},
        {"2 2/3'", 2, 0, 4, K::Drawbar, 0, 8, {}, "An octave and a fifth up."},
        {"2'", 2, 4, 4, K::Drawbar, 0, 8, {}, "Two octaves up."},
        {"1 3/5'", 3, 0, 4, K::Drawbar, 0, 8, {}, "Two octaves and a major third up."},
        {"1 1/3'", 3, 4, 4, K::Drawbar, 0, 8, {}, "Two octaves and a fifth up."},
        {"1'", 4, 0, 4, K::Drawbar, 0, 8, {}, "Three octaves up."},
        {"Percussion", 5, 0, 2, K::List, 0, 2, {"Off", "Second", "Third"}, "A decaying ping on the 4' (second) or 2 2/3' (third) at each note."},
        {"Perc decay", 5, 2, 1, K::List, 0, 1, {"Slow", "Fast"}, "How fast the percussion ping dies away."},
        {"Perc level", 5, 3, 1, K::List, 0, 1, {"Normal", "Soft"}, "Normal percussion takes 3 dB off the drawbars; soft leaves them."},
        {"Sound", 5, 4, 1, K::List, 0, 1, {"Tonewheels", "Pipes"}, "Tonewheels (folded back at the top, a little off equal temperament) or flue pipe ranks that speak slowly, with a chiff."},
        {"Key click", 6, 0, 0, K::Share, 0, 255, {}, "The contacts' click as a key goes down (pipes: the chiff as a pipe speaks)."},
        {"Leakage", 7, 0, 0, K::Share, 0, 255, {}, "Wheels you didn't pull out, heard faintly through the others."},
    };
    static const std::vector<ModelParam> modal = {
        {"Object", 0, 0, 3, K::List, 0, 7, {"Marimba bar", "Free bar", "Bell", "Glass", "Tine", "Drum head", "Plate", "String"}, "What is struck: each has its own family of overtones."},
        {"Hardness", 1, 0, 0, K::Share, 0, 255, {}, "The mallet: soft brings out the low modes, hard the high ones. Harder notes are harder too."},
        {"Decay", 2, 0, 0, K::Ms50, 1, 255, {}, "How long the lowest mode rings."},
        {"High damping", 3, 0, 0, K::Share, 0, 255, {}, "How much sooner the high modes die than the low."},
        {"Stretch", 4, 0, 0, K::Centred, 0, 255, {}, "Spreads the overtones wider or squeezes them together."},
        {"Strike point", 5, 0, 0, K::Share, 0, 255, {}, "Where it's struck: some modes have a node there and go quiet."},
        {"Strike noise", 6, 0, 0, K::Share, 0, 255, {}, "The thump of the strike itself."},
    };
    static const std::vector<ModelParam> scan = {
        {"Start shape", 0, 0, 3, K::List, 0, 5, {"Pluck", "Hammer", "Sine", "Saw", "Square", "Noise"}, "The shape the ring of masses starts in."},
        {"Tension", 1, 0, 0, K::Share, 0, 255, {}, "How hard each mass pulls its neighbours: the shape smooths out faster."},
        {"Centring", 2, 0, 0, K::Share, 0, 255, {}, "A spring pulling every mass back to rest: the motion turns to a wobble."},
        {"Damping", 3, 0, 0, K::Share, 0, 255, {}, "How fast the motion dies: the tone settles to a softer wave."},
        {"Hammer width", 4, 0, 0, K::Share, 0, 255, {}, "How wide the strike is: narrow is bright, wide is round."},
        {"Scan path", 5, 0, 2, K::List, 0, 3, {"Round", "Skip 3", "Skip 5", "Skip 7"}, "The order the masses are read in: skipping makes the tone harsher."},
        {"Motion", 6, 0, 0, K::Share, 0, 255, {}, "How fast the masses move against the pitch: a slow drift to a fast churn."},
    };
    static const std::vector<ModelParam> formant = {
        {"Vowel", 0, 0, 0, K::Vowel, 0, 255, {}, "From a through e, i and o to u; the vowels in between blend."},
        {"Voice", 1, 0, 2, K::List, 0, 3, {"Bass", "Tenor", "Alto", "Soprano"}, "Whose vowels: each voice has its own formants."},
        {"Breath", 2, 0, 0, K::Share, 0, 255, {}, "Air in the voice."},
        {"Width", 3, 0, 0, K::Centred, 0, 255, {}, "The formants' width: narrow is ringing and nasal, wide is soft."},
        {"Formant shift", 4, 0, 0, K::Centred, 0, 255, {}, "Moves the formants up or down without moving the pitch: a smaller or larger singer."},
        {"Brightness", 5, 0, 0, K::Share, 0, 255, {}, "How sharply the vocal folds close: a soft, round voice to a bright, pressed one."},
    };
    static const std::vector<ModelParam> analog = {
        {"Wave", 0, 0, 0, K::List, 0, 4, {"Saw", "Square", "Pulse", "Triangle", "Saw stack"}, "The oscillators' wave. Saw stack: three saws spread apart, a supersaw."},
        {"Pulse width", 1, 0, 0, K::Share, 0, 255, {}, "Pulse: how narrow the pulse is (0 a square). Saw stack: how far the three saws spread."},
        {"PWM depth", 2, 0, 0, K::Share, 0, 255, {}, "Pulse: how far a slow triangle moves the width."},
        {"PWM rate", 3, 0, 0, K::Share, 0, 255, {}, "Pulse: how fast it moves (0.1 to 10 Hz)."},
        {"Osc 2 level", 4, 0, 0, K::Share, 0, 255, {}, "A second oscillator of the same wave, mixed in."},
        {"Osc 2 detune", 5, 0, 0, K::Share, 0, 255, {}, "The second oscillator's detune, up to 50 cents: the beating of two analog oscillators."},
        {"Osc 2 interval", 6, 0, 0, K::List, 0, 4, {"Unison", "Fifth", "Octave", "Octave down", "Two octaves"}, "Where the second oscillator sits."},
        {"Sync", 7, 0, 0, K::Share, 0, 255, {}, "Hard sync: the second oscillator restarts with the first, at 1 to 4 times its pitch. 0: off."},
        {"Sub", 8, 0, 0, K::Share, 0, 255, {}, "A square an octave down."},
        {"Noise", 9, 0, 0, K::Share, 0, 255, {}, "White noise mixed in."},
        {"Drift", 10, 0, 0, K::Share, 0, 255, {}, "A slow random wander of the pitch, up to 10 cents."},
    };
    static const std::vector<ModelParam> morph = {
        {"Wave A", 0, 0, 5, K::Cycle, 0, 31, {}, "The single cycle at the start of the blend."},
        {"Wave B", 1, 0, 5, K::Cycle, 0, 31, {}, "The single cycle at the end of the blend."},
        {"Position", 2, 0, 0, K::Share, 0, 255, {}, "Where the blend starts: 0 all A, 100 % all B."},
        {"Sweep", 3, 0, 0, K::Centred, 0, 255, {}, "How far the blend travels over the sweep time, toward B (+) or A (-)."},
        {"Sweep time", 4, 0, 0, K::Ms50, 1, 255, {}, "How long the sweep takes."},
        {"LFO depth", 5, 0, 0, K::Share, 0, 255, {}, "A triangle moving the blend back and forth."},
        {"LFO rate", 6, 0, 0, K::Share, 0, 255, {}, "How fast it moves (0.05 to 13 Hz)."},
        {"Velocity", 7, 0, 0, K::Share, 0, 255, {}, "How far harder notes start toward B."},
    };
    static const std::vector<ModelParam> drum = {
        {"Drum", 0, 0, 0, K::List, 0, 7, {"Kick", "Snare", "Tom", "Closed hat", "Open hat", "Clap", "Rim", "Cowbell"}, "Which drum."},
        {"Tune", 1, 0, 0, K::Centred, 0, 255, {}, "The drum's pitch, an octave either way of its own."},
        {"Decay", 2, 0, 0, K::Share, 0, 255, {}, "How long it rings, from its own short decay to 64 times it."},
        {"Tone", 3, 0, 0, K::Share, 0, 255, {}, "The snare's wires, the hats' ring, the clap's and cowbell's band: higher and brighter."},
        {"Snap", 4, 0, 0, K::Share, 0, 255, {}, "A click at the start: the beater or the stick."},
        {"Pitch sweep", 5, 0, 0, K::Share, 0, 255, {}, "Kick and tom: how far the pitch falls at the start."},
        {"Key follow", 6, 0, 0, K::Share, 0, 255, {}, "How much the drum's pitch follows the key (0: the same on every key)."},
        {"Noise", 7, 0, 0, K::Share, 0, 255, {}, "Noise in the drum: the snare's wires, the hats' hiss, a kick's or tom's breath."},
    };
    switch (type) {
        case 1: return pluck; case 2: return organ; case 3: return modal; case 4: return scan; case 5: return formant;
        case 6: return analog; case 7: return morph; case 8: return drum;
        default: return none;
    }
}
int modelParamGet(const ModelSlot& s, const ModelParam& p) {
    if (p.bits == 16) return std::clamp(int(s.set[size_t(p.byte)] | s.set[size_t(p.byte + 1)] << 8), p.lo, p.hi);
    if (p.bits == 0) return std::clamp(int(s.set[size_t(p.byte)]), p.lo, p.hi);
    return std::clamp((s.set[size_t(p.byte)] >> p.shift) & ((1 << p.bits) - 1), p.lo, p.hi);
}
void modelParamSet(ModelSlot& s, const ModelParam& p, int v) {
    v = std::clamp(v, p.lo, p.hi);
    if (p.bits == 16) { s.set[size_t(p.byte)] = uint8_t(v & 255); s.set[size_t(p.byte + 1)] = uint8_t(v >> 8); return; }
    if (p.bits == 0) { s.set[size_t(p.byte)] = uint8_t(v); return; }
    const int mask = ((1 << p.bits) - 1) << p.shift;
    s.set[size_t(p.byte)] = uint8_t((s.set[size_t(p.byte)] & ~mask) | ((v << p.shift) & mask));
}
std::string modelParamText(const ModelSlot& s, const ModelParam& p) {
    const int v = modelParamGet(s, p);
    char b[48];
    switch (p.kind) {
        case ModelParam::Share: std::snprintf(b, sizeof b, "%d %%", int(std::lround(v * 100.0 / 255.0))); break;
        case ModelParam::List: return v >= 0 && v < int(p.items.size()) ? p.items[size_t(v)] : "?";
        case ModelParam::Drawbar: std::snprintf(b, sizeof b, "%d", v); break;
        case ModelParam::Millis: if (v < 1000) std::snprintf(b, sizeof b, "%d ms", v); else std::snprintf(b, sizeof b, "%.2f s", v / 1000.0); break;
        case ModelParam::Ms50: std::snprintf(b, sizeof b, "%.2f s", v * 0.05); break;
        case ModelParam::Centred: std::snprintf(b, sizeof b, "%+d", v - 128); break;
        case ModelParam::Cycle: return morphCycleName(v);
        case ModelParam::Vowel: {
            static const char* vw = "aeiou";
            const float pos = v / 255.f * 4.f; const int i = std::min(int(pos), 3); const float f = pos - float(i);
            if (f < 0.12f) std::snprintf(b, sizeof b, "%c", vw[i]);
            else if (f > 0.88f) std::snprintf(b, sizeof b, "%c", vw[i + 1]);
            else std::snprintf(b, sizeof b, "%c/%c", vw[i], vw[i + 1]);
            break;
        }
    }
    return b;
}

const std::vector<ModelPreset>& modelPresets() {
    // (Evenkeel's own settings; drawbars two a byte, 16' first in the low four bits; decays in ms, low byte first)
    static const std::vector<ModelPreset> p = {
        {"Nylon string", 1, {90, 140, 70, 0xC4, 0x09, 0, 0}, "A soft finger on a nylon string."},
        {"Steel string", 1, {170, 60, 40, 0xA0, 0x0F, 0, 0}, "A pick on a bright steel string."},
        {"Harp", 1, {120, 110, 110, 0x88, 0x13, 0, 0}, "Plucked near the middle, a long ring."},
        {"Koto", 1, {180, 70, 30, 0x98, 0x08, 40, 120}, "Bright, near the bridge, a touch of buzz."},
        {"Buzzing bridge", 1, {200, 60, 25, 0x08, 0x07, 140, 60}, "A flat bridge: the string buzzes as it rings."},
        {"Pizzicato", 1, {60, 200, 90, 0x58, 0x02, 0, 0}, "A short, dull pluck."},
        {"Quill", 1, {230, 40, 20, 0xB8, 0x0B, 0, 0}, "A hard quill at the very end of the string."},
        {"Muted bass", 1, {50, 220, 100, 0x84, 0x03, 0, 0}, "A palm-muted low string."},
        {"Three bars", 2, {0x88, 0x08, 0, 0, 0, 6, 120, 30}, "The first three drawbars out, third percussion, fast."},
        {"All out", 2, {0x88, 0x88, 0x88, 0x88, 8, 0, 60, 40}, "Every drawbar out."},
        {"Church choir", 2, {0x88, 0x88, 0, 0, 8, 1, 90, 25}, "Low bars and the top, second percussion."},
        {"Soft flute", 2, {0, 0x48, 0, 0, 0, 0, 30, 10}, "8' and a little 4'."},
        {"Driving", 2, {0x88, 0x88, 0, 0, 0, 6, 160, 50}, "The first four out, fast third percussion, lots of click."},
        {"Principal pipes", 2, {0, 0x68, 0x40, 0, 0, 16, 70, 0}, "Principal ranks at 8', 4' and 2'."},
        {"Flute pipes", 2, {0, 0x48, 0, 0, 0, 16, 140, 0}, "A breathy flute rank with a strong chiff."},
        {"Full pipes", 2, {0x05, 0x78, 0x64, 0x40, 4, 16, 60, 0}, "A full chorus of ranks."},
        {"Marimba", 3, {0, 90, 30, 80, 128, 128, 20}, "A tuned bar under a soft mallet."},
        {"Vibes", 3, {0, 150, 80, 30, 128, 110, 10}, "A metal bar, a long ring."},
        {"Glockenspiel", 3, {1, 200, 60, 40, 128, 60, 0}, "A small steel bar, hard mallet."},
        {"Bell", 3, {2, 200, 120, 50, 128, 80, 20}, "A cast bell's overtones."},
        {"Glass", 3, {3, 170, 70, 20, 128, 70, 0}, "A struck glass."},
        {"Tine", 3, {4, 150, 60, 90, 128, 30, 0}, "A clamped metal tine."},
        {"Tom", 3, {5, 110, 12, 120, 128, 120, 120}, "A drum head, struck in the middle."},
        {"Plate", 3, {6, 180, 50, 60, 140, 90, 60}, "A thin metal plate."},
        {"Wood block", 3, {1, 120, 3, 200, 128, 100, 160}, "A short, dry knock."},
        {"Soft hammer", 4, {1, 60, 40, 80, 120, 0, 40}, "A round tone that drifts as it settles."},
        {"Bright churn", 4, {3, 30, 20, 40, 60, 1, 140}, "A saw shape that keeps moving."},
        {"Slow pad", 4, {2, 20, 15, 120, 180, 0, 20}, "A sine that slowly bends."},
        {"Grit", 4, {5, 120, 60, 30, 40, 3, 200}, "Noise read on a skipping path: rough and alive."},
        {"Scanned pluck", 4, {0, 80, 30, 60, 100, 0, 90}, "A plucked shape that smooths out."},
        {"Bass oh", 5, {191, 0, 40, 128, 128, 90}, "A low 'oh'."},
        {"Tenor ah", 5, {0, 1, 40, 128, 128, 140}, "An open 'ah'."},
        {"Alto ee", 5, {128, 2, 50, 128, 128, 150}, "A bright 'ee'."},
        {"Soprano ah", 5, {0, 3, 30, 128, 128, 170}, "A high, pressed 'ah'."},
        {"Choir oo", 5, {255, 2, 90, 150, 128, 80}, "A soft 'oo' with air."},
        {"Whisper", 5, {64, 2, 200, 170, 140, 60}, "Mostly breath."},
        // (Analog and Drum: Evenkeel FM1 0.9.0's model waves' settings, waves/models2.txt)
        {"Saw lead", 6, {0, 0, 0, 0, 200, 60, 0, 0, 0, 0, 60}, "Two saws, a little detuned."},
        {"Square lead", 6, {1, 0, 0, 0, 150, 40, 2, 0, 0, 0, 40}, "Two squares an octave apart."},
        {"PWM pad", 6, {2, 60, 180, 60, 160, 80, 0, 0, 0, 0, 80}, "A pulse whose width sways."},
        {"Saw stack", 6, {4, 160, 0, 0, 0, 0, 0, 0, 0, 0, 40}, "Three saws spread wide."},
        {"Sync lead", 6, {0, 0, 0, 0, 255, 0, 0, 150, 0, 0, 30}, "The second saw synced to the first, at twice and more its pitch."},
        {"Sub bass", 6, {1, 0, 0, 0, 0, 0, 0, 0, 220, 0, 20}, "A square and its sub an octave down."},
        {"Triangle flute", 6, {3, 0, 0, 0, 0, 0, 0, 0, 0, 40, 30}, "A triangle with breath."},
        {"Analog brass", 6, {0, 0, 0, 0, 220, 90, 0, 0, 60, 0, 50}, "Detuned saws and a little sub."},
        // (Morph: Evenkeel's own, on its own cycles)
        {"Vowel morph", 7, {13, 15, 0, 255, 40, 30, 100, 0}, "Ah turning to ee over two seconds, with a slow sway."},
        {"Keys", 7, {24, 22, 200, 0, 20, 0, 0, 60}, "A bright tine at the attack settling to a round bass; harder notes stay brighter."},
        {"Pulse sweep", 7, {4, 3, 0, 128, 1, 120, 60, 0}, "A quarter pulse and a square, swapped back and forth by the LFO."},
        {"Organ morph", 7, {9, 10, 64, 128, 1, 60, 140, 80}, "Two drawbar settings, a quick wobble between them."},
        {"Bass morph", 7, {22, 2, 0, 128, 1, 0, 0, 200}, "A round bass that turns to a saw the harder it's played."},
        {"Slow sweep", 7, {0, 7, 0, 255, 100, 20, 40, 0}, "A sine opening to a bright saw over five seconds."},
        {"Kick", 8, {0, 128, 80, 60, 80, 150, 0, 0}, "A punchy kick."},
        {"Deep kick", 8, {0, 100, 170, 40, 40, 110, 0, 0}, "A long, low kick."},
        {"Snare", 8, {1, 128, 70, 120, 100, 0, 0, 120}, "A snare: body and wires."},
        {"Snappy snare", 8, {1, 140, 60, 200, 180, 0, 0, 200}, "Bright wires and a hard stick."},
        {"Tuned tom", 8, {2, 128, 90, 80, 60, 90, 255, 0}, "A tom that follows the keys."},
        {"Closed hat", 8, {3, 128, 60, 150, 0, 0, 0, 80}, "A short, closed hi-hat."},
        {"Open hat", 8, {4, 128, 140, 150, 0, 0, 0, 80}, "An open hi-hat."},
        {"Clap", 8, {5, 128, 120, 120, 200, 0, 0, 0}, "Three quick claps and the room."},
        {"Rim", 8, {6, 128, 60, 0, 120, 0, 0, 0}, "A rimshot's knock."},
        {"Cowbell", 8, {7, 128, 110, 100, 0, 0, 0, 0}, "Two squares through a band."},
    };
    return p;
}
ModelSlot modelDefault(int type) {
    ModelSlot s;
    for (const auto& p : modelPresets()) if (p.type == type) { s.type = type; s.set = p.set; return s; }
    s.type = type;
    return s;
}

std::string modelsToText(const VoiceModels& m) {
    std::string t;
    for (int e = 0; e < 4; ++e)
        for (int k = 0; k < 7; ++k) {
            const ModelSlot& s = m.at[size_t(e)][size_t(k)];
            if (!s.on()) continue;
            t += "|M" + std::to_string(e + 1) + std::to_string(k) + '=' + std::to_string(s.type);
            for (uint8_t b : s.set) t += ',' + std::to_string(int(b));
        }
    return t;
}
void modelsFromSection(const std::string& sec, VoiceModels& m) {
    if (sec.size() < 5 || sec[0] != 'M' || sec[3] != '=') return;
    const int e = sec[1] - '1', k = sec[2] - '0';
    if (e < 0 || e > 3 || k < 0 || k > 6) return;
    std::vector<int> v;
    for (size_t q = 4; q < sec.size();) {
        const size_t c = std::min(sec.find(',', q), sec.size());
        v.push_back(std::atoi(sec.substr(q, c - q).c_str()));
        q = c + 1;
    }
    if (v.size() != 13 || v[0] < 1 || v[0] > kModelTypes) return;
    ModelSlot s;
    s.type = v[0];
    for (int i = 0; i < 12; ++i) s.set[size_t(i)] = uint8_t(std::clamp(v[size_t(i + 1)], 0, 255));
    m.at[size_t(e)][size_t(k)] = s;
}

} // namespace evk
