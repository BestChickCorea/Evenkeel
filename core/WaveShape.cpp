// SPDX-License-Identifier: AGPL-3.0-or-later
#include "WaveShape.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace evk::rom {
namespace {

struct TargetRow { int wave, note; const char* d; };
#include "WaveTargets.inc"

constexpr double kPi = 3.14159265358979323846;
constexpr double kSr = kRate;
constexpr double kSeconds = 1.6;                       // how much of a held note is measured
constexpr double kSegs[3][2] = {{0, 0.040}, {0.040, 0.250}, {0.250, 1.5}};
constexpr double kFloor = -90;                         // the table's lowest value: "this quiet or quieter"

using cd = std::complex<double>;

// in-place radix-2 FFT (n a power of two); inverse unscaled
void fft(std::vector<cd>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2 * kPi / double(len) * (inverse ? 1 : -1);
        const cd wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cd w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

double fromChar(char c) { const int v = c - 35 - (c > 92 ? 1 : 0); return -double(v); }

struct Measured { int note; Profile p; };
const std::map<int, std::vector<Measured>>& table() {
    static const std::map<int, std::vector<Measured>> t = [] {
        std::map<int, std::vector<Measured>> m;
        for (const auto& r : kTargetRows) {
            Measured x; x.note = r.note;
            for (int b = 0; b < kBands; ++b) {
                x.p.attack[size_t(b)] = float(fromChar(r.d[b]));
                x.p.settle[size_t(b)] = float(fromChar(r.d[kBands + b]));
                x.p.sustain[size_t(b)] = float(fromChar(r.d[2 * kBands + b]));
            }
            for (int e = 0; e < kEnvPoints; ++e) x.p.env[size_t(e)] = float(fromChar(r.d[3 * kBands + e]));
            x.p.holds = r.d[3 * kBands + kEnvPoints] == 'L';
            m[r.wave].push_back(x);
        }
        for (auto& [k, v] : m) std::sort(v.begin(), v.end(), [](const Measured& a, const Measured& b) { return a.note < b.note; });
        return m;
    }();
    return t;
}

double bandIndex(double hz) { return std::log2(std::max(hz, 1.0) / 40.0) * 3.0; }

// the band levels of a stretch of sound, as the measuring of the recordings did them
std::array<float, kBands> bands(const float* x, size_t n) {
    std::array<float, kBands> out;
    out.fill(-150.f);
    if (n < 64) return out;
    std::vector<double> power;
    size_t fftN;
    auto hann = [](size_t i, size_t len) { return 0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(len - 1)); };
    // (padded to at least 16384 points, so even the lowest bands have points in them at any sample rate)
    if (n > 8192) {                                     // averaged over half-overlapping 4096-sample windows
        const size_t W = 4096;
        fftN = 16384;
        double wsq = 0; for (size_t i = 0; i < W; ++i) wsq += hann(i, W) * hann(i, W);
        power.assign(fftN / 2 + 1, 0.0);
        int frames = 0;
        std::vector<cd> buf(fftN);
        for (size_t s = 0; s + W <= n; s += W / 2) {
            std::fill(buf.begin(), buf.end(), cd(0));
            for (size_t i = 0; i < W; ++i) buf[i] = cd(x[s + i] * hann(i, W), 0);
            fft(buf, false);
            for (size_t k = 0; k <= fftN / 2; ++k) power[k] += std::norm(buf[k]);
            ++frames;
        }
        for (auto& p : power) p = p / frames / wsq / double(fftN) * 2;
    } else {                                            // one window over all of it, padded
        fftN = 16384; while (fftN < n) fftN <<= 1;
        double wsq = 0; for (size_t i = 0; i < n; ++i) wsq += hann(i, n) * hann(i, n);
        std::vector<cd> buf(fftN, cd(0));
        for (size_t i = 0; i < n; ++i) buf[i] = cd(x[i] * hann(i, n), 0);
        fft(buf, false);
        power.resize(fftN / 2 + 1);
        for (size_t k = 0; k <= fftN / 2; ++k) power[k] = std::norm(buf[k]) / wsq / double(fftN) * 2;
    }
    const auto& c = bandCentres();
    for (int b = 0; b < kBands; ++b) {
        const double lo = c[size_t(b)] / std::exp2(1.0 / 6), hi = c[size_t(b)] * std::exp2(1.0 / 6);
        double s = 0;
        for (size_t k = 0; k <= fftN / 2; ++k) { const double f = double(k) * kSr / double(fftN); if (f >= lo && f < hi) s += power[k]; }
        out[size_t(b)] = float(10 * std::log10(s + 1e-15));
    }
    return out;
}

// the zone played at its root for kSeconds, its loop repeating
std::vector<float> unroll(const Zone& z) {
    std::vector<float> y(size_t(kSeconds * kSr), 0.f);
    const auto& d = z.data;
    const bool loop = z.loopStart >= 0 && z.loopEnd > z.loopStart && size_t(z.loopEnd) <= d.size();
    for (size_t i = 0; i < y.size(); ++i) {
        size_t p = i;
        if (loop && p >= size_t(z.loopStart)) p = size_t(z.loopStart) + (p - size_t(z.loopStart)) % size_t(z.loopEnd - z.loopStart);
        if (p < d.size()) y[i] = d[p];
    }
    return y;
}

// ---------------------------------------------------------------- the correction
struct Correction {
    std::array<std::array<double, kBands>, 3> shape {};   // attack, settle, sustain: dB, changing the balance but not the level
    std::array<double, kEnvPoints> env {};                 // dB over time
};

std::array<double, kBands> shapeFor(const std::array<float, kBands>& target, const std::array<float, kBands>& mine, double offset) {
    std::array<double, kBands> c {};
    double tmax = -1e9, mmax = -1e9;
    for (int b = 0; b < kBands; ++b) { tmax = std::max(tmax, double(target[size_t(b)])); mmax = std::max(mmax, double(mine[size_t(b)])); }
    if (tmax <= kFloor + 0.5 || mmax < -140) return c;                 // nothing to go by
    std::array<bool, kBands> valid {};
    int nValid = 0;
    for (int b = 0; b < kBands; ++b) {
        const double t = target[size_t(b)], m = mine[size_t(b)];
        // a band counts where either has something in it; where only the original has, Evenkeel's is lifted only a
        // little (what's there may be next to nothing), where only Evenkeel's has, it comes down
        const bool tHas = t > tmax - 50 && t > kFloor + 0.5, mHas = m > mmax - 50 && m > -140;
        valid[size_t(b)] = tHas || mHas;
        if (valid[size_t(b)]) {
            double v = (std::max(t, kFloor) - offset) - m;
            if (!mHas) v = std::min(v, 6.0);
            c[size_t(b)] = v; ++nValid;
        }
    }
    if (nValid == 0) return std::array<double, kBands> {};
    for (int b = 0; b < kBands; ++b) if (!valid[size_t(b)]) {          // bands with nothing in them follow the nearest band that has
        for (int d = 1; d < kBands; ++d) {
            if (b - d >= 0 && valid[size_t(b - d)]) { c[size_t(b)] = c[size_t(b - d)]; break; }
            if (b + d < kBands && valid[size_t(b + d)]) { c[size_t(b)] = c[size_t(b + d)]; break; }
        }
    }
    for (int pass = 0; pass < 2; ++pass) {                             // broad, not band by band
        auto s = c;
        for (int b = 0; b < kBands; ++b) s[size_t(b)] = 0.25 * c[size_t(std::max(0, b - 1))] + 0.5 * c[size_t(b)] + 0.25 * c[size_t(std::min(kBands - 1, b + 1))];
        c = s;
    }
    // the balance only: the same total level as before
    double before = 0, after = 0;
    for (int b = 0; b < kBands; ++b) { before += std::pow(10.0, mine[size_t(b)] / 10.0); after += std::pow(10.0, (mine[size_t(b)] + c[size_t(b)]) / 10.0); }
    const double delta = 10 * std::log10((after + 1e-30) / (before + 1e-30));
    for (auto& v : c) v = std::clamp(v - delta, -24.0, 15.0);
    return c;
}

Correction correctionFor(const Profile& target, const Profile& mine) {
    Correction c;
    c.shape[0] = shapeFor(target.attack, mine.attack, kFileGainDb);
    c.shape[1] = shapeFor(target.settle, mine.settle, kFileGainDb);
    c.shape[2] = shapeFor(target.sustain, mine.sustain, kFileGainDb);
    for (int e = 0; e < kEnvPoints; ++e) {
        const double t = target.env[size_t(e)], m = mine.env[size_t(e)];
        double v;
        if (t <= kFloor + 0.5) v = std::clamp(kFloor - kFileGainDb - m, -30.0, 0.0);   // quiet by now: at least as quiet
        else v = std::clamp(t - kFileGainDb - m, -30.0, 24.0);
        c.env[size_t(e)] = m < -140 ? 0 : v;
    }
    return c;
}

// the correction (dB per band) at time t
void correctionAt(const Correction& c, double t, std::array<double, kBands>& out) {
    // shape: attack around 20 ms, settling around 100 ms, sustain from 600 ms; between, along log time
    static const double anchors[3] = {0.02, 0.10, 0.60};
    int a = 0; double f = 0;
    if (t <= anchors[0]) { a = 0; f = 0; }
    else if (t >= anchors[2]) { a = 1; f = 1; }
    else { a = t < anchors[1] ? 0 : 1; f = std::log(t / anchors[a]) / std::log(anchors[a + 1] / anchors[a]); }
    // level along log time
    const auto& et = envTimes();
    double env;
    if (t <= et[0]) env = c.env[0];
    else if (t >= et[kEnvPoints - 1]) env = c.env[kEnvPoints - 1];
    else {
        int k = 0; while (k + 1 < kEnvPoints - 1 && t > et[size_t(k + 1)]) ++k;
        const double g = std::log(t / et[size_t(k)]) / std::log(et[size_t(k + 1)] / et[size_t(k)]);
        env = c.env[size_t(k)] + (c.env[size_t(k + 1)] - c.env[size_t(k)]) * g;
    }
    for (int b = 0; b < kBands; ++b) out[size_t(b)] = c.shape[size_t(a)][size_t(b)] + (c.shape[size_t(a + 1)][size_t(b)] - c.shape[size_t(a)][size_t(b)]) * f + env;
}

// Filters x with a gain per band that can change from frame to frame (zero phase, 23 ms frames, half overlapping).
// A frame starting at sample s uses gainAt(s, centre time). Writes outLen samples.
std::vector<float> filter(const std::vector<float>& x, size_t outLen, const std::function<void(long, double, std::array<double, kBands>&)>& gainAt) {
    constexpr size_t N = 1024, hop = 512, F = 8192, back = 3584;
    std::vector<double> y(outLen, 0.0);
    std::vector<double> win(N);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(N));   // periodic: overlaps add to 1
    std::vector<double> binBand(F / 2 + 1);
    for (size_t k = 0; k <= F / 2; ++k) binBand[k] = std::clamp(bandIndex(double(k) * kSr / double(F)), 0.0, double(kBands - 1));
    std::vector<cd> buf(F);
    // two frames at once: one as the real part, the next as the imaginary part
    struct Gains { std::array<double, kBands> dB {}; std::vector<double> g; bool set = false; };
    Gains gains[2];
    for (auto& gg : gains) gg.g.resize(F / 2 + 1);
    auto gainsFor = [&](Gains& gg, long s) {
        std::array<double, kBands> dB;
        gainAt(s, (double(s) + N / 2) / kSr, dB);
        if (gg.set && dB == gg.dB) return;
        for (size_t k = 0; k <= F / 2; ++k) {
            const double bi = binBand[k];
            const int b0 = std::min(int(bi), kBands - 2);
            gg.g[k] = std::pow(10.0, (dB[size_t(b0)] + (dB[size_t(b0 + 1)] - dB[size_t(b0)]) * (bi - b0)) / 20.0);
        }
        gg.dB = dB; gg.set = true;
    };
    for (long s = -long(hop); s < long(x.size()); s += 2 * long(hop)) {
        bool any[2] = {false, false};
        std::fill(buf.begin(), buf.end(), cd(0));
        for (int h = 0; h < 2; ++h)
            for (size_t i = 0; i < N; ++i) {
                const long idx = s + h * long(hop) + long(i);
                if (idx >= 0 && idx < long(x.size()) && x[size_t(idx)] != 0.f) {
                    const double v = x[size_t(idx)] * win[i];
                    buf[i] += h == 0 ? cd(v, 0) : cd(0, v);
                    any[h] = true;
                }
            }
        if (!any[0] && !any[1]) continue;
        gainsFor(gains[0], s);
        gainsFor(gains[1], s + long(hop));
        fft(buf, false);
        // split into the two frames' spectra, filter each, put back together
        for (size_t k = 0; k <= F / 2; ++k) {
            const size_t m = (F - k) % F;
            const cd X = buf[k], Xm = std::conj(buf[m]);
            const cd A = 0.5 * (X + Xm), B = cd(0, -0.5) * (X - Xm);
            const cd Ya = A * gains[0].g[k], Yb = B * gains[1].g[k];
            buf[k] = Ya + cd(0, 1) * Yb;
            if (m != k) buf[m] = std::conj(Ya) + cd(0, 1) * std::conj(Yb);
        }
        fft(buf, true);
        for (size_t k = 0; k < F; ++k) {
            const long off = k < F - back ? long(k) : long(k) - long(F);
            const long i0 = s + off, i1 = s + long(hop) + off;
            if (i0 >= 0 && i0 < long(outLen)) y[size_t(i0)] += buf[k].real() / double(F);
            if (i1 >= 0 && i1 < long(outLen)) y[size_t(i1)] += buf[k].imag() / double(F);
        }
    }
    std::vector<float> out(outLen);
    for (size_t i = 0; i < outLen; ++i) out[i] = float(y[i]);
    return out;
}

