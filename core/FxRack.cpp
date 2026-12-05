// SPDX-License-Identifier: AGPL-3.0-or-later
#include "FxRack.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace evk {

namespace {
constexpr float kTwoPi = 6.28318530718f;
using U = FxParamDef::Unit;

FxParamDef P(const char* id, const char* name, float lo, float hi, float def, U unit, const char* tip, float centre = 0, bool main = false) {
    FxParamDef d; d.id = id; d.name = name; d.lo = lo; d.hi = hi; d.def = def; d.unit = unit; d.tip = tip; d.centre = centre; d.main = main;
    return d;
}
FxParamDef C(const char* id, const char* name, std::vector<std::string> choices, int def, const char* tip, bool main = false) {
    FxParamDef d; d.id = id; d.name = name; d.lo = 0; d.hi = float(choices.size() - 1); d.def = float(def); d.unit = U::Choice;
    d.choices = std::move(choices); d.tip = tip; d.main = main;
    return d;
}
FxParamDef T(const char* id, const char* name, bool def, const char* tip) {
    FxParamDef d; d.id = id; d.name = name; d.lo = 0; d.hi = 1; d.def = def ? 1.f : 0.f; d.unit = U::Toggle; d.tip = tip;
    return d;
}

const std::vector<std::vector<FxParamDef>>& defs() {
    static const std::vector<std::vector<FxParamDef>> all = [] {
        std::vector<std::vector<FxParamDef>> v(FxNumTypes);
        std::vector<std::string> spaceModes, echoModes, divs, pats, keys{"Its input"};
        for (int p = 1; p <= 16; ++p) keys.push_back("Part " + std::to_string(p));
        for (int m = 0; m < SpaceSettings::NumModes; ++m) spaceModes.push_back(spaceModeName(m));
        for (int m = 0; m < EchoSettings::NumModes; ++m) echoModes.push_back(echoModeName(m));
        for (int d = 0; d < echoDivisionCount(); ++d) divs.push_back(echoDivisionName(d));
        for (int q = 0; q < echoPatternCount(); ++q) pats.push_back(echoPatternName(q));
        v[FxSpace] = {
            P("decay", "Decay", 0.2f, 100, 3, U::Sec, "How long the tail takes to fade away (60 dB), up to 100 seconds.", 4, true),
            P("size", "Size", 0, 1, 0.5f, U::Pct, "Small rooms to vast halls; moving it while it rings bends the tail like tape.", 0, true),
            P("highCut", "High cut", 500, 20000, 8000, U::Hz, "Above this the tail fades faster: low for warm and distant, high for airy.", 5000, true),
            C("mode", "Mode", spaceModes, 0, "Hall, Bloom (swells in), Cloud (echoes into a cloud), Echo wash, Abyss, Shimmer (rises an octave)."),
            P("predelay", "Pre-delay", 0, 1000, 20, U::Ms, "A gap before the reverb starts, so the dry note stays clear.", 80),
            P("density", "Density", 0, 1, 0.7f, U::Pct, "How smeared the start is: low for distinct reflections, high for an instant wash."),
            P("drift", "Drift", 0, 1, 0.4f, U::Pct, "The tail's slow drift: a chorus that stops long tails ringing. High is seasick."),
            P("driftSpeed", "Drift speed", 0, 1, 0.3f, U::Pct, "How fast the drift moves."),
            P("lowCut", "Low cut", 10, 2000, 80, U::Hz, "Below this the tail fades faster, so it doesn't muddy the bass.", 150),
            P("echoTime", "Echo time", 10, 2000, 350, U::Ms, "Cloud and Echo wash modes: the time between echoes.", 300),
            P("echoes", "Echoes / Shimmer", 0, 0.95f, 0.5f, U::Pct, "Cloud and Echo wash: how many echoes. Shimmer: how much octave-up tail feeds back."),
            P("width", "Width", 0, 1, 1, U::Pct, "Stereo width of the tail."),
            T("freeze", "Freeze", false, "Hold the tail forever and let nothing new in."),
        };
        v[FxEcho] = {
            P("feedback", "Feedback", 0, 1.1f, 0.4f, U::Pct, "How many repeats; past 100% they grow until the saturation holds them.", 0, true),
            C("division", "Time", divs, 8, "The echo time in note values, when synced to the tempo (Sync to tempo off: Time (ms) instead).", true),
            P("highCut", "High cut", 500, 20000, 9000, U::Hz, "Each repeat darkens above this.", 5000, true),
            C("mode", "Mode", echoModes, 0, "Digital, Tape, Analog, Ping-pong, Rhythm, Reverse, Shimmer, Ghost."),
            T("sync", "Sync to tempo", true, "Time the echoes to the song's tempo (or the DAW's); off: Time in milliseconds."),
            P("time", "Time (ms)", 1, 4000, 375, U::Ms, "The echo time when not synced. On Tape, changing it bends the pitch.", 400),
            P("spread", "Spread", -1, 1, 0, U::SignedPct, "The right side's time shorter or longer than the left's (up to half)."),
            P("lowCut", "Low cut", 10, 2000, 100, U::Hz, "Each repeat loses its lows below this.", 150),
            P("drive", "Drive", 0, 1, 0, U::Pct, "Saturation in the loop: each repeat grittier."),
            P("wow", "Wow", 0, 1, 0.2f, U::Pct, "Wow and flutter (Tape), drift (Analog) or a slight chorus."),
            P("wowSpeed", "Wow speed", 0, 1, 0.3f, U::Pct, "How fast the wow moves."),
            P("duck", "Ducking", 0, 1, 0, U::Pct, "The echoes dip while the input plays and come up in the gaps."),
            P("pitch", "Pitch", -12, 12, 12, U::Semis, "Shimmer mode: semitones each repeat moves."),
            C("pattern", "Rhythm", pats, 0, "Rhythm mode: where the taps fall within the echo time."),
            P("smear", "Smear", 0, 1, 0, U::Pct, "Each repeat blurred a little more, towards a reverb-like trail."),
            P("width", "Width", 0, 1, 1, U::Pct, "Stereo width of the echoes."),
            T("freeze", "Freeze", false, "Loop the echoes that are there, forever; let nothing new in."),
        };
        v[FxChorus] = {
            P("rate", "Rate", 0.05f, 5, 0.6f, U::Hz, "How fast the voices sway.", 0.8f, true),
            P("depth", "Depth", 0, 1, 0.5f, U::Pct, "How far they sway: subtle thickening to seasick.", 0, true),
            P("width", "Width", 0, 1, 0.8f, U::Pct, "How differently the left and right sway.", 0, true),
            P("delay", "Delay", 5, 30, 12, U::Ms, "The voices' base delay: short for shimmer, long for a doubled ensemble.", 12),
            C("voices", "Voices", {"2", "3", "4"}, 1, "How many chorus voices."),
            P("feedback", "Feedback", -0.9f, 0.9f, 0, U::SignedPct, "Some of the chorus back in: a metallic edge."),
        };
        v[FxFlanger] = {
            P("rate", "Rate", 0.02f, 5, 0.25f, U::Hz, "How fast the sweep moves.", 0.5f, true),
            P("depth", "Depth", 0, 1, 0.7f, U::Pct, "How far the sweep goes.", 0, true),
            P("feedback", "Feedback", -0.95f, 0.95f, 0.6f, U::SignedPct, "Resonance of the sweep: high for the jet-plane sound; negative is hollower.", 0, true),
            P("manual", "Manual", 0.1f, 10, 1.5f, U::Ms, "The delay the sweep moves around: where the notches sit.", 2),
            P("width", "Width", 0, 1, 0.5f, U::Pct, "Left and right swept out of step, for a wide flange."),
        };
        v[FxPhaser] = {
            P("rate", "Rate", 0.02f, 5, 0.4f, U::Hz, "How fast the notches move.", 0.5f, true),
            P("depth", "Depth", 0, 1, 0.7f, U::Pct, "How far they move.", 0, true),
            P("feedback", "Feedback", -0.9f, 0.9f, 0.5f, U::SignedPct, "Sharper, more vocal notches.", 0, true),
            C("stages", "Stages", {"4", "6", "8", "12"}, 1, "How many notches: 4 gentle, 12 deep and swirling."),
            P("centre", "Centre", 100, 5000, 700, U::Hz, "Where the sweep is centred.", 800),
            P("width", "Width", 0, 1, 0.5f, U::Pct, "Left and right moving out of step."),
        };
        v[FxCompressor] = {
            P("threshold", "Threshold", -60, 0, -18, U::Db, "Where it starts to turn down: everything louder than this is squeezed.", 0, true),
            P("ratio", "Ratio", 1, 20, 3, U::Ratio, "How hard: 2:1 gentle, 4:1 firm, 10:1 and up nearly a limiter.", 4, true),
            P("attack", "Attack", 0.1f, 100, 10, U::Ms, "How fast it grabs: slow lets a drum's hit through, fast tames it.", 10),
            P("release", "Release", 10, 1000, 150, U::Ms, "How fast it lets go: short pumps, long holds the level steady.", 150),
            P("knee", "Knee", 0, 12, 6, U::Db, "How gently it begins around the threshold: 0 is sudden."),
            P("makeup", "Makeup", 0, 24, 0, U::Db, "Gain afterwards, to bring the level back up.", 0, true),
            C("key", "Key", keys, 0, "What it listens to: its own input, or a part (a sidechain: pads that duck under the kick)."),
            C("keyFilter", "Key filter", {"All", "Lows (kick)", "Highs"}, 0, "What it hears of the key: Lows follows a kick and ignores the rest."),
        };
        return v;
    }();
    return all;
}
} // namespace

