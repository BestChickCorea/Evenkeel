// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Space.h"
#include <algorithm>
#include <cmath>

namespace evk {

namespace {
constexpr float kTwoPi = 6.28318530718f;
// line lengths at size 0.5 (ms): spread out and mutually far from simple ratios, so the modes don't pile up
constexpr float kBase[16] = {29.7f, 34.3f, 37.9f, 43.1f, 47.3f, 53.9f, 59.1f, 64.7f,
                             71.3f, 76.9f, 83.9f, 89.1f, 97.3f, 103.7f, 109.9f, 117.1f};
struct ModeShape {
    std::array<float, 8> diffMs; int stages; float diffG0, diffGk, diffScale;
    bool loopAp, echoes, echoDirect; float sizeMul;
};
const ModeShape kModes[SpaceSettings::NumModes] = {
    // Hall: a short diffuser, a clear attack
    {{4.7f, 3.6f, 12.7f, 9.3f, 17.3f, 6.1f, 0, 0}, 6, 0.45f, 0.30f, 1.0f, false, false, false, 1.0f},
    // Bloom: a long chain of diffusers, so the sound swells up instead of starting at once
    {{13.1f, 23.7f, 31.3f, 41.9f, 53.3f, 61.7f, 74.9f, 87.1f}, 8, 0.55f, 0.20f, 1.0f, true, false, false, 1.0f},
    // Cloud: echoes smeared by allpasses, fed into a dense tail
    {{7.1f, 11.3f, 17.9f, 23.3f, 29.9f, 37.7f, 0, 0}, 6, 0.5f, 0.25f, 1.0f, true, true, false, 1.0f},
    // Echo wash: clear ping-pong echoes, each repeat feeding the reverb
    {{3.1f, 4.9f, 7.3f, 11.1f, 0, 0, 0, 0}, 4, 0.4f, 0.3f, 1.0f, false, true, true, 1.0f},
    // Abyss: everything larger and denser
    {{9.7f, 17.3f, 26.9f, 33.1f, 47.3f, 58.7f, 71.1f, 89.3f}, 8, 0.55f, 0.2f, 1.2f, true, false, false, 1.7f},
    // Shimmer: a large blooming tail with its own sound an octave up fed back in, so it rises as it rings
    {{9.1f, 15.3f, 23.9f, 31.7f, 41.3f, 52.9f, 0, 0}, 6, 0.5f, 0.25f, 1.0f, true, false, false, 1.3f},
};
inline float onePoleCoef(double hz, double sr) { return float(std::exp(-2.0 * M_PI * std::clamp(hz, 5.0, sr * 0.45) / sr)); }
} // namespace

const char* spaceModeName(int m) {
    static const char* n[] = {"Hall", "Bloom", "Cloud", "Echo wash", "Abyss", "Shimmer"};
    return n[std::clamp(m, 0, SpaceSettings::NumModes - 1)];
}
const char* spaceModeDescription(int m) {
    static const char* d[] = {
        "A natural space with a clear attack: rooms, halls, cathedrals.",
        "The sound swells in slowly before it fades: pads and strings bloom into the tail.",
        "Echoes that blur into a dense cloud; the echo controls set their spacing and how many.",
        "Clear echoes bouncing left and right, each one washing into the reverb.",
        "Everything huge and dense: endless dark tails for drones and ambient.",
        "The tail is fed back an octave up, so it rises and glows as it rings; the Echoes knob sets how much."};
    return d[std::clamp(m, 0, SpaceSettings::NumModes - 1)];
}

const std::vector<SpacePreset>& spacePresets() {
    static const std::vector<SpacePreset> p = [] {
        std::vector<SpacePreset> v;
        auto add = [&](const char* name, const char* what, int mode, float size, float decay, float pre, float dens, float mod,
                       float rate, float lowCut, float highCut, float echoMs, float fb, float mix) {
            SpacePreset x; x.name = name; x.description = what; x.mix = mix;
            x.s.mode = mode; x.s.size = size; x.s.decay = decay; x.s.predelayMs = pre; x.s.density = dens; x.s.modDepth = mod;
            x.s.modRate = rate; x.s.lowCut = lowCut; x.s.highCut = highCut; x.s.echoMs = echoMs; x.s.echoFeedback = fb;
            v.push_back(x);
        };
        using S = SpaceSettings;
        // natural spaces
        add("Small room", "A tight, natural room that glues drums and plucks together.", S::Hall, 0.25f, 0.9f, 3, 0.85f, 0.2f, 0.3f, 120, 10000, 350, 0.5f, 0.45f);
        add("Big drums", "A punchy hall with the lows kept out of the tail.", S::Hall, 0.55f, 1.8f, 8, 0.8f, 0.25f, 0.3f, 180, 10000, 350, 0.5f, 0.55f);
        add("Concert hall", "A warm, full hall that wraps keys and strings.", S::Hall, 0.7f, 3.2f, 12, 0.85f, 0.35f, 0.3f, 90, 8000, 350, 0.5f, 0.6f);
        add("Bright plate", "Dense and shiny, no audible room: vocals and leads.", S::Hall, 0.4f, 2.6f, 0, 1.0f, 0.5f, 0.45f, 150, 13000, 350, 0.5f, 0.6f);
        add("Cathedral", "Stone and air: nine seconds of slightly dark decay.", S::Hall, 0.95f, 9.0f, 20, 0.9f, 0.45f, 0.25f, 70, 6500, 350, 0.5f, 0.7f);
        // blooming
        add("Slow bloom", "Chords swell into the reverb rather than starting it.", S::Bloom, 0.75f, 8.0f, 10, 0.95f, 0.55f, 0.3f, 90, 7000, 350, 0.5f, 0.75f);
        add("Endless pad", "Three quarters of a minute of moving tail: hold a chord, let go, listen.", S::Bloom, 1.0f, 45.0f, 20, 1.0f, 0.65f, 0.2f, 100, 5500, 350, 0.5f, 0.7f);
        add("Ghost choir", "A blooming tail with deep, slow drift that sounds almost sung.", S::Bloom, 0.85f, 18.0f, 15, 0.95f, 1.0f, 0.45f, 150, 6000, 350, 0.5f, 0.7f);
        add("Tidal", "Huge and slowly swaying, like the sea pulling the sound back and forth.", S::Bloom, 0.9f, 25.0f, 0, 1.0f, 0.8f, 0.08f, 80, 4500, 350, 0.5f, 0.7f);
        // clouds of echoes
        add("Cloud nine", "Echoes melting into a soft, endless cloud.", S::Cloud, 0.85f, 16.0f, 10, 0.95f, 0.6f, 0.3f, 100, 7000, 300, 0.65f, 0.65f);
        add("Rain on glass", "Fast scattered echoes over a bright, shimmering tail.", S::Cloud, 0.5f, 6.0f, 0, 0.8f, 0.8f, 0.55f, 180, 11000, 110, 0.75f, 0.65f);
        add("Lo-fi space", "Warbling, dark and wobbly, like a worn tape.", S::Cloud, 0.4f, 3.0f, 5, 0.7f, 1.0f, 0.85f, 300, 2800, 90, 0.5f, 0.6f);
        add("Galaxy", "Long echoes spinning out into forty seconds of cloud.", S::Cloud, 1.0f, 40.0f, 30, 1.0f, 0.7f, 0.2f, 120, 6000, 520, 0.85f, 0.6f);
        // echoes into reverb
        add("Tape echo wash", "Echoes that dissolve into reverb as they fade.", S::EchoWash, 0.55f, 5.0f, 0, 0.8f, 0.55f, 0.35f, 120, 4500, 375, 0.7f, 0.65f);
        add("Dub chamber", "Long dark repeats bouncing between the speakers into a chamber.", S::EchoWash, 0.5f, 4.0f, 0, 0.7f, 0.45f, 0.3f, 200, 2800, 500, 0.82f, 0.7f);
        // vast
        add("Abyss", "Over a minute of dark ocean.", S::Abyss, 1.0f, 70.0f, 10, 1.0f, 0.6f, 0.15f, 90, 4000, 350, 0.5f, 0.75f);
        add("Black hole", "Nothing escapes: a near-infinite, very dark tail.", S::Abyss, 0.95f, 100.0f, 30, 1.0f, 0.85f, 0.1f, 150, 2200, 350, 0.5f, 0.75f);
        add("Starfield", "Huge but bright, glittering with fast drift.", S::Abyss, 0.9f, 30.0f, 10, 0.95f, 0.75f, 0.7f, 200, 11000, 350, 0.5f, 0.8f);
        add("Event horizon", "Infinite and slowly churning: every note you play joins it.", S::Abyss, 1.0f, 100.0f, 0, 1.0f, 1.0f, 0.05f, 60, 6000, 350, 0.5f, 0.7f);
        // shimmer
        add("Heaven", "The tail rises an octave as it rings: a glowing halo over everything.", S::Shimmer, 0.85f, 14.0f, 10, 0.95f, 0.5f, 0.3f, 250, 9000, 350, 0.5f, 0.75f);
        add("Cathedral of light", "A vast stone room with a soft octave shimmer in the air.", S::Shimmer, 0.95f, 22.0f, 30, 0.95f, 0.4f, 0.2f, 200, 7000, 350, 0.4f, 0.7f);
        add("Supernova", "Forty seconds of shimmering, ever-rising light. Play slow chords.", S::Shimmer, 1.0f, 40.0f, 20, 1.0f, 0.7f, 0.25f, 300, 12000, 350, 0.7f, 0.55f);
        return v;
    }();
    return p;
}

// ---------------------------------------------------------------- building blocks
void Space::Line::init(int n) {
    int size = 1;
    while (size < n + 8) size <<= 1;
    buf.assign(size_t(size), 0.f); mask = size - 1; w = 0;
}
float Space::Line::tapFrac(float d) const {
    d = std::max(d, 1.0f);
    const int i = int(d);
    const float f = d - float(i);
    const float xm1 = tap(i - 1 < 0 ? 0 : i - 1), x0 = tap(i), x1 = tap(i + 1), x2 = tap(i + 2);
    const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}
float Space::Allpass::run(float x) {
    const float d = l.tap(len);
    const float v = x + g * d;
    l.push(v);
    return d - g * v;
}

// ---------------------------------------------------------------- set up
void Space::prepare(double s, int) {
    sr = s;
    const int lineMax = int(0.62 * sr);                   // longest line at the largest size, plus drift
    for (auto& l : lines) l.init(lineMax);
    for (auto& p : pre) p.init(int(1.05 * sr));
    for (auto& e : echo) e.init(int(2.1 * sr));
    for (auto& c : diff) for (auto& a : c) a.l.init(int(0.25 * sr));
    for (auto& a : loopAp) a.l.init(int(0.04 * sr));
    for (auto& c : echoAp) for (auto& a : c) a.l.init(int(0.05 * sr));
    shimLine.init(int(0.12 * sr)); shimWin = float(0.07 * sr);
    for (int i = 0; i < N; ++i) {
        phase[i] = kTwoPi * std::fmod(0.37f + float(i) * 0.6180339f, 1.0f);
        len[i] = kBase[i] * 0.001f * float(sr);
    }
    reset();
    set(cur);
    for (int i = 0; i < N; ++i) len[i] = std::clamp(kBase[i] * (0.3f + 2.2f * cur.size) * 0.001f * float(sr), 8.f, float(lineMax - 16));
}
void Space::reset() {
    for (auto& l : lines) l.clear();
    for (auto& p : pre) p.clear();
    for (auto& e : echo) e.clear();
    for (auto& c : diff) for (auto& a : c) a.l.clear();
    for (auto& a : loopAp) a.l.clear();
    for (auto& c : echoAp) for (auto& a : c) a.l.clear();
    std::fill(std::begin(lp), std::end(lp), 0.f);
    std::fill(std::begin(hpS), std::end(hpS), 0.f);
    echoLp[0] = echoLp[1] = echoHpS[0] = echoHpS[1] = 0;
    shimLine.clear(); shimPhase = 0; shimPrev = 0;
}
void Space::set(const SpaceSettings& in) {
    cur = in;
    cur.mode = std::clamp(cur.mode, 0, int(SpaceSettings::NumModes) - 1);
    cur.size = std::clamp(cur.size, 0.f, 1.f);
    cur.decay = std::clamp(cur.decay, 0.2f, 100.f);
    cur.predelayMs = std::clamp(cur.predelayMs, 0.f, 1000.f);
    cur.density = std::clamp(cur.density, 0.f, 1.f);
    cur.modDepth = std::clamp(cur.modDepth, 0.f, 1.f);
    cur.modRate = std::clamp(cur.modRate, 0.f, 1.f);
    cur.lowCut = std::clamp(cur.lowCut, 10.f, 2000.f);
    cur.highCut = std::clamp(cur.highCut, 500.f, 20000.f);
    cur.echoMs = std::clamp(cur.echoMs, 10.f, 2000.f);
    cur.echoFeedback = std::clamp(cur.echoFeedback, 0.f, 0.95f);
    cur.width = std::clamp(cur.width, 0.f, 1.f);
    const ModeShape& m = kModes[cur.mode];
    const float scale = (0.3f + 2.2f * cur.size) * m.sizeMul;
    // the diffusers (left and right a little apart, for width)
    nDiff = m.stages;
    const float dg = std::min(0.78f, m.diffG0 + m.diffGk * cur.density);
    for (int c = 0; c < 2; ++c)
        for (int k = 0; k < 8; ++k) {
            auto& a = diff[c][k];
            a.len = std::clamp(int(m.diffMs[size_t(k)] * (0.5f + cur.size) * m.diffScale * (c ? 1.071f : 1.f) * 0.001f * float(sr)), 1,
                               int(a.l.buf.size()) - 8);
            a.g = (k % 2 ? -dg : dg) * (cur.density > 0.02f ? 1.f : 0.f);
        }
    loopAllpass = m.loopAp; echoes = m.echoes; echoDirect = m.echoDirect;
    for (int i = 0; i < N; ++i) {
        loopAp[i].len = std::clamp(int((3.1f + 0.71f * float(i)) * (0.5f + cur.size) * 0.001f * float(sr)), 1, int(loopAp[i].l.buf.size()) - 8);
        loopAp[i].g = 0.35f + 0.25f * cur.density;
        // the decay: each line loses its share of 60 dB over `decay` seconds (its own length plus its loop allpass)
        const float target = std::clamp(kBase[i] * scale * 0.001f * float(sr), 8.f, float(lines[i].buf.size()) - 0.005f * float(sr) - 16.f);
        const float total = target + (loopAllpass ? float(loopAp[i].len) : 0.f);
        gain[i] = cur.freeze ? 1.f : float(std::pow(10.0, -3.0 * total / (double(cur.decay) * 1.14 * sr)));
        // absorption: above the high cut the tail lasts a third of the decay, below the low cut half of it; in between
        // it rings the whole decay (filters that took a slice on every pass would thin the tail out long before that)
        auto g = [&](double t60) { return std::pow(10.0, -3.0 * total / (t60 * 1.14 * sr)); };
        rHF[i] = cur.freeze ? 1.f : float(g(cur.decay * 0.33) / g(cur.decay));
        rLF[i] = cur.freeze ? 1.f : float(g(cur.decay * 0.5) / g(cur.decay));
    }
    for (int c = 0; c < 2; ++c) {
        echoAp[c][0].len = int((11.3f + 2.f * float(c)) * 0.001f * float(sr)); echoAp[c][0].g = 0.6f;
        echoAp[c][1].len = int((17.9f + 3.f * float(c)) * 0.001f * float(sr)); echoAp[c][1].g = -0.6f;
    }
    lpK = onePoleCoef(cur.highCut, sr);
    hpK = 1.f - onePoleCoef(cur.lowCut, sr);
    depth = cur.modDepth * 0.0045f * float(sr);
    const float rateHz = 0.05f * std::pow(80.f, cur.modRate);
    for (int i = 0; i < N; ++i)
        phInc[i] = kTwoPi * rateHz * (0.6f + 0.8f * std::fmod(float(i) * 0.6180339f, 1.0f)) / float(sr);
    // the return at 100% comes back about as loud as what's sent (a long tail a little louder, a short room a little quieter)
    // the octave fed back: scaled down for long tails (which hold more energy), so it stays below runaway at any decay
    shimScale = shimK * std::pow(std::max(1.f, cur.decay), -shimP);
    outScale = 0.70f * std::pow(std::clamp(cur.decay / 2.5f, 0.2f, 40.f), -0.12f);
}

// ---------------------------------------------------------------- run
void Space::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    const ModeShape& m = kModes[cur.mode];
    const float scale = (0.3f + 2.2f * cur.size) * m.sizeMul;
    float target[N];
    for (int i = 0; i < N; ++i)
        target[i] = std::clamp(kBase[i] * scale * 0.001f * float(sr), 8.f, float(lines[i].buf.size()) - depth - 16.f);
    const float slew = 0.02f;                                   // line lengths glide (like tape) when the size moves
    const int preLen = std::max(1, int(cur.predelayMs * 0.001f * float(sr)));
    const float echoLen = cur.echoMs * 0.001f * float(sr);
    const float fb = cur.echoFeedback;
    const bool frz = cur.freeze;
    const float eLpK = onePoleCoef(std::min(cur.highCut * 1.5f, 16000.f), sr), eHpK = 1.f - onePoleCoef(std::max(cur.lowCut, 60.f), sr);
    for (int s = 0; s < n; ++s) {
        float x[2] = {frz ? 0.f : inL[s], frz ? 0.f : inR[s]};
        float direct[2] = {0, 0};
        for (int c = 0; c < 2; ++c) { pre[c].push(x[c]); x[c] = pre[c].tap(preLen); }
        if (echoes) {
            const float e0 = echo[0].tapFrac(echoLen), e1 = echo[1].tapFrac(echoLen * (m.echoDirect ? 1.f : 1.013f));
            const float ein[2] = {m.echoDirect ? e1 : 0.75f * e0 + 0.25f * e1, m.echoDirect ? e0 : 0.75f * e1 + 0.25f * e0};   // ping-pong or a little cross
            for (int c = 0; c < 2; ++c) {
                float v = ein[c];
                echoLp[c] = v + (echoLp[c] - v) * eLpK; v = echoLp[c];
                echoHpS[c] += (v - echoHpS[c]) * eHpK; v -= echoHpS[c];
                if (!m.echoDirect) { v = echoAp[c][0].run(v); v = echoAp[c][1].run(v); }   // each repeat more smeared
                echo[c].push((m.echoDirect ? (c == 0 ? 0.5f * (x[0] + x[1]) : 0.f) : x[c]) + std::tanh(fb * v * 1.1f) / 1.1f);   // ping-pong: input on the left
                direct[c] = c == 0 ? e0 : e1;
            }
            x[0] = 0.5f * x[0] + direct[0];
            x[1] = 0.5f * x[1] + direct[1];
        }
        if (cur.mode == SpaceSettings::Shimmer) {                // the last output, an octave up, back in
            shimLine.push(shimPrev);
            shimPhase -= 1.f / shimWin;                          // ratio 2: the read point closes in one sample per sample
            shimPhase -= std::floor(shimPhase);
            const float p2 = shimPhase + 0.5f - std::floor(shimPhase + 0.5f);
            const float up = (0.5f - 0.5f * std::cos(kTwoPi * shimPhase)) * shimLine.tapFrac(shimPhase * shimWin + 2.f)
                           + (0.5f - 0.5f * std::cos(kTwoPi * p2)) * shimLine.tapFrac(p2 * shimWin + 2.f);
            const float fbk = std::tanh(up * cur.echoFeedback * shimScale);
            x[0] += fbk; x[1] += fbk;
        }
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < nDiff; ++k) x[c] = diff[c][k].run(x[c]);
        float o[N], h[N];
        for (int i = 0; i < N; ++i) {
            len[i] += std::clamp(target[i] - len[i], -slew, slew);
            float v = lines[i].tapFrac(len[i] + depth * std::sin(phase[i]));
            phase[i] += phInc[i];
            if (phase[i] > kTwoPi) phase[i] -= kTwoPi;
            if (!frz) {
                lp[i] = v + (lp[i] - v) * lpK;                   // the part below the high cut ...
                v = lp[i] + (v - lp[i]) * rHF[i];                // ... rings on; the highs decay faster
                hpS[i] += (v - hpS[i]) * hpK;                    // the part below the low cut decays faster too
                v = (v - hpS[i]) + hpS[i] * rLF[i];
            }
            if (loopAllpass) v = loopAp[i].run(v);
            o[i] = v * gain[i];
            h[i] = o[i];
        }
        // 16-point Hadamard mixing (orthogonal once scaled by 1/4): every line feeds every other
        for (int st = 1; st < N; st <<= 1)
            for (int i = 0; i < N; i += 2 * st)
                for (int j = i; j < i + st; ++j) { const float a = h[j], b = h[j + st]; h[j] = a + b; h[j + st] = a - b; }
        denorm = -denorm;
        for (int i = 0; i < N; ++i) {
            const float inj = (i & 1 ? x[1] : x[0]) * ((i >> 1) & 1 ? -0.35f : 0.35f);
            lines[i].push(h[i] * 0.25f + inj + denorm);
        }
        float l = 0, r = 0;
        for (int i = 0; i < N; i += 2) { const float sg = (i >> 1) & 1 ? -1.f : 1.f; l += o[i] * sg; r += o[i + 1] * sg; }
        shimPrev = 0.5f * (l + r) * 0.32f;                       // (at the old output scale, so the shimmer amount is independent of it)
        l *= outScale; r *= outScale;
        if (echoDirect) { l += 0.5f * direct[0]; r += 0.5f * direct[1]; }
        const float mid = 0.5f * (l + r), side = 0.5f * (l - r) * cur.width;
        outL[s] += mid + side;
        outR[s] += mid - side;
    }
}

} // namespace evk
