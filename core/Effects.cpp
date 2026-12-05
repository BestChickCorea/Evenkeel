// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Effects.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace evk {

// ======================================================================= parameter tables
namespace {
enum Kind { None, ModFreq, Pct100, ModDelay, Pct99, Phase, RevTime, Lpf, Hpf, InitDelay, Delay300, Delay152, Delay50,
            RoomSize, Direction, GainDb, Brilliance, HighCtl };
struct TypeInfo { const char* name; Kind k[4]; const char* n[4]; };

const TypeInfo kMod[5] = {
    {"Through", {None, None, None, None}, {"", "", "", ""}},
    {"St.Chorus", {ModFreq, Pct100, Pct100, None}, {"Mod frequency", "Pitch mod depth", "Amp mod depth", ""}},
    {"St.Flange", {ModFreq, Pct100, ModDelay, Pct99}, {"Mod frequency", "Mod depth", "Mod delay", "Feedback"}},
    {"Ensemble", {ModFreq, Pct100, None, None}, {"Mod frequency", "Mod depth", "", ""}},
    {"Tremolo", {ModFreq, Pct100, Phase, None}, {"Mod frequency", "Mod depth", "Phase", ""}},
};
#define REVERB(nm) {nm, {RevTime, Lpf, InitDelay, None}, {"Reverb time", "LPF", "Initial delay", ""}}
#define ER(nm) {nm, {RoomSize, Lpf, InitDelay, None}, {"Room size", "LPF", "Initial delay", ""}}
#define FBER(nm) {nm, {RoomSize, Lpf, Pct99, None}, {"Room size", "LPF", "Feedback", ""}}
const TypeInfo kRev[41] = {
    {"Through", {None, None, None, None}, {"", "", "", ""}},
    REVERB("Rev.Hall"), REVERB("Rev.Room"), REVERB("Rev.Plate"), REVERB("Rev.Church"),
    REVERB("Rev.Club"), REVERB("Rev.Stage"), REVERB("Bath Room"), REVERB("Metal Rev"),
    {"Single Dly", {Delay300, Delay300, Pct99, None}, {"Delay time", "Feedback delay", "Feedback", ""}},
    {"Delay L,R", {Delay300, Delay300, Pct99, None}, {"Left delay", "Right delay", "Feedback", ""}},
    {"St.Echo", {Delay152, Delay152, Pct99, None}, {"Left delay", "Right delay", "Feedback", ""}},
    {"Doubler 1", {Delay50, Hpf, Lpf, None}, {"Delay time", "HPF", "LPF", ""}},
    {"Doubler 2", {Delay50, Delay50, Lpf, None}, {"Left delay", "Right delay", "LPF", ""}},
    {"Ping-Pong", {Delay152, Delay152, Pct99, None}, {"Delay time", "Pre-delay", "Feedback", ""}},
    {"Pan Refl.", {RoomSize, Pct99, Direction, None}, {"Room size", "Feedback", "Direction", ""}},
    ER("Early Ref."), ER("Gate Rev."), ER("Reverse Gate"),
    FBER("FB E.Ref."), FBER("FB Gate"), FBER("FB Reverse"),
    {"S.Dly&Rev", {RevTime, Delay152, Pct99, None}, {"Reverb time", "Delay time", "Feedback", ""}},
    {"L/R Dly&Rev", {RevTime, Delay152, Delay152, None}, {"Reverb time", "Left delay", "Right delay", ""}},
    {"Tunnel Rev.", {RevTime, Delay152, Pct99, None}, {"Reverb time", "Delay time", "Feedback", ""}},
    {"Tone Ctrl 1", {GainDb, GainDb, GainDb, None}, {"Low (800 Hz)", "Mid (1.26 kHz)", "High (3 kHz)", ""}},
    {"Dly+Tone1", {Brilliance, Delay300, Pct99, None}, {"Brilliance", "Delay time", "Feedback", ""}},
    {"L/R Dly+Tone1", {Brilliance, Delay300, Pct99, None}, {"Brilliance", "Delay time", "Feedback", ""}},
    {"Tone Ctrl 2", {Hpf, GainDb, Lpf, None}, {"HPF", "Mid (1.26 kHz)", "LPF", ""}},
    {"Dly+Tone2", {Brilliance, Delay300, Pct99, None}, {"Brilliance", "Delay time", "Feedback", ""}},
    {"L/R Dly+Tone2", {Brilliance, Delay300, Pct99, None}, {"Brilliance", "Delay time", "Feedback", ""}},
    {"Dist+Rev", {RevTime, Pct100, Pct100, None}, {"Reverb time", "Distortion", "Dist/rev balance", ""}},
    {"Dist+S.Dly", {Delay300, Pct99, Pct100, None}, {"Delay time", "Feedback", "Distortion", ""}},
    {"Dist+L/R Dly", {Delay300, Pct99, Pct100, None}, {"Delay time", "Feedback", "Distortion", ""}},
    {"Distortion", {Pct100, Hpf, Lpf, None}, {"Distortion", "HPF", "LPF", ""}},
    {"Ind.Delay", {Delay152, Delay152, Pct99, None}, {"Left delay", "Right delay", "Feedback", ""}},
    {"Ind.Tone", {Brilliance, Brilliance, GainDb, None}, {"Left brilliance", "Right brilliance", "Mid (1.26 kHz)", ""}},
    {"Ind.Dist", {Pct100, Pct100, Lpf, None}, {"Left distortion", "Right distortion", "LPF", ""}},
    {"Ind.Rev", {RevTime, RevTime, HighCtl, None}, {"Left reverb time", "Right reverb time", "High control", ""}},
    {"Ind.Dly&Rev", {Delay152, Pct99, RevTime, None}, {"Left delay", "Left feedback", "Right reverb time", ""}},
    {"Ind.Rev&Dly", {RevTime, Delay152, Pct99, None}, {"Left reverb time", "Right delay", "Right feedback", ""}},
};
#undef REVERB
#undef ER
#undef FBER

const TypeInfo& info(bool rev, int type) {
    return rev ? kRev[std::clamp(type, 0, 40)] : kMod[std::clamp(type, 0, 4)];
}
Kind kindOf(bool rev, int type, int i) { return (i < 0 || i > 3) ? None : info(rev, type).k[i]; }

// raw -> natural units (GUESS mappings, fitted to the manual's ranges and the values found on the disks)
double value(Kind k, int r) {
    switch (k) {
        case ModFreq:  return std::min(20.0, 0.2 + 0.2 * r);                                 // Hz
        case ModDelay: return std::min(15.0, 0.2 + 0.2 * r);                                 // ms
        case Pct100:   return std::clamp(r, 0, 100);
        case Pct99:    return std::clamp(r, 0, 99);
        case Phase:    return std::clamp(r, 0, 16) - 8;
        // seconds. The manual's table (0.3-10 s) matches the synth up to 27; above that its reverbs decay slower than
        // the table says: measured in 0.27.10 (RT60 of Hall, Room and Plate) 4.1 s at 30 and 6.3 s at 41, not 4.5 and 10
        case RevTime:  return r <= 27 ? 0.3 + 0.1 * r : r <= 30 ? 3.0 + (r - 27) / 3.0 : std::min(6.3, 4.0 + 0.209 * (r - 30));
        case Lpf:      return r >= 14 ? 0.0 : 1250.0 * std::pow(12000.0 / 1250.0, r / 13.0); // Hz, 0 = thru
        case Hpf:      return r <= 0 ? 0.0 : 160.0 * std::pow(1000.0 / 160.0, (std::min(r, 8) - 1) / 7.0);
        case InitDelay:return std::clamp(double(r), 0.1, 50.0);                              // ms
        // delays: measured on the hardware (0.27.19, the effects session): 4 ms a step (raw 40 = 160 ms), up to 300 ms
        // (raw 75) and 152 ms (raw 38), which is also the largest value any voice on the disks or presets uses; the
        // doubler's 0.5 ms a step (raw 40 = 20 ms) up to 50 ms
        case Delay300: return std::clamp(4.0 * r, 0.1, 300.0);                                // ms
        case Delay152: return std::clamp(4.0 * r, 0.1, 152.0);
        case Delay50:  return std::clamp(0.5 * r, 0.1, 50.0);
        case RoomSize: return std::min(3.2, 0.5 + 0.1 * r);
        case Direction:return r ? 1 : 0;
        case GainDb:   return (std::clamp(r, 0, 12) - 6) * 2.0;                              // dB
        case Brilliance: return std::clamp(r, 0, 12);
        case HighCtl:  return std::min(1.0, 0.1 + 0.1 * r);
        default: return 0;
    }
}
int maxRaw(Kind k) {
    switch (k) {
        case ModFreq: return 99; case ModDelay: return 74; case Pct100: return 100; case Pct99: return 99; case Phase: return 16;
        case RevTime: return 41; case Lpf: return 14; case Hpf: return 8; case InitDelay: return 50;
        case Delay300: return 75; case Delay152: return 38; case Delay50: return 100; case RoomSize: return 27; case Direction: return 1;
        case GainDb: return 12; case Brilliance: return 12; case HighCtl: return 9; default: return 127;
    }
}
}