const char* fxTypeName(int t) {
    static const char* n[] = {"(empty)", "Space", "Echo", "Chorus", "Flanger", "Phaser", "Compressor"};
    return n[std::clamp(t, 0, FxNumTypes - 1)];
}
const char* fxTypeDescription(int t) {
    static const char* d[] = {
        "Nothing: the sound passes through.",
        "A big reverb: halls to infinite shimmering tails.",
        "A character delay: tape, analog, ping-pong, rhythm, reverse, shimmer.",
        "Several slightly detuned copies swaying around the sound: wider and thicker.",
        "A sweeping comb: from subtle swoosh to jet plane.",
        "Notches sweeping through the sound: the classic swirl.",
        "Evens out the level: the loud parts turned down, then all of it brought up. Best on an insert bus."};
    return d[std::clamp(t, 0, FxNumTypes - 1)];
}
float fxTypeDefaultMix(int t, bool insert) {
    if (t == FxCompressor) return 1.0f;           // a compressor is the whole sound (Mix is for parallel compression)
    if (!insert) return 1.0f;                     // on a send the dry is already in the mix: the bus gives the effect alone
    return t == FxChorus || t == FxFlanger || t == FxPhaser ? 0.5f : 0.3f;
}
bool fxIsModulation(int t) { return t == FxChorus || t == FxFlanger || t == FxPhaser; }
const std::vector<FxParamDef>& fxParams(int type) { return defs()[size_t(std::clamp(type, 0, FxNumTypes - 1))]; }

