// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the SY77's effect section: two modulation-type units (Mod 1, Mod 2) and two reverb-type units
// (Rev 1, Rev 2), connected in one of three ways (owner's manual, Voice common 10.1):
//   off    : group 1 -> Out 1, group 2 -> Out 2
//   mode 1 : group 1 -> Mod 1 -> Rev 1 -> Out 1;   group 2 -> Mod 2 -> Rev 2 -> Out 2
//   mode 2 : group 1 -> Mod 1 -> Rev 1 -> Rev 2 -> Out 1;   group 2 -> Mod 2 -> Out 2
//   mode 3 : group 1 -> Mod 1 (left) + group 1 -> Mod 2 (right) -> Rev 1 -> Rev 2 -> Out 1;   group 2 -> Out 2 (measured)
// Stereo mix 1/2 add the dry group 1/2 sound to Out 1/Out 2 (mix 2 isn't available in mode 3).
// Modulation effects and reverb types 35-40 are stereo in; reverb types 1-34 sum their input to mono.
// The parameter lists and ranges are the manual's; how raw values map to them, and the algorithms themselves,
// are Evenkeel's (GUESS) - the SY77's DSP code isn't documented.
#pragma once
#include "VoiceFileDisk.h"
#include <string>
#include <vector>

namespace evk {

// ---- what the bytes mean ----
int fxTypeCount(bool reverbUnit);                         // 5 (0-4) or 41 (0-40)
std::string fxTypeName(bool reverbUnit, int type);        // "St.Chorus", "Rev.Hall", ...
int fxParamCount(bool reverbUnit, int type);
std::string fxParamName(bool reverbUnit, int type, int index);    // "" when the type doesn't use it
std::string fxParamText(bool reverbUnit, int type, int index, int raw);   // in real units: "2.4 s", "120 ms", "Thru"
int fxParamMax(bool reverbUnit, int type, int index);     // largest sensible raw value

// ---- small DSP pieces ----
struct DelayLine {
    std::vector<float> buf;
    int w = 0, mask = 0;
    void init(int maxSamples);
    void clear();
    void push(float x) { buf[size_t(w)] = x; w = (w + 1) & mask; }
    float tap(float d) const;                  // d samples ago (fractional; d >= 1)
};
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass(double hz, double sr, double q = 0.707);
    void highpass(double hz, double sr, double q = 0.707);
    void peak(double hz, double sr, double db, double q = 0.9);
    void lowShelf(double hz, double sr, double db);
    void highShelf(double hz, double sr, double db);
    void thru() { b0 = 1; b1 = b2 = a1 = a2 = 0; }
    void clear() { z1 = z2 = 0; }
    float operator()(float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

// 8-line feedback delay network reverb with input diffusion.
class Reverb {
public:
    void prepare(double sr);
    void clear();
    // size 0.3-2 (room scale), seconds to decay 60 dB, damping cutoff Hz (0 = none), diffusion 0-1, predelay ms
    // outLpfHz: a gentle low-pass on what comes out (the effect's LPF setting; 0 = none), outside the decay loop
    void set(double size, double t60, double dampHz, double diffusion, double predelayMs, double outLpfHz = 0, double levelDb = 0);
    void process(float in, float& outL, float& outR);
private:
    double sr = 44100;
    DelayLine pre, lines[8], ap[4];
    int len[8]{}, apLen[4]{};
    float g[8]{}, lp[8]{}, damp = 0, diff = 0.6f;
    float hpA = 0, hpX = 0, hpY = 0, olp = 0, olL = 0, olR = 0, outGain = 0.6f;
    int preLen = 1;
};

class EffectRack {
public:
    void prepare(double sampleRate, int maxBlock);
    void set(const EffectSettings& s);          // call between blocks (same thread as process, or under a lock)
    const EffectSettings& settings() const { return cfg; }
    void reset();
    // groups: [0] group 1 L, [1] group 1 R, [2] group 2 L, [3] group 2 R (read only).
    // Writes Out 1 into out1L/out1R and Out 2 into out2L/out2R (overwrites).
    void process(const float* const* groups, float* out1L, float* out1R, float* out2L, float* out2R, int n);

    struct Unit {
        bool reverb = false;
        EffectUnit p;
        double sr = 44100;
        // state
        DelayLine dl[4];
        Biquad f[6];
        Reverb rv[2];
        double phase = 0;
        float fbL = 0, fbR = 0, smBal = 0, smLvl = 1;
        int pingSide = 0;
        std::vector<float> taps, tapGain, tapPan;
        void prepare(double s);
        void configure(const EffectUnit& u, bool force);
        void process(float* L, float* R, int n);
    private:
        void processMod(float& l, float& r);
        void processRev(float& l, float& r);
    };
private:
    EffectSettings cfg;
    Unit mod[2], rev[2];
    std::vector<float> a, b, c, d;
    double sr = 44100;
    bool configured = false;
};

} // namespace evk