int fxTypeCount(bool rev) { return rev ? 41 : 5; }
std::string fxTypeName(bool rev, int type) { return info(rev, type).name; }
int fxParamCount(bool rev, int type) { int n = 0; for (int i = 0; i < 4; ++i) n += kindOf(rev, type, i) != None; return n; }
std::string fxParamName(bool rev, int type, int i) { return (i < 0 || i > 3) ? "" : info(rev, type).n[i]; }
int fxParamMax(bool rev, int type, int i) { const Kind k = kindOf(rev, type, i); return k == None ? 127 : maxRaw(k); }

std::string fxParamText(bool rev, int type, int i, int r) {
    const Kind k = kindOf(rev, type, i);
    const double v = value(k, r);
    char b[48];
    switch (k) {
        case None: return "not used";
        case ModFreq: std::snprintf(b, sizeof b, "%.1f Hz", v); break;
        case ModDelay: case InitDelay: case Delay300: case Delay152: case Delay50: std::snprintf(b, sizeof b, v < 10 ? "%.1f ms" : "%.0f ms", v); break;
        case Pct100: case Pct99: std::snprintf(b, sizeof b, "%.0f%%", v); break;
        case Phase: std::snprintf(b, sizeof b, "%+.0f", v); break;
        case RevTime: std::snprintf(b, sizeof b, "%.1f s", v); break;
        case Lpf: if (v <= 0) return "Thru"; std::snprintf(b, sizeof b, "%.2f kHz", v / 1000); break;
        case Hpf: if (v <= 0) return "Thru"; std::snprintf(b, sizeof b, "%.0f Hz", v); break;
        case RoomSize: std::snprintf(b, sizeof b, "%.1f", v); break;
        case Direction: return v > 0 ? "L<-R" : "L->R";
        case GainDb: std::snprintf(b, sizeof b, "%+.0f dB", v); break;
        case Brilliance: std::snprintf(b, sizeof b, "%.0f", v); break;
        case HighCtl: std::snprintf(b, sizeof b, "%.1f", v); break;
    }
    return b;
}

// ======================================================================= DSP pieces
void DelayLine::init(int maxSamples) {
    int n = 1;
    while (n < maxSamples + 4) n <<= 1;
    buf.assign(size_t(n), 0.f); mask = n - 1; w = 0;
}
void DelayLine::clear() { std::fill(buf.begin(), buf.end(), 0.f); }
float DelayLine::tap(float d) const {
    d = std::clamp(d, 1.f, float(mask - 2));
    const int i = int(d); const float f = d - float(i);
    const float a = buf[size_t((w - i) & mask)], b = buf[size_t((w - i - 1) & mask)];
    return a + (b - a) * f;
}

