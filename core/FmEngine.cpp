// SPDX-License-Identifier: AGPL-3.0-or-later
#include "FmEngine.h"
#include "WaveTables.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace evk {

namespace {
// X-Factory lookup table: DX7 0-99 -> SY 0-63 (operator EG rate and level). We invert it.
const int kEgs[100] = {0,1,1,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,12,12,13,14,15,15,16,17,18,18,19,20,21,22,23,24,25,26,27,
    28,29,30,31,32,33,34,35,36,37,38,39,40,40,41,42,42,43,43,43,44,45,45,46,47,47,48,48,49,49,50,50,51,52,52,53,53,54,54,55,
    55,56,56,56,57,57,58,58,59,59,60,60,61,61,61,62,62,62,63,63};

struct Tables {
    float sy2dx[64];
    float dxlev[100];
    Tables() {
        for (int y = 0; y < 64; ++y) {
            float sum = 0; int n = 0;
            for (int x = 0; x < 100; ++x) if (kEgs[x] == y) { sum += x; ++n; }
            sy2dx[y] = n ? sum / n : (y ? sy2dx[y - 1] : 0.f);
        }
        const int first[20] = {0,5,9,13,17,20,23,25,27,29,31,33,35,37,39,41,42,43,45,46};  // X-Factory output-level table
        for (int i = 0; i < 100; ++i) dxlev[i] = i < 20 ? float(first[i]) : float(i + 28);
    }
};
const Tables& T() { static Tables t; return t; }
inline int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
// GUESS: the SY77 mixes up to 32 element voices (16 notes x 2 elements) into the effect DSP and DAC, so a single
// note sits well below full scale. -18 dB keeps an 8-note chord of a typical voice (and the disk songs) out of the
// output limiter. To be set against recordings of the hardware.
constexpr float kOutputHeadroom = 0.125f;
inline float db127ToAmp(float v) { return std::exp2((v - 127.f) / 8.f); }   // 0.75 dB per unit (DX7 scale)
// Drum-key levels (0-127): amplitude goes with the square of the level, 40 log10(L/127) dB, not the DX7's 0.75 dB a
// step. Measured in 0.27.8 on the card's drum kits (the same wave at different key levels: 40 -> -17..-21 dB,
// 50 -> -14..-16, 90 -> -4..-6 against 127).
inline float drumLevelToAmp(float v) { const float x = std::clamp(v, 0.f, 127.f) / 127.f; return x * x; }
// Element levels: 0.42 dB a step (measured in 0.27.8: the card's 19 voices with their elements at 117 play 4.1 dB under
// its full-level voices, the one at 108 9 dB under; at 0.75 dB a step they were 3.4 dB too quiet)
inline float levelToAmp(float v) { return std::pow(10.f, -0.42f * (127.f - std::clamp(v, 0.f, 127.f)) / 20.f); }
// Output level correction (COR): the SY77 sets it on the carriers by how many there are (on the disks: 2 carriers
// -> 1, 3 -> 3, 4 -> 4, 5 -> 5, 6 -> 6) and it lowers the operator's own output, feedback included: a full-feedback
// sawtooth needs level 115 with one carrier (algorithm 1) and 127 with six (algorithm 45) (Janen 5.2), so COR 6 is
// 12 level steps (9 dB) down. GUESS: 2 level steps (1.5 dB) per COR step in between.
// Measured on the hardware (0.27): the 8 steps of COR lower the output by these dB (about 2.3 dB a step).
// voices with four elements at work come out about 1.6 dB under what four summed elements give (measured 0.27.27
// on the presets: 20 such voices against the two-element ones; three-element organs show no drop)
float fourElementGain(const Voice& v) {
    int voiced = 0;
    for (const auto& e : v.elements) voiced += e.sw.level > 0;
    return voiced >= 4 ? 0.832f : 1.f;
}
inline float corGain(int cor) {
    static const float db[8] = {0.f, -2.98f, -6.0f, -8.3f, -9.8f, -12.1f, -14.3f, -15.8f};
    return std::pow(10.f, db[clampi(cor, 0, 7)] / 20.f);
}
// Output level 0-127: measured on the hardware (0.27) at 0.6 dB per step (the DX7's 0.75 made every level under
// 127 too quiet, and every modulator too weak, so FM voices came out duller than the original)
constexpr float kOutLevelDb = 0.6f;
// Velocity sensitivity: measured on the hardware (0.27) at +7, in dB against sensitivity 0, at velocities
// 1, 16, 32 ... 112, 127 (FM and sample elements alike); other settings scale it (+3 measured at 3/7 of it).
// Negative settings mirror it (soft notes loud).
float velocityDb(int sens, int vel) {
    if (sens == 0) return 0.f;
    static const float v[9] = {1, 16, 32, 48, 64, 80, 96, 112, 127};
    static const float d[9] = {-58.7f, -34.8f, -23.4f, -16.3f, -10.2f, -4.6f, -0.5f, 2.9f, 4.4f};
    // negative sensitivity: measured on the hardware (0.27.16) at -7, every velocity plays at the level velocity 127 has at
    // +7 (it doesn't turn the curve round)
    const float x = sens > 0 ? float(std::clamp(vel, 1, 127)) : 127.f;
    int i = 0;
    while (i < 7 && x > v[i + 1]) ++i;
    const float f = (x - v[i]) / (v[i + 1] - v[i]);
    return (d[i] + (d[i + 1] - d[i]) * f) * float(std::min(7, std::abs(sens))) / 7.f;
}
// Voice volume (0-127): the squared law of MIDI volume and of the multi parts' volume (100 = -4 dB, 64 = -12 dB).
// GUESS for the SY77's own curve. (0.14-0.16 used 0.75 dB per step here, which put voices with volume 55 54 dB down.)
constexpr float kAttackJump = 60.6f;   // msfa's attack jump target (1716 << 16), in 0.75 dB steps from silence
inline float voiceVolumeGain(int v) { const float x = float(std::clamp(v, 0, 127)) / 127.f; return x * x; }
}

float egLevel127(int L) {
    float d = T().sy2dx[clampi(L, 0, 63)];
    int i = int(d); float f = d - i;
    return T().dxlev[i] * (1 - f) + T().dxlev[std::min(i + 1, 99)] * f;
}

// An operator's output amplitude for a note: output level and level scaling at 0.6 dB a step, plus velocity
float operatorOutAmp(const Operator& o, int note, int vel) {
    const float out = std::clamp(o.tl + levelScaleOffset(o, note), 0.f, 127.f);
    if (out <= 0) return 0.f;
    return std::pow(10.f, ((out - 127.f) * kOutLevelDb + velocityDb(o.VSON, vel)) / 20.f);
}

float egSpeed(int r, float rsd) {
    // Measured on the hardware (0.27): decay and release run at 0.276 dB/s at rate 0, doubling every 4 rate steps
    // (2.2 dB/s at 12, 53 at 30, 1100 at 48), rate scaling adding steps; in the EG's 0.75 dB units per second.
    const float q = std::clamp(float(clampi(r, 0, 63)) + rsd, 0.f, 70.f);
    return float(0.2763 * std::exp2(q / 4.0) / 0.75);
}


float levelScaleOffset(const Operator& o, int n) {
    if (n <= o.bp[0]) return float(o.egos[0]);
    if (n >= o.bp[3]) return float(o.egos[3]);
    for (int i = 0; i < 3; ++i)
        if (o.bp[i] <= n && n <= o.bp[i + 1])
            return o.egos[i] + float(o.egos[i + 1] - o.egos[i]) * (n - o.bp[i]) / std::max(1, o.bp[i + 1] - o.bp[i]);  // straight in dB (measured, 0.27.16)
    return 0.f;
}

double operatorFrequency(const Operator& o, double keyHz) {
    double f;
    if (o.fpm) {
        static const double base[5] = {0, 1, 10, 100, 1000};
        f = base[clampi(o.fpc, 0, 4)] * std::pow(10.0, o.fpf / 100.0);
    } else {
        f = keyHz * (o.fpc == 0 ? 0.5 : double(o.fpc)) * (1.0 + o.fpf / 100.0);
    }
    return f * std::exp2(o.fpd * 1.171875 / 1200.0);
}

const char* inputSourceName(int c) {
    static const char* n[] = {"off", "thru", "WM", "Reg 1", "Reg 2", "Reg 3", "FB 1", "FB 2", "FB 3", "Accum", "Noise"};
    return (c >= 0 && c <= 10) ? n[c] : "?";
}