void applyCorrection(Zone& z, const Correction& c) {
    const bool loop = z.loopStart >= 0 && z.loopEnd > z.loopStart && size_t(z.loopEnd) <= z.data.size();
    if (!loop) {
        const size_t n = z.data.size();
        z.data = filter(z.data, n, [&](long, double t, std::array<double, kBands>& out) { correctionAt(c, t, out); });
        const size_t fade = std::min(n, size_t(0.004 * kSr));
        for (size_t i = 0; i < fade; ++i) z.data[n - 1 - i] *= float(double(i) / double(fade));
        return;
    }
    // A loop: the stretch before it gets the correction as it changes over time; from the loop on, the sustain's
    // correction, held, so the loop stays a loop. The loop is played on for a few rounds and taken from a round where
    // the filter has settled, so it joins itself exactly and joins what comes before it.
    const size_t ls = size_t(z.loopStart), L = size_t(z.loopEnd - z.loopStart);
    const size_t settle = std::max<size_t>(1, (8192 + L - 1) / L), tail = (4096 + L - 1) / L;
    std::vector<float> ext(z.data.begin(), z.data.begin() + long(ls));
    for (size_t r = 0; r < settle + 1 + tail; ++r) ext.insert(ext.end(), z.data.begin() + long(ls), z.data.begin() + long(ls + L));
    std::array<double, kBands> held;
    correctionAt(c, 10.0, held);
    z.data = filter(ext, ls + L * (settle + 1), [&](long s, double t, std::array<double, kBands>& out) {
        if (s + 1024 > long(ls)) out = held; else correctionAt(c, t, out);
    });
    z.loopStart = int(ls + L * settle);
    z.loopEnd = int(ls + L * (settle + 1));
}

} // namespace

