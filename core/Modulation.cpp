// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Modulation.h"
#include "FmEngine.h"
#include <algorithm>
#include <cmath>
#include <iterator>

namespace evk {

namespace {
constexpr double PI = 3.141592653589793;
int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
float keyScale(const int* bpIn, const int* osIn, int n) {
    // the four (note, offset) points in note order: break points edited out of order still give a joined-up line
    int bp[4], os[4], idx[4] = {0, 1, 2, 3};
    std::stable_sort(idx, idx + 4, [&](int a, int b) { return bpIn[a] < bpIn[b]; });
    for (int i = 0; i < 4; ++i) { bp[i] = bpIn[idx[i]]; os[i] = osIn[idx[i]]; }
    if (n <= bp[0]) return float(os[0]);
    if (n >= bp[3]) return float(os[3]);
    for (int i = 0; i < 3; ++i)
        if (bp[i] <= n && n <= bp[i + 1])
            return os[i] + float(os[i + 1] - os[i]) * (n - bp[i]) / std::max(1, bp[i + 1] - bp[i]);
    return float(os[3]);
}
// GUESS: depth tables shaped like the DX7's, scaled to the SY77 ranges
const float kPitchSens[8] = {0.f, 10.f, 20.f, 33.f, 55.f, 92.f, 153.f, 255.f};   // /255 of one octave at full depth
const float kAmpSens[8]   = {0.f, 0.08f, 0.16f, 0.27f, 0.40f, 0.55f, 0.75f, 1.0f};
}

// LFO speeds measured on an SY99 (same FM section as the SY77) by Herbert Janen, "SY Programming" 0.40 (1995), 9.7.
// Between the measured settings the frequency is interpolated on a log scale.
namespace {
struct Pt { int s; double hz; };
double interpLog(const Pt* t, int n, int s) {
    if (s <= t[0].s) return t[0].hz;
    for (int i = 0; i + 1 < n; ++i)
        if (s <= t[i + 1].s) {
            const double f = double(s - t[i].s) / (t[i + 1].s - t[i].s);
            return t[i].hz * std::pow(t[i + 1].hz / t[i].hz, f);
        }
    return t[n - 1].hz;
}
const Pt kMainLfo[] = {
    {0, 1 / 32.5}, {1, 1 / 16.5}, {2, 1 / 6.5}, {3, 1 / 4.65}, {4, 1 / 3.25}, {5, 1 / 2.7}, {6, 1 / 2.15}, {7, 1 / 1.8},
    {8, 1 / 1.6}, {9, 1 / 1.4}, {10, 1 / 1.3}, {11, 1 / 1.15}, {12, 0.93}, {13, 1.0}, {25, 2}, {37, 3}, {51, 4}, {63, 5},
    {66, 6}, {70, 8}, {75, 10}, {78, 12}, {84, 15}, {92, 20}, {96, 22}, {97, 23}, {98, 23.7}, {99, 24.4}};
// sub LFO: 0-99 much slower than the main LFO, 100-127 a fast range (20-175 Hz). Setting 0 measured as "0?" (stopped);
// 100 and 101 weren't measured (GUESS: continuing the curve).
const Pt kSubLfo[] = {
    {0, 1 / 348.0}, {1, 1 / 174.0}, {2, 1 / 87.0}, {3, 1 / 57.0}, {4, 1 / 43.5}, {5, 1 / 34.5}, {6, 1 / 29.0}, {7, 1 / 24.5},
    {8, 1 / 21.5}, {9, 1 / 19.5}, {10, 1 / 17.5}, {11, 1 / 15.5}, {12, 1 / 14.5}, {13, 1 / 13.5}, {14, 1 / 12.0},
    {43, 1}, {54, 2}, {64, 3}, {70, 4}, {75, 5}, {80, 6}, {86, 8}, {91, 10}, {96, 12}, {98, 15}, {99, 16.5},
    {100, 18}, {101, 19}, {102, 20}, {103, 22}, {104, 23.5}, {105, 25}, {106, 30}, {107, 32}, {108, 35}, {109, 38},
    {110, 41}, {111, 44}, {112, 47}, {113, 53}, {114, 59}, {115, 65}, {116, 70}, {117, 75}, {118, 80}, {119, 88},
    {120, 94}, {121, 105}, {122, 116}, {123, 130}, {124, 140}, {125, 153}, {126, 164}, {127, 175}};
}
// measured on the hardware (0.27): the main LFO runs 3.5% faster than this table at every speed
double lfoHz(int speed) { return 1.035 * interpLog(kMainLfo, int(std::size(kMainLfo)), clampi(speed, 0, 99)); }
double subLfoHz(int speed) { return interpLog(kSubLfo, int(std::size(kSubLfo)), clampi(speed, 0, 127)); }
// Main LFO delay: measured on the hardware (0.27) as the time the tremolo takes to reach half its depth: 0.1 s at 20,
// 0.3 at 40, 0.73 at 60, 2.1 at 80, 4.8 at 99, about doubling every 14.5 steps. Modelled as a wait of half that time,
// then a fade in over the same again.
double lfoDelaySeconds(int d) {
    if (d <= 0) return 0.0;
    static const Pt half[] = {{0, 0.02}, {20, 0.1025}, {40, 0.3025}, {60, 0.7275}, {80, 2.1475}, {99, 4.7875}};   // measured
    return interpLog(half, int(std::size(half)), clampi(d, 0, 99)) / 1.4;   // the wait; the fade in over as long again reaches half at 1.4x
}
// Sub LFO delay / decay time: measured on the hardware (0.27.16) as the time the vibrato takes to reach (delay) or fall
// to (decay) half its depth: 0.19 s at 30, 0.76 at 60, 4.1 at 99, the same either way and close to the main LFO's
// delay. Modelled as a wait (or hold) of 2/3 of that, then a fade over as long again.
double subTimeSeconds(int d) {
    if (d <= 0) return 0.0;
    static const Pt half[] = {{0, 0.02}, {30, 0.19}, {60, 0.76}, {99, 4.08}};   // measured (0.27.16)
    return interpLog(half, int(std::size(half)), clampi(d, 0, 99)) / 1.5;
}
// Sample filter cutoff 0-127: measured on the hardware (0.27) on a sawtooth at A1 (cutoff where the harmonics fall
// 3 dB): 155 Hz at 40 ... 576 at 64 ... 3.2 kHz at 96, 5.4 at 104, 13.6 at 112, open above. About 13 steps an octave,
// 0.7 octave below the earlier curve.
double filterCutoffHz(double v) {
    struct P { double v, hz; };
    static const P t[] = {{0, 18.4}, {40, 155}, {48, 248}, {56, 378}, {64, 576}, {72, 872}, {80, 1319}, {88, 2014},
                          {96, 3161}, {104, 5376}, {112, 13556}, {120, 20000}, {127, 22430}};
    const double x = std::clamp(v, 0.0, 127.0);
    int i = 0;
    while (i < int(std::size(t)) - 2 && x > t[i + 1].v) ++i;
    const double f = (x - t[i].v) / (t[i + 1].v - t[i].v);
    return t[i].hz * std::pow(t[i + 1].hz / t[i].hz, f);
}
// The high-pass filter follows the same curve up to 96, then keeps doubling about every 16 steps instead of opening up
// steeply: measured on the hardware in 0.27.8, 6.5 kHz at 112 where the low-pass is at 13.6 kHz (the cutoff at
// 16-96 matched the low-pass's within a few dB at every harmonic)
double highPassCutoffHz(double v) {
    // Measured on the synth (0.27.32, the filter_hpf_ takes fitted with this filter's own shape): the high-pass corner
    // sits about 1.5-1.8 times higher than the low-pass table gives (it borrowed that table before), with a softer knee.
    static const double at[9] = {0, 16, 32, 48, 64, 80, 96, 112, 127};
    static const double hz[9] = {20, 118, 177, 391, 864, 2121, 5000, 9500, 14000};
    const double x = std::clamp(v, 0.0, 127.0);
    int i = 0;
    while (i < 7 && x > at[i + 1]) ++i;
    const double f = (x - at[i]) / (at[i + 1] - at[i]);
    return hz[i] * std::pow(hz[i + 1] / hz[i], f);
}
// Pitch EG range (the whole span; +63 goes half of it up): measured on the hardware (0.27), the stored values run
// 0 = 8 octaves, 1 = 2 octaves (+63 = +1200 cents), 2 = 1 octave, 3 = 1/2 octave: the reverse of the earlier guess.
double pegRangeOctaves(int r) { static const double o[4] = {8, 2, 1, 0.5}; return o[clampi(r, 0, 3)]; }

// ---------------------------------------------------------------- LFO
void Lfo::start(int w, double hz, double ph0, double delaySec, bool decayMode, double s, uint32_t seed) {
    wave = w; sr = s; phase = ph0 - std::floor(ph0);
    inc = hz / sr;
    decay = decayMode;
    delayLeft = delaySec * sr;
    fadeLen = (decay ? std::max(0.05, delaySec) : std::max(0.02, delaySec)) * sr;    // delay: fades in over the wait again; decay: out over `time`
    fade = decay ? 1.0 : (delaySec > 0 ? 0.0 : 1.0);
    rng = seed ? seed : 1;
    rng = rng * 1664525u + 1013904223u;
    held = float(rng >> 8) / 8388608.f - 1.f;
}

float Lfo::advance(int n) {
    phase += inc * rateScale * n;
    if (phase >= 1.0) {
        phase -= std::floor(phase);
        if (wave == 5) { rng = rng * 1664525u + 1013904223u; held = float(rng >> 8) / 8388608.f - 1.f; }
    }
    if (decay) {
        if (delayLeft > 0) delayLeft -= n;
        else fade = std::max(0.0, fade - n / fadeLen);
    } else {
        if (delayLeft > 0) delayLeft -= n;
        else fade = std::min(1.0, fade + n / fadeLen);
    }
    float v = 0;
    switch (wave) {
        case 0: v = float(phase < 0.5 ? 4 * phase - 1 : 3 - 4 * phase); break;   // triangle
        case 1: v = float(1 - 2 * phase); break;                                 // saw down
        case 2: v = float(2 * phase - 1); break;                                 // saw up
        case 3: v = phase < 0.5 ? 1.f : -1.f; break;                             // square
        case 4: v = float(std::sin(2 * PI * phase)); break;                      // sine
        default: v = held; break;                                                // sample & hold
    }
    return v * float(fade);
}

// ---------------------------------------------------------------- segment EG
void SegmentEg::start(const int* lv0, int nLevels, const int* r, const int* rr, const int* rl, int nRel, float rateScaleDelta, double s) {
    sr = s; rsd = rateScaleDelta;
    numKeyOn = std::min(nLevels - 1, 5);
    for (int i = 0; i <= numKeyOn; ++i) levels[i] = lv0[i];
    for (int i = 0; i < numKeyOn; ++i) rates[i] = r[i];
    numRel = std::min(nRel, 2);
    for (int i = 0; i < numRel; ++i) { rRates[i] = rr[i]; rLevels[i] = rl[i]; }
    lv = float(levels[0]); seg = 0; released = false; done = false;
    setTarget();
}

void SegmentEg::setTarget() {
    int r;
    if (!released) {
        if (seg >= numKeyOn && loopSeg >= 0 && loopSeg < numKeyOn - 1) seg = loopSeg;   // loop while the key is held
        if (seg >= numKeyOn) { done = true; return; }
        target = float(levels[seg + 1]); r = rates[seg];
    } else {
        if (seg >= numRel) { done = true; return; }
        target = float(rLevels[seg]); r = rRates[seg];
    }
    done = false;
    // the pitch EG (measured on the hardware, 0.27): 33 steps a second at rate 10, doubling every 12.4 rates (from +63 to
    // 0 in 1.7 s at 10, 0.5 s at 30, 0.1 s at 60); the other EGs share the amplitude EG's curve
    // the dynamic pan EG (0.27.16, the synth's own preset pans against the 0.27.8 recordings): rate 26 crosses the field
    // (63 steps) in 3.6 s, 30 swings left-right at 0.26 Hz, 40 at about 1.5 Hz: 17.5 steps a second at 26, doubling
    // every 4.4 rates. Rate 63 jumps; rate 0 doesn't move.
    if (panLaw) {
        const int rc = std::clamp(r, 0, 63);
        speed = rc >= 63 ? 1e6f : rc <= 0 ? 0.f : float(17.5 * std::exp2((rc + rsd - 26) / 4.4)) * speedScale;
    } else
        speed = pitchLaw ? float(33.2 * std::exp2((std::clamp(r, 0, 63) + rsd - 10) / 12.4)) * speedScale : egSpeed(r, rsd) * speedScale;
}

void SegmentEg::clampLevel(float lo, float hi) {
    if (lv > hi) lv = hi;
    if (lv < lo) lv = lo;
    if (done) return;
    // heading further out than the bound allows: this segment is over (it can't get any further)
    if ((target > hi && lv >= hi) || (target < lo && lv <= lo)) {
        int guard = 0;
        while (!done && guard++ < 8 && ((target > hi && lv >= hi) || (target < lo && lv <= lo))) { ++seg; setTarget(); }
    }
}

void SegmentEg::release() { released = true; seg = 0; setTarget(); }

float SegmentEg::advance(int n) {
    int guard = 0;
    double left = n / sr;
    while (!done && left > 0 && guard++ < 8) {
        const float d = target - lv;
        const double need = std::abs(d) / std::max(1e-6f, speed);
        if (need <= left) { lv = target; left -= need; ++seg; setTarget(); }
        else { lv += float((d > 0 ? 1 : -1) * speed * left); left = 0; }
    }
    return lv;
}

// ---------------------------------------------------------------- filter
void Svf::set(double hz, double s, double kk) {
    const double fc = std::clamp(hz, 10.0, 0.45 * s);
    const double g = std::tan(PI * fc / s);
    k = float(kk);
    a1 = float(1.0 / (1.0 + g * (g + kk)));
    a2 = float(g * a1);
    a3 = float(g * a2);
}
float Svf::lowpass(float x) {
    const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
    return v2;
}
float Svf::highpass(float x) {
    const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
    return x - k * v1 - v2;
}

// ---------------------------------------------------------------- element modulation
void ElementMod::start(const FmElement& e, int n, int vel, double s, uint32_t seed, const ModInputs& in, float randomCents, int filterNote) {
    sr = s; note = n; velocity = vel;
    keyOnCutoff = in.cutoffAdd;          // EG-controlled filters take the cutoff controller only at key-on (manual)
    randCents = randomCents;
    const auto rsdFor = [n](int rs) { return rs * std::min(31, std::max(0, n / 3 - 7)) / 8.f; };

    main.start(std::clamp(e.lfoWave, 0, 5), lfoHz(e.lfoSpeed), e.lfoPhase / 99.0 * 0.999, lfoDelaySeconds(e.lfoDelay), false, sr, seed);
    static const int subToMain[4] = {0, 1, 3, 5};          // sub LFO: triangle, saw down, square, S&H
    sub.start(subToMain[std::clamp(e.subWave, 0, 3)], subLfoHz(e.subSpeed), 0.0, subTimeSeconds(e.subTime), e.subMode == 1, sr, seed * 7 + 3);

    // pitch EG: L0 -> R1 L1 -> R2 L2 -> R3 L3, release RR -> RL
    peg.setPitchLaw(true);
    // The rate law was measured at range 1 (2 octaves). The synth moves at the same speed in pitch whatever the range:
    // at 8 octaves a level takes 4 times as long to cross (measured in 0.27.8 on the card's E.Drum1, which slides about
    // 40 levels a second at rate 36, not 142).
    peg.setSpeedScale(float(2.0 / pegRangeOctaves(e.pegRange)));
    peg.start(e.pegL, 4, e.pegR, &e.pegRR, &e.pegRL, 1, rsdFor(e.pegRateScale), sr);
    // the range is the whole span: "2 octaves" bends one octave up or down (+63 = exactly +1 octave, -64 = -1)
    pegScaleOct = float(pegRangeOctaves(e.pegRange) / 2.0);
    if (e.pegVelSw) pegScaleOct *= vel / 127.f;     // measured (0.27.16): range 1 at +63 bends 1/4 octave at velocity 32, 1 at 127

    // filters
    // measured on the hardware (0.27.16, sensitivity 7, cutoff 64, "EG" control): velocity 1 nearly closes the filter
    // (15 dB quieter on a low note), 127 opens it most of the way: about +-48 cutoff steps (it was +-24 here)
    velShift = e.filterVelSens / 7.f * (vel - 64) / 63.f * 48.f;
    for (int f = 0; f < 2; ++f) {
        const auto& p = e.filter[f];
        svf[f].reset();
        // cutoff key scaling: straight between the break points, but an offset step moves the cutoff about 0.85 of a
        // cutoff step (measured on the hardware, 0.27.16: offset 0 at C1 to +48 at C6, cutoff 64)
        keyScaleOff[f] = keyScale(p.bp, p.os, filterNote >= 0 ? filterNote : n) * 0.85f;
        int L[5]; int R[4];
        for (int i = 0; i < 5; ++i) L[i] = p.L[i];
        for (int i = 0; i < 4; ++i) R[i] = p.R[i];
        egDepth[f] = 1.f;
        if (p.control == FilterParams::EgVa) {
            // "EG + velocity": velocity doesn't shift the cutoff (0.27.16) and doesn't change how far the envelope opens it
            // (0.27.34: held at +24, velocities 1-127 at +7 all land on the same cutoff). What's left for velocity is the
            // envelope's speed: GUESS, faster attack for harder notes.
            egDepth[f] = 1.f;   // measured (0.27.34, fin_fegvel): velocity 1 to 127 at sensitivity +7 doesn't change how far it opens
            R[0] = std::clamp(R[0] + int(e.filterVelSens * (vel - 64) / 63.f * 4.f), 0, 63);    // GUESS
        }
        // the filter envelope moves about 3.5 times as fast as the amplitude law gives (fitted 0.27.30 on how the presets'
        // brightness falls over the first 1.5 s: brass, basses and clavis closed far too slowly here, so they stayed
        // bright on top; the fegrate_ takes of 0.27.32 agree at rates 25 and 35)
        feg[f].setSpeedScale(3.5f);
        feg[f].start(L, 5, R, p.RR, p.RL, 2, rsdFor(p.rateScale), sr);
    }
}

void ElementMod::release() { peg.release(); feg[0].release(); feg[1].release(); }

void ElementMod::update(const FmElement& e, float pitchRatio[6], float amGain[6], const ModInputs& in, float extraCents,
                        const MatrixMods* mx) {
    const int n = controlBlock;
    static const MatrixMods noMatrix;
    const MatrixMods& m = mx ? *mx : noMatrix;
    main.setRateScale(m.lfoRate);
    const float lfoMain = main.advance(n), lfoSub = sub.advance(n);
    lastLfo = lfoMain; lastSub = lfoSub;
    const float pegLv = peg.advance(n);
    const float pegOct = pegLv * pegScaleOct / (pegLv > 0 ? 63.f : 64.f);    // +63 is the full half span on the synth (0.27.8)
    const float subCents = e.subPmd / 127.f * 1174.f * lfoSub;                              // measured: 2070 cents peak to peak at 127 on both hardware runs; 1035 here measured 1825 (0.27.8)
    // controllers add to the LFO depths (manual: "in addition to" the element's PMD/AMD/FMD)
    const float pmd = std::clamp(e.lfoPmd + in.pmdAdd + m.pmd, 0.f, 127.f), amd = std::clamp(e.lfoAmd + in.amdAdd + m.amd, 0.f, 127.f) / 127.f;
    const float uni = 0.5f * (lfoMain + 1.f);
    const float common = subCents + in.bendCents + randCents + extraCents;
    for (int i = 0; i < 6; ++i) {
        const Operator& o = e.ops[i];
        const float pmCents = pmd / 127.f * kPitchSens[o.fmlpms & 7] / 255.f * 1200.f * lfoMain;
        const float cents = pmCents + common + (o.pes ? pegOct * 1200.f : 0.f) + m.pitchCents[i];
        pitchRatio[i] = cents == 0.f ? 1.f : std::exp2(cents / 1200.f);
        const float sens = kAmpSens[o.FAMS & 7];
        // the synth's tremolo goes with the square of (1 - depth): at full depth it dips to silence at the bottom of each
        // cycle but spends little time low (measured in 0.27.12 on the full-depth LFO takes: a triangle is more than 24 dB
        // down for 22% of the time and more than 40 dB down for 8%; the square law gives 25% and 10%, the old 48 dB-linear
        // law 50% and never reached 40)
        const float am = 1.f - std::clamp(amd * sens * uni, 0.f, 1.f);
        amGain[i] = am * am * (1.f - in.egBias * sens) * (m.levelDb[i] == 0.f ? 1.f : std::pow(10.f, m.levelDb[i] / 20.f));
    }
    const float fmd = std::min(127.f, e.lfoFmd + in.fmdAdd);
    // filter type, cutoff and resonance are read live, so edits are heard on sounding notes
    highpass1 = e.filter[0].mode == FilterParams::HighPass;
    // Resonance, measured on the hardware in 0.27.8 (a sawtooth through the low-pass at cutoff 64, resonance 0-99, each
    // fitted to a two-pole low-pass within 0.6 dB): resonance doesn't add a peak at the cutoff, it moves the filter's
    // natural frequency up (to 2.6 times at 99) and sharpens it (Q 0.55 at 0, 0.8 at 11, 2.35 at 99) while lowering
    // everything below it by the square of that ratio, so the harmonics above the corner stay where they were and the
    // body of the sound drops up to 17 dB. It acts on the first low-pass; none when filter 1 is a high-pass (manual).
    {
        static const float lnA[10] = {0.f, 0.3098f, 0.3755f, 0.4404f, 0.5057f, 0.5872f, 0.6847f, 0.7503f, 0.8480f, 0.9618f};
        static const float kk[10] = {1.833f, 1.256f, 1.165f, 1.053f, 0.953f, 0.840f, 0.741f, 0.637f, 0.534f, 0.426f};
        const float r = std::clamp(e.resonance / 99.f + m.resonance, 0.f, 1.f) * 9.f;
        const int i = std::min(8, int(r));
        const float f = r - float(i);
        resRatio = std::exp(lnA[i] + (lnA[i + 1] - lnA[i]) * f);
        k = kk[i] + (kk[i + 1] - kk[i]) * f;
        resGain = 1.f / (resRatio * resRatio);
    }
    for (int f = 0; f < 2; ++f) {
        float egLv = feg[f].advance(n);
        const auto& p = e.filter[f];
        active[f] = p.mode != FilterParams::Thru;
        if (!active[f]) continue;
        float c = float(p.cutoff) + keyScaleOff[f] + m.cutoff;
        if (p.control == FilterParams::Lfo)   // continuous: LFO and the cutoff controller (weighted by LFO cutoff sens, per the manual)
            // measured (0.27.16): full depth (square wave, sensitivity 7, from cutoff 64) closes the filter to silence at
            // one end and opens it at the other: +-64 steps (it was +-48)
            c += velShift + lfoMain * fmd / 127.f * e.filterLfoSens / 7.f * 64.f
               + in.cutoffAdd * std::abs(e.filterLfoSens) / 7.f * (e.filterLfoSens < 0 ? -1.f : 1.f);
        else
            // the envelope moves the cutoff about 1.9 steps a level (measured in 0.27.11 at cutoff 64: level -16 -> step 33,
            // +16 -> step 94); it was 1 here, so filters that open with their envelope sounded far darker than the synth's
        {
            // The synth's filter envelope can't carry the cutoff past the top (or bottom) of its range: from cutoff 30 at
            // +63, and from 64 at +32, it starts closing at once from the top, along the same curve (fegrate_ and fin_feg64_
            // takes, 0.27.34). So the envelope's own level is held inside what the range allows.
            const float base = c + (p.control == FilterParams::Eg ? velShift : 0.f) + keyOnCutoff;
            const float d = 1.9f * egDepth[f];
            if (d > 0.f) {
                const float hiL = (127.f - base) / d, loL = (0.f - base) / d;
                if (egLv > hiL || egLv < loL) { feg[f].clampLevel(std::min(loL, hiL), std::max(loL, hiL)); egLv = feg[f].level(); }
            }
            c = base + egSteps(egLv) * egDepth[f];
        }
        if (p.mode == FilterParams::HighPass) { svf[f].set(highPassCutoffHz(c), sr, 1.667); gain[f] = 1.f; continue; }   // Q 0.6 (measured)
        // the cutoff table gives the -3 dB point at resonance 0, which this filter's shape (k 1.833) has at 0.7275 of
        // its natural frequency
        const bool resonant = !highpass1 && (f == 0 || !active[0]);      // the first low-pass
        const double fn = filterCutoffHz(c) / 0.7275;
        if (resonant) { svf[f].set(fn * resRatio, sr, k); gain[f] = resGain; }
        else { svf[f].set(fn, sr, 1.833); gain[f] = 1.f; }
    }
}

// cutoff steps for a filter envelope level: 1.9 a level (measured 0.27.11 at cutoff 64, within +-16). The fegrate_
// takes (0.27.32) suggest it flattens towards +-63 (from cutoff 30, +63 doesn't open past the top of the range), but
// fitted that way the preset voices came out further from the synth, so it stays straight for now.
float ElementMod::egSteps(float lv) { return 1.9f * lv; }

float ElementMod::filter(float x) {
    if (active[0]) x = highpass1 ? svf[0].highpass(x) : svf[0].lowpass(x) * gain[0];
    if (active[1]) x = svf[1].lowpass(x) * gain[1];
    return x;
}

} // namespace evk