Routing analyseRouting(const FmElement& e) {
    Routing r;
    int regOwner[4] = {0, 0, 0, 0};
    for (auto& o : e.ops) if (o.dst) regOwner[o.dst] = o.op;
    std::set<int> acc;
    for (int i = 0; i < 6; ++i) {
        const Operator& o = e.ops[i];
        const int k = o.op;
        const int codes[2] = {o.src0, o.src1}, lv[2] = {o.shift0, o.shift1};
        for (int s = 0; s < 2; ++s) {
            const int c = codes[s];
            if (!c || !lv[s]) continue;
            Edge ed; ed.to = k; ed.code = c; ed.level = lv[s]; ed.slot = s;
            if (c == 1) { if (k < 6) { ed.from = k + 1; ed.kind = Edge::Thru; r.edges.push_back(ed); } }
            else if (c >= 3 && c <= 5) { if (regOwner[c - 2]) { ed.from = regOwner[c - 2]; ed.kind = Edge::Register; r.edges.push_back(ed); } }
            else if (c >= 6 && c <= 8) { if (regOwner[c - 5]) { ed.from = regOwner[c - 5]; ed.kind = Edge::Feedback; r.edges.push_back(ed); } }
            else if (c == 9) { for (int f : acc) { ed.from = f; ed.kind = Edge::Accumulator; r.edges.push_back(ed); } }
            else if (c == 2) { ed.kind = Edge::Wm; r.edges.push_back(ed); }
            else if (c == 10) { ed.kind = Edge::Noise; r.edges.push_back(ed); }
        }
        if (o.oac0 == 1 && o.oac1 == 0) acc = {k};
        else if (o.oac0 == 1 && o.oac1 == 1) acc.insert(k);
        else if (o.oac0 == 0 && o.oac1 == 0) acc.clear();
    }
    r.carriers.assign(acc.rbegin(), acc.rend());
    return r;
}

// ---------------------------------------------------------------- synth
void FmSynth::setSampleRate(double s) {
    sr = s > 0 ? s : 44100.0;
    for (auto& n : notes) n.elems.reserve(4);   // no allocation (and no pointer moves) on the audio thread later
    scratch.assign(size_t(16 * 8192), 0.f);   // render()'s buses: no allocation on the audio thread for blocks up to 8192
}
void FmSynth::setVoice(const Voice* v) { voice = v; allNotesOff(); updateInputs(); }

// ---- controllers (Voice common job 12): the voice decides what each wheel/pedal/CC does ----
float FmSynth::controllerValue(int assign) const {
    if (assign == VoiceControllers::aftertouch) return pressure;
    if (assign <= 0 || assign > 120) return 0.f;     // CC 0 is bank select on modern gear: never routed
    return cc[assign];
}

void FmSynth::updateInputs() {
    in = ModInputs{};
    volume = 1.f;
    if (!voice) return;
    const VoiceControllers& c = voice->controllers;
    in.bendCents = bend * c.bendRange * 100.f + pressure * c.aftertouchBend * 100.f;
    in.pmdAdd = controllerValue(c.pitchModAssign) * c.pitchModDepth;
    in.amdAdd = controllerValue(c.ampModAssign) * c.ampModDepth;
    in.fmdAdd = controllerValue(c.filterModAssign) * c.filterModDepth;
    in.cutoffAdd = controllerValue(c.cutoffAssign) * c.cutoffDepth / 127.f * 64.f;          // GUESS: up to +64 cutoff steps
    in.egBias = controllerValue(c.egBiasAssign) * c.egBiasDepth / 127.f;
    in.panLfo = controllerValue(c.panLfoAssign) * c.panLfoDepth / 127.f;
    in.panBias = controllerValue(c.panBiasAssign) * c.panBiasDepth / 127.f;
    // volume controller: until it has been moved it counts as fully up, so voices aren't silent by default
    if (c.volumeAssign >= 1 && c.volumeAssign <= 120 && ccSeen[c.volumeAssign]) {
        const float low = c.volumeLowLimit / 127.f;
        const float v = low + (1.f - low) * cc[c.volumeAssign];
        volume = v * v;
    }
    if (useChannelVolume) volume *= channelVolume;
}

void FmSynth::controller(int number, int value) {
    if (number < 0 || number > 127) return;
    cc[number] = std::clamp(value, 0, 127) / 127.f;
    ccSeen[number] = true;
    if (number == 7) channelVolume = (value / 127.f) * (value / 127.f);
    if (number == 65) portamentoOn = value >= 64;
    if (number == 64) setSustain(value >= 64);
    else if (number == 120 || number == 123) allNotesOff();
    else if (number == 121) resetControllers();
    updateInputs();
}

void FmSynth::pitchBend(int v) { bend = std::clamp((v - 8192) / 8192.f, -1.f, 1.f); updateInputs(); }
void FmSynth::channelPressure(int v) { pressure = std::clamp(v, 0, 127) / 127.f; updateInputs(); }

void FmSynth::resetControllers() {
    for (int i = 0; i < 128; ++i) { cc[i] = 0; ccSeen[i] = false; }
    pressure = 0; bend = 0; channelVolume = 1; portamentoOn = true;
    updateInputs();
}

namespace {
// element detune -7..+7: measured on the hardware, 7 cents at +3 and 19 at +7 (0.27), and 1 cent at 1 (0.27.26, two
// elements at +1 and -1 beat once in 2 s at A3): 3 cents a step after the first, which is 1
inline float elementDetuneCents(int n) { const int a = std::abs(n); return a == 0 ? 0.f : float((n > 0 ? 1 : -1) * (3 * a - 2)); }
// sample element / drum key fine tune -64..+63: measured (0.27) at 1.17 cents a step, the operators' detune unit
constexpr float kSampleFineCents = 1.171875f;

// A sample element runs on the FM element machinery: operator slot 0 carries its amplitude EG, level scaling,
// velocity and modulation sensitivities; the element-wide LFO, pitch EG and filters are the WM element's own.
Operator ampEgOperator(const WmElement& a) {
    Operator o;
    o.op = 6;
    const bool holdMode = a.egMode == 1;
    // attack mode: 0 -> max at R1, R2 -> L2, R3 -> L3, R4 -> 0 (R4 = 0 sustains at L3); release RR -> 0
    // hold mode: starts at max for the hold time (stored in R1's byte: 0 = longest, as the operator hold), then R2...
    o.L0 = holdMode ? 63 : 0;
    o.HT = holdMode ? a.R[0] : 63;
    o.R[0] = holdMode ? 63 : a.R[0]; o.R[1] = a.R[1]; o.R[2] = a.R[2]; o.R[3] = a.R[3];
    o.L[0] = 63; o.L[1] = a.L2; o.L[2] = a.L3; o.L[3] = 0;
    o.RR[0] = o.RR[1] = a.RR; o.RL[0] = o.RL[1] = 0;
    o.SLP = 3;
    o.RS = a.rateScale; o.VSON = a.velSens; o.rvsw = a.rateVel;
    o.FAMS = a.ams > 0 ? a.ams : 0;          // negative AMS: EG bias only, inverted (handled in the render)
    o.fmlpms = a.pms; o.pes = 1;
    o.tl = 127;
    o.wmEg = true;
    for (int i = 0; i < 4; ++i) { o.bp[i] = a.bp[i]; o.egos[i] = a.os[i]; }
    return o;
}

FmElement wmShadow(const WmElement& a) {
    FmElement e;
    for (int i = 0; i < 6; ++i) { e.ops[i] = Operator{}; e.ops[i].op = 6 - i; e.ops[i].tl = 0; }
    e.ops[0] = ampEgOperator(a);
    for (int i = 0; i < 3; ++i) e.pegR[i] = a.pegR[i];
    e.pegRR = a.pegRR;
    for (int i = 0; i < 4; ++i) e.pegL[i] = a.pegL[i];
    e.pegRL = a.pegRL;
    e.pegRange = std::max(a.pegRange, 1);    // measured (0.27.16): at +63 ranges 0 and 1 both go +1 octave, 2 a half, 3 a quarter
    e.pegRateScale = a.pegRateScale; e.pegVelSw = a.pegVelSw;
    e.lfoSpeed = a.lfoSpeed; e.lfoDelay = a.lfoDelay; e.lfoPmd = a.lfoPmd; e.lfoAmd = a.lfoAmd; e.lfoFmd = a.lfoFmd;
    e.lfoWave = a.lfoWave; e.lfoPhase = a.lfoPhase;
    e.subPmd = 0;
    e.filter[0] = a.filter[0]; e.filter[1] = a.filter[1];
    e.resonance = a.resonance; e.filterVelSens = a.filterVelSens; e.filterLfoSens = a.filterLfoSens;
    return e;
}

FmElement drumShadow() {                    // a drum key: the wave plays at full level until it ends
    WmElement a;
    a.egMode = 0; a.R[0] = 63; a.R[1] = 63; a.R[2] = 63; a.R[3] = 0; a.L2 = 63; a.L3 = 63; a.RR = 63;
    a.velSens = 3;                           // GUESS: drum keys have no velocity setting; moderate sensitivity
    a.pms = 0;
    for (auto& f : a.filter) f.mode = FilterParams::Thru;
    a.pegRange = 0;
    return wmShadow(a);
}
}