const std::array<double, kBands>& bandCentres() {
    static const std::array<double, kBands> c = [] { std::array<double, kBands> a {}; for (int b = 0; b < kBands; ++b) a[size_t(b)] = 40.0 * std::exp2(b / 3.0); return a; }();
    return c;
}

const std::array<double, kEnvPoints>& envTimes() {
    static const std::array<double, kEnvPoints> t = {0.002, 0.005, 0.010, 0.020, 0.040, 0.080, 0.160, 0.320, 0.640, 1.280};
    return t;
}

bool targetAt(int number, double note, Profile& out) {
    const auto& t = table();
    const auto it = t.find(number);
    if (it == t.end() || it->second.empty()) return false;
    const auto& v = it->second;
    double shift = 0;
    if (note <= v.front().note) { out = v.front().p; shift = note - v.front().note; }
    else if (note >= v.back().note) { out = v.back().p; shift = note - v.back().note; }
    else {
        size_t k = 0; while (k + 2 < v.size() && note > v[k + 1].note) ++k;
        const double f = (note - v[k].note) / double(v[k + 1].note - v[k].note);
        const auto& a = v[k].p; const auto& b = v[k + 1].p;
        auto mix = [f](float x, float y) { return float(x + (y - x) * f); };
        for (int i = 0; i < kBands; ++i) {
            out.attack[size_t(i)] = mix(a.attack[size_t(i)], b.attack[size_t(i)]);
            out.settle[size_t(i)] = mix(a.settle[size_t(i)], b.settle[size_t(i)]);
            out.sustain[size_t(i)] = mix(a.sustain[size_t(i)], b.sustain[size_t(i)]);
        }
        for (int e = 0; e < kEnvPoints; ++e) out.env[size_t(e)] = mix(a.env[size_t(e)], b.env[size_t(e)]);
    }
    {
        const Measured* nearest = &v.front();
        for (const auto& m : v) if (std::abs(m.note - note) < std::abs(nearest->note - note)) nearest = &m;
        out.holds = nearest->p.holds;
    }
    if (shift != 0) {                                   // beyond the measured notes: the same sound moved up or down
        const double bandsShift = shift / 4.0;          // 12 semitones = 3 bands
        for (auto* arr : {&out.attack, &out.settle, &out.sustain}) {
            const auto src = *arr;
            for (int b = 0; b < kBands; ++b) {
                const double from = b - bandsShift;
                if (from < 0 || from > kBands - 1) { (*arr)[size_t(b)] = float(kFloor); continue; }
                const int f0 = std::min(int(from), kBands - 2);
                (*arr)[size_t(b)] = float(src[size_t(f0)] + (src[size_t(f0 + 1)] - src[size_t(f0)]) * (from - f0));
            }
        }
    }
    return true;
}

