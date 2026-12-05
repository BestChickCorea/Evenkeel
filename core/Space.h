// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - "Space": a big modern reverb and echo network on a send bus (an Evenkeel addition, not part of the
// original synth's effects, which stay as they were). A 16-line feedback delay network with slowly drifting line
// lengths (no metallic ringing on long tails), input diffusion that sets how fast the sound blooms, an optional
// feedback echo network in front that smears echoes into the tail, filters in the loop, and freeze.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace evk {

struct SpaceSettings {
    enum Mode { Hall, Bloom, Cloud, EchoWash, Abyss, Shimmer, NumModes };
    int mode = Hall;
    float size = 0.5f;          // 0-1: room scale (line lengths)
    float decay = 3.0f;         // seconds to fall 60 dB (0.2-100)
    float predelayMs = 20;      // 0-1000
    float density = 0.7f;       // 0-1: input diffusion (how smeared the attack is)
    float modDepth = 0.4f;      // 0-1: line-length drift (chorus in the tail)
    float modRate = 0.3f;       // 0-1: drift speed (0.05-4 Hz)
    float lowCut = 80;          // Hz, in the loop: the tail loses its lows below this
    float highCut = 8000;       // Hz, in the loop: the tail darkens above this
    float echoMs = 350;         // the echo network (Cloud, Echo wash): echo time
    float echoFeedback = 0.5f;  // 0-0.95 (Shimmer mode: how much of the octave-up tail feeds back)
    float width = 1.0f;         // 0 mono .. 1 full stereo
    bool freeze = false;        // hold the tail forever, take no new input
};
const char* spaceModeName(int mode);           // "Hall", "Bloom", "Cloud", "Echo wash", "Abyss", "Shimmer"
const char* spaceModeDescription(int mode);

struct SpacePreset { std::string name, description; SpaceSettings s; float mix = 0.35f; };
const std::vector<SpacePreset>& spacePresets();

class Space {
public:
    void prepare(double sampleRate, int maxBlock);
    void reset();
    void set(const SpaceSettings& s);           // smoothly: cheap to call every block
    // in: the send bus (stereo); out: the wet signal only (stereo), added to outL/outR
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    const SpaceSettings& settings() const { return cur; }
private:
    struct Line {
        std::vector<float> buf; int w = 0, mask = 0;
        void init(int len);
        void push(float x) { buf[size_t(w)] = x; w = (w + 1) & mask; }
        float tap(int d) const { return buf[size_t((w - d) & mask)]; }
        float tapFrac(float d) const;                    // cubic (Hermite) interpolation
        void clear() { std::fill(buf.begin(), buf.end(), 0.f); }
    };
    struct Allpass { Line l; int len = 1; float g = 0.5f; float run(float x); };
    static constexpr int N = 16;
    double sr = 48000;
    SpaceSettings cur;
    Line pre[2], echo[2];
    Line lines[N];
    Allpass diff[2][8], loopAp[N], echoAp[2][2];
    int nDiff = 4;
    bool loopAllpass = false, echoes = false, echoDirect = false;
    float len[N]{}, gain[N]{}, lp[N]{}, hpS[N]{}, lpK = 0, hpK = 0;
    float rHF[N]{}, rLF[N]{};      // per pass, how much more the highs (above the high cut) and lows (below the low cut) lose
    float phase[N]{}, phInc[N]{}, depth = 0;
    float echoLp[2]{}, echoHpS[2]{};
    float outScale = 0.25f;
    Line shimLine; float shimPhase = 0, shimWin = 2880, shimPrev = 0, shimScale = 0.5f;
public:
    float shimK = 1.0f, shimP = 0.5f;     // shimmer feedback scaling (tuned so every decay length still fades)
private:
    uint32_t noise = 22222;
    float denorm = 1e-20f;
};

} // namespace evk