void FmSynth::setStage(OpState& s, int st) const {
    s.stage = st;
    int r;
    if (st < 4) { s.target = s.kl[st]; r = s.o->R[st]; }
    else if (st == 5) { s.target = s.rl[0]; r = s.o->RR[0]; }
    else if (st == 6) { s.target = s.rl[1]; r = s.o->RR[1]; }
    else return;
    // Measured on the hardware (0.27): a sample element's EG decays and releases twice as fast as an operator's at the
    // same rate (4 steps) and attacks 1.64x as fast; attacks rise at 0.79 of the decay speed through the DX7 curve
    const bool wm = s.o->wmEg;
    const float sp = egSpeed(r, s.rsd + (st == 0 ? s.rvd : 0.f) + (wm ? 4.f : 0.f));
    s.up = float(sp * (wm ? 0.79 * 1.64 / 2.0 : 0.79) / sr);   // rising segments (the DX7 attack curve in stepEg)
    s.dn = float(sp / sr);
}

void FmSynth::nextStage(OpState& s) const {
    const int st = s.stage;
    if (st < 3) setStage(s, st + 1);
    else if (st == 3) { if (s.o->SLP < 3) setStage(s, s.o->SLP); else s.stage = 4; }   // S1-S3 loop, S4 holds
    else if (st == 5) setStage(s, 6);
    else if (st == 6) s.stage = 7;
}

void FmSynth::initOp(OpState& s, const Operator& o, int note, int vel, double keyHz, int scaleNote) {
    // key scaling (level and rate) follows the note the element plays, after its note shift: measured 0.27.28 (an
    // element shifted down two octaves with its filter scaled away from low notes was 12 dB quiet and far too bright;
    // across both presets brightness errors fell from 2.6 and 2.1 to 1.9 and 1.8 semitones)
    if (scaleNote < 0) scaleNote = note;
    const int lvNote = scaleNote, rsNote = scaleNote;
    s.o = &o;
    s.rsd = o.RS * std::min(31, std::max(0, rsNote / 3 - 7)) / 8.f;                         // DX7-style rate scaling
    s.outAmp = operatorOutAmp(o, lvNote, vel);
    s.baseInc = s.inc = operatorFrequency(o, keyHz) / sr;
    s.am = 1;
    // phase sync on: start at the initial phase (0-127 = one cycle); off: the oscillator runs free (random start)
    if (o.koe) s.phase = o.phase / 128.0;
    else { rng = rng * 1664525u + 1013904223u; s.phase = double(rng >> 8) / 16777216.0; }
    s.lv = egLevel127(o.L0);                                   // the EG starts from level 0 (L0), not silence
    // hold: stored 63..0 = 0..63. Measured on the hardware (0.27): 99 ms at 32, doubling every 4 steps (7 ms at 16,
    // 1.6 s at 48)
    const int h = 63 - clampi(o.HT, 0, 63);
    s.hold = h > 0 ? int(0.099 * std::exp2((h - 32) / 4.0) * sr) : 0;
    // rate velocity: velocity changes the attack rate (R1). Measured on the hardware (0.27.16, attack 30, sensitivity
    // +-7): velocity 127 attacks the same either way, about 2.4 rate steps slower than with rate velocity off; below
    // 127 positive sensitivity slows the attack (up to 16 steps at velocity 1) and negative speeds it up (19.5 steps), on
    // a curve ((127 - velocity) / 126)^1.4. Sensitivity 0 changes nothing (0.27.8).
    if (o.rvsw && o.VSON != 0) {
        const float sv = float(clampi(o.VSON, -7, 7)) / 7.f;
        s.rvd = -sv * (sv > 0 ? 16.f : 19.5f) * std::pow(float(127 - clampi(vel, 1, 127)) / 126.f, 1.4f) - 2.4f * std::abs(sv);
    } else s.rvd = 0.f;
    for (int i = 0; i < 4; ++i) s.kl[i] = egLevel127(o.L[i]);
    for (int i = 0; i < 2; ++i) s.rl[i] = egLevel127(o.RL[i]);
    s.g0 = o.shift0 ? std::exp2(float(o.shift0 - 7)) : 0.f;    // GUESS: 6 dB per input-level step
    s.g1 = o.shift1 ? std::exp2(float(o.shift1 - 7)) : 0.f;
    s.wave = kWaves[clampi(o.pwave, 0, kNumWaves - 1)];
    s.cor = corGain(o.cor);
    setStage(s, 0);
}