namespace {
constexpr double PI = 3.14159265358979;
}
void Biquad::lowpass(double hz, double sr, double q) {
    hz = std::clamp(hz, 20.0, sr * 0.45);
    const double w = 2 * PI * hz / sr, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = float((1 - c) / 2 / a0); b1 = float((1 - c) / a0); b2 = b0; a1 = float(-2 * c / a0); a2 = float((1 - al) / a0);
}
void Biquad::highpass(double hz, double sr, double q) {
    hz = std::clamp(hz, 10.0, sr * 0.45);
    const double w = 2 * PI * hz / sr, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = float((1 + c) / 2 / a0); b1 = float(-(1 + c) / a0); b2 = b0; a1 = float(-2 * c / a0); a2 = float((1 - al) / a0);
}
void Biquad::peak(double hz, double sr, double db, double q) {
    const double A = std::pow(10.0, db / 40), w = 2 * PI * hz / sr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al / A;
    b0 = float((1 + al * A) / a0); b1 = float(-2 * c / a0); b2 = float((1 - al * A) / a0); a1 = b1; a2 = float((1 - al / A) / a0);
}
void Biquad::lowShelf(double hz, double sr, double db) {
    const double A = std::pow(10.0, db / 40), w = 2 * PI * hz / sr, c = std::cos(w), s = std::sin(w), al = s / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) + (A - 1) * c + sa;
    b0 = float(A * ((A + 1) - (A - 1) * c + sa) / a0); b1 = float(2 * A * ((A - 1) - (A + 1) * c) / a0);
    b2 = float(A * ((A + 1) - (A - 1) * c - sa) / a0); a1 = float(-2 * ((A - 1) + (A + 1) * c) / a0); a2 = float(((A + 1) + (A - 1) * c - sa) / a0);
}
void Biquad::highShelf(double hz, double sr, double db) {
    const double A = std::pow(10.0, db / 40), w = 2 * PI * hz / sr, c = std::cos(w), s = std::sin(w), al = s / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) - (A - 1) * c + sa;
    b0 = float(A * ((A + 1) + (A - 1) * c + sa) / a0); b1 = float(-2 * A * ((A - 1) + (A + 1) * c) / a0);
    b2 = float(A * ((A + 1) + (A - 1) * c - sa) / a0); a1 = float(2 * ((A - 1) - (A + 1) * c) / a0); a2 = float(((A + 1) - (A - 1) * c - sa) / a0);
}

// ---------------------------------------------------------------- reverb
void Reverb::prepare(double s) {
    sr = s;
    const double scale = sr / 44100.0;
    pre.init(int(0.06 * sr));
    for (auto& l : lines) l.init(int(4000 * 2.2 * scale));    // longest line at the largest size
    for (auto& a : ap) a.init(int(800 * scale));
    clear();
}
void Reverb::clear() {
    hpX = hpY = olL = olR = 0;
    pre.clear();
    for (auto& l : lines) l.clear();
    for (auto& a : ap) a.clear();
    for (auto& x : lp) x = 0;
}
void Reverb::set(double size, double t60, double dampHz, double diffusion, double predelayMs, double outLpfHz, double levelDb) {
    static const int base[8] = {1153, 1327, 1559, 1801, 2063, 2347, 2617, 2903};   // mutually prime, ~26-66 ms
    static const int apBase[4] = {142, 107, 379, 277};
    const double scale = sr / 44100.0;
    size = std::clamp(size, 0.2, 2.2);
    t60 = std::max(0.1, t60);
    for (int i = 0; i < 8; ++i) {
        len[i] = std::max(8, int(base[i] * size * scale));
        g[i] = float(std::pow(10.0, -3.0 * len[i] / (t60 * sr)));
    }
    for (int i = 0; i < 4; ++i) apLen[i] = std::max(4, int(apBase[i] * scale * std::min(1.5, 0.5 + size * 0.5)));
    damp = dampHz <= 0 ? 0.05f : float(std::exp(-2 * PI * dampHz / sr));
    diff = float(std::clamp(diffusion, 0.0, 0.85));
    preLen = std::max(1, int(predelayMs * 0.001 * sr));
    // measured (0.27.19): the synth's reverbs carry less low end than the input (about 4-7 dB less at 250 Hz than at
    // 1 kHz): a one-pole high-pass at 250 Hz on the way in
    hpA = float(std::exp(-2 * PI * 250.0 / sr));
    // level: measured on the tails alone (0.27.27; the 0.27.19 fit had the dry burst in it): a longer time doesn't make
    // the synth's reverbs louder overall, the gain falls as 1/time; levelDb sets each type's own level
    // 0.27.34: 1 dB lower: the 0.27.27 tail fit matched levels across recording sessions, and against the dry sound in
    // the same session (fin_rev_ takes) the synth's Hall sits about 1 dB further down
    outGain = float(0.891 * 0.6 * 1.78 * std::pow(t60 / 1.8, -1.0) * std::pow(10.0, levelDb / 20.0));
    olp = outLpfHz > 0 ? float(std::exp(-2 * PI * outLpfHz / sr)) : 0.f;
}
void Reverb::process(float in, float& outL, float& outR) {
    hpY = hpA * (hpY + in - hpX); hpX = in; in = hpY;
    pre.push(in);
    float x = pre.tap(float(preLen));
    for (int i = 0; i < 4; ++i) {                     // input diffusion (Schroeder allpasses)
        const float d = ap[i].tap(float(apLen[i]));
        const float v = x + diff * d;
        ap[i].push(v);
        x = d - diff * v;
    }
    float o[8];
    for (int i = 0; i < 8; ++i) {
        const float y = lines[i].tap(float(len[i]));
        lp[i] = y + (lp[i] - y) * damp;               // damping in the loop
        o[i] = lp[i] * g[i];
    }
    // 8x8 Hadamard mixing (scaled), then feed back
    float h[8];
    for (int i = 0; i < 8; ++i) h[i] = o[i];
    for (int s = 1; s < 8; s <<= 1)
        for (int i = 0; i < 8; i += 2 * s)
            for (int j = i; j < i + s; ++j) { const float a = h[j], b = h[j + s]; h[j] = a + b; h[j + s] = a - b; }
    for (int i = 0; i < 8; ++i) lines[i].push(h[i] * 0.35355339f + x * 0.5f);
    // the two sides from different lines with different signs: the synth's tails are uncorrelated between left and
    // right (measured 0.27.19: correlation about 0 to 0.2; it was 0.2-0.36 here)
    outL = (o[0] - o[2] + o[4] - o[6]) * outGain;
    outR = (o[1] + o[3] - o[5] - o[7]) * outGain;
    if (olp > 0) { olL = outL + (olL - outL) * olp; olR = outR + (olR - outR) * olp; outL = olL; outR = olR; }
}

