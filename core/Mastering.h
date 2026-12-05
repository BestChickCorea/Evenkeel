// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the master's tone and space (an Evenkeel addition): an EQ (a low cut, low and high shelves, two bells),
// saturation (tape or tube warmth) and a stereo tool (width, with the lows kept in the middle). Plain C++, no JUCE.
#pragma once
#include <array>

namespace evk {

struct EqBiquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1[2]{}, z2[2]{};                                    // per side
    float run(float x, int c) { const double y = b0 * x + z1[c]; z1[c] = b1 * x - a1 * y + z2[c]; z2[c] = b2 * x - a2 * y; return float(y); }
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
    double magnitudeDb(double freq, double sr) const;           // its response at freq
    // the RBJ cookbook's shapes
    void lowShelf(double sr, double f, double gainDb, double q = 0.707);
    void highShelf(double sr, double f, double gainDb, double q = 0.707);
    void bell(double sr, double f, double gainDb, double q);
    void highPass(double sr, double f, double q = 0.707);
    void lowPass(double sr, double f, double q = 0.707);
    void flat() { b0 = 1; b1 = b2 = a1 = a2 = 0; }
};

struct EqSettings {
    float lowCut = 0;                                           // Hz (0: off), 24 dB per octave
    float lowFreq = 100, lowGain = 0;                           // the low shelf
    float bell1Freq = 250, bell1Gain = 0, bell1Q = 1;
    float bell2Freq = 3000, bell2Gain = 0, bell2Q = 1;
    float highFreq = 10000, highGain = 0;                       // the high shelf
};

class MasterEq {
public:
    void prepare(double sampleRate) { sr = sampleRate; set(es, true); reset(); }
    void reset() { for (auto& b : band) b.reset(); }
    void set(const EqSettings& s, bool force = false);         // cheap when nothing changed
    void process(float* l, float* r, int n);
    double responseDb(double freq) const;                       // the whole EQ's response (for drawing its curve)
    static double responseDb(const EqSettings& s, double freq, double sr);
private:
    double sr = 48000;
    EqSettings es;
    std::array<EqBiquad, 6> band;                                 // low cut (two stages), low shelf, bell, bell, high shelf
    bool cut = false;
};

// Saturation: tape (soft, symmetric, the highs a touch rounder as it's pushed) or tube (asymmetric: even harmonics,
// warmer). Drive 0-1; the level is kept about where it was, so it's the colour that changes, not the loudness.
struct SatSettings { int type = 0; float drive = 0.3f, mix = 1; };     // type 0 tape, 1 tube
class Saturator {
public:
    void prepare(double sampleRate) { sr = sampleRate; lp[0] = lp[1] = 0; }
    void set(const SatSettings& s) { ss = s; }
    void process(float* l, float* r, int n);
private:
    double sr = 48000;
    SatSettings ss;
    float lp[2]{};
};

// Stereo: width (0 mono, 1 as it is, 2 twice as wide) on the side signal, and the side signal under bassMono Hz taken
// out, so the bass stays in the middle (where a club's subs and vinyl want it).
struct StereoSettings { float width = 1; float bassMono = 0; };        // bassMono: Hz, 0 off
class StereoTool {
public:
    void prepare(double sampleRate) { sr = sampleRate; set(st, true); lo.reset(); }
    void set(const StereoSettings& s, bool force = false);
    void process(float* l, float* r, int n);
private:
    double sr = 48000;
    StereoSettings st;
    EqBiquad lo, lo2;                                             // the side's high-pass (two stages)
};

} // namespace evk
