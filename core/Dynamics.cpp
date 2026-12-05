// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Dynamics.h"
#include <algorithm>
#include <cmath>

namespace evk {
namespace {
inline float toDb(float x) { return 20.f * std::log10(std::max(x, 1e-9f)); }
inline float fromDb(float d) { return std::pow(10.f, d / 20.f); }
inline float coef(double ms, double sr) { return ms <= 0 ? 0.f : float(std::exp(-1.0 / (0.001 * ms * sr))); }
}

// ---------------------------------------------------------------- compressor
void Compressor::prepare(double s) { sr = s; reset(); }
void Compressor::reset() { env = 0; level = 0; maxGr = 0; kf1 = kf2 = 0; }

void Compressor::process(float* l, float* r, int n) { processInto(l, r, l, r, n); }

void Compressor::processInto(const float* inL, const float* inR, float* outL, float* outR, int n) {
    float g[256];
    for (int off = 0; off < n; off += 256) {
        const int m = std::min(256, n - off);
        gains(inL + off, inR + off, g, m);
        for (int i = 0; i < m; ++i) { outL[off + i] = inL[off + i] * g[i]; outR[off + i] = inR[off + i] * g[i]; }
    }
}

void Compressor::gains(const float* keyA, const float* keyB, float* gOut, int n) {
    const float T = cs.threshold, R = std::max(1.f, cs.ratio), W = std::max(0.f, cs.knee);
    const float at = coef(std::max(0.05f, cs.attack), sr), rt = coef(std::max(5.f, cs.release), sr);
    const float makeup = fromDb(cs.makeup), wet = std::clamp(cs.mix, 0.f, 1.f), dry = 1.f - wet;
    // the key filter: two one-pole stages, low-pass at 150 Hz (the kick) or high-pass at 2 kHz
    const float pLo = float(std::exp(-6.283185307 * 150.0 / sr)), pHi = float(std::exp(-6.283185307 * 2000.0 / sr));
    float most = 0;
    for (int i = 0; i < n; ++i) {
        const float a = keyA[i], b = keyB != nullptr ? keyB[i] : keyA[i];
        float k;
        if (cs.keyFilter == 1) {
            const float x = 0.5f * (a + b);
            kf1 = (1 - pLo) * x + pLo * kf1; kf2 = (1 - pLo) * kf1 + pLo * kf2;
            k = std::fabs(kf2) * 2.f;                            // (two poles at 150 Hz take about 6 dB off a kick's body)
        } else if (cs.keyFilter == 2) {
            const float x = 0.5f * (a + b);
            kf1 = (1 - pHi) * x + pHi * kf1; const float h1 = x - kf1;
            kf2 = (1 - pHi) * h1 + pHi * kf2;
            k = std::fabs(h1 - kf2);
        } else k = std::max(std::fabs(a), std::fabs(b));
        // the level: the peak, held and let go at the release rate (so a steady tone reads steady, not its every cycle)
        level = std::max(k, level * rt);
        const float x = toDb(level);
        // the gain computer, with a soft knee W dB wide around the threshold
        float y;
        if (2.f * (x - T) < -W) y = x;
        else if (W > 0 && 2.f * std::fabs(x - T) <= W) { const float d = x - T + W / 2; y = x + (1.f / R - 1.f) * d * d / (2.f * W); }
        else y = T + (x - T) / R;
        const float gr = std::max(0.f, x - y);
        env = gr > env ? at * env + (1.f - at) * gr : rt * env + (1.f - rt) * gr;   // attack while it turns down, release after
        most = std::max(most, env);
        gOut[i] = dry + fromDb(-env) * makeup * wet;
    }
    maxGr = most;
}

// ---------------------------------------------------------------- limiter
void Limiter::prepare(double s) {
    sr = s;
    look = std::max(8, int(0.0015 * sr));
    dl.assign(size_t(look), 0.f); dr.assign(size_t(look), 0.f); need.assign(size_t(look), 1.f);
    reset();
}
void Limiter::reset() {
    std::fill(dl.begin(), dl.end(), 0.f); std::fill(dr.begin(), dr.end(), 0.f); std::fill(need.begin(), need.end(), 1.f);
    pos = 0; gain = 1; maxGr = 0;
    for (auto& t : tp) t.reset();
}

void Limiter::process(float* l, float* r, int n) {
    if (dl.empty()) prepare(sr);
    const float drive = fromDb(ls.drive), ceil = fromDb(std::min(0.f, ls.ceiling));
    const float rel = coef(std::max(1.f, ls.release), sr);
    const float att = coef(0.0015 * 1000.0 / 5.0, sr);                // reaches the gain needed well within the lookahead
    float most = 0;
    for (int i = 0; i < n; ++i) {
        const float a = l[i] * drive, b = r[i] * drive;
        const float pk = ls.truePeak ? std::max(tp[0].process(a), tp[1].process(b)) : std::max(std::fabs(a), std::fabs(b));
        // the gain this sample needs, then the least gain any sample in the lookahead needs
        need[size_t(pos)] = pk > ceil ? ceil / pk : 1.f;
        float target = 1.f;
        for (float v : need) target = std::min(target, v);
        gain = target < gain ? att * gain + (1.f - att) * target : rel * gain + (1.f - rel) * target;
        gain = std::min(gain, 1.f);
        const float oa = dl[size_t(pos)], ob = dr[size_t(pos)];
        dl[size_t(pos)] = a; dr[size_t(pos)] = b;
        if (++pos >= look) pos = 0;
        // the delayed sound at that gain; never over the ceiling (a hard stop for anything the smoothing missed)
        l[i] = std::clamp(oa * gain, -ceil, ceil);
        r[i] = std::clamp(ob * gain, -ceil, ceil);
        most = std::max(most, -toDb(gain));
    }
    maxGr = most;
}

// ---------------------------------------------------------------- true peak
namespace {
// a 48-tap windowed-sinc interpolator, four phases of 12 (each phase summing to 1)
struct TpTaps {
    float h[4][12];
    TpTaps() {
        const double pi = 3.14159265358979323846;
        double f[48];
        for (int m = 0; m < 48; ++m) {
            const double t = (m - 23.5) / 4.0;
            const double sinc = std::abs(t) < 1e-9 ? 1.0 : std::sin(pi * t) / (pi * t);
            const double w = 0.5 - 0.5 * std::cos(2 * pi * (m + 0.5) / 48.0);      // Hann
            f[m] = sinc * w;
        }
        for (int p = 0; p < 4; ++p) {
            double sum = 0;
            for (int k = 0; k < 12; ++k) sum += f[4 * k + p];
            for (int k = 0; k < 12; ++k) h[p][k] = float(f[4 * k + p] / sum);
        }
    }
};
const TpTaps& taps() { static const TpTaps t; return t; }
}

float TruePeak::process(float x) {
    hist[size_t(at)] = x;
    const auto& t = taps();
    float most = 0;
    for (int p = 0; p < 4; ++p) {
        float y = 0;
        for (int k = 0; k < 12; ++k) y += t.h[p][k] * hist[size_t((at - k + 12) % 12)];
        most = std::max(most, std::fabs(y));
    }
    at = (at + 1) % 12;
    return most;
}

// ---------------------------------------------------------------- the master meter
void MasterMeter::prepare(double s) {
    sr = s;
    // BS.1770 K-weighting: a high shelf (+4 dB above ~1.7 kHz, the head's effect) then a high-pass (~38 Hz)
    const double pi = 3.14159265358979323846;
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(pi * f0 / sr), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        for (auto& f : pre) {
            f.b0 = (Vh + Vb * K / Q + K * K) / a0; f.b1 = 2.0 * (K * K - Vh) / a0; f.b2 = (Vh - Vb * K / Q + K * K) / a0;
            f.a1 = 2.0 * (K * K - 1.0) / a0; f.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(pi * f0 / sr), a0 = 1.0 + K / Q + K * K;
        for (auto& f : rlb) { f.b0 = 1; f.b1 = -2; f.b2 = 1; f.a1 = 2.0 * (K * K - 1.0) / a0; f.a2 = (1.0 - K / Q + K * K) / a0; }
    }
    rmsCoef = std::exp(-1.0 / (0.3 * sr));                       // RMS over about 300 ms
    corrCoef = std::exp(-1.0 / (0.3 * sr));
    blockLen = std::max(1, int(0.1 * sr));
    reset();
}

void MasterMeter::reset() {
    for (auto& f : pre) f.z1 = f.z2 = 0;
    for (auto& f : rlb) f.z1 = f.z2 = 0;
    ms[0] = ms[1] = 0; blockSum = 0; blockFill = 0; blocks.fill(0); blockAt = 0; blocksHad = 0;
    peak[0] = peak[1] = 0; rms[0] = rms[1] = 0; momentary = -70.f; shortTerm = -70.f; overs[0] = 0; overs[1] = 0;
    intE.fill(0); lraE.fill(0); intN.fill(0); lraN.fill(0);
    integrated = -70.f; range = 0.f; truePeakMax = 0.f; truePeak[0] = 0; truePeak[1] = 0;
    for (auto& t : tp) t.reset();
    sLR = sLL = sRR = 0; correlation = 1.f;
}

void MasterMeter::process(const float* l, const float* r, int n) {
    // peaks fall back at 20 dB a second (meter ballistics here, so any number of meters can read them)
    const float fall = std::pow(10.f, -float(n) / float(sr));
    float pk[2] = {peak[0].load(std::memory_order_relaxed) * fall, peak[1].load(std::memory_order_relaxed) * fall};
    float tpk[2] = {truePeak[0].load(std::memory_order_relaxed) * fall, truePeak[1].load(std::memory_order_relaxed) * fall};
    float tpMost = truePeakMax.load(std::memory_order_relaxed);
    if (resetLoudness.exchange(false)) {
        intE.fill(0); lraE.fill(0); intN.fill(0); lraN.fill(0);
        integrated = -70.f; range = 0.f; tpMost = 0;
        blocks.fill(0); blocksHad = 0; blockSum = 0; blockFill = 0;   // (a fresh start: nothing of what came before)
    }
    int over[2] = {0, 0};
    for (int i = 0; i < n; ++i) {
        const float x[2] = {l[i], r[i]};
        double k = 0;
        for (int c = 0; c < 2; ++c) {
            const float a = std::fabs(x[c]);
            pk[c] = std::max(pk[c], a);
            const float t = tp[size_t(c)].process(x[c]);
            tpk[c] = std::max(tpk[c], t); tpMost = std::max(tpMost, t);
            over[c] += a >= 0.9999f;
            ms[c] = rmsCoef * ms[c] + (1.0 - rmsCoef) * double(x[c]) * x[c];
            const double w = rlb[size_t(c)].run(pre[size_t(c)].run(x[c]));
            k += w * w;
        }
        blockSum += k;
        sLR = corrCoef * sLR + (1 - corrCoef) * double(x[0]) * x[1];
        sLL = corrCoef * sLL + (1 - corrCoef) * double(x[0]) * x[0];
        sRR = corrCoef * sRR + (1 - corrCoef) * double(x[1]) * x[1];
        if (++blockFill >= blockLen) {
            blocks[size_t(blockAt)] = blockSum / blockLen;
            blockAt = (blockAt + 1) % int(blocks.size());
            blocksHad = std::min(blocksHad + 1, int(blocks.size()));
            blockSum = 0; blockFill = 0;
            auto lufs = [&](int count) {
                count = std::min(count, blocksHad);
                if (count <= 0) return -70.f;
                double s = 0;
                for (int j = 1; j <= count; ++j) s += blocks[size_t((blockAt - j + int(blocks.size())) % int(blocks.size()))];
                s /= count;
                return s <= 1e-10 ? -70.f : std::max(-70.f, float(-0.691 + 10.0 * std::log10(s)));
            };
            momentary.store(lufs(4));                            // 400 ms
            shortTerm.store(lufs(30));                           // 3 s
            auto energy = [&](int count) {
                if (blocksHad < count) return -1.0;
                double e = 0;
                for (int j = 1; j <= count; ++j) e += blocks[size_t((blockAt - j + int(blocks.size())) % int(blocks.size()))];
                return e / count;
            };
            integrate(energy(4), energy(30));
        }
    }
    peak[0].store(pk[0], std::memory_order_relaxed); peak[1].store(pk[1], std::memory_order_relaxed);
    rms[0].store(float(std::sqrt(ms[0]))); rms[1].store(float(std::sqrt(ms[1])));
    truePeak[0].store(tpk[0], std::memory_order_relaxed); truePeak[1].store(tpk[1], std::memory_order_relaxed);
    truePeakMax.store(tpMost, std::memory_order_relaxed);
    correlation.store(sLL * sRR > 1e-14 ? float(sLR / std::sqrt(sLL * sRR)) : 1.f);
    for (int c = 0; c < 2; ++c) if (over[c]) overs[size_t(c)].fetch_add(over[c]);
}

// The gated measures, from histograms of the blocks' loudness (0.1 dB bins), so they cost the same however long it runs.
// Integrated (BS.1770-4): 400 ms blocks every 100 ms, those under -70 LUFS left out, then those more than 10 LU under
// the mean of the rest. Loudness range (EBU Tech 3342): the 3 s values every 100 ms, gated at -70 and 20 LU under their
// mean; the spread between the 10th and the 95th percentile.
void MasterMeter::integrate(double e400, double e3) {
    auto toL = [](double e) { return e <= 1e-12 ? -200.0 : -0.691 + 10.0 * std::log10(e); };
    auto bin = [](double L) { return std::clamp(int(std::floor((L + 70.0) * 10.0)), 0, kBins - 1); };
    auto add = [&](double e, std::array<double, kBins>& E, std::array<int, kBins>& N) {
        const double L = toL(e);
        if (L <= -70.0) return;
        const int b = bin(L);
        E[size_t(b)] += e; N[size_t(b)] += 1;
    };
    if (e400 >= 0) add(e400, intE, intN);
    if (e3 >= 0) add(e3, lraE, lraN);
    // integrated
    {
        double sum = 0; long cnt = 0;
        for (int b = 0; b < kBins; ++b) { sum += intE[size_t(b)]; cnt += intN[size_t(b)]; }
        if (cnt > 0) {
            const double rel = toL(sum / double(cnt)) - 10.0;
            double s2 = 0; long c2 = 0;
            for (int b = bin(rel); b < kBins; ++b) {
                if (-70.0 + (b + 0.5) / 10.0 < rel) continue;
                s2 += intE[size_t(b)]; c2 += intN[size_t(b)];
            }
            integrated.store(c2 > 0 ? float(std::max(-70.0, toL(s2 / double(c2)))) : -70.f);
        }
    }
    // loudness range
    {
        double sum = 0; long cnt = 0;
        for (int b = 0; b < kBins; ++b) { sum += lraE[size_t(b)]; cnt += lraN[size_t(b)]; }
        if (cnt > 0) {
            const double rel = toL(sum / double(cnt)) - 20.0;
            long c2 = 0;
            const int from = bin(rel);
            for (int b = from; b < kBins; ++b) c2 += lraN[size_t(b)];
            if (c2 > 1) {
                auto pct = [&](double q) {
                    const long want = long(std::ceil(q * double(c2)));
                    long run = 0;
                    for (int b = from; b < kBins; ++b) { run += lraN[size_t(b)]; if (run >= want) return -70.0 + (b + 0.5) / 10.0; }
                    return 10.0;
                };
                range.store(float(std::max(0.0, pct(0.95) - pct(0.10))));
            }
        }
    }
}

} // namespace evk