float fxToValue(const FxParamDef& d, float n) {
    n = std::clamp(n, 0.f, 1.f);
    if (d.unit == U::Choice || d.unit == U::Toggle) return std::round(d.lo + n * (d.hi - d.lo));
    if (d.centre > d.lo && d.centre < d.hi) {
        // the same skew as JUCE's setSkewForCentre: value at n = 0.5 is centre
        const double skew = std::log(0.5) / std::log((d.centre - d.lo) / (d.hi - d.lo));
        return float(d.lo + (d.hi - d.lo) * std::exp(std::log(double(n)) / skew));
    }
    return d.lo + n * (d.hi - d.lo);
}
float fxToNorm(const FxParamDef& d, float v) {
    v = std::clamp(v, d.lo, d.hi);
    const double p = double(v - d.lo) / double(d.hi - d.lo);
    if (d.unit != U::Choice && d.unit != U::Toggle && d.centre > d.lo && d.centre < d.hi) {
        const double skew = std::log(0.5) / std::log((d.centre - d.lo) / (d.hi - d.lo));
        return float(std::pow(p, skew));
    }
    return float(p);
}
std::string fxValueText(const FxParamDef& d, float v) {
    char b[64];
    switch (d.unit) {
        case U::Pct: std::snprintf(b, sizeof b, "%d%%", int(std::lround(v * 100))); break;
        case U::SignedPct: std::snprintf(b, sizeof b, "%+d%%", int(std::lround(v * 100))); break;
        case U::Hz: if (v >= 1000) std::snprintf(b, sizeof b, "%.1f kHz", v / 1000); else if (v < 10) std::snprintf(b, sizeof b, "%.2f Hz", v); else std::snprintf(b, sizeof b, "%d Hz", int(std::lround(v))); break;
        case U::Ms: if (v < 10) std::snprintf(b, sizeof b, "%.1f ms", v); else std::snprintf(b, sizeof b, "%d ms", int(std::lround(v))); break;
        case U::Sec: if (v >= 99.5f) std::snprintf(b, sizeof b, "100 s"); else if (v >= 10) std::snprintf(b, sizeof b, "%d s", int(std::lround(v))); else std::snprintf(b, sizeof b, "%.1f s", v); break;
        case U::Semis: std::snprintf(b, sizeof b, "%+d st", int(std::lround(v))); break;
        case U::Db: std::snprintf(b, sizeof b, "%.1f dB", v); break;
        case U::Ratio: if (v >= 19.95f) std::snprintf(b, sizeof b, "20:1"); else std::snprintf(b, sizeof b, v < 10 ? "%.1f:1" : "%.0f:1", v); break;
        case U::Choice: return d.choices[size_t(std::clamp(int(std::lround(v)), 0, int(d.choices.size()) - 1))];
        case U::Toggle: return v > 0.5f ? "On" : "Off";
        default: std::snprintf(b, sizeof b, "%.2f", v); break;
    }
    return b;
}
bool fxParamActive(int type, const float* v, int i) {
    const auto& p = fxParams(type);
    if (i < 0 || i >= int(p.size())) return false;
    const std::string& id = p[size_t(i)].id;
    if (type == FxSpace) {
        const int mode = int(std::lround(v[3]));          // Hall, Bloom, Cloud, Echo wash, Abyss, Shimmer
        if (id == "echoTime") return mode == 2 || mode == 3;
        if (id == "echoes") return mode == 2 || mode == 3 || mode == 5;
    }
    if (type == FxEcho) {
        const int mode = int(std::lround(v[3]));          // Digital, Tape, Analog, Ping-pong, Rhythm, Reverse, Shimmer, Ghost
        const bool sync = v[4] > 0.5f;
        if (id == "division") return sync;
        if (id == "time") return ! sync;
        if (id == "pitch") return mode == 6;
        if (id == "pattern") return mode == 4;
    }
    return true;
}

