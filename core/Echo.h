// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - "Echo": a character delay on a send bus (an Evenkeel addition, beside Space; the original synth's own
// effects stay as they were). Eight modes, from a clean digital delay to tape, analog bucket-brigade, ping-pong,
// rhythmic multi-tap, reverse, pitch-shifting shimmer and diffused ghost echoes. Filters, saturation, diffusion and
// (in Shimmer) a pitch shift sit in the feedback loop, so each repeat is changed again; feedback can pass 100% and the
// saturation keeps it bounded. Ducking lowers the echoes while the input plays; freeze loops what's there.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace evk {

struct EchoSettings {
    enum Mode { Digital, Tape, Analog, PingPong, Rhythm, Reverse, Shimmer, Ghost, NumModes };
    int mode = Digital;
    float timeMs = 375;         // left time (1-4000 ms; the processor works it out from the tempo when synced)
    float spread = 0;           // -1..1: the right side's time is this much shorter / longer (up to half)
    float feedback = 0.4f;      // 0-1.1 (over 1: the echoes grow until the saturation holds them)
    float lowCut = 100;         // Hz, in the loop
    float highCut = 9000;       // Hz, in the loop
    float drive = 0.0f;         // 0-1: saturation in the loop (Tape and Analog have some anyway)
    float mod = 0.2f;           // 0-1: wow and flutter / drift
    float modRate = 0.3f;       // 0-1
    float duck = 0.0f;          // 0-1: how far the echoes dip while the input plays
    float pitch = 12;           // Shimmer: semitones per repeat (-12..+12)
    int pattern = 0;            // Rhythm: which tap pattern (echoPatternName)
    float diffusion = 0.0f;     // 0-1: allpass smear in the loop (Ghost uses a lot)
    float width = 1.0f;         // 0-1
    bool freeze = false;        // loop what's there forever, let nothing new in
};
const char* echoModeName(int mode);           // "Digital", "Tape" ...
const char* echoModeDescription(int mode);
int echoPatternCount();
const char* echoPatternName(int pattern);     // "Dotted pair", "Triplets" ...
// tempo divisions for synced times
int echoDivisionCount();
const char* echoDivisionName(int d);          // "1/16", "1/8 dotted", "1/4 triplet", "1 bar" ...
double echoDivisionBeats(int d);              // in quarter notes

struct EchoPreset { std::string name, description; EchoSettings s; bool sync = true; int division = 8; float mix = 0.35f;
                    float toSpace = 0; };   // toSpace: how much goes on into Space (the reverb tab)
const std::vector<EchoPreset>& echoPresets();

class Echo {
public:
    void prepare(double sampleRate, int maxBlock);
    void reset();
    void set(const EchoSettings& s);
    // in: the send bus; the wet echoes are added to outL/outR
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    const EchoSettings& settings() const { return cur; }
private:
    struct Line {
        std::vector<float> buf; int w = 0, mask = 0;
        void init(int len);
        void push(float x) { buf[size_t(w)] = x; w = (w + 1) & mask; }
        float tap(int d) const { return buf[size_t((w - d) & mask)]; }
        float tapFrac(float d) const;
        void clear() { std::fill(buf.begin(), buf.end(), 0.f); }
    };
    struct Allpass { Line l; int len = 1; float g = 0; float run(float x); };
    struct PitchShift {             // two crossfaded grains reading a short line at a changed speed
        Line l; float phase = 0, window = 2400;
        float run(float x, float ratio);
    };
    double sr = 48000;
    EchoSettings cur;
    Line line[2];
    Allpass diff[2][4];
    PitchShift shift[2];
    float t[2]{18000, 18000};          // current times in samples (glide to the target)
    float hpS[2]{}, lp1[2]{}, lp2[2]{}, env = 0;
    float wow = 0, flutter = 0, drift[2]{}, driftTarget[2]{};
    float revPhase = 0;
    uint32_t noise = 12345;
    float denorm = 1e-20f;
};

} // namespace evk