void FmSynth::noteOn(int note, int vel) {
    struct ClearLocks { NoteLocks& l; ~ClearLocks() { l = NoteLocks{}; } } clearLocks{pendingLocks};   // they're for this note only
    if (!voice) return;
    if (voice->isDrumSet) { drumNoteOn(note, vel); return; }
    const VoiceControllers& vc = voice->controllers;
    // portamento: poly voices always glide from the last note ("follow"); mono voices glide always (full time)
    // or only when playing legato (fingered). Mono voices cut the previous note (manual, Voice common 9).
    bool legato = false;
    for (auto& n : notes) if (n.active && !n.released) legato = true;
    if (voice->isMono())
        for (auto& n : notes) if (n.active) { n.active = false; n.elems.clear(); }
    const bool glide = portamentoOn && vc.portamentoTime > 0 && lastPitch >= 0 &&
                       (!voice->isMono() || vc.portamentoMode == 1 || legato);
    const float glideCents = glide ? float(lastPitch - note) * 100.f : 0.f;
    // GUESS: glide time constant 4 ms .. ~2.2 s across 1-127
    const double glideSec = 0.0157 * std::exp2(vc.portamentoTime / 16.0);   // measured (0.27): 0.13 s at 16, 0.5 at 48, 2 at 80
    const float glideDecay = float(std::exp(-ElementMod::controlBlock / (glideSec * sr)));
    lastPitch = note;
    // pick a free slot, else the oldest
    Note* slot = nullptr;
    for (auto& n : notes) if (!n.active) { slot = &n; break; }
    if (!slot) { slot = &notes[0]; for (auto& n : notes) if (n.started < slot->started) slot = &n; }
    slot->elems.clear();
    slot->elems.reserve(4);                     // keeps OpState pointers into es.data valid
    const float fourGain = fourElementGain(*voice);
    for (size_t ei = 0; ei < voice->elements.size(); ++ei) {
        const Element& e = voice->elements[ei];
        if (note < e.sw.noteLo || note > e.sw.noteHi || vel < e.sw.velLo || vel > e.sw.velHi) continue;
        const bool isWm = e.type == Element::Type::WM;
        const bool fromFm = isWm && e.wm.source == WmElement::Fm;   // "waveform = FM": plays the FM element (XM)
        // a model engine for this element's operators or its wave (an Evenkeel addition: not in "Original only")
        const auto* models = !matrixOff && ei < 4 ? &voice->matrix.models.at[ei] : nullptr;
        const bool wmModel = isWm && !fromFm && models && (*models)[size_t(VoiceModels::kSample)].on();
        if (isWm && !fromFm && !bank && !wmModel) continue;
        slot->elems.emplace_back();
        ElemState& es = slot->elems.back();
        es.locks = pendingLocks;
        es.wm = isWm;
        es.data = isWm ? wmShadow(e.wm) : e.fm;
        const double keyPitch = e.sw.microTuning ? double(voice->micro[std::clamp(note, 0, 127)]) : double(note);   // micro tuning
        const double keyHz = 440.0 * std::exp2((keyPitch + e.sw.noteShift - 69 + (elementDetuneCents(e.sw.detune) + partCents) / 100.0) / 12.0);
        for (int i = 0; i < 6; ++i) initOp(es.ops[i], es.data.ops[i], note, vel, keyHz, std::clamp(note + e.sw.noteShift, 0, 127));
        es.ncar = 1.f;                     // carrier summing is the operators' own output level correction (OpState::cor)
        es.level = levelToAmp(float(e.sw.level)) * voiceVolumeGain(voice->volume) * fourGain;   // element level x voice volume
        es.fromFm = fromFm;
        if (isWm && !fromFm && !wmModel) setupSample(es, &e, nullptr, note, true);
        es.modelOn = 0;
        if (models) {
            const uint32_t clock = uint32_t(counter * 7919u + uint64_t(note) * 131u + ei);
            if (wmModel) {
                const double keyPitch = e.sw.microTuning ? double(voice->micro[std::clamp(note, 0, 127)]) : double(note);
                const double pitch = e.wm.fixedPitch ? e.wm.fixedNote : keyPitch + e.sw.noteShift;
                const double cents = e.wm.fine * kSampleFineCents + elementDetuneCents(e.sw.detune) + partCents;
                es.modelHz = 440.0 * std::exp2((pitch - 69) / 12.0 + cents / 1200.0);
                es.model[VoiceModels::kSample].start((*models)[size_t(VoiceModels::kSample)], float(sr), float(es.modelHz), vel, clock);
                es.modelOn |= 1u << VoiceModels::kSample;
            } else if (!isWm)
                for (int i = 0; i < 6; ++i) {
                    const ModelSlot& ms = (*models)[size_t(std::clamp(es.data.ops[i].op, 1, 6) - 1)];
                    if (!ms.on()) continue;
                    es.model[i].start(ms, float(sr), float(es.ops[i].baseInc * sr), vel, clock + uint32_t(i) * 977u);
                    es.modelOn |= 1u << i;
                }
        }
        rng = rng * 1664525u + 1013904223u;
        const float rnd = (float(rng >> 8) / 8388608.f - 1.f) * vc.randomPitch * 5.3f;           // measured (0.27): notes spread 48 cents at 7
        es.mod.start(es.data, note, vel, sr, uint32_t(counter + 1) * 2654435761u, in, rnd,
                     std::clamp(note + e.sw.noteShift, 0, 127));
        rng = rng * 1664525u + 1013904223u;
        es.mxRandom = float(rng >> 8) / 8388608.f - 1.f;   // the mod matrix's "random per note" source
        es.mxSmInit = false;
        es.mxStart = beat;
        es.ctrl = 0;
        es.portaCents = glideCents;
        es.elementIndex = int(ei); es.note = note; es.velocity = vel; es.keyHz = keyHz;
        // the synth starts each element of a note a little later than the one before: measured (0.27.26, two identical
        // elements sum 1.5 dB over one, a comb with its notches where a 1.365 ms delay puts them, the same for sample and
        // FM elements); the beats of detuned pairs show the order: sample elements in order, FM elements the other way
        // round (GUESS for voices with both)
        es.startDelay = int((isWm ? int(ei) : int(voice->elements.size() - 1 - ei)) * 0.001365 * sr);
        es.portaDecay = glideDecay;
        // dynamic pan: EG in pan units (-32..+31) on its own measured rate curve, plus a source
        es.pan = e.pan;
        const PanMemory& pm = es.pan;
        int pl[5], pr[4];
        for (int i = 0; i < 5; ++i) pl[i] = pm.L[i];
        for (int i = 0; i < 4; ++i) pr[i] = pm.R[i];
        es.panEg.setPanLaw(true);
        es.panEg.setLoop(pm.loop < 3 ? pm.loop : -1);
        es.panEg.start(pl, 5, pr, pm.RR, pm.RL, 2, 0.f, sr);
        const int panHoldSteps = 63 - std::clamp(pm.hold, 0, 63);                       // same curve as the operator hold
        es.panHold = panHoldSteps > 0 ? int(0.003 * std::exp2(panHoldSteps / 6.3) * sr / ElementMod::controlBlock) : 0;
        const float depth = pm.depth / 127.f;
        es.panSrc = pm.source == 0 ? ((vel - 1) / 63.f - 1.f) * depth                    // soft left, hard right
                  : pm.source == 1 ? std::clamp((note - 66) / 32.f, -1.f, 1.f) * depth   // measured (0.27.16): centred on F#3, full width 32 notes away
                  : 0.f;
        es.toG1 = groupOverride >= 0 ? (groupOverride & 1) != 0 : e.sw.out1;
        es.toG2 = groupOverride >= 0 ? (groupOverride & 2) != 0 : e.sw.out2;
        float l, r; panTargets(es, l, r);
        es.gL = l; es.gR = r; es.dL = es.dR = 0;
    }
    if (slot->elems.empty()) { slot->active = false; return; }
    slot->active = true; slot->released = false; slot->sustained = false;
    slot->drum = false; slot->alternate = false;
    slot->note = note; slot->started = ++counter;
    lastNote = int(slot - notes.data());
}

void FmSynth::voiceDataChanged() {
    updateInputs();
    if (!voice) return;
    for (auto& nt : notes) {
        if (!nt.active) continue;
        for (auto& es : nt.elems) {
            if (es.elementIndex < 0 || es.elementIndex >= int(voice->elements.size())) continue;    // drum keys: nothing to follow
            const Element& e = voice->elements[size_t(es.elementIndex)];
            if (es.wm) {
                if (e.type != Element::Type::WM) continue;
                es.data = wmShadow(e.wm);           // copy assignment: the EG operator pointer stays valid
                OpState& st = es.ops[0];
                const Operator& o = es.data.ops[0];
                st.outAmp = operatorOutAmp(o, std::clamp(es.note + e.sw.noteShift, 0, 127), es.velocity);
                for (int k = 0; k < 4; ++k) st.kl[k] = egLevel127(o.L[k]);
                for (int k = 0; k < 2; ++k) st.rl[k] = egLevel127(o.RL[k]);
                es.level = levelToAmp(float(e.sw.level)) * voiceVolumeGain(voice->volume) * fourElementGain(*voice);
                es.fromFm = e.wm.source == WmElement::Fm;
                if (!es.fromFm) setupSample(es, &e, nullptr, es.note, false);
                es.ctrl = 0;
                continue;
            }
            if (e.type != Element::Type::FM) continue;
            es.data = e.fm;                          // copy assignment: operator pointers into es.data stay valid
            es.level = levelToAmp(float(e.sw.level)) * voiceVolumeGain(voice->volume) * fourElementGain(*voice);
            for (int i = 0; i < 6; ++i) {
                OpState& st = es.ops[i];
                const Operator& o = es.data.ops[i];
                st.outAmp = operatorOutAmp(o, std::clamp(es.note + e.sw.noteShift, 0, 127), es.velocity);
                st.cor = corGain(o.cor);
                st.baseInc = operatorFrequency(o, es.keyHz) / sr;
                st.wave = kWaves[clampi(o.pwave, 0, kNumWaves - 1)];
                st.g0 = o.shift0 ? std::exp2(float(o.shift0 - 7)) : 0.f;
                st.g1 = o.shift1 ? std::exp2(float(o.shift1 - 7)) : 0.f;
                for (int k = 0; k < 4; ++k) st.kl[k] = egLevel127(o.L[k]);
                for (int k = 0; k < 2; ++k) st.rl[k] = egLevel127(o.RL[k]);
            }
            es.ncar = 1.f;
            es.ctrl = 0;                               // re-run the control-rate update now
        }
    }
}

void FmSynth::release(Note& n) {
    n.released = true; n.sustained = false;
    for (auto& e : n.elems) { for (auto& s : e.ops) setStage(s, 5); e.mod.release(); e.panEg.release(); e.panHold = 0; }
}

void FmSynth::noteOff(int note) {
    for (auto& n : notes)
        if (n.active && !n.released && !n.drum && n.note == note) { if (sustain) n.sustained = true; else release(n); }
}

void FmSynth::setSustain(bool down) {
    sustain = down;
    if (!down) for (auto& n : notes) if (n.active && n.sustained) release(n);
}

void FmSynth::allNotesOff() { for (auto& n : notes) { n.active = false; n.elems.clear(); } lastNote = -1; }

// The mod matrix (beyond the SY77): each active route's source, scaled by its amount, moves its destination for this
// element of this note. Sources are as of the last control block.
void FmSynth::setClock(double bpm, double beatNow) {
    beatsPerSecond = std::clamp(bpm, 10.0, 999.0) / 60.0;
    if (beatNow >= 0) beat = beatNow;
}