Profile measure(const Zone& z) {
    const auto y = unroll(z);
    Profile p;
    std::array<float, kBands>* seg[3] = {&p.attack, &p.settle, &p.sustain};
    for (int s = 0; s < 3; ++s) {
        const size_t a = size_t(kSegs[s][0] * kSr), b = std::min(y.size(), size_t(kSegs[s][1] * kSr));
        *seg[s] = bands(y.data() + a, b - a);
    }
    const auto& et = envTimes();
    for (int e = 0; e < kEnvPoints; ++e) {
        const long h = std::max(long(kSr * et[size_t(e)] * 0.35), 24L), c = long(et[size_t(e)] * kSr);
        const long a = std::max(0L, c - h), b = std::min(long(y.size()), c + h);
        double s = 0; for (long i = a; i < b; ++i) s += double(y[size_t(i)]) * y[size_t(i)];
        p.env[size_t(e)] = float(10 * std::log10(s / double(std::max(1L, b - a)) + 1e-15));
    }
    return p;
}

void addLoop(Zone& z, double fromSeconds) {
    auto& d = z.data;
    if (z.loopStart >= 0 && size_t(z.loopEnd) <= d.size()) d.resize(size_t(z.loopEnd));   // an old loop gives way
    z.loopStart = z.loopEnd = -1;
    if (d.size() < 2048) return;
    size_t ls = size_t(fromSeconds * kSr), len = size_t(0.30 * kSr);
    if (ls + len > d.size()) { ls = d.size() * 2 / 5; len = d.size() / 2; }
    size_t le = ls + len;
    // hold the level steady from the loop start on: divide out the decay (30 ms windows), smoothly
    const size_t win = size_t(0.015 * kSr);
    auto rmsAt = [&](size_t c) {
        const size_t a = c > win ? c - win : 0, b = std::min(d.size(), c + win);
        double s = 0; for (size_t i = a; i < b; ++i) s += double(d[i]) * d[i];
        return std::sqrt(s / double(std::max<size_t>(1, b - a))) + 1e-9;
    };
    const double ref = rmsAt(ls);
    const size_t stepN = 256;
    std::vector<double> gk;
    for (size_t c = ls; c <= le + stepN; c += stepN) gk.push_back(std::clamp(ref / rmsAt(c), 0.25, 8.0));
    for (size_t i = ls; i < le; ++i) {
        const double p = double(i - ls) / stepN; const size_t k = size_t(p);
        const double g = gk[std::min(k, gk.size() - 1)] + (gk[std::min(k + 1, gk.size() - 1)] - gk[std::min(k, gk.size() - 1)]) * (p - double(k));
        d[i] = float(d[i] * g);
    }
    // the end where the waveform best matches what precedes the start (within 20 ms), then a crossfade into it
    const size_t fade = std::min({size_t(0.1 * kSr), ls, len / 3});
    const size_t search = std::min(size_t(0.02 * kSr), len / 4), cmp = std::min(fade, size_t(1024));
    double best = -2; size_t bestLe = le;
    for (size_t e = le - search; e <= le; ++e) {
        double xy = 0, xx = 0, yy = 0;
        for (size_t i = 0; i < cmp; ++i) { const double x = d[e - cmp + i], y = d[ls - cmp + i]; xy += x * y; xx += x * x; yy += y * y; }
        const double r = xy / std::sqrt(xx * yy + 1e-20);
        if (r > best) { best = r; bestLe = e; }
    }
    le = bestLe;
    const bool alike = best > 0.6;
    for (size_t i = 0; i < fade; ++i) {
        const double a = double(i + 1) / double(fade);
        const double gIn = alike ? a : std::sin(a * kPi / 2), gOut = alike ? 1 - a : std::cos(a * kPi / 2);
        d[le - fade + i] = float(d[le - fade + i] * gOut + d[ls - fade + i] * gIn);
    }
    d.resize(le);
    z.loopStart = int(ls); z.loopEnd = int(le);
}