// ======================================================================= units
namespace {
// Distortion, measured on the hardware (0.27.19: a sine at five levels through each distortion type at 40 and 90):
// at 40 the synth's distortion is still clean at full level; at 90 it saturates from about 18 dB below full and keeps
// growing slowly above that (third harmonic -15 dB at full level). Fitted: y = M (tanh(K x) + 0.1 K x), K rising
// from 1.5 at 40 to 57 at 90, and M setting the clean gain (+15.6 dB from 40 to 90). (It was a much harder clip whose
// output was 8-14 dB louder than the synth's.)
inline float distort(float x, int amount) {
    const double p = std::clamp(amount, 0, 100);
    const double K = 57.0 * std::exp(-0.0725 * (90.0 - p));
    const double G = 1.36 * std::pow(8.2 / 1.36, (p - 40.0) / 50.0);
    const double M = G / (1.1 * K);
    return float(M * (std::tanh(K * x) + 0.1 * K * x));
}
// reverb character per type 1-8: size, damping Hz when the LPF is Thru, diffusion (GUESS)
struct RevChar { double size, damp, diff, levelDb; };
// The damping (in the decay loop) was fitted in 0.27.19 to the synth's own tails: how much faster 4 and 8 kHz die away
// than 1 kHz, per type (Metal Rev barely at all). Sizes and diffusion are still GUESSES.
// levels measured on the tails (0.27.27)
// the reverbs inside the combined types (22-24, 31, 38-40), and the reflection patterns (15-21): levels, dB (0.27.27)
// the reverbs inside the combined types: level at 1.8 s, and their tails lose less with a long time than the plain
// reverbs do (measured on the tails, 0.27.27: about 3.3 dB louder at 4.0 s than the plain law gives)
float combLevel(int t, double t60) {
    float l = 6.1f;
    switch (t) { case 22: l = -4.4f; break; case 23: l = -4.2f; break; case 24: l = -1.1f; break; case 31: l = 6.55f; break;
                 case 38: l = -2.5f; break; case 39: l = -1.15f; break; case 40: l = -1.7f; break; default: break; }
    return t == 31 ? l : l + float(9.4 * std::log10(std::max(0.1, t60) / 1.8));
}
float erLevel(int t) {
    switch (t) { case 15: return 5.5f; case 16: return 3.9f; case 17: return -3.1f; case 18: return -4.6f;
                 case 19: return 5.4f; case 20: return -1.9f; case 21: return -4.1f; default: return 0.f; }
}
const RevChar kRevChar[9] = {{1, 8000, 0.6, 0},                                       // (0: unused)
                             {1.25, 11200, 0.7, 6.1}, {0.6, 13800, 0.65, 2.5}, {0.8, 11600, 0.8, 3.6}, {1.7, 5700, 0.7, 7.9},   // Hall Room Plate Church
                             {0.5, 17400, 0.6, 1.2}, {1.0, 11400, 0.7, 4.1}, {0.35, 16900, 0.5, -0.2}, {0.4, 36000, 0.25, -0.3}}; // Club Stage Bath Metal
}

void EffectRack::Unit::prepare(double s) {
    sr = s;
    dl[0].init(int(0.65 * sr)); dl[1].init(int(0.65 * sr));
    dl[2].init(int(0.65 * sr)); dl[3].init(int(0.65 * sr));
    rv[0].prepare(sr); rv[1].prepare(sr);
    taps.reserve(32); tapGain.reserve(32); tapPan.reserve(32);
    configure(p, true);
}