std::array<int, 3> fxMainParams(int type) {
    std::array<int, 3> m{-1, -1, -1};
    int k = 0;
    const auto& p = fxParams(type);
    for (int i = 0; i < int(p.size()) && k < 3; ++i) if (p[size_t(i)].main) m[size_t(k++)] = i;
    return m;
}

// ---------------------------------------------------------------- the effects
namespace {
class SpaceUnit : public FxUnit {
public:
    void prepare(double s, int b) override { sp.prepare(s, b); }
    void reset() override { sp.reset(); }
    void set(const float* v, double) override {
        SpaceSettings s;
        s.decay = v[0]; s.size = v[1]; s.highCut = v[2]; s.mode = int(v[3]); s.predelayMs = v[4]; s.density = v[5]; s.modDepth = v[6];
        s.modRate = v[7]; s.lowCut = v[8]; s.echoMs = v[9]; s.echoFeedback = v[10]; s.width = v[11]; s.freeze = v[12] > 0.5f;
        frozen = s.freeze;
        sp.set(s);
    }
    void process(const float* a, const float* b, float* l, float* r, int n) override { sp.process(a, b, l, r, n); }
    bool holding() const override { return frozen; }
private:
    Space sp; bool frozen = false;
};
class EchoUnit : public FxUnit {
public:
    void prepare(double s, int b) override { ec.prepare(s, b); }
    void reset() override { ec.reset(); }
    void set(const float* v, double bpm) override {
        EchoSettings s;
        s.feedback = v[0]; s.highCut = v[2]; s.mode = int(v[3]);
        s.timeMs = v[4] > 0.5f ? float(echoDivisionBeats(int(v[1])) * 60000.0 / std::max(20.0, bpm)) : v[5];
        s.timeMs = std::clamp(s.timeMs, 1.f, 4000.f);
        s.spread = v[6]; s.lowCut = v[7]; s.drive = v[8]; s.mod = v[9]; s.modRate = v[10]; s.duck = v[11]; s.pitch = v[12];
        s.pattern = int(v[13]); s.diffusion = v[14]; s.width = v[15]; s.freeze = v[16] > 0.5f;
        frozen = s.freeze || s.feedback >= 1.f;
        ec.set(s);
    }
    void process(const float* a, const float* b, float* l, float* r, int n) override { ec.process(a, b, l, r, n); }
    bool holding() const override { return frozen; }
private:
    Echo ec; bool frozen = false;
};

// a modulated stereo delay line, shared by chorus and flanger
struct ModLine {
    std::vector<float> b; int w = 0, mask = 0;
    void init(int n) { int s = 1; while (s < n + 8) s <<= 1; b.assign(size_t(s), 0.f); mask = s - 1; w = 0; }
    void push(float x) { b[size_t(w)] = x; w = (w + 1) & mask; }
    float read(float d) const {
        d = std::max(d, 1.f);
        const int i = int(d); const float f = d - float(i);
        const float a = b[size_t((w - i) & mask)], c = b[size_t((w - i - 1) & mask)];
        return a + (c - a) * f;
    }
    void clear() { std::fill(b.begin(), b.end(), 0.f); }
};

class ChorusUnit : public FxUnit {
public:
    void prepare(double s, int) override { sr = s; for (auto& l : line) l.init(int(0.06 * s)); }
    void reset() override { for (auto& l : line) l.clear(); fbL = fbR = 0; }
    void set(const float* v, double) override {
        rate = v[0]; depth = v[1]; width = v[2]; delayMs = v[3]; voices = 2 + int(v[4]); fb = v[5];
    }
    void process(const float* a, const float* bb, float* l, float* r, int n) override {
        // each voice sways at its own slightly different speed (and from its own start), so they drift in and out of
        // step instead of cancelling each other's movement out; summed at equal power, the wet is about the dry's level
        static const float speed[4] = {1.0f, 1.17f, 0.83f, 1.31f};
        const float base = delayMs * 0.001f * float(sr), dep = depth * 0.008f * float(sr) * 0.5f;
        const float norm = 1.f / std::sqrt(float(voices));
        for (int i = 0; i < n; ++i) {
            line[0].push(a[i] + fbL * fb); line[1].push(bb[i] + fbR * fb);
            float ol = 0, orr = 0;
            for (int k = 0; k < voices; ++k) {
                const float ph = phase[k] + kTwoPi * float(k) / float(voices);
                ol += line[0].read(base + dep * (1.f + std::sin(ph)));
                orr += line[1].read(base + dep * (1.f + std::sin(ph + width * kTwoPi * 0.25f)));
            }
            fbL = std::tanh(ol / float(voices)); fbR = std::tanh(orr / float(voices));   // the average back in: loop gain below 1
            l[i] += ol * norm; r[i] += orr * norm;
            for (int k = 0; k < voices; ++k) {
                phase[k] += kTwoPi * rate * speed[k] / float(sr);
                if (phase[k] > kTwoPi) phase[k] -= kTwoPi;
            }
        }
    }
private:
    double sr = 48000; ModLine line[2]; float phase[4]{}, rate = 0.6f, depth = 0.5f, width = 0.8f, delayMs = 12, fb = 0, fbL = 0, fbR = 0;
    int voices = 3;
};

class FlangerUnit : public FxUnit {
public:
    void prepare(double s, int) override { sr = s; for (auto& l : line) l.init(int(0.03 * s)); }
    void reset() override { for (auto& l : line) l.clear(); fbs[0] = fbs[1] = 0; }
    void set(const float* v, double) override { rate = v[0]; depth = v[1]; fb = v[2]; manual = v[3]; width = v[4]; }
    void process(const float* a, const float* bb, float* l, float* r, int n) override {
        const float inc = kTwoPi * rate / float(sr);
        const float centre = manual * 0.001f * float(sr);
        for (int i = 0; i < n; ++i) {
            const float in[2] = {a[i], bb[i]};
            float o[2];
            for (int c = 0; c < 2; ++c) {
                const float lfo = 0.5f + 0.5f * std::sin(phase + (c ? width * kTwoPi * 0.5f : 0.f));
                // the sweep moves the delay between a sliver and twice the manual setting (exponentially, as the ear hears it)
                const float d = std::max(1.5f, centre * std::exp2((lfo - 0.5f) * 4.f * depth));
                o[c] = line[c].read(d);
                line[c].push(in[c] + std::tanh(o[c] * fb));
            }
            l[i] += o[0]; r[i] += o[1];
            phase += inc; if (phase > kTwoPi) phase -= kTwoPi;
        }
    }
private:
    double sr = 48000; ModLine line[2]; float phase = 0, rate = 0.25f, depth = 0.7f, fb = 0.6f, manual = 1.5f, width = 0.5f, fbs[2]{};
};

class PhaserUnit : public FxUnit {
public:
    void prepare(double s, int) override { sr = s; reset(); }
    void reset() override { for (auto& c : z) std::fill(std::begin(c), std::end(c), 0.f); last[0] = last[1] = 0; }
    void set(const float* v, double) override {
        rate = v[0]; depth = v[1]; fb = v[2]; static const int st[] = {4, 6, 8, 12}; stages = st[std::clamp(int(v[3]), 0, 3)];
        centre = v[4]; width = v[5];
    }
    void process(const float* a, const float* bb, float* l, float* r, int n) override {
        const float inc = kTwoPi * rate / float(sr);
        for (int i = 0; i < n; ++i) {
            const float in[2] = {a[i], bb[i]};
            for (int c = 0; c < 2; ++c) {
                const float lfo = std::sin(phase + (c ? width * kTwoPi * 0.5f : 0.f));
                const float f = std::clamp(centre * std::exp2(lfo * depth * 2.5f), 30.f, float(sr) * 0.45f);
                const float t = std::tan(float(M_PI) * f / float(sr));
                const float g = (t - 1.f) / (t + 1.f);            // first-order allpass coefficient
                float x = in[c] + std::tanh(last[c] * fb);
                for (int k = 0; k < stages; ++k) {
                    const float y = g * x + z[c][k];
                    z[c][k] = x - g * y;
                    x = y;
                }
                last[c] = x;
                (c ? r : l)[i] += x;
            }
            phase += inc; if (phase > kTwoPi) phase -= kTwoPi;
        }
    }
private:
    double sr = 48000; float z[2][12]{}, last[2]{}, phase = 0, rate = 0.4f, depth = 0.7f, fb = 0.5f, centre = 700, width = 0.5f;
    int stages = 6;
};
class CompressorUnit : public FxUnit {
public:
    void prepare(double s, int) override { c.prepare(s); }
    void reset() override { c.reset(); }
    void set(const float* v, double) override {
        CompSettings cs; cs.threshold = v[0]; cs.ratio = v[1]; cs.attack = v[2]; cs.release = v[3]; cs.knee = v[4]; cs.makeup = v[5];
        cs.keyFilter = std::clamp(int(std::lround(v[7])), 0, 2);
        c.set(cs); key = std::clamp(int(std::lround(v[6])), 0, 16);
    }
    void setKeys(const float* const* k) override { keys = k; }
    void process(const float* a, const float* b, float* l, float* r, int n) override {
        buf.resize(size_t(n));
        if (key > 0 && keys != nullptr && keys[key - 1] != nullptr) c.gains(keys[key - 1], nullptr, buf.data(), n);   // a sidechain
        else c.gains(a, b, buf.data(), n);
        for (int i = 0; i < n; ++i) { l[i] += a[i] * buf[size_t(i)]; r[i] += b[i] * buf[size_t(i)]; }
    }
private:
    Compressor c;
    std::vector<float> buf;
    const float* const* keys = nullptr;
    int key = 0;
};
} // namespace

