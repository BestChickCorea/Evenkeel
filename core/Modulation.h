// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - per-note modulation for an FM element, in the SY77's order:
//   main LFO + sub LFO + pitch EG  -> operator pitch
//   main LFO (x AModSens)          -> operator level
//   operators -> filter 1 -> filter 2 (each 12 dB/oct; cutoff from its own EG, or the LFO) -> element out
// Plain C++. Everything marked GUESS is an estimate until measured on hardware.
#pragma once
#include "VoiceFileDisk.h"
#include <cstdint>

namespace evk {

// ---- parameter curves ----
double lfoHz(int speed);                 // main LFO 0-99 -> Hz   (measured on an SY99, Janen 9.7)
double subLfoHz(int speed);              // sub LFO 0-127 -> Hz   (measured; 100-127 is a fast range, 20-175 Hz)
double lfoDelaySeconds(int delay);       // 0-99 -> the wait before the main LFO fades in (measured on the hardware)
double subTimeSeconds(int time);         // 0-99 -> seconds, the sub LFO's delay or decay wait (measured, 0.27.16)
double filterCutoffHz(double value);     // 0-127 -> Hz           measured on the hardware (0.27)
double highPassCutoffHz(double value);   // 0-127 -> Hz, the high-pass's curve (measured, 0.27.8)
double pegRangeOctaves(int range);       // 0-3 -> 8, 2, 1, 1/2 octaves (measured): the whole span, half up, half down

class Lfo {
public:
    // wave numbering differs between the main and sub LFO; pass the main-LFO equivalent:
    // 0 triangle, 1 saw down, 2 saw up, 3 square, 4 sine, 5 sample & hold
    void start(int wave, double hz, double initialPhase01, double delaySec, bool decayMode, double sr, uint32_t seed);
    // Advances by n samples; returns the current value (-1..1) already scaled by the delay/decay envelope.
    float advance(int n);
    void setRateScale(double r) { rateScale = r; }   // the mod matrix's LFO speed (1 = as set)
private:
    int wave = 0;
    double rateScale = 1;
    double phase = 0, inc = 0, sr = 44100;
    double delayLeft = 0, fadeLen = 0.3, fade = 1;
    bool decay = false;
    float held = 0;
    uint32_t rng = 1;
};

// Multi-segment envelope in arbitrary units, moving at the SY77 EG speed for each rate (shared curve with the operator EG).
class SegmentEg {
public:
    // levels[0] is the start level; then rates[i] moves to levels[i+1]. Holds at the last key-on level.
    void start(const int* levels, int numLevels, const int* rates, const int* relRates, const int* relLevels, int numRel,
               float rateScaleDelta, double sr);
    void release();
    float advance(int n);               // returns the current level
    float level() const { return lv; }
    // holds the level itself inside [lo, hi]; a segment heading past the bound counts as done there (the next one starts)
    void clampLevel(float lo, float hi);
    void setLoop(int segment) { loopSeg = segment; }      // after the last key-on level, repeat from this segment (-1 = hold)
    void setSpeedScale(float s) { speedScale = s; }       // e.g. the pan EG runs slower than the amplitude EG
    void setPitchLaw(bool on) { pitchLaw = on; }          // the pitch EG's own (slower) rate curve, measured on the hardware
    void setPanLaw(bool on) { panLaw = on; }              // the dynamic pan EG's own rate curve (measured, 0.27.16)
private:
    void setTarget();
    float lv = 0, target = 0, speed = 0, speedScale = 1;
    bool pitchLaw = false, panLaw = false;
    int loopSeg = -1;
    int seg = 0, numKeyOn = 0, numRel = 0;
    bool released = false, done = false;
    int rates[6]{}, levels[6]{}, rRates[2]{}, rLevels[2]{};
    float rsd = 0;
    double sr = 44100;
};

// 12 dB/octave state-variable filter (topology-preserving transform).
class Svf {
public:
    void reset() { ic1 = ic2 = 0; }
    void set(double hz, double sr, double k);   // k = 1/Q
    float lowpass(float x);
    float highpass(float x);
private:
    float ic1 = 0, ic2 = 0, a1 = 1, a2 = 0, a3 = 0, k = 1.414f;
};

// Live controller input (wheels, pedals, aftertouch) already routed through the voice's controller settings.
struct ModInputs {
    float bendCents = 0;        // pitch wheel + aftertouch bend
    float pmdAdd = 0, amdAdd = 0, fmdAdd = 0;   // added to the LFO depths (0-127 units)
    float cutoffAdd = 0;        // cutoff steps (continuous for LFO-controlled filters, sampled at key-on otherwise)
    float egBias = 0;           // 0-1: lowers operators in proportion to their AModSens
    float panLfo = 0;           // 0-1: LFO pan width added by the pan LFO controller
    float panBias = 0;          // 0-1: moves the pan position to the right
};

// What the mod matrix adds to one element of one note this control block (all zero / one when no route applies).
struct MatrixMods {
    float pitchCents[6]{};      // per operator (index = position in e.ops; a sample element uses 0)
    float levelDb[6]{};         // per operator (a sample element: its level)
    float cutoff = 0;           // cutoff steps, both filters, continuous
    float resonance = 0;        // -1..1 of the resonance range
    float lfoRate = 1;          // main LFO speed factor
    float pmd = 0, amd = 0;     // added to the main LFO's pitch / amplitude depth (0-127 units)
};

// Everything that modulates one element of one note.
class ElementMod {
public:
    static constexpr int controlBlock = 32;     // control-rate update interval (samples)
    void start(const FmElement& e, int note, int velocity, double sr, uint32_t seed, const ModInputs& in, float randomCents,
               int filterNote = -1);   // the note the filters' key scaling follows (-1: the played note)
    void release();
    // Call every controlBlock samples. Fills pitch ratio per operator (index = position in e.ops) and AM gain.
    // extraCents: per-note pitch offset (portamento glide).
    void update(const FmElement& e, float pitchRatio[6], float amGain[6], const ModInputs& in, float extraCents,
                const MatrixMods* matrix = nullptr);
    float filter(float x);                      // runs the two filters on one sample
    static float egSteps(float level);   // cutoff steps for a filter envelope level
    bool filtersActive() const { return active[0] || active[1]; }
    float mainLfo() const { return lastLfo; }   // main LFO value (-1..1) at the last update, for LFO panning
    // mod matrix sources, as of the last update: sub LFO (-1..1), pitch EG and filter 1 EG (-1..1 of their level range)
    float subLfo() const { return lastSub; }
    float pitchEg() const { return peg.level() / 64.f; }
    float filterEg() const { return feg[0].level() / 64.f; }
private:
    Lfo main, sub;
    SegmentEg peg, feg[2];
    Svf svf[2];
    bool active[2]{}, highpass1 = false;
    double sr = 44100;
    int note = 60, velocity = 100;
    float lastLfo = 0, lastSub = 0;
    float keyScaleOff[2]{}, egDepth[2]{1.f, 1.f}, velShift = 0, pegScaleOct = 0, k = 1.414f, keyOnCutoff = 0, randCents = 0;
    float resRatio = 1.f, resGain = 1.f, gain[2]{1.f, 1.f};   // resonance: natural frequency ratio and level (measured, 0.27.8)
};

} // namespace evk