namespace {
float shapeAt(int shape, double phase, int64_t cycle) {   // phase 0..1 -> -1..1
    const float p = float(phase);
    switch (shape) {
        case SyncLfo::Triangle: return p < 0.5f ? 4.f * p - 1.f : 3.f - 4.f * p;
        case SyncLfo::SawUp: return 2.f * p - 1.f;
        case SyncLfo::SawDown: return 1.f - 2.f * p;
        case SyncLfo::Square: return p < 0.5f ? 1.f : -1.f;
        case SyncLfo::SampleHold: {
            uint32_t h = uint32_t(cycle) * 2654435761u + 0x9e3779b9u;   // the same value for every note in the cycle
            h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
            return float(h >> 8) / 8388608.f - 1.f;
        }
        default: return std::sin(6.2831853f * p);
    }
}
float curveOf(int curve, float v) {
    const float sgn = v < 0 ? -1.f : 1.f, x = std::min(1.f, std::fabs(v));
    float y = x;
    switch (curve) {
        case ModSlot::Exponential: y = x * x * x; break;
        case ModSlot::Logarithmic: y = 1.f - (1.f - x) * (1.f - x) * (1.f - x); break;
        case ModSlot::SCurve: y = x * x * (3.f - 2.f * x); break;
        case ModSlot::Stepped: y = std::floor(x * 8.f + 1e-4f) / 8.f; break;
        default: break;
    }
    return sgn * y;
}
}

float FmSynth::syncLfoValue(int which, const ElemState& e, double beatNow) const {
    const SyncLfo& l = voice->matrix.lfo[size_t(which)];
    const double len = syncDivisionBeats(l.division);
    const double t = (l.retrigger ? beatNow - e.mxStart : beatNow) / len;
    const double c = std::floor(t);
    return shapeAt(l.shape, t - c, int64_t(c) + (l.retrigger ? int64_t(e.note) * 7919 : 0) + which * 104729);
}

float FmSynth::moverValue(const ModMatrix& m, int which, double beatNow) {
    if (which == 0 || which == 1) {
        const SyncLfo& l = m.lfo[size_t(which)];
        const double t = beatNow / syncDivisionBeats(l.division), c = std::floor(t);
        return shapeAt(l.shape, t - c, int64_t(c) + which * 104729);
    }
    if (which == 2 || which == 3) {
        const StepLane& l = m.lane[size_t(which - 2)];
        const int len = std::clamp(l.length, 1, StepLane::kSteps);
        const double t = beatNow / syncDivisionBeats(l.division), c = std::floor(t);
        const int i = int(((int64_t(c) % len) + len) % len);
        float v = l.step[size_t(i)] / 100.f;
        if (l.glide) v += (l.step[size_t((i + 1) % len)] / 100.f - v) * float(t - c);
        return v;
    }
    return 0.f;
}

float FmSynth::clockSource(int which) const {
    switch (which) {
        case 0: case 1: {
            if (!voice) return 0.f;
            const SyncLfo& l = voice->matrix.lfo[size_t(which)];
            const double t = beat / syncDivisionBeats(l.division), c = std::floor(t);
            return shapeAt(l.shape, t - c, int64_t(c) + which * 104729);
        }
        case 2: case 3: return voice ? laneValue(which - 2, beat) : 0.f;
        case 4: return cc[1];
        case 5: return pressure;
        default: return 0.f;
    }
}

float FmSynth::laneValue(int which, double beatNow) const {
    const StepLane& l = voice->matrix.lane[size_t(which)];
    const int len = std::clamp(l.length, 1, StepLane::kSteps);
    const double t = beatNow / syncDivisionBeats(l.division);
    const double c = std::floor(t);
    const int i = int(((int64_t(c) % len) + len) % len);
    float v = l.step[size_t(i)] / 100.f;
    if (l.glide) v += (l.step[size_t((i + 1) % len)] / 100.f - v) * float(t - c);
    return v;
}

void FmSynth::matrixFor(ElemState& e, MatrixMods& m, int sampleOffset) {
    e.mxLevel = 1; e.mxPan = 0; e.mxFb = 1;
    for (auto& v : e.mxSend) v = 0;
    const bool locked = anyLocks(e.locks);
    if (matrixOff || !voice || (!voice->matrix.any() && !locked)) return;
    const double beatNow = beat + sampleOffset / sr * beatsPerSecond;
    const float dt = float(ElementMod::controlBlock / sr);
    float levelDb = 0, fb = 0;
    auto applyDest = [&](int dest, int op, float a) {
        switch (dest) {
            case ModSlot::Pitch:
                for (int i = 0; i < 6; ++i) if (e.wm || op == 0 || 6 - i == op) m.pitchCents[i] += a * 1200.f;
                break;
            case ModSlot::OpLevel:
                if (e.wm) levelDb += a * 24.f;
                else for (int i = 0; i < 6; ++i) if (op == 0 || 6 - i == op) m.levelDb[i] += a * 24.f;
                break;
            case ModSlot::Cutoff: m.cutoff += a * 64.f; break;
            case ModSlot::Resonance: m.resonance += a; break;
            case ModSlot::ElementLevel: levelDb += a * 24.f; break;
            case ModSlot::Pan: e.mxPan += a; break;
            case ModSlot::LfoSpeed: m.lfoRate *= std::exp2(2.f * a); break;
            case ModSlot::VibratoDepth: m.pmd += a * 127.f; break;
            case ModSlot::TremoloDepth: m.amd += a * 127.f; break;
            case ModSlot::Feedback: fb += a; break;
            case ModSlot::Send1: case ModSlot::Send2: case ModSlot::Send3: case ModSlot::Send4: case ModSlot::Send5: case ModSlot::Send6:
                e.mxSend[dest - ModSlot::Send1] += a; break;
            default: break;
        }
    };
    for (size_t si = 0; si < voice->matrix.slot.size(); ++si) {
        const auto& s = voice->matrix.slot[si];
        if (!s.active()) continue;
        if (s.element != 0 && s.element != e.elementIndex + 1) continue;
        float v = 0;
        switch (s.source) {
            case ModSlot::MainLfo: v = e.mod.mainLfo(); break;
            case ModSlot::SubLfo: v = e.mod.subLfo(); break;
            case ModSlot::PitchEg: v = e.mod.pitchEg(); break;
            case ModSlot::FilterEg: v = e.mod.filterEg(); break;
            case ModSlot::Velocity: v = e.velocity / 127.f; break;
            case ModSlot::Key: v = std::clamp((e.note - 60) / 36.f, -1.f, 1.f); break;
            case ModSlot::ModWheel1: v = cc[1]; break;
            case ModSlot::ModWheel2: v = cc[13]; break;                   // the SY77's factory controller for wheel 2
            case ModSlot::Aftertouch: v = pressure; break;
            case ModSlot::Breath: v = cc[2]; break;
            case ModSlot::Foot: v = cc[4]; break;
            case ModSlot::Expression: v = cc[11]; break;
            case ModSlot::PitchBend: v = bend; break;
            case ModSlot::Random: v = e.mxRandom; break;
            case ModSlot::Macro1: case ModSlot::Macro2: case ModSlot::Macro3: case ModSlot::Macro4:
                v = std::clamp(perf.macro[s.source - ModSlot::Macro1], 0.f, 1.f); break;
            case ModSlot::PadX: v = std::clamp(perf.padX, -1.f, 1.f); break;
            case ModSlot::PadY: v = std::clamp(perf.padY, -1.f, 1.f); break;
            case ModSlot::Lfo3: v = syncLfoValue(0, e, beatNow); break;
            case ModSlot::Lfo4: v = syncLfoValue(1, e, beatNow); break;
            case ModSlot::LaneA: v = laneValue(0, beatNow); break;
            case ModSlot::LaneB: v = laneValue(1, beatNow); break;
            default:
                if (s.source >= ModSlot::Piece1 && s.source <= ModSlot::Piece16) v = std::clamp(perf.piece[s.source - ModSlot::Piece1], 0.f, 1.f);
                break;
        }
        v = curveOf(s.curve, v);
        if (s.smooth > 0 && si < 8) {                                 // lag: glide towards the new value
            if (!e.mxSmInit) e.mxSm[si] = v;
            else e.mxSm[si] += (v - e.mxSm[si]) * (1.f - std::exp(-3.f * dt / (std::min(s.smooth, 2000) / 1000.f)));   // 95% there in the time set
            v = e.mxSm[si];
        }
        applyDest(s.dest, s.op, std::clamp(s.amount, -100, 100) / 100.f * v);
    }
    // the step's parameter locks: fixed offsets for this note, on every element and operator
    for (const auto& l : e.locks)
        if (l.dest != ModSlot::Off && l.amount != 0) applyDest(l.dest, 0, std::clamp<int>(l.amount, -100, 100) / 100.f);
    e.mxSmInit = true;
    e.mxLevel = levelDb == 0.f ? 1.f : std::pow(10.f, levelDb / 20.f);
    e.mxFb = std::clamp(1.f + fb, 0.f, 2.f);
}

