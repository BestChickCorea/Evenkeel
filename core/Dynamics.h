// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - dynamics (an Evenkeel addition): a compressor (an FX bus effect, and the master's), a brickwall limiter
// with lookahead for the master, and the master meter (peak, RMS and loudness in LUFS, as broadcast meters measure
// it: ITU-R BS.1770's K-weighting, momentary over 400 ms and short-term over 3 s). Plain C++, no JUCE.
#pragma once
#include <array>
#include <atomic>
#include <vector>

namespace evk {

struct CompSettings {
    float threshold = -18;      // dB
    float ratio = 3;            // 1..20 (20: nearly a limiter)
    float attack = 10;          // ms
    float release = 150;        // ms
    float knee = 6;             // dB (0: hard)
    float makeup = 0;           // dB
    float mix = 1;              // 0..1: the compressed sound against the untouched (parallel compression)
    int keyFilter = 0;          // what the detector hears of its key: 0 all of it, 1 the lows (a kick), 2 the highs
};

// Stereo-linked feed-forward compressor: the louder of the two sides sets the gain for both, so the image stays put.
class Compressor {
public:
    void prepare(double sampleRate);
    void reset();
    void set(const CompSettings& s) { cs = s; }
    void process(float* l, float* r, int n);                     // in place
    void processInto(const float* inL, const float* inR, float* outL, float* outR, int n);   // (out may be in)
    // The gain for each sample (what to multiply every channel by, makeup and mix included), the detector listening to
    // keyA and keyB (the sound itself, or another part's: a sidechain; keyB may be null for a mono key).
    void gains(const float* keyA, const float* keyB, float* gainOut, int n);
    float reduction() const { return maxGr; }                    // the most it turned down in the last block, dB (>= 0)
private:
    CompSettings cs;
    double sr = 48000;
    float kf1 = 0, kf2 = 0;                                      // the key filter's state
    float env = 0;                                               // the gain reduction now, dB
    float level = 0;                                             // the detector's level (linear)
    float maxGr = 0;
};

struct LimiterSettings {
    float drive = 0;            // dB into it
    float ceiling = -0.3f;      // dB: nothing comes out louder
    float release = 50;         // ms
    bool truePeak = false;      // the ceiling in true peak (the peaks between the samples kept under it too)
};

// True peak (ITU-R BS.1770 annex 2): the signal four times oversampled, so the peaks between the samples count too (a
// converter can swing over 0 dB even when no sample does).
class TruePeak {
public:
    void reset() { hist.fill(0.f); at = 0; }
    float process(float x);                                      // the highest |value| among this sample's four
private:
    std::array<float, 12> hist{};
    int at = 0;
};

// Brickwall limiter: it looks 1.5 ms ahead, so it's already turned down when a peak arrives, then lets go over the
// release time. The output never goes over the ceiling. Delays the sound by its lookahead.
class Limiter {
public:
    void prepare(double sampleRate);
    void reset();
    void set(const LimiterSettings& s) { ls = s; }
    void process(float* l, float* r, int n);                     // in place
    float reduction() const { return maxGr; }                    // dB (>= 0), the last block's most
    int latency() const { return look; }
private:
    LimiterSettings ls;
    double sr = 48000;
    int look = 72, pos = 0;
    std::vector<float> dl, dr, need;                             // the delayed sound, and the gain each sample needs
    std::vector<float> win;                                      // (min over the lookahead: a sliding window)
    float gain = 1, maxGr = 0;
    std::array<TruePeak, 2> tp;
};

// The master meter: peak and RMS per side, and loudness. Fed on the audio thread, read anywhere.
class MasterMeter {
public:
    void prepare(double sampleRate);
    void reset();
    void process(const float* l, const float* r, int n);
    // peak (falling back at 20 dB/s) and RMS per side (linear), momentary and short-term loudness (LUFS; silence as -70)
    std::array<std::atomic<float>, 2> peak{}, rms{};
    std::atomic<float> momentary{-70.f}, shortTerm{-70.f};
    std::array<std::atomic<int>, 2> overs{};                     // samples at or over full scale per side, counted up (clip lights)
    // since the last reset (EBU R128): integrated loudness (gated), loudness range (LU), the highest true peak (linear)
    std::atomic<float> integrated{-70.f}, range{0.f}, truePeakMax{0.f};
    std::array<std::atomic<float>, 2> truePeak{};               // per side, falling back like the peaks
    std::atomic<float> correlation{1.f};                         // how alike left and right are: +1 mono, 0 unrelated, -1 opposed
    std::atomic<bool> resetLoudness{false};                      // set it: the integrated measure starts again
private:
    void integrate(double energy400, double energy3s);
    static constexpr int kBins = 800;                            // -70 .. +10 LUFS in 0.1 dB steps
    std::array<double, kBins> intE{}, lraE{};
    std::array<int, kBins> intN{}, lraN{};
    std::array<TruePeak, 2> tp;
    double sLR = 0, sLL = 0, sRR = 0, corrCoef = 0;
    struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
                    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    double sr = 48000;
    std::array<Biquad, 2> pre, rlb;                             // K-weighting, per side
    double ms[2]{}, rmsCoef = 0;
    double blockSum = 0; int blockFill = 0, blockLen = 4800;     // 100 ms blocks of K-weighted energy
    std::array<double, 30> blocks{}; int blockAt = 0, blocksHad = 0;
};

} // namespace evk