void EffectRack::Unit::configure(const EffectUnit& u, bool force) {
    const bool typeChanged = force || u.type != p.type;
    p = u;
    if (typeChanged) {
        for (auto& d : dl) d.clear();
        for (auto& b : f) b.clear();
        rv[0].clear(); rv[1].clear();
        fbL = fbR = 0; phase = 0; pingSide = 0;
    }
    if (!reverb) return;
    const int t = std::clamp(p.type, 0, 40);
    auto v = [&](int i) { return value(kindOf(true, t, i), p.p[i]); };
    for (auto& b : f) b.thru();
    taps.clear(); tapGain.clear(); tapPan.clear();
    if (t >= 1 && t <= 8) {
        const auto& c = kRevChar[t];
        // the LPF setting filters what comes out; it doesn't shorten the tail's top end (measured, 0.27.19)
        rv[0].set(c.size, v(0), c.damp, c.diff, v(2), v(1), c.levelDb);
    } else if (t == 22 || t == 23 || t == 24 || t == 31) {          // the reverbs inside the combined types: the Hall's
        rv[0].set(1.25, v(0), 11200, 0.7, 0.1, 0, combLevel(t, v(0)));      // character (measured 0.27.19, close to the synth's)
    } else if (t == 38) {
        // high control: measured (0.27.19) at 1.0 the tail's top end doesn't die away faster at all, at 0.6 about as the
        // Hall's does; in between on a log scale (below 0.6, GUESS)
        const double hf = 11200.0 * std::pow(36000.0 / 11200.0, (v(2) - 0.6) / 0.4);
        rv[0].set(1.25, v(0), hf, 0.7, 0.1, 0, combLevel(t, v(0))); rv[1].set(1.3, v(1), hf, 0.7, 0.1, 0, combLevel(t, v(1)));
    } else if (t == 39) {
        rv[1].set(1.25, v(2), 11200, 0.7, 0.1, 0, combLevel(t, v(2)));
    } else if (t == 40) {
        rv[0].set(1.25, v(0), 11200, 0.7, 0.1, 0, combLevel(t, v(0)));
    }
    // filters
    auto lpfOrThru = [&](Biquad& b, double hz) { if (hz > 0) b.lowpass(hz, sr); else b.thru(); };
    auto hpfOrThru = [&](Biquad& b, double hz) { if (hz > 0) b.highpass(hz, sr); else b.thru(); };
    auto brilliance = [&](Biquad& b, double br) { b.highShelf(3000, sr, (br - 6) * 0.6); };   // 6 = flat; 0.6 dB a step (measured 0.27.19: 12 adds less than 1 dB to a noise burst)
    switch (t) {
        case 12: hpfOrThru(f[0], v(1)); lpfOrThru(f[1], v(2)); f[2] = f[0]; f[3] = f[1]; break;
        case 13: lpfOrThru(f[0], v(2)); f[1] = f[0]; break;
        case 16: case 17: case 18: case 19: case 20: case 21: lpfOrThru(f[0], v(1)); f[1] = f[0]; break;
        case 25: f[0].lowShelf(800, sr, v(0)); f[1].peak(1260, sr, v(1)); f[2].highShelf(3000, sr, v(2));
                 f[3] = f[0]; f[4] = f[1]; f[5] = f[2]; break;
        case 26: case 27: brilliance(f[0], v(0)); f[1] = f[0]; break;
        case 29: case 30: f[0].highShelf(3000, sr, (v(0) - 6) * 0.1); f[1] = f[0]; break;   // Tone 2: hardly brightens (tails, 0.27.27)
        case 28: hpfOrThru(f[0], v(0)); f[1].peak(1260, sr, v(1)); lpfOrThru(f[2], v(2)); f[3] = f[0]; f[4] = f[1]; f[5] = f[2]; break;
        case 31: case 32: case 33: f[0].lowpass(5000, sr); f[1] = f[0]; break;
        case 34: hpfOrThru(f[0], v(1)); lpfOrThru(f[1], v(2)); f[2] = f[0]; f[3] = f[1]; break;
        case 36: brilliance(f[0], v(0)); brilliance(f[1], v(1)); f[2].peak(1260, sr, v(2)); f[3] = f[2]; break;
        case 37: lpfOrThru(f[0], v(2)); f[1] = f[0]; break;
        default: break;
    }
    // early-reflection patterns (GUESS: tap times scale with room size)
    if (t >= 15 && t <= 21) {
        const double room = (t == 15 ? v(0) : v(0));
        const int n = (t == 17 || t == 18 || t == 20 || t == 21) ? 24 : 14;
        // pattern lengths measured (0.27.19): the synth's reflections last about 1.7 times as long as first guessed
        // (Pan Refl. 1.4 times), and each side gets its own reflections (left and right uncorrelated)
        const double span = (t == 15 ? 0.084 : (t == 20 || t == 21) ? 0.109 : (t == 17 || t == 18) ? 0.153 : t == 19 ? 0.10 : 0.085) * room;   // seconds
        uint32_t seed = 12345u + uint32_t(t);
        for (int k = 0; k < n; ++k) {
            seed = seed * 1664525u + 1013904223u;
            const double jitter = (seed >> 8) / 16777216.0;
            const double pos = (k + 0.3 + 0.6 * jitter) / n;
            taps.push_back(float(pos * span * sr) + 1.f);
            double gn;
            if (t == 18 || t == 21) gn = 0.25 + 0.75 * pos;                  // reverse: rising
            else if (t == 17 || t == 20) gn = 0.9;                           // gate: flat, then cut
            else gn = std::pow(1.0 - 0.85 * pos, 1.5);                       // natural decay
            tapGain.push_back(float(gn * (k % 2 ? -1 : 1) * 3.0 / std::sqrt(double(n)) * std::pow(10.0, erLevel(t) / 20.0)));
            tapPan.push_back(t == 15 ? float((v(2) > 0) == (k % 2 == 0) ? 1.0 : 0.0) : float((seed >> 20) & 1 ? 1.0 : 0.0));
        }
    }
}

