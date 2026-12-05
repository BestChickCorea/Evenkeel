// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Echo.h"
#include <algorithm>
#include <cmath>

namespace evk {

namespace {
constexpr float kTwoPi = 6.28318530718f;
inline float onePole(double hz, double sr) { return float(std::exp(-2.0 * M_PI * std::clamp(hz, 5.0, sr * 0.45) / sr)); }
struct Tap { float at, gain, pan; };       // at: fraction of the loop time
struct Pattern { const char* name; std::vector<Tap> taps; };
const std::vector<Pattern>& patterns() {
    static const std::vector<Pattern> p = {
        {"Dotted pair", {{0.375f, 1.0f, -0.6f}, {0.75f, 0.8f, 0.6f}, {1.0f, 0.7f, 0.0f}}},
        {"Triplets", {{1.f / 3, 1.0f, -0.7f}, {2.f / 3, 0.8f, 0.7f}, {1.0f, 0.7f, 0.0f}}},
        {"Gallop", {{0.125f, 0.6f, -0.5f}, {0.25f, 0.9f, 0.5f}, {0.5f, 0.8f, -0.3f}, {0.625f, 0.5f, 0.6f}, {1.0f, 0.8f, 0.0f}}},
        {"Clave", {{0.1875f, 0.9f, -0.6f}, {0.375f, 0.8f, 0.6f}, {0.625f, 0.8f, -0.3f}, {0.75f, 0.7f, 0.3f}, {1.0f, 0.7f, 0.0f}}},
        {"Speeding up", {{0.4f, 1.0f, -0.6f}, {0.65f, 0.85f, 0.6f}, {0.82f, 0.7f, -0.4f}, {0.92f, 0.55f, 0.4f}, {1.0f, 0.45f, 0.0f}}},
        {"Slowing down", {{0.08f, 0.9f, -0.4f}, {0.18f, 0.8f, 0.4f}, {0.35f, 0.7f, -0.6f}, {0.6f, 0.6f, 0.6f}, {1.0f, 0.5f, 0.0f}}},
        {"Wide stereo", {{0.25f, 0.9f, -1.0f}, {0.5f, 0.9f, 1.0f}, {0.75f, 0.7f, -1.0f}, {1.0f, 0.7f, 1.0f}}},
    };
    return p;
}
struct Div { const char* name; double beats; };
const Div kDivs[] = {
    {"1/64", 0.0625}, {"1/32 triplet", 1.0 / 12}, {"1/32", 0.125}, {"1/16 triplet", 1.0 / 6}, {"1/16", 0.25}, {"1/16 dotted", 0.375},
    {"1/8 triplet", 1.0 / 3}, {"1/8", 0.5}, {"1/8 dotted", 0.75}, {"1/4 triplet", 2.0 / 3}, {"1/4", 1.0}, {"1/4 dotted", 1.5},
    {"1/2 triplet", 4.0 / 3}, {"1/2", 2.0}, {"1/2 dotted", 3.0}, {"1 bar", 4.0}, {"2 bars", 8.0}};
} // namespace

const char* echoModeName(int m) {
    static const char* n[] = {"Digital", "Tape", "Analog", "Ping-pong", "Rhythm", "Reverse", "Shimmer", "Ghost"};
    return n[std::clamp(m, 0, EchoSettings::NumModes - 1)];
}
const char* echoModeDescription(int m) {
    static const char* d[] = {
        "Clean, exact repeats; the filters and drive shape them as they fade.",
        "A tape loop: wow and flutter, warm saturation, repeats that darken, and pitch that glides when the time changes.",
        "A bucket-brigade chip: dark, gritty repeats with a slow drift, like a vintage pedal.",
        "Repeats bounce from left to right.",
        "Several taps in a rhythm (pick the pattern); the whole pattern repeats with the feedback.",
        "Each repeat plays backwards: swells instead of attacks.",
        "Each repeat is pitched again (an octave up by default): echoes climb into the sky.",
        "Repeats smear into a soft reverb-like trail, more with every pass."};
    return d[std::clamp(m, 0, EchoSettings::NumModes - 1)];
}
int echoPatternCount() { return int(patterns().size()); }
const char* echoPatternName(int p) { return patterns()[size_t(std::clamp(p, 0, echoPatternCount() - 1))].name; }
int echoDivisionCount() { return int(sizeof kDivs / sizeof kDivs[0]); }
const char* echoDivisionName(int d) { return kDivs[std::clamp(d, 0, echoDivisionCount() - 1)].name; }
double echoDivisionBeats(int d) { return kDivs[std::clamp(d, 0, echoDivisionCount() - 1)].beats; }

const std::vector<EchoPreset>& echoPresets() {
    static const std::vector<EchoPreset> v = [] {
        std::vector<EchoPreset> p;
        auto div = [](const char* name) { for (int i = 0; i < echoDivisionCount(); ++i) if (std::string(kDivs[i].name) == name) return i; return 7; };
        auto add = [&](const char* name, const char* what, int mode, const char* d, float fb, float lowCut, float highCut, float drive,
                       float mod, float mix) -> EchoPreset& {
            EchoPreset e; e.name = name; e.description = what; e.mix = mix; e.division = div(d);
            e.s.mode = mode; e.s.feedback = fb; e.s.lowCut = lowCut; e.s.highCut = highCut; e.s.drive = drive; e.s.mod = mod;
            p.push_back(e);
            return p.back();
        };
        using E = EchoSettings;
        // the classics
        { auto& e = add("Slapback", "One quick repeat, the rockabilly vocal and guitar sound.", E::Tape, "1/16", 0.05f, 120, 7000, 0.3f, 0.15f, 0.6f);
          e.sync = false; e.s.timeMs = 95; }
        add("Quarter notes", "Clean repeats on the beat.", E::Digital, "1/4", 0.4f, 120, 12000, 0, 0, 0.5f);
        { auto& e = add("Dotted eighth", "The anthem-guitar delay: repeats between the beats, spread a little in stereo.", E::Digital, "1/8 dotted", 0.5f, 150, 9000, 0, 0.05f, 0.55f);
          e.s.spread = 0.06f; }
        add("Tape echo", "Warm, wobbly tape repeats that darken as they fade.", E::Tape, "1/4", 0.55f, 120, 5000, 0.4f, 0.35f, 0.6f);
        add("Worn cassette", "Lo-fi: heavy wow and flutter, dark and saturated.", E::Tape, "1/8 dotted", 0.5f, 250, 2800, 0.7f, 0.85f, 0.6f);
        add("Tape chamber", "Long tape repeats with some smear, for dub and ambient.", E::Tape, "1/4 dotted", 0.7f, 150, 3500, 0.5f, 0.4f, 0.6f).s.diffusion = 0.35f;
        add("Bucket brigade", "A dark vintage pedal with a gentle drift.", E::Analog, "1/4", 0.55f, 100, 3500, 0.35f, 0.3f, 0.6f);
        add("Chorus echo", "Analog repeats with deep, fast drift: echo and chorus at once.", E::Analog, "1/8", 0.4f, 120, 4500, 0.2f, 0.8f, 0.55f).s.modRate = 0.7f;
        add("Ping-pong eighths", "Eighth notes bouncing between the speakers.", E::PingPong, "1/8", 0.55f, 150, 8000, 0, 0.05f, 0.6f);
        add("Wide triplets", "Triplet repeats bouncing left and right.", E::PingPong, "1/8 triplet", 0.5f, 150, 7000, 0.1f, 0.1f, 0.55f);
        add("Gallop", "A galloping multi-tap rhythm across the bar.", E::Rhythm, "1 bar", 0.35f, 150, 9000, 0, 0.05f, 0.55f).s.pattern = 2;
        add("Clave taps", "Taps in a clave rhythm, repeating every bar.", E::Rhythm, "1 bar", 0.4f, 150, 8000, 0.1f, 0.05f, 0.55f).s.pattern = 3;
        add("Bouncing ball", "Taps that speed up like a dropped ball.", E::Rhythm, "1/2", 0.3f, 150, 9000, 0, 0, 0.55f).s.pattern = 4;
        add("Reverse swell", "Each note comes back backwards, swelling into the next.", E::Reverse, "1/2", 0.4f, 150, 8000, 0, 0.1f, 0.65f);
        add("Shimmer octave", "Every repeat an octave higher, sparkling into the distance.", E::Shimmer, "1/4", 0.6f, 300, 9000, 0, 0.1f, 0.6f).s.diffusion = 0.3f;
        { auto& e = add("Fifths ladder", "Repeats climb in fifths.", E::Shimmer, "1/8 dotted", 0.55f, 200, 8000, 0, 0.05f, 0.6f); e.s.pitch = 7; }
        { auto& e = add("Falling", "Each repeat an octave lower, sinking away.", E::Shimmer, "1/4", 0.55f, 60, 7000, 0, 0.05f, 0.6f); e.s.pitch = -12; }
        add("Ghost trails", "Echoes that blur into a soft trail.", E::Ghost, "1/4", 0.65f, 150, 6000, 0, 0.25f, 0.65f).s.diffusion = 0.8f;
        { auto& e = add("Ducked vocal", "Repeats stay out of the way while you play and bloom in the gaps.", E::Digital, "1/4", 0.55f, 200, 8000, 0.1f, 0.1f, 0.8f);
          e.s.duck = 0.8f; }
        // the dramatic ones: long feedback, drive, and echoes poured on into Space (set Space's own preset too)
        { auto& e = add("Dub siren", "Feedback past 100%: the echoes build and roar until the tape saturation holds them. Ride the "
                        "feedback (map it to a macro).", E::Tape, "1/8 dotted", 1.05f, 300, 2500, 0.8f, 0.35f, 0.6f); e.toSpace = 0.3f; }
        { auto& e = add("Infinite tape", "A tape loop that almost never fades: each pass darker and wobblier. Play a phrase and let it "
                        "turn into texture.", E::Tape, "1/2", 0.97f, 150, 3000, 0.5f, 0.5f, 0.65f); e.toSpace = 0.25f; }
        { auto& e = add("Into the void", "Dark dotted-quarter tape echoes falling into the reverb: pair with Space on Abyss or "
                        "Black hole.", E::Tape, "1/4 dotted", 0.75f, 150, 3500, 0.4f, 0.4f, 0.7f); e.toSpace = 0.9f; e.s.diffusion = 0.2f; }
        { auto& e = add("Reverse cathedral", "Backwards bar-long swells poured into the reverb: pair with Space on Cathedral or Heaven.",
                        E::Reverse, "1 bar", 0.55f, 200, 6000, 0, 0.2f, 0.75f); e.toSpace = 0.8f; e.s.diffusion = 0.45f; }
        { auto& e = add("Rising stairs", "Repeats climbing in fifths into a shimmering reverb: pair with Space on Supernova.",
                        E::Shimmer, "1/8 dotted", 0.75f, 250, 9000, 0, 0.1f, 0.65f); e.s.pitch = 7; e.s.diffusion = 0.3f; e.toSpace = 0.6f; }
        { auto& e = add("Galactic ping-pong", "Dotted-quarter repeats flung across the stereo field and into the reverb.",
                        E::PingPong, "1/4 dotted", 0.8f, 150, 7000, 0.15f, 0.3f, 0.65f); e.s.diffusion = 0.3f; e.toSpace = 0.6f; }
        { auto& e = add("Shattered", "Speeding-up taps, gritty and bright, that fall apart into smear.", E::Rhythm, "1/2", 0.65f, 200, 12000,
                        0.6f, 0.2f, 0.65f); e.s.pattern = 4; e.s.diffusion = 0.35f; e.toSpace = 0.3f; }
        { auto& e = add("Reverse dream", "Long reversed repeats with smear: a backwards haze.", E::Reverse, "1 bar", 0.65f, 200, 5000, 0, 0.2f,
                        0.7f); e.s.diffusion = 0.4f; e.toSpace = 0.5f; }
        return p;
    }();
    return v;
}

// ---------------------------------------------------------------- building blocks
void Echo::Line::init(int n) {
    int size = 1;
    while (size < n + 8) size <<= 1;
    buf.assign(size_t(size), 0.f); mask = size - 1; w = 0;
}
float Echo::Line::tapFrac(float d) const {
    d = std::max(d, 1.0f);
    const int i = int(d);
    const float f = d - float(i);
    const float xm1 = tap(std::max(0, i - 1)), x0 = tap(i), x1 = tap(i + 1), x2 = tap(i + 2);
    const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}
float Echo::Allpass::run(float x) {
    const float d = l.tap(len);
    const float v = x + g * d;
    l.push(v);
    return d - g * v;
}
float Echo::PitchShift::run(float x, float ratio) {
    l.push(x);
    phase += (1.f - ratio) / window;
    phase -= std::floor(phase);
    const float p2 = phase + 0.5f - std::floor(phase + 0.5f);
    const float g1 = 0.5f - 0.5f * std::cos(kTwoPi * phase), g2 = 0.5f - 0.5f * std::cos(kTwoPi * p2);
    return g1 * l.tapFrac(phase * window + 2.f) + g2 * l.tapFrac(p2 * window + 2.f);
}

// ---------------------------------------------------------------- set up
void Echo::prepare(double s, int) {
    sr = s;
    for (auto& l : line) l.init(int(8.6 * sr));                    // 4 s, half again for spread, twice for reverse
    for (auto& c : diff) for (auto& a : c) a.l.init(int(0.05 * sr));
    for (auto& p : shift) { p.l.init(int(0.1 * sr)); p.window = float(0.06 * sr); }
    reset();
    set(cur);
    t[0] = t[1] = cur.timeMs * 0.001f * float(sr);
}
void Echo::reset() {
    for (auto& l : line) l.clear();
    for (auto& c : diff) for (auto& a : c) a.l.clear();
    for (auto& p : shift) { p.l.clear(); p.phase = 0; }
    for (int c = 0; c < 2; ++c) { hpS[c] = lp1[c] = lp2[c] = 0; drift[c] = driftTarget[c] = 0; }
    env = 0; revPhase = 0;
}
void Echo::set(const EchoSettings& in) {
    cur = in;
    cur.mode = std::clamp(cur.mode, 0, int(EchoSettings::NumModes) - 1);
    cur.timeMs = std::clamp(cur.timeMs, 1.f, 4000.f);
    cur.spread = std::clamp(cur.spread, -1.f, 1.f);
    cur.feedback = std::clamp(cur.feedback, 0.f, 1.1f);
    cur.lowCut = std::clamp(cur.lowCut, 10.f, 2000.f);
    cur.highCut = std::clamp(cur.highCut, 500.f, 20000.f);
    cur.drive = std::clamp(cur.drive, 0.f, 1.f);
    cur.mod = std::clamp(cur.mod, 0.f, 1.f);
    cur.modRate = std::clamp(cur.modRate, 0.f, 1.f);
    cur.duck = std::clamp(cur.duck, 0.f, 1.f);
    cur.pitch = std::clamp(cur.pitch, -12.f, 12.f);
    cur.pattern = std::clamp(cur.pattern, 0, echoPatternCount() - 1);
    cur.diffusion = std::clamp(cur.diffusion, 0.f, 1.f);
    cur.width = std::clamp(cur.width, 0.f, 1.f);
    const float dg = cur.mode == EchoSettings::Ghost ? 0.35f + 0.4f * cur.diffusion : 0.7f * cur.diffusion;
    static const float ms[4] = {4.7f, 7.3f, 11.9f, 17.1f};
    for (int c = 0; c < 2; ++c)
        for (int k = 0; k < 4; ++k) {
            diff[c][k].len = std::max(1, int(ms[k] * (c ? 1.09f : 1.f) * (cur.mode == EchoSettings::Ghost ? 2.f : 1.f) * 0.001f * float(sr)));
            diff[c][k].g = k % 2 ? -dg : dg;
        }
}

// ---------------------------------------------------------------- run
void Echo::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    const int mode = cur.mode;
    const bool frz = cur.freeze;
    const float sR = float(sr);
    const float target[2] = {cur.timeMs * 0.001f * sR, cur.timeMs * 0.001f * sR * (1.f + 0.5f * cur.spread)};
    const float glide = mode == EchoSettings::Tape ? 0.00003f : mode == EchoSettings::Analog ? 0.0001f : 0.0015f;   // tape glides slowly (pitch bends)
    const float hpK = 1.f - onePole(cur.lowCut, sr);
    const float hc = mode == EchoSettings::Analog ? std::min(cur.highCut, 4500.f) : mode == EchoSettings::Tape ? std::min(cur.highCut, 9000.f) : cur.highCut;
    const float lpK = onePole(hc, sr);
    const bool twoPole = mode == EchoSettings::Analog || mode == EchoSettings::Tape;
    const float fb = frz ? 1.0f : cur.feedback;
    const float sat = (mode == EchoSettings::Tape ? 0.3f : mode == EchoSettings::Analog ? 0.4f : 0.f) + cur.drive * 2.5f;
    const float k = 0.25f + sat;                                     // tanh(k x) / k: near-linear when small, holds runaway feedback
    // wow (slow) and flutter (fast), in samples
    const float rate = 0.3f + 2.2f * cur.modRate;
    const float wowDepth = cur.mod * (mode == EchoSettings::Tape ? 0.004f : mode == EchoSettings::Analog ? 0.0025f : 0.0015f) * sR;
    const float flutDepth = cur.mod * (mode == EchoSettings::Tape ? 0.0004f : 0.f) * sR;
    const float wowInc = kTwoPi * rate / sR, flutInc = kTwoPi * (6.f + 4.f * cur.modRate) / sR;
    const float ratio = std::pow(2.f, cur.pitch / 12.f);
    const float envAtk = 1.f - std::exp(-1.f / (0.005f * sR)), envRel = 1.f - std::exp(-1.f / (0.25f * sR));
    const auto& taps = patterns()[size_t(cur.pattern)].taps;
    for (int s = 0; s < n; ++s) {
        const float xL = frz ? 0.f : inL[s], xR = frz ? 0.f : inR[s];
        const float a = std::max(std::fabs(xL), std::fabs(xR));
        env += (a - env) * (a > env ? envAtk : envRel);
        for (int c = 0; c < 2; ++c) t[c] += (target[c] - t[c]) * glide;
        wow += wowInc; if (wow > kTwoPi) wow -= kTwoPi;
        flutter += flutInc; if (flutter > kTwoPi) flutter -= kTwoPi;
        if (mode == EchoSettings::Analog && (s & 255) == 0)
            for (int c = 0; c < 2; ++c) { noise = noise * 1664525u + 1013904223u; driftTarget[c] = (float(noise >> 8) / 16777216.f - 0.5f) * 2.f; }
        float y[2], loop[2];
        for (int c = 0; c < 2; ++c) {
            drift[c] += (driftTarget[c] - drift[c]) * 0.0004f;
            const float m = wowDepth * (std::sin(wow + (c ? 0.9f : 0.f)) + (mode == EchoSettings::Analog ? drift[c] : 0.f))
                          + flutDepth * std::sin(flutter + (c ? 1.7f : 0.f));
            const float d = std::clamp(t[c] + m + wowDepth + flutDepth + 2.f, 2.f, float(line[c].buf.size()) * 0.5f - 8.f);
            if (mode == EchoSettings::Reverse) {
                // two overlapping grains, each reading the last `d` samples backwards
                const float q1 = revPhase, q2 = revPhase + 0.5f - std::floor(revPhase + 0.5f);
                const float g1 = 0.5f - 0.5f * std::cos(kTwoPi * q1), g2 = 0.5f - 0.5f * std::cos(kTwoPi * q2);
                y[c] = g1 * line[c].tapFrac(2.f * q1 * d + 2.f) + g2 * line[c].tapFrac(2.f * q2 * d + 2.f);
                loop[c] = y[c];
            } else if (mode == EchoSettings::Rhythm) {
                // taps read the mono line (the left one) within one loop time; the loop repeats the whole pattern
                float o = 0;
                for (const auto& tp : taps) {
                    const float v = line[0].tapFrac(std::max(2.f, tp.at * d)) * tp.gain;
                    o += v * (c == 0 ? std::min(1.f, 1.f - tp.pan) : std::min(1.f, 1.f + tp.pan));
                }
                y[c] = o;
                loop[c] = line[0].tapFrac(d);
            } else {
                y[c] = line[c].tapFrac(d);
                loop[c] = y[c];
            }
        }
        if (mode == EchoSettings::Reverse) { revPhase += 1.f / std::max(64.f, t[0]); revPhase -= std::floor(revPhase); }
        // the loop: filters, saturation, smear, pitch, then back in with the input
        float back[2];
        for (int c = 0; c < 2; ++c) {
            float v = loop[c];
            if (!frz) {
                hpS[c] += (v - hpS[c]) * hpK; v -= hpS[c];
                lp1[c] = v + (lp1[c] - v) * lpK; v = lp1[c];
                if (twoPole) { lp2[c] = v + (lp2[c] - v) * lpK; v = lp2[c]; }
            }
            v = std::tanh(v * k) / k;
            if (cur.diffusion > 0.01f || mode == EchoSettings::Ghost) for (auto& ap : diff[c]) v = ap.run(v);
            if (mode == EchoSettings::Shimmer) v = shift[c].run(v, ratio);
            if (mode == EchoSettings::Analog) { noise = noise * 1664525u + 1013904223u; v += (float(noise >> 8) / 16777216.f - 0.5f) * 0.0004f; }
            back[c] = v * fb;
        }
        denorm = -denorm;
        if (mode == EchoSettings::PingPong) {
            line[0].push(0.5f * (xL + xR) + back[1] + denorm);
            line[1].push(back[0] + denorm);
        } else if (mode == EchoSettings::Rhythm) {
            line[0].push(0.5f * (xL + xR) + back[0] + denorm);
            line[1].push(0.f);
        } else {
            line[0].push(xL + back[0] + denorm);
            line[1].push(xR + back[1] + denorm);
        }
        const float dg = 1.f - cur.duck * std::min(1.f, env * 6.f);
        const float l = y[0] * dg, r = y[1] * dg;
        const float mid = 0.5f * (l + r), side = 0.5f * (l - r) * cur.width;
        outL[s] += mid + side;
        outR[s] += mid - side;
    }
}

} // namespace evk
