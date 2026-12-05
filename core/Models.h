// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the model engines: eight small synths that can stand in for an FM operator's sine or a sample element's
// wave. They come from Evenkeel FM1 (engine/evkp_models.c), with the same twelve settings, so a voice made on one sounds
// the same on the other. Here each can also take an input: what an operator's modulators send it.
//
//   Pluck      a plucked string (a delay line, a loss filter, a fractional-delay allpass)
//   Tonewheel  a tonewheel organ: nine drawbars of phase-locked wheels, foldback, leakage, key click, percussion;
//              or (settings[5] bit 4) pipes: flue ranks with their harmonics, a slower speech and a chiff
//   Modal      a struck body: ten resonant modes in one of eight families of ratios, and the strike's noise
//   Scanned    a ring of 32 masses set moving by a hammer, read as a wavetable at the note's pitch
//   Formant    a sung vowel: a glottal pulse through five formant resonators
//   Analog     two band-limited oscillators (saw, square, pulse, triangle, a stack of three saws), hard sync, a sub an
//              octave down, noise, pulse-width modulation and drift (Evenkeel FM1 0.9.0's)
//   Morph      a blend of two of 32 single cycles, swept over time and by an LFO (the cycles are Evenkeel's own, made
//              here from their harmonics: Evenkeel FM1's come from its ROM, so a Morph setting picks other waves here)
//   Drum       a synthesized drum: kick, snare, tom, closed and open hat, clap, rim, cowbell (Evenkeel FM1 0.9.0's)
//
// The input (an operator's modulation, in radians of phase, as a sine operator would take it):
//   Tonewheel, Scanned, Formant, Analog, Morph: it moves them in time, as phase modulation moves a sine (each wheel by
//              its own pitch)
//   Pluck, Modal: it drives them, as a bow or a hand would: the string or the body rings at what the modulator plays
//   Drum: it moves the pitched drums' tones in time (kick, tom, snare's body, rim); the hats, clap and cowbell take none
//
// Settings, x/255 a share (as Evenkeel FM1's panel shows them):
//   Pluck:     0 brightness, 1 damping, 2 pick point (100%: mid-string), 3-4 decay (ms, little-endian), 5 buzz,
//              6 buzz from
//   Tonewheel: 0-4 the nine drawbars 16' 5 1/3' 8' 4' 2 2/3' 2' 1 3/5' 1 1/3' 1', two a byte (0-8, the first in the low
//              four bits); 5 bits 0-1 percussion (1 second, 2 third), 2 fast decay, 3 soft, 4 pipes; 6 key click
//              (pipes: chiff), 7 leakage
//   Modal:     0 object, 1 hardness, 2 decay (50 ms steps), 3 high damping, 4 stretch (128 none), 5 strike point,
//              6 strike noise
//   Scanned:   0 start shape, 1 tension, 2 centring, 3 damping, 4 hammer width, 5 scan path, 6 motion
//   Formant:   0 vowel (a e i o u at 0 64 128 191 255), 1 voice, 2 breath, 3 width (128 as sung), 4 formant shift
//              (128 none), 5 brightness
//   Analog:    0 wave (saw, square, pulse, triangle, saw stack), 1 pulse width (stack: spread), 2 PWM depth, 3 PWM
//              rate, 4 oscillator 2 level, 5 its detune (to 50 cents), 6 its interval (unison, fifth, octave, octave
//              down, two octaves), 7 sync (oscillator 2 synced to 1, at 1 to 4 times its pitch), 8 sub, 9 noise,
//              10 drift
//   Morph:     0 wave A, 1 wave B (morphCycleName 0-31), 2 position (0 A, 255 B), 3 sweep (128 none: how far the
//              position travels, down or up), 4 sweep time (50 ms steps), 5 LFO depth, 6 LFO rate, 7 velocity (to B)
//   Drum:      0 drum (kick, snare, tom, closed hat, open hat, clap, rim, cowbell), 1 tune (128: the drum's own pitch,
//              an octave either way), 2 decay, 3 tone, 4 snap, 5 pitch sweep, 6 key follow, 7 noise
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace evk {

enum class ModelType { Off = 0, Pluck, Tonewheel, Modal, Scanned, Formant, Analog, Morph, Drum };
constexpr int kModelTypes = 8;                      // (Pluck .. Drum)
constexpr int kMorphCycles = 32;
const char* morphCycleName(int i);                  // the Morph model's single cycles: "Sine", "Saw" ...
// one cycle of Morph's wave i (0-31) at its fullest (256 harmonics), n points: for pictures
std::vector<float> morphCycleShape(int i, int n);
const char* modelName(int type);                    // 1..5: "Pluck" ...; 0 "Off"
const char* modelTitle(int type);                   // "Plucked string" ...

// One operator's or sample element's model: which (0 = none, the operator's sine or the element's wave) and its settings
struct ModelSlot {
    int type = 0;
    std::array<uint8_t, 12> set{};
    bool on() const { return type >= 1 && type <= kModelTypes; }
    bool operator==(const ModelSlot& o) const { return type == o.type && set == o.set; }
};
// A voice's models: for each element (1-4), its six operators (index 0 = OP1 .. 5 = OP6) and, for a sample element, the
// element itself (index 6). Kept with the voice's mod matrix (in sessions and the disk's .evkmod file): SY77 files can't
// hold them.
struct VoiceModels {
    static constexpr int kSample = 6;
    std::array<std::array<ModelSlot, 7>, 4> at{};
    bool any() const { for (auto& e : at) for (auto& s : e) if (s.on()) return true; return false; }
    bool operator==(const VoiceModels& o) const { return at == o.at; }
};

// The settings each model's panel shows: what byte (or bits of it), and how to read it
struct ModelParam {
    enum Kind { Share, List, Drawbar, Millis, Ms50, Centred, Vowel, Cycle };
    const char* name;
    int byte, shift, bits;                          // bits 0: the whole byte (0-255); else that many bits from `shift`
    Kind kind;
    int lo, hi;
    std::vector<const char*> items;                 // List: the choices (Cycle: Morph's single cycles, from morphCycleName)
    const char* help;
};
const std::vector<ModelParam>& modelParams(int type);
int modelParamGet(const ModelSlot& s, const ModelParam& p);          // its value, lo..hi
void modelParamSet(ModelSlot& s, const ModelParam& p, int value);
std::string modelParamText(const ModelSlot& s, const ModelParam& p); // "40 %", "1.20 s", "Marimba bar", "e/i" ...

// Ready-made settings for each model (Evenkeel's own)
struct ModelPreset { const char* name; int type; std::array<uint8_t, 12> set; const char* about; };
const std::vector<ModelPreset>& modelPresets();
ModelSlot modelDefault(int type);                   // the first preset of that model

// A playing model
class ModelVoice {
public:
    void start(const ModelSlot& s, float sampleRate, float hz, int velocity, uint32_t clock);
    void pitch(float hz);                           // a new pitch (bend, pitch EG, LFO), at the control rate
    float next(float in = 0.f);                     // one sample, about -1..1; in: the modulation (radians)
    bool silent() const;                            // (the plucked and struck ones) has it died away
    int type() const { return kind; }
    float hz() const { return f0; }
private:
    enum { KS = 256, MODES = 10, SCAN = 32, TBL = 256 };
    int kind = 0;
    std::array<uint8_t, 12> set{};
    int vel = 100;
    float sr = 44100.f, f0 = 440.f;
    uint32_t rng = 1;
    float rnd();
    // Pluck
    struct { float buf[KS]; float ap, apZ, lpZ, gain, damp, last, prev, frac, step, buzz, buzzFrom, quiet, drive, held;
             int w, n, div; } ks{};
    void ksTune(float hz); void ksStart(); float ksStep(float in); float ksNext(float in);
    // Tonewheel and pipes
    struct { float ph[9], inc[9], amp[9], h3[9], perc, percMul, percInc, percPh, click, clickMul, clickLp, speak, speakMul,
             chiffBp[2], chiffK, leak; int pipes, percHarm; } tw{};
    void twTune(float hz); void twStart(uint32_t clock); float twNext(float in);
    // Modal
    struct { float y1[MODES], y2[MODES], b1[MODES], b2[MODES], g[MODES], r[MODES], ratio[MODES], drive[MODES];
             float exc, excMul, bow, bowLp, quiet; } md{};
    void mdTune(float hz); void mdStart(); float mdNext(float in);
    // Scanned
    struct { float x[SCAN], v[SCAN], x0[SCAN], xp[SCAN]; float k, damp, center, phase, inc, norm, tick, tickStep; int stride; } sc{};
    void scTune(float hz); void scStart(); void scStepString(); float scNext(float in);
    // Formant
    struct { float z1[5], z2[5], b1[5], b2[5], g[5]; float phase, inc, open, breath, jitter, lp, gain; } fo{};
    void foTune(float hz); void foStart(); float foNext(float in);
    // Analog
    struct { float p1, p2, ps, ss[3], inc1, inc2, base, ratio2, pw, pwmDepth, pwmPh, pwmInc, lvl2, sync, sub, noise,
             drift, driftV, spread, gain; int tick, wave; } va{};
    void vaTune(float hz); void vaStart(); float vaNext(float in);
    // Morph
    struct { float phase, inc, base, sweepAmt, sweep, sweepInc, lfoDepth, lfoInc, lfoPh, pos, step; int a, b, level, ctrl; } mo{};
    void moTune(float hz); void moStart(); float moNext(float in);
    // Drum
    struct { float ph[6], inc[6], env, envMul, sw, swMul, f0, click, clickMul, noise, z1, z2, b1, b2, bg, hp, hpA, lp,
             clapT, gain; int kind, claps; } dr{};
    void drBand(float hz, float q); float drBandRun(float x);
    void drTune(float hz); void drStart(); float drNext(float in);
};

// The models as text, for the matrix's text form: "|M<element><slot>=type,s0,...,s11" each (see matrixToText)
std::string modelsToText(const VoiceModels& m);
void modelsFromSection(const std::string& section, VoiceModels& m);   // one "M..=..." section (without the '|')

} // namespace evk