namespace {
// chorus and ensemble, fitted in 0.27.21 to the routing and width session (a saw, centred and hard left, two speeds
// and depths) and the 0.27.19 sine takes: base delay, swing (at speed 10, and how it follows the speed), and the levels
// of the sound itself and of the copies
constexpr float kChBase = 0.0007f, kChExp = -0.85f, kChSw = 0.0038f, kChDry = 1.0f, kChWet = 1.0f;
constexpr float kSyBase = 0.012f, kSyExp = -0.7f, kSySw = 0.0035f, kSyDry = 0.7f, kSyWet = 1.2f;
}
void EffectRack::Unit::processMod(float& l, float& r) {
    const int t = std::clamp(p.type, 0, 4);
    if (t == 0) return;
    const double hz = value(ModFreq, p.p[0]);
    phase += hz / sr; if (phase >= 1) phase -= 1;
    const double ph = phase * 2 * PI;
    const float depth = float(value(Pct100, p.p[1]) / 100.0);
    float wl = l, wr = r;
    switch (t) {
        // Depths measured on the hardware (0.27.19, the effects session: wet only, depths 25/50/100 at speed 10 and 50 at
        // speed 40, compared by how far the tone's spectral line spreads). The synth's swing grows faster than the depth
        // setting (depth^1.1 chorus, ^1.5 ensemble, ^1.6 flanger) and shrinks as the speed rises. Its chorus is two voices a side that beat against each other
        // (5-20 dB of amplitude ripple even with AMD at 0), its flanger's wet sound is the comb itself (sound plus
        // delayed copy: deep notches), and its tremolo is shallow (about 4 dB at depth 100). The 0.27.17 estimate came
        // from takes with the dry sound mixed in and was too shallow by about 4 times.
        case 1: {   // stereo chorus: each side its own sound plus a modulated copy of it, plus tremolo (AMD)
            // measured (0.27.21, a saw): each side keeps to itself (a hard-left sound stays left), the sound comes through
            // with the copy (about 5 dB over the dry level, sides correlating about 0.8, little ripple)
            const float base = float(kChBase * sr);
            const float sw = float(kChSw * std::pow(hz / 2.2, kChExp) * sr) * std::pow(depth, 1.1f);
            dl[0].push(l); dl[1].push(r);
            const float sl = float(std::sin(ph)), sr2 = float(std::cos(ph));
            wl = kChDry * l + kChWet * dl[0].tap(base + sw * (0.5f + 0.5f * sl));
            wr = kChDry * r + kChWet * dl[1].tap(base + sw * (0.5f + 0.5f * sr2));
            const float amd = float(value(Pct100, p.p[2]) / 100.0);
            wl *= 1.f - amd * 0.1f * (1.f + sl); wr *= 1.f - amd * 0.1f * (1.f - sl);
            break;
        }
        case 2: {   // stereo flanger: the sound plus a short modulated delay with feedback (a moving comb)
            const float d = float(value(ModDelay, p.p[2]) * 0.001 * sr);
            const float kFl = float(std::min(0.95, 0.41 * std::pow(hz / 2.2, -0.6))) * std::pow(depth, 1.6f) / std::max(depth, 1e-3f);
            const float fb = float(value(Pct99, p.p[3]) / 100.0);
            const float sl = float(std::sin(ph)), sr2 = float(std::sin(ph + PI * 0.5));
            dl[0].push(l + fbL * fb); dl[1].push(r + fbR * fb);
            const float al = dl[0].tap(1.f + d * (1.f + depth * kFl * sl)), ar = dl[1].tap(1.f + d * (1.f + depth * kFl * sr2));
            fbL = al; fbR = ar;
            wl = 0.5f * (l + al); wr = 0.5f * (r + ar);
            break;
        }
        case 3: {   // ensemble: each side its own sound plus two modulated copies of it (no crossing between sides:
                    // measured 0.27.21, a hard-left sound stays left; the sides correlate about 0.6 on a full sound)
            const float base = float(kSyBase * sr), sw = float(std::min(0.010, kSySw * std::pow(hz / 2.2, kSyExp)) * sr) * std::pow(depth, 1.5f);
            dl[0].push(l); dl[1].push(r);
            auto tp = [&](int side, double off) { return dl[side].tap(base + sw * float(0.5 + 0.5 * std::sin(ph + off))); };
            wl = kSyDry * l + kSyWet * (tp(0, 0.0) + tp(0, 2.0944));
            wr = kSyDry * r + kSyWet * (tp(1, 4.1888) + tp(1, 1.0472));
            break;
        }
        case 4: {   // tremolo, measured on the hardware (0.27.23, the tremolo session: five speeds, two depths, two sounds,
                    // three phase settings): the gain goes with the square of (1 - 0.6 x depth x LFO), the same kind of law as
                    // the voice LFO's tremolo; at depth 100 that's about 7 dB down on average at every speed, swinging less
                    // as the speed rises (an LFO smoothed at about 6 Hz). The phase setting moves the right side up to a quarter cycle
                    // either way (0 and 16 the same distance from 8, which is in phase).
            const double off = value(Phase, p.p[2]) / 8.0 * PI * 0.5;
            const float a = float(1.0 - std::exp(-2.0 * PI * 6.0 / sr));       // the LFO smoothed at 6 Hz
            fbL += a * (0.5f * (1.f + float(std::sin(ph))) - fbL);
            fbR += a * (0.5f * (1.f + float(std::sin(ph + off))) - fbR);
            const float gl = 1.f - 0.6f * depth * fbL, gr = 1.f - 0.6f * depth * fbR;
            wl = l * gl * gl;
            wr = r * gr * gr;
            break;
        }
    }
    l = wl; r = wr;
}