std::unique_ptr<FxUnit> makeFxUnit(int type) {
    switch (type) {
        case FxSpace: return std::make_unique<SpaceUnit>();
        case FxEcho: return std::make_unique<EchoUnit>();
        case FxChorus: return std::make_unique<ChorusUnit>();
        case FxFlanger: return std::make_unique<FlangerUnit>();
        case FxPhaser: return std::make_unique<PhaserUnit>();
        case FxCompressor: return std::make_unique<CompressorUnit>();
        default: return {};
    }
}

// ---------------------------------------------------------------- presets
const std::vector<FxPreset>& fxPresets() {
    static const std::vector<FxPreset> all = [] {
        std::vector<FxPreset> v;
        auto defaults = [](int type) { std::array<float, kFxValues> a{}; const auto& p = fxParams(type); for (size_t i = 0; i < p.size(); ++i) a[i] = p[i].def; return a; };
        for (const auto& sp : spacePresets()) {
            FxPreset p; p.name = sp.name; p.description = sp.description; p.type = FxSpace; p.mix = 1; p.v = defaults(FxSpace);
            const auto& s = sp.s;
            const float vals[] = {s.decay, s.size, s.highCut, float(s.mode), s.predelayMs, s.density, s.modDepth, s.modRate, s.lowCut,
                                  s.echoMs, s.echoFeedback, s.width, s.freeze ? 1.f : 0.f};
            std::copy(std::begin(vals), std::end(vals), p.v.begin());
            v.push_back(p);
        }
        for (const auto& ep : echoPresets()) {
            FxPreset p; p.name = ep.name; p.description = ep.description; p.type = FxEcho; p.mix = 1; p.v = defaults(FxEcho);
            const auto& s = ep.s;
            const float vals[] = {s.feedback, float(ep.division), s.highCut, float(s.mode), ep.sync ? 1.f : 0.f, s.timeMs, s.spread, s.lowCut,
                                  s.drive, s.mod, s.modRate, s.duck, s.pitch, float(s.pattern), s.diffusion, s.width, s.freeze ? 1.f : 0.f};
            std::copy(std::begin(vals), std::end(vals), p.v.begin());
            v.push_back(p);
        }
        auto add = [&](int type, const char* name, const char* what, std::initializer_list<float> vals, float mix) {
            FxPreset p; p.name = name; p.description = what; p.type = type; p.mix = mix; p.v = defaults(type);
            std::copy(vals.begin(), vals.end(), p.v.begin());
            v.push_back(p);
        };
        // chorus: rate, depth, width, delay, voices (0 = 2), feedback
        add(FxChorus, "Gentle thickening", "A subtle widening that makes one voice sound like a few.", {0.4f, 0.3f, 0.8f, 10, 1, 0}, 0.4f);
        add(FxChorus, "Classic ensemble", "The lush eighties chorus on pads and electric pianos.", {0.7f, 0.6f, 1.0f, 14, 1, 0}, 0.5f);
        add(FxChorus, "String machine", "Deep, slow four-voice swirl like a vintage string ensemble.", {0.35f, 0.9f, 1.0f, 22, 2, 0.1f}, 0.6f);
        add(FxChorus, "Seasick", "Fast and deep: deliberately wobbly.", {3.5f, 1.0f, 0.9f, 18, 1, 0.3f}, 0.6f);
        // flanger: rate, depth, feedback, manual, width
        add(FxFlanger, "Jet plane", "The slow, deep, resonant whoosh.", {0.12f, 0.9f, 0.85f, 2.5f, 0.3f}, 0.5f);
        add(FxFlanger, "Subtle swoosh", "A gentle moving comb that adds motion without colour.", {0.3f, 0.5f, 0.3f, 1.2f, 0.5f}, 0.4f);
        add(FxFlanger, "Metallic", "Fast and resonant: robotic and ringing.", {2.5f, 0.6f, 0.9f, 0.6f, 0.2f}, 0.5f);
        add(FxFlanger, "Through-zero hollow", "Negative feedback for a hollow, tube-like sweep.", {0.2f, 0.8f, -0.8f, 2.0f, 0.5f}, 0.5f);
        // phaser: rate, depth, feedback, stages (0 = 4), centre, width
        add(FxPhaser, "Classic swirl", "The seventies four-stage phase on keys and guitar.", {0.4f, 0.7f, 0.3f, 0, 700, 0.3f}, 0.5f);
        add(FxPhaser, "Deep twelve", "Twelve stages, slow and dramatic: a sweeping vowel.", {0.15f, 0.9f, 0.6f, 3, 900, 0.5f}, 0.5f);
        add(FxPhaser, "Bubbles", "Fast and resonant: liquid and bubbling.", {3.0f, 0.6f, 0.75f, 1, 1200, 0.6f}, 0.5f);
        add(FxPhaser, "Stereo spin", "Left and right swept in opposite directions, spinning around you.", {0.5f, 0.8f, 0.4f, 2, 800, 1.0f}, 0.5f);
        add(FxCompressor, "Glue", "A gentle 2:1 over the whole bus: the parts sit together.", {-20, 2, 30, 200, 6, 2}, 1.0f);
        add(FxCompressor, "Punchy drums", "Slow attack lets each hit through, fast release: drums that snap.", {-24, 4, 25, 80, 4, 5}, 1.0f);
        add(FxCompressor, "Even level", "Steady 3:1 that keeps a part at one level all the way through.", {-22, 3, 8, 250, 6, 4}, 1.0f);
        add(FxCompressor, "Squash", "Hard and fast, for an obvious, pumping sound.", {-32, 10, 1, 60, 2, 10}, 1.0f);
        add(FxCompressor, "Sidechain pump", "Ducks under the kick (part 10's lows) and swells back: the dance-music pump. Put pads or bass through it.",
            {-30, 6, 1, 180, 4, 0, 10, 1}, 1.0f);
        add(FxCompressor, "Parallel", "Squashed hard, mixed in under the dry sound: thicker without losing the hits.", {-35, 8, 3, 120, 4, 10}, 0.4f);
        return v;
    }();
    return all;
}