void FmSynth::panTargets(ElemState& e, float& l, float& r) const {
    const PanMemory& pm = e.pan;
    float pos;
    if (staticPan != -999) pos = staticPan / 31.f;            // a multi's static pan replaces all of the voice's pan (manual)
    else {
        const float lv = e.panEg.level();
        pos = (lv >= 0 ? lv / 31.f : lv / 32.f) + e.panSrc;     // +31 is hard right as -32 is hard left (measured: "Right 6")
        if (pm.source == 2) pos += e.mod.mainLfo() * pm.depth / 127.f;
        pos += e.mod.mainLfo() * in.panLfo + in.panBias;
    }
    pos = std::clamp(pos + e.mxPan, -1.f, 1.f);
    // a balance law, measured on the hardware (0.27.16, the "L>R slow" sweep): the near side stays at full level and the
    // far side falls in a straight line to silence (1 - |pos|). (It was equal power with the centre at unity, which put
    // a hard-panned element 3 dB too loud.)
    l = pos <= 0.f ? 1.f : 1.f - pos;
    r = pos >= 0.f ? 1.f : 1.f + pos;
}

void FmSynth::render(float* out, int nSamples) {
    if (int(mixTemp.size()) < 4 * nSamples) mixTemp.resize(size_t(4 * nSamples));
    std::fill(mixTemp.begin(), mixTemp.begin() + 4 * nSamples, 0.f);
    float* bus[4] = {mixTemp.data(), mixTemp.data() + nSamples, mixTemp.data() + 2 * nSamples, mixTemp.data() + 3 * nSamples};
    render(bus, nSamples);
    for (int i = 0; i < nSamples; ++i) out[i] += 0.5f * (bus[0][i] + bus[1][i] + bus[2][i] + bus[3][i]);
}

void FmSynth::stepEg(OpState& s) const {
    if (s.hold > 0) { if (s.stage < 4) --s.hold; else s.hold = 0; }   // key-on delay (release cancels it)
    else if (s.stage != 4 && s.stage != 7) {
        const float d = s.target - s.lv;
        if (d > 0) {
            // DX7 attack (msfa/Dexed): a rising segment starts no lower than ~50 dB below full, then climbs faster the
            // quieter it is (17 - level in octaves, x the rate), easing off near the top: slow attacks swell in audibly
            // instead of spending seconds below hearing.
            if (s.lv < kAttackJump) s.lv = std::min(kAttackJump, s.target);
            s.lv += s.up * (2.f + (127.f - s.lv) * 0.125f);
            if (s.lv >= s.target) { s.lv = s.target; nextStage(s); }
        }
        else if (d < 0) { s.lv -= s.dn; if (s.lv <= s.target) { s.lv = s.target; nextStage(s); } }
        else nextStage(s);
    }
}

// Picks the wave and zone for a sample element (or drum key) and sets the playback rate for the note.
void FmSynth::setupSample(ElemState& es, const Element* e, const DrumKey* dk, int note, bool resetPosition) {
    const int source = e ? e->wm.source : dk->source;
    const int wave = e ? e->wm.wave : dk->wave;
    es.ws = !bank ? nullptr : source == WmElement::Card ? bank->card(wave) : bank->preset(std::clamp(wave, 0, WaveBank::kPresets - 1));
    double pitch, cents;
    if (e) {
        const double keyPitch = e->sw.microTuning && voice ? double(voice->micro[std::clamp(note, 0, 127)]) : double(note);
        pitch = e->wm.fixedPitch ? e->wm.fixedNote : keyPitch + e->sw.noteShift;
        cents = e->wm.fine * kSampleFineCents + elementDetuneCents(e->sw.detune);
        es.amsNeg = e->wm.ams < 0 ? -e->wm.ams : 0;
    } else {                                  // drum key: the wave at its own pitch, moved by the key's shift
        // A few of the melodic waves sound higher on a drum key than at C3 on a sample element (measured 0.27.32,
        // drum3_ takes): Strings at A3, Vox Attack an octave up. The drum waves themselves sound at C3.
        int up = 0;
        if (dk->source == WmElement::Preset) { if (dk->wave + 1 == 26) up = 9; else if (dk->wave + 1 == 56) up = 12; }
        pitch = 60 + up + dk->noteShift;
        cents = dk->fine * kSampleFineCents;
        es.amsNeg = 0;
    }
    cents += partCents;
    const WaveZone* z = es.ws ? es.ws->zoneFor(int(std::lround(pitch))) : nullptr;
    if (!z || z->data.empty()) { es.zone = nullptr; es.sBase = 0; return; }
    es.zone = z;
    es.sBase = z->rate / sr * std::exp2((pitch - z->rootNote) / 12.0 + cents / 1200.0);
    es.nUni = std::clamp(es.ws->unison, 1, 3);
    static const float uniDir[3] = {0.f, 1.f, -1.f};
    for (int u = 0; u < 3; ++u) es.uniRatio[u] = std::exp2(uniDir[u] * es.ws->unisonCents / 1200.0);
    es.uniGain = 1.f / std::sqrt(float(es.nUni));
    if (resetPosition) {
        for (int u = 0; u < 3; ++u) {
            es.uniEnded[u] = u >= es.nUni;
            // extra unison copies start part-way through the loop so they don't begin in phase
            es.spos[u] = (u > 0 && z->loopStart >= 0) ? z->loopStart + (z->loopEnd - z->loopStart) * u / 3.0 : 0.0;
        }
    } else {
        for (int u = 0; u < 3; ++u) es.spos[u] = std::min(es.spos[u], double(z->data.size()) - 1);
    }
}

void FmSynth::drumNoteOn(int note, int vel) {
    const int key = note - 36;                                    // C1 .. C6
    if (key < 0 || key >= int(voice->drumKeys.size()) || !bank) return;
    const DrumKey& dk = voice->drumKeys[size_t(key)];
    const bool g1 = groupOverride >= 0 ? (groupOverride & 1) != 0 : dk.out1;
    const bool g2 = groupOverride >= 0 ? (groupOverride & 2) != 0 : dk.out2;
    if (!dk.out1 && !dk.out2) return;                              // output "off": the key is silent (manual)
    for (auto& n : notes)                                           // retrigger the same key; the alternate group chokes
        if (n.active && n.drum && (n.note == note || (dk.alternate && n.alternate))) { n.active = false; n.elems.clear(); }
    Note* slot = nullptr;
    for (auto& n : notes) if (!n.active) { slot = &n; break; }
    if (!slot) { slot = &notes[0]; for (auto& n : notes) if (n.started < slot->started) slot = &n; }
    slot->elems.clear();
    slot->elems.reserve(4);
    slot->elems.emplace_back();
    ElemState& es = slot->elems.back();
        es.locks = pendingLocks;
    es.wm = true;
    es.data = drumShadow();
    for (int i = 0; i < 6; ++i) initOp(es.ops[i], es.data.ops[i], note, vel, 261.63);
    es.ncar = 1;
    es.level = drumLevelToAmp(float(dk.level)) * voiceVolumeGain(voice->volume);
    setupSample(es, nullptr, &dk, note, true);
    // a drum key plays its wave to the end and ignores the key's release. A looping wave never ends: measured on the
    // hardware (0.27.16, Strings on a drum key held 0.3, 1 and 3 s) it plays 3 s from the strike whenever the key is
    // let go, then fades out at about 70 dB a second (0.27.32: 2.75 s, from the drum3_ takes).
    const bool loops = es.zone != nullptr && es.zone->loopStart >= 0 && es.zone->loopEnd > es.zone->loopStart + 1;
    if (loops) for (auto& o : es.data.ops) o.RR[0] = o.RR[1] = 30;
    // On a drum key some of the looping drum waves don't hold their loop: they fade from the strike (measured 0.27.28 on
    // the preset drum sets against the same waves held on a sample element, which sustain): dB a second, by wave
    es.drumFade = 1.f; es.drumFadeMul = 1.f;
    if (loops && dk.source == WmElement::Preset) {
        float dbs = 0.f;
        switch (dk.wave + 1) {      // drum3_ takes (0.27.32): the same however long the key is held
            case 102: dbs = 31.f; break;   // Tom 1
            case 105: dbs = 36.f; break;   // HH open
            case 106: dbs = 28.f; break;   // Crash
            case 107: dbs = 26.f; break;   // Ride
            case 109: dbs = 150.f; break;  // Cowbell
            case 110: dbs = 78.f; break;   // Tambrn
            default: break;                // SD roll holds, as other looping waves (Strings: 3 s)
        }
        if (dbs > 0.f) es.drumFadeMul = float(std::pow(10.0, -dbs / 20.0 / sr));
    }
    es.mod.start(es.data, note, vel, sr, uint32_t(counter + 1) * 2654435761u, in, 0.f);
    es.ctrl = 0;
    es.elementIndex = -1; es.note = note; es.velocity = vel; es.keyHz = 261.63;
    es.pan = PanMemory{};
    es.pan.depth = 0;
    int zeros[5] = {}, rz[4] = {};
    es.panEg.setPanLaw(true);
    es.panEg.setLoop(-1);
    es.panEg.start(zeros, 5, rz, rz, zeros, 2, 0.f, sr);
    es.panHold = 0;
    es.panSrc = std::clamp(dk.pan / 31.f, -1.f, 1.f);              // static pan
    es.toG1 = g1; es.toG2 = g2;
    float l, r; panTargets(es, l, r);
    es.gL = l; es.gR = r; es.dL = es.dR = 0;
    slot->active = true; slot->released = false; slot->sustained = false;
    slot->drum = true; slot->alternate = dk.alternate; slot->drumLoops = loops;
    slot->drumLeft = loops ? int(2.75 * sr) : 0;      // 2.75 s, then the fade (drum3_ takes, 0.27.32: Strings, SD roll)
    slot->note = note; slot->started = ++counter;
    lastNote = int(slot - notes.data());
}