void EffectRack::Unit::processRev(float& l, float& r) {
    const int t = std::clamp(p.type, 0, 40);
    if (t == 0) return;
    auto v = [&](int i) { return value(kindOf(true, t, i), p.p[i]); };
    const float m = 0.5f * (l + r);                     // types 1-34 are mono in
    const float ms = float(0.001 * sr);
    float wl = 0, wr = 0;
    if (t >= 1 && t <= 8) { rv[0].process(m, wl, wr); }
    else switch (t) {
        case 9: {   // single delay: first echo at the delay time, repeats at the feedback delay
            dl[0].push(m);
            const float first = dl[0].tap(float(v(0)) * ms);
            const float rep = dl[1].tap(float(v(1)) * ms);
            dl[1].push((first + rep) * float(v(2) / 100.0));      // measured (0.27.19): the second echo is already down by the feedback
            wl = wr = first + rep;
            break;
        }
        case 10: {  // delay L,R
            const float fb = float(v(2) / 100.0);
            const float a = dl[0].tap(float(v(0)) * ms), b = dl[1].tap(float(v(1)) * ms);
            dl[0].push(m + a * fb); dl[1].push(m + b * fb);
            wl = a; wr = b;
            break;
        }
        case 11: {  // stereo echo: left feeds right and back
            const float fb = float(v(2) / 100.0);
            const float a = dl[0].tap(float(v(0)) * ms), b = dl[1].tap(float(v(1)) * ms);
            dl[0].push(m + b * fb); dl[1].push(a * fb);
            wl = 1.33f * a; wr = 1.33f * b;                        // level: measured on the echoes (0.27.27)
            break;
        }
        case 12: {  // doubler 1: the sound plus a filtered delayed copy on the other side
            dl[0].push(m);
            const float d = dl[0].tap(float(v(0)) * ms);
            wl = f[1](f[0](m)); wr = f[3](f[2](d));
            break;
        }
        case 13: {  // doubler 2
            dl[0].push(m);
            wl = f[0](dl[0].tap(float(v(0)) * ms)); wr = f[1](dl[0].tap(float(v(1)) * ms));
            break;
        }
        case 14: {  // ping-pong: pre-delay, then echoes alternate left and right
            dl[0].push(m);
            const float in = dl[0].tap(float(v(1)) * ms);
            const float fb = float(v(2) / 100.0);
            const float a = dl[1].tap(float(v(0)) * ms), b = dl[2].tap(float(v(0)) * ms);
            dl[1].push(in + b * fb); dl[2].push(a);
            wl = a; wr = b;
            break;
        }
        case 15: case 16: case 17: case 18: case 19: case 20: case 21: {   // reflections (pattern taps)
            const bool fbType = t == 15 || t >= 19;
            const float fb = fbType ? float((t == 15 ? v(1) : v(2)) / 100.0) * 0.8f : 0.f;
            const float pre = (t >= 16 && t <= 18) ? float(v(2)) * ms : 1.f;
            const float in = f[0](m) + (fbL + fbR) * 0.5f * fb;
            dl[0].push(in);
            float sum = 0;
            for (size_t k = 0; k < taps.size(); ++k) {
                const float x = dl[0].tap(pre + taps[k]) * tapGain[k];
                wl += x * (1.f - tapPan[k]); wr += x * tapPan[k];
                sum += x;
            }
            if (fbType && !taps.empty()) {           // recirculate the pattern; normalised so the loop gain stays below 1
                float norm = 0; for (float gk : tapGain) norm += std::fabs(gk);
                fbL = fbR = dl[1].tap(taps.back() + 1.f);
                dl[1].push(sum / std::max(1.f, norm));
            }
            break;
        }
        case 22: case 23: {   // delay and reverb: the echoes also feed the reverb, and come out quieter than it
            // (measured 0.27.19: the synth's tails are uncorrelated between the sides and outlast the reverb time alone)
            dl[0].push(m);
            float a, b;
            if (t == 22) { a = b = dl[1].tap(float(v(1)) * ms); dl[1].push(m + a * float(v(2) / 100.0)); }
            else { a = dl[0].tap(float(v(1)) * ms); b = dl[0].tap(float(v(2)) * ms); }
            float rl, rr; rv[0].process(m + 0.5f * (a + b), rl, rr);
            wl = rl + 0.3f * a; wr = rr - 0.3f * b;
            break;
        }
        case 24: {  // tunnel: reverb inside a feedback delay
            const float a = dl[0].tap(float(v(1)) * ms);
            float rl, rr; rv[0].process(m + a * float(v(2) / 100.0) * 0.25f, rl, rr);
            dl[0].push(std::tanh(0.25f * (rl + rr)));        // loop gain kept below 1 (and soft-limited)
            wl = rl; wr = rr;
            break;
        }
        // levels measured (0.27.19, a noise burst with every setting flat): Tone Ctrl 1 and 2 come out 2 dB under the
        // input, Ind.Tone 1.6 dB over it
        case 25: case 28: { wl = 0.79f * f[2](f[1](f[0](m))); wr = wl; break; }   // tone control (mono in, same on both sides)
        case 26: case 27: case 29: case 30: {   // delay + tone: the brilliance shapes the echoes
            const float fb = float(v(2) / 100.0);
            const float d = float(v(1)) * ms;
            const float a = dl[0].tap(d), b = dl[1].tap(t == 27 || t == 30 ? d * 1.5f : d);
            dl[0].push(m + a * fb);
            // measured (0.27.19): the sound itself comes through (with the tone) and the echoes about 9 dB below it
            if (t == 27 || t == 30) { dl[1].push(m + b * fb); wl = f[0](0.67f * m + 0.47f * a); wr = f[1](0.67f * m + 0.47f * b); }
            else { wl = wr = f[0](0.67f * m + 0.47f * a); }
            if (t >= 29) { wl *= 0.88f; wr *= 0.88f; }
            break;
        }
        case 31: {  // distortion + reverb
            const float dist = distort(m, int(v(1)));
            float rl, rr; rv[0].process(dist, rl, rr);
            const float bal = float(v(2) / 100.0);
            wl = f[0](dist) * (1.f - bal) + rl * bal * bal; wr = f[1](dist) * (1.f - bal) + rr * bal * bal;   // the reverb goes by the square (tails, 0.27.27)
            break;
        }
        case 32: case 33: {  // distortion + delay
            const float dist = f[0](distort(m, int(v(2))));
            const float fb = float(v(1) / 100.0);
            const float a = dl[0].tap(float(v(0)) * ms), b = dl[1].tap(float(v(0)) * ms * 0.75f);
            dl[0].push(dist + a * fb); dl[1].push(dist + b * fb);
            wl = dist + 0.5f * a; wr = dist + 0.5f * (t == 33 ? b : a);   // echoes 6 dB down (tails, 0.27.27)
            break;
        }
        case 34: {  // distortion with filters before and after
            const float x = f[0](m);
            wl = wr = f[1](distort(x, int(v(0))));
            break;
        }
        case 35: {  // independent delays (stereo in)
            const float fb = float(v(2) / 100.0);
            const float a = dl[0].tap(float(v(0)) * ms), b = dl[1].tap(float(v(1)) * ms);
            dl[0].push(l + a * fb); dl[1].push(r + b * fb);
            wl = a; wr = b;
            break;
        }
        case 36: { wl = 1.2f * f[2](f[0](l)); wr = 1.2f * f[3](f[1](r)); break; }
        case 37: {
            wl = f[0](distort(l, int(v(0))));
            wr = f[1](distort(r, int(v(1))));
            break;
        }
        case 38: { float a, b, c, d; rv[0].process(l, a, b); rv[1].process(r, c, d); wl = a + 0.3f * b; wr = d + 0.3f * c; break; }
        case 39: {
            const float a = dl[0].tap(float(v(0)) * ms);
            dl[0].push(l + a * float(v(1) / 100.0));
            float c, d; rv[1].process(r, c, d);
            wl = a; wr = d + 0.3f * c;
            break;
        }
        case 40: {
            float a, b; rv[0].process(l, a, b);
            const float x = dl[0].tap(float(v(1)) * ms);
            dl[0].push(r + x * float(v(2) / 100.0));
            wl = a + 0.3f * b; wr = x;
            break;
        }
        default: break;
    }
    l = wl; r = wr;
}