bool shape(Wave& w, ShapeReport* report) {
    std::vector<Profile> targets(w.zones.size());
    for (size_t i = 0; i < w.zones.size(); ++i) if (!targetAt(w.number, w.zones[i].root, targets[i])) return false;
    // hold on, or die away, as the original does
    for (size_t i = 0; i < w.zones.size(); ++i) {
        auto& z = w.zones[i];
        const bool loops = z.loopStart >= 0 && z.loopEnd > z.loopStart;
        // where the original has settled: from here on its level stays within 1.5 dB of where it ends up
        const auto& e = targets[i].env;
        double settled = envTimes()[kEnvPoints - 1];
        for (int k = kEnvPoints - 1; k >= 0 && std::abs(e[size_t(k)] - e[kEnvPoints - 1]) <= 1.5; --k) settled = envTimes()[size_t(k)];
        settled = std::max(settled, 0.3);
        if (targets[i].holds && (!loops || z.loopStart > int((settled + 0.4) * kSr))) addLoop(z, settled);
        else if (!targets[i].holds && loops) {
            auto y = unroll(z);
            z.data = std::move(y); z.loopStart = z.loopEnd = -1;
        }
    }
    for (int pass = 0; pass < 2; ++pass)                // the second pass takes up what the first left over
        for (size_t i = 0; i < w.zones.size(); ++i) applyCorrection(w.zones[i], correctionFor(targets[i], measure(w.zones[i])));
    // peaks in range: the whole wave down together, so its zones stay level with each other
    double peak = 0;
    for (auto& z : w.zones) for (auto& x : z.data) { if (!std::isfinite(x)) x = 0; peak = std::max(peak, double(std::abs(x))); }
    double cut = 0;
    if (peak > 0.97) {
        const float k = float(0.97 / peak);
        for (auto& z : w.zones) for (auto& x : z.data) x *= k;
        cut = 20 * std::log10(peak / 0.97);
    }
    if (report) report->maxLevelCut = cut;
    return true;
}

} // namespace evk::rom