// The SY77's outputs are AC-coupled, so DC never reaches them; several operator waves (the half and absolute sines)
// carry a lot of it, and without this some voices (QBass2, ~Anaswirl~, BreathBass...) sat far off centre and near full
// scale (found in 0.27.8 against the hardware). A 5 Hz one-pole high-pass per output and per send, as the capacitors do.
void FmSynth::render(float* const* bus, int nSamples) {
    const int chans = sendOut ? 16 : 4;
    if (scratch.size() < size_t(16 * nSamples)) scratch.assign(size_t(16 * nSamples), 0.f);
    std::fill(scratch.begin(), scratch.begin() + chans * nSamples, 0.f);
    float* sb[4]; float* ss[12];
    for (int k = 0; k < 4; ++k) sb[k] = scratch.data() + k * nSamples;
    for (int k = 0; k < 12; ++k) ss[k] = scratch.data() + (4 + k) * nSamples;
    float* const* outerSends = sendOut;
    if (outerSends) sendOut = ss;
    renderRaw(sb, nSamples);
    sendOut = outerSends;
    const float R = float(std::exp(-6.283185307179586 * 5.0 / sr));
    for (int k = 0; k < chans; ++k) {
        float* x = scratch.data() + k * nSamples;
        float* dst = k < 4 ? bus[k] : sendOut[k - 4];
        float& x1 = dcX[size_t(k)]; float& y1 = dcY[size_t(k)];
        for (int i = 0; i < nSamples; ++i) { const float y = x[i] - x1 + R * y1; x1 = x[i]; y1 = y; dst[i] += y; }
    }
}

void FmSynth::renderRaw(float* const* outBus, int nSamples) {
    float* jb[4]; float* js[12];
    if (keyMask != nullptr) {
        if (junk.size() < size_t(16 * nSamples)) junk.assign(size_t(16 * nSamples), 0.f);
        std::fill(junk.begin(), junk.begin() + 16 * nSamples, 0.f);
        junkLen = nSamples;
        for (int k = 0; k < 4; ++k) jb[k] = junk.data() + k * nSamples;
        for (int k = 0; k < 12; ++k) js[k] = junk.data() + (4 + k) * nSamples;
    }
    float* const* realSends = sendOut;
    for (auto& nt : notes) {
        if (!nt.active) continue;
        const bool heard = keyMask == nullptr || (*keyMask)[size_t(nt.note & 127)];
        float* const* bus = heard ? outBus : jb;
        sendOut = heard || realSends == nullptr ? realSends : js;
        if (nt.drumLoops && !nt.released && (nt.drumLeft -= nSamples) <= 0) release(nt);
        bool anyWm = false, anyXm = false, fmTakesWm = false;
        for (auto& e : nt.elems) {
            anyWm |= e.wm && !e.fromFm; anyXm |= e.fromFm;
            if (!e.wm) for (auto& o : e.data.ops) fmTakesWm |= (o.src0 == 2 && o.shift0) || (o.src1 == 2 && o.shift1);
        }
        // a "waveform = FM" sample element that the FM element also takes back in (looped XM) closes a loop: run it
        // one sample at a time so the loop has a single sample of delay, as in the hardware
        const int step = anyXm && fmTakesWm ? 1 : kChunk;
        for (int off = 0; off < nSamples; off += step) {
            const int m = std::min(step, nSamples - off);
            std::fill(nt.wmOut, nt.wmOut + m, 0.f);
            std::fill(nt.fmOut, nt.fmOut + m, 0.f);
            // sample elements first: an FM operator can take a sample element as its input (source 2)
            // an element that hasn't started yet (staggered start) sits out this chunk, or its first part
            auto waitFor = [m](ElemState& e) { if (e.startDelay <= 0) return 0; const int k = std::min(e.startDelay, m); e.startDelay -= k; return k; };
            if (anyWm) for (auto& e : nt.elems) if (e.wm && !e.fromFm) { const int k = waitFor(e); if (k < m) renderWm(e, bus, off + k, m - k, nt.wmOut + k); }
            if (anyXm && step == 1) nt.wmOut[0] += nt.xmLast;
            for (auto& e : nt.elems) if (!e.wm) { const int k = waitFor(e); if (k < m) renderFm(e, bus, off + k, m - k, nt.wmOut + k, nt.fmOut + k); }
            if (anyXm) {
                float xm[kChunk]{};
                for (auto& e : nt.elems) if (e.fromFm) { const int k = waitFor(e); if (k < m) renderWm(e, bus, off + k, m - k, xm + k, nt.fmOut + k); }
                nt.xmLast = xm[m - 1];
            }
        }
        bool alive = false;
        for (auto& e : nt.elems) {
            if (e.wm) {
                const auto& s = e.ops[0];
                bool playing = e.zone != nullptr || e.fromFm;
                if (playing) { playing = false; for (int u = 0; u < e.nUni; ++u) playing |= !e.uniEnded[u]; }
                if (playing && (s.lv > 0.6f || s.hold > 0) && s.outAmp > 0) alive = true;
            } else {
                for (auto& s : e.ops) if ((s.lv > 0.6f || s.hold > 0) && s.outAmp > 0) alive = true;
            }
        }
        if ((nt.released || nt.drum) && !alive) { nt.active = false; nt.elems.clear(); }
    }
    sendOut = realSends;
    beat += nSamples / sr * beatsPerSecond;                     // the matrix's clock runs on
}