void EffectRack::Unit::process(float* L, float* R, int n) {
    if (p.type == 0) return;                           // Through: the sound passes unchanged
    const bool through = false;
    const float bal = std::clamp(p.balance, 0, 100) / 100.f;
    // balance mixes linearly (measured 0.27.34 at 0, 25, 50, 75, 100); level is a little steeper than linear: 50 is
    // 7.1 dB down, not 6 (fin_rev_ takes)
    const float lvl = std::pow(std::clamp(p.level, 0, 100) / 100.f, 1.18f);
    for (int i = 0; i < n; ++i) {
        smBal += (bal - smBal) * 0.002f;
        smLvl += (lvl - smLvl) * 0.002f;
        float l = L[i], r = R[i];
        if (!through) { if (reverb) processRev(l, r); else processMod(l, r); }
        // balance: 0 = only the unprocessed sound, 100 = only the processed sound; then the output level
        L[i] = (L[i] * (1.f - smBal) + l * smBal) * smLvl;
        R[i] = (R[i] * (1.f - smBal) + r * smBal) * smLvl;
    }
}

// ======================================================================= the rack
void EffectRack::prepare(double s, int maxBlock) {
    sr = s;
    for (int u = 0; u < 2; ++u) { mod[u].reverb = false; rev[u].reverb = true; mod[u].prepare(sr); rev[u].prepare(sr); }
    for (auto* v : {&a, &b, &c, &d}) v->assign(size_t(std::max(1, maxBlock)), 0.f);
    configured = false;
    set(cfg);
}

void EffectRack::set(const EffectSettings& s) {
    const bool modeChanged = !configured || s.mode != cfg.mode;
    cfg = s;
    for (int u = 0; u < 2; ++u) { mod[u].configure(s.mod[u], modeChanged); rev[u].configure(s.rev[u], modeChanged); }
    configured = true;
}

void EffectRack::reset() { configured = false; set(cfg); }

void EffectRack::process(const float* const* g, float* o1L, float* o1R, float* o2L, float* o2R, int n) {
    if (int(a.size()) < n) { for (auto* v : {&a, &b, &c, &d}) v->resize(size_t(n)); }
    auto copy = [n](const float* src, float* dst) { std::copy(src, src + n, dst); };
    switch (cfg.mode) {
        default:   // off
            copy(g[0], o1L); copy(g[1], o1R); copy(g[2], o2L); copy(g[3], o2R);
            return;
        case 1:
            copy(g[0], o1L); copy(g[1], o1R); copy(g[2], o2L); copy(g[3], o2R);
            mod[0].process(o1L, o1R, n); rev[0].process(o1L, o1R, n);
            mod[1].process(o2L, o2R, n); rev[1].process(o2L, o2R, n);
            break;
        case 2:
            copy(g[0], o1L); copy(g[1], o1R); copy(g[2], o2L); copy(g[3], o2R);
            mod[0].process(o1L, o1R, n); rev[0].process(o1L, o1R, n); rev[1].process(o1L, o1R, n);
            mod[1].process(o2L, o2R, n);
            break;
        case 3:
            // measured on the hardware (0.27.21, the routing session): both modulation effects take group 1 (group 2
            // alone reaches neither them nor the reverbs: it comes out dry, untouched), Mod 1's left and Mod 2's right
            // feed Rev 1, about 3 dB hotter than a plain stereo input would
            copy(g[0], a.data()); copy(g[1], b.data()); copy(g[0], c.data()); copy(g[1], d.data());
            mod[0].process(a.data(), b.data(), n);
            mod[1].process(c.data(), d.data(), n);
            for (int i = 0; i < n; ++i) { o1L[i] = 1.41f * a[size_t(i)]; o1R[i] = 1.41f * d[size_t(i)]; }
            rev[0].process(o1L, o1R, n); rev[1].process(o1L, o1R, n);
            copy(g[2], o2L); copy(g[3], o2R);               // Out 2: group 2 as it is
            break;
    }
    if (cfg.mix1) for (int i = 0; i < n; ++i) { o1L[i] += g[0][i]; o1R[i] += g[1][i]; }
    if (cfg.mix2 && cfg.mode != 3) for (int i = 0; i < n; ++i) { o2L[i] += g[2][i]; o2R[i] += g[3][i]; }
}

} // namespace evk