// ---------------------------------------------------------------- the bus
void FxBus::prepare(double s, int b) {
    sr = s; maxBlock = std::max(64, b);
    wl.assign(size_t(maxBlock), 0.f); wr.assign(size_t(maxBlock), 0.f);
    for (auto& u : unit) if (u) { u->prepare(sr, maxBlock); u->reset(); }
    idleBlocks = int(3.0 * sr / maxBlock) + 1;
    quiet = 0;
}
void FxBus::setSlot(int s, int t, const float* values, float m, double bpm) {
    s = std::clamp(s, 0, kFxSlots - 1);
    t = std::clamp(t, 0, FxNumTypes - 1);
    if (type[size_t(s)] != t || (t != FxNone && !unit[size_t(s)])) {
        unit[size_t(s)] = makeFxUnit(t);
        if (unit[size_t(s)]) { unit[size_t(s)]->prepare(sr, maxBlock); unit[size_t(s)]->reset(); }
        type[size_t(s)] = t;
    }
    mix[size_t(s)] = std::clamp(m, 0.f, 1.f);
    if (unit[size_t(s)]) unit[size_t(s)]->set(values, bpm);
}
void FxBus::process(float* l, float* r, int n) {
    // idle: nothing has come in, nothing came out for a few seconds (the tails have died) and nothing is held: skip the work
    float in = 0;
    for (int i = 0; i < n; ++i) in = std::max(in, std::max(std::fabs(l[i]), std::fabs(r[i])));
    bool hold = false, any = false;
    for (auto& u : unit) { hold = hold || (u && u->holding()); any = any || u; }
    if (!any) { std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f); return; }   // an empty bus returns nothing
    if (in <= 1e-6f && !hold && quiet > idleBlocks) { std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f); return; }
    if (int(wl.size()) < n) { wl.resize(size_t(n)); wr.resize(size_t(n)); }
    for (int s = 0; s < kFxSlots; ++s) {
        auto& u = unit[size_t(s)];
        if (!u) continue;
        std::fill(wl.begin(), wl.begin() + n, 0.f); std::fill(wr.begin(), wr.begin() + n, 0.f);
        u->process(l, r, wl.data(), wr.data(), n);
        const float m = mix[size_t(s)], d = 1.f - m;
        for (int i = 0; i < n; ++i) { l[i] = l[i] * d + wl[i] * m; r[i] = r[i] * d + wr[i] * m; }
    }
    float out = 0;
    for (int i = 0; i < n; ++i) out = std::max(out, std::max(std::fabs(l[i]), std::fabs(r[i])));
    if (in <= 1e-6f && out < 1e-5f && !hold) { if (quiet <= idleBlocks) ++quiet; } else quiet = 0;
}

} // namespace evk