void FmSynth::renderFm(ElemState& e, float* const* bus, int off, int m, const float* wmIn, float* fmOut) {
    constexpr double TWO_PI = 6.283185307179586;
    // Modulation index at full level (127) and input level 7: pi * 2^(33/16) = 13.12, the DX7's (Chowning/Bristow) as
    // carried over to the SY's 0-127 level scale (Janen, "SY Programming" 9.4); 0.75 dB per level step below that.
    // Measured on the synth (0.27.32, fmwarm_ takes: one sine brightening another at levels 79-127 and input levels 3-7,
    // fitted to Bessel spectra): the index is 1.15 times this; and operator feedback 1.3 times the figure below
    // (harmonics within 1 dB at feedback 3 and 5; at 7 both turn to noise).
    constexpr float K = float(1.15 * 3.141592653589793 * 4.1720),   // 2^(33/16) = 4.1720
                    // Feedback: a single sine operator with full feedback gives a clean sawtooth at level 115 (Janen 5.2), i.e.
                    // a feedback index of 1 there, 12 steps (2^1.5) below full level; above it the sound turns to aliasing.
                    FBK = 1.3f * 2.8284271f;
    for (int k = 0; k < m; ++k) {
        const int n = off + k;
        if (--e.ctrl <= 0) {                     // control rate: LFOs, pitch EG, filter cutoffs
            float ratio[6], am[6];
            MatrixMods mm;
            matrixFor(e, mm, n);
            e.mod.update(e.data, ratio, am, in, e.portaCents, &mm);
            e.portaCents *= e.portaDecay;
            for (int i = 0; i < 6; ++i) { e.ops[i].inc = e.ops[i].baseInc * ratio[i]; e.ops[i].am = am[i]; }
            if (e.modelOn) for (int i = 0; i < 6; ++i) if (e.modelOn >> i & 1u) e.model[i].pitch(float(e.ops[i].inc * sr));
            e.ctrl = ElementMod::controlBlock;
            if (e.panHold > 0) --e.panHold; else e.panEg.advance(ElementMod::controlBlock);
            float l, rr; panTargets(e, l, rr);
            e.dL = (l - e.gL) / ElementMod::controlBlock; e.dR = (rr - e.gR) / ElementMod::controlBlock;
        }
        float acc = 0, last = 0;
        e.reg[1] = e.reg[2] = e.reg[3] = 0;
        for (int i = 0; i < 6; ++i) {
            OpState& s = e.ops[i];
            const Operator& o = *s.o;
            stepEg(s);
            const float a = s.lv > 0.5f ? db127ToAmp(s.lv) * s.outAmp * s.am * s.cor : 0.f;
            float mIn = 0;
            auto input = [&](int c) -> float {
                if (c == 1) return last;
                if (c == 2) return wmIn[k];                 // the voice's sample element(s)
                if (c >= 3 && c <= 5) return e.reg[c - 2];
                if (c >= 6 && c <= 8) return e.fb[c - 5];
                if (c == 9) return acc;
                if (c == 10) { rng = rng * 1664525u + 1013904223u; return float(rng >> 8) / 8388608.f - 1.f; }
                return 0.f;
            };
            if (o.src0 && s.g0 != 0) mIn += input(o.src0) * s.g0 * ((o.src0 >= 6 && o.src0 <= 8) ? FBK * e.mxFb : K);
            if (o.src1 && s.g1 != 0) mIn += input(o.src1) * s.g1 * ((o.src1 >= 6 && o.src1 <= 8) ? FBK * e.mxFb : K);
            if (e.modelOn >> i & 1u) {               // a model engine in the sine's place: the input moves or drives it
                const float cur = e.model[i].next(mIn) * a;
                if (o.dst) e.reg[o.dst] = cur;
                if (o.oac0 <= 1) acc = o.oac0 * cur + o.oac1 * acc;
                last = cur;
                continue;
            }
            s.phase += s.inc; s.phase -= std::floor(s.phase);
            double p = s.phase + mIn / TWO_PI; p -= std::floor(p);
            // between the table's 512 points, not the nearest one: the nearest alone left a noise floor about 44 dB
            // under every FM sound, all the way up to 24 kHz (0.27.30: the fizz on top that the synth doesn't have)
            const double pk = p * kWaveLen;
            const int i0 = int(pk);
            const float fr = float(pk - i0), w0 = s.wave[i0 & (kWaveLen - 1)], w1 = s.wave[(i0 + 1) & (kWaveLen - 1)];
            const float cur = (w0 + fr * (w1 - w0)) * a;
            if (o.dst) e.reg[o.dst] = cur;
            if (o.oac0 <= 1) acc = o.oac0 * cur + o.oac1 * acc;   // IP0 = 2 unknown: leaves accumulator as is
            last = cur;
        }
        e.fb[1] = e.reg[1]; e.fb[2] = e.reg[2]; e.fb[3] = e.reg[3];
        fmOut[k] += acc;                        // before the filters: "waveform = FM" takes it from here (Janen 6.2.3)
        const float y = e.mod.filter(acc / e.ncar) * e.level * e.mxLevel * volume * kOutputHeadroom;
        e.gL += e.dL; e.gR += e.dR;
        if (e.toG1) { bus[0][n] += y * e.gL; bus[1][n] += y * e.gR; }
        if (e.toG2) { bus[2][n] += y * e.gL; bus[3][n] += y * e.gR; }
        if (sendOut)
            for (int b = 0; b < 6; ++b)
                if (e.mxSend[b] > 0.f) {
                    const float sg = std::min(e.mxSend[b], 1.f);
                    sendOut[2 * b][n] += y * e.gL * sg; sendOut[2 * b + 1][n] += y * e.gR * sg;
                }
    }
}

void FmSynth::renderWm(ElemState& e, float* const* bus, int off, int m, float* wmOut, const float* fmIn) {
    const WaveZone* z = e.zone;
    const bool model = (e.modelOn >> VoiceModels::kSample & 1u) != 0;
    if (!z && !(e.fromFm && fmIn) && !model) return;
    static const float none = 0.f;
    const float* d = z ? z->data.data() : &none;
    const int size = z ? int(z->data.size()) : 0;
    const bool looped = z && z->loopStart >= 0 && z->loopEnd > z->loopStart + 1;
    const double loopLen = looped ? z->loopEnd - z->loopStart : 0;
    const int loopEnd = looped ? z->loopEnd : 0;
    // 4-point cubic (Hermite) read; inside the loop the neighbours wrap around it
    auto at = [&](int i) -> float {
        if (looped && i >= loopEnd) i -= int(loopLen);
        return (i >= 0 && i < size) ? d[i] : 0.f;
    };
    OpState& s = e.ops[0];
    for (int k = 0; k < m; ++k) {
        const int n = off + k;
        if (--e.ctrl <= 0) {
            float ratio[6], am[6];
            MatrixMods mm;
            matrixFor(e, mm, n);
            e.mod.update(e.data, ratio, am, in, e.portaCents, &mm);
            e.portaCents *= e.portaDecay;
            e.pitchRatio = ratio[0];
            if (model) e.model[VoiceModels::kSample].pitch(float(e.modelHz * e.pitchRatio));
            // negative AMS: the EG bias controller fades this element the other way (crossfades, per the manual)
            e.amGain = e.amsNeg ? 1.f - std::min(1.f, e.amsNeg / 7.f) * (1.f - in.egBias) : am[0];
            e.ctrl = ElementMod::controlBlock;
            if (e.panHold > 0) --e.panHold; else e.panEg.advance(ElementMod::controlBlock);
            float l, rr; panTargets(e, l, rr);
            e.dL = (l - e.gL) / ElementMod::controlBlock; e.dR = (rr - e.gR) / ElementMod::controlBlock;
        }
        stepEg(s);
        const float a = s.lv > 0.5f ? db127ToAmp(s.lv) * s.outAmp * e.amGain * e.drumFade : 0.f;
        e.drumFade *= e.drumFadeMul;
        float x = 0;
        const double inc = e.sBase * e.pitchRatio;
        if (model) x = e.model[VoiceModels::kSample].next();   // a model engine in the wave's place
        else if (e.fromFm) x = fmIn[k];        // waveform = FM: the FM element's sound through this element's EG and filter
        else for (int u = 0; u < e.nUni; ++u) {
            if (e.uniEnded[u]) continue;
            double& p = e.spos[u];
            const int i = int(p);
            const float t = float(p - i);
            const float y0 = at(i - 1 < 0 && looped ? 0 : i - 1), y1 = at(i), y2 = at(i + 1), y3 = at(i + 2);
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            x += ((c3 * t + c2) * t + c1) * t + y1;
            p += inc * e.uniRatio[u];
            if (looped) { while (p >= loopEnd) p -= loopLen; }
            else if (p >= size - 1) e.uniEnded[u] = true;
        }
        const float raw = x * (e.fromFm || model ? 1.f : e.uniGain) * a;
        wmOut[k] += raw;
        const float y = e.mod.filter(raw) * e.level * e.mxLevel * volume * kOutputHeadroom;
        e.gL += e.dL; e.gR += e.dR;
        if (e.toG1) { bus[0][n] += y * e.gL; bus[1][n] += y * e.gR; }
        if (e.toG2) { bus[2][n] += y * e.gL; bus[3][n] += y * e.gR; }
        if (sendOut)
            for (int b = 0; b < 6; ++b)
                if (e.mxSend[b] > 0.f) {
                    const float sg = std::min(e.mxSend[b], 1.f);
                    sendOut[2 * b][n] += y * e.gL * sg; sendOut[2 * b + 1][n] += y * e.gR * sg;
                }
    }
}

std::array<float, 6> FmSynth::meterLevels() const {
    std::array<float, 6> m{};
    if (lastNote < 0) return m;
    const Note& n = notes[size_t(lastNote)];
    if (!n.active || n.elems.empty()) return m;
    for (int i = 0; i < 6; ++i) m[size_t(n.elems[0].ops[i].o->op - 1)] = std::min(1.f, n.elems[0].ops[i].lv / 127.f);
    return m;
}

} // namespace evk
