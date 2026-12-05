// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Mastering.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace evk {
namespace { constexpr double kPi = 3.14159265358979323846; }

// ---------------------------------------------------------------- biquads (RBJ's audio EQ cookbook)
void EqBiquad::lowShelf(double sr, double f, double g, double q) {
    const double A = std::pow(10.0, g / 40.0), w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * q), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) + (A - 1) * cw + sa;
    b0 = A * ((A + 1) - (A - 1) * cw + sa) / a0; b1 = 2 * A * ((A - 1) - (A + 1) * cw) / a0; b2 = A * ((A + 1) - (A - 1) * cw - sa) / a0;
    a1 = -2 * ((A - 1) + (A + 1) * cw) / a0; a2 = ((A + 1) + (A - 1) * cw - sa) / a0;
}
void EqBiquad::highShelf(double sr, double f, double g, double q) {
    const double A = std::pow(10.0, g / 40.0), w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * q), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) - (A - 1) * cw + sa;
    b0 = A * ((A + 1) + (A - 1) * cw + sa) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0; b2 = A * ((A + 1) + (A - 1) * cw - sa) / a0;
    a1 = 2 * ((A - 1) - (A + 1) * cw) / a0; a2 = ((A + 1) - (A - 1) * cw - sa) / a0;
}
void EqBiquad::bell(double sr, double f, double g, double q) {
    const double A = std::pow(10.0, g / 40.0), w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * q);
    const double a0 = 1 + al / A;
    b0 = (1 + al * A) / a0; b1 = -2 * cw / a0; b2 = (1 - al * A) / a0; a1 = -2 * cw / a0; a2 = (1 - al / A) / a0;
}
void EqBiquad::highPass(double sr, double f, double q) {
    const double w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = (1 + cw) / 2 / a0; b1 = -(1 + cw) / a0; b2 = (1 + cw) / 2 / a0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
}
void EqBiquad::lowPass(double sr, double f, double q) {
    const double w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = (1 - cw) / 2 / a0; b1 = (1 - cw) / a0; b2 = (1 - cw) / 2 / a0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
}
double EqBiquad::magnitudeDb(double f, double sr) const {
    const std::complex<double> z = std::polar(1.0, -2 * kPi * f / sr), z2 = z * z;
    const auto h = (b0 + b1 * z + b2 * z2) / (1.0 + a1 * z + a2 * z2);
    return 20 * std::log10(std::max(1e-9, std::abs(h)));
}

// ---------------------------------------------------------------- EQ
void MasterEq::set(const EqSettings& s, bool force) {
    const bool same = !force && s.lowCut == es.lowCut && s.lowFreq == es.lowFreq && s.lowGain == es.lowGain && s.bell1Freq == es.bell1Freq
                      && s.bell1Gain == es.bell1Gain && s.bell1Q == es.bell1Q && s.bell2Freq == es.bell2Freq && s.bell2Gain == es.bell2Gain
                      && s.bell2Q == es.bell2Q && s.highFreq == es.highFreq && s.highGain == es.highGain;
    if (same) return;
    es = s;
    const double ny = sr * 0.45;
    cut = es.lowCut > 0;
    if (cut) { band[0].highPass(sr, es.lowCut, 0.5412); band[1].highPass(sr, es.lowCut, 1.3066); }   // 4th-order Butterworth
    else { band[0].flat(); band[1].flat(); }
    band[2].lowShelf(sr, std::min<double>(es.lowFreq, ny), es.lowGain);
    band[3].bell(sr, std::min<double>(es.bell1Freq, ny), es.bell1Gain, std::max(0.1f, es.bell1Q));
    band[4].bell(sr, std::min<double>(es.bell2Freq, ny), es.bell2Gain, std::max(0.1f, es.bell2Q));
    band[5].highShelf(sr, std::min<double>(es.highFreq, ny), es.highGain);
}
void MasterEq::process(float* l, float* r, int n) {
    const bool active[6] = {cut, cut, es.lowGain != 0, es.bell1Gain != 0, es.bell2Gain != 0, es.highGain != 0};
    for (int k = 0; k < 6; ++k) {
        if (!active[k]) continue;
        auto& b = band[size_t(k)];
        for (int i = 0; i < n; ++i) { l[i] = b.run(l[i], 0); r[i] = b.run(r[i], 1); }
    }
}
double MasterEq::responseDb(double f) const {
    double d = 0;
    const bool active[6] = {cut, cut, es.lowGain != 0, es.bell1Gain != 0, es.bell2Gain != 0, es.highGain != 0};
    for (int k = 0; k < 6; ++k) if (active[k]) d += band[size_t(k)].magnitudeDb(f, sr);
    return d;
}
double MasterEq::responseDb(const EqSettings& s, double f, double sr) {
    MasterEq e; e.sr = sr; e.set(s, true);
    return e.responseDb(f);
}

// ---------------------------------------------------------------- saturation
void Saturator::process(float* l, float* r, int n) {
    const float d = std::clamp(ss.drive, 0.f, 1.f);
    if (d <= 0.001f) return;
    const float k = 1.f + d * 7.f;                               // how hard into the curve
    const float wet = std::clamp(ss.mix, 0.f, 1.f), dry = 1.f - wet;
    // tape rounds the highs a little more as it's pushed (a gentle low-pass from 20 kHz down to 12 kHz)
    const float fc = 20000.f - 8000.f * d;
    const float p = float(std::exp(-2 * kPi * std::min<double>(fc, sr * 0.45) / sr));
    float* ch[2] = {l, r};
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < n; ++i) {
            const float x = ch[c][i];
            float y;
            if (ss.type == 1) {                                  // tube: a bias makes the curve lopsided (even harmonics)
                const float bias = 0.2f * d;
                y = (std::tanh(k * x + bias) - std::tanh(bias)) / k;
            } else {
                y = std::tanh(k * x) / k;
                lp[c] = (1 - p) * y + p * lp[c];
                y = lp[c];
            }
            // keep the level: the curve's small-signal gain is 1 already (tanh(kx)/k); a pushed loud signal comes out
            // a little quieter, which the limiter after it makes up
            ch[c][i] = x * dry + y * wet;
        }
}

// ---------------------------------------------------------------- stereo
void StereoTool::set(const StereoSettings& s, bool force) {
    if (!force && s.width == st.width && s.bassMono == st.bassMono) return;
    st = s;
    if (st.bassMono > 0) { lo.highPass(sr, st.bassMono, 0.707); lo2.highPass(sr, st.bassMono, 0.707); }   // (24 dB/octave)
}
void StereoTool::process(float* l, float* r, int n) {
    const float w = std::clamp(st.width, 0.f, 2.f);
    if (w == 1.f && st.bassMono <= 0) return;
    for (int i = 0; i < n; ++i) {
        const float m = 0.5f * (l[i] + r[i]);
        float s = 0.5f * (l[i] - r[i]);
        if (st.bassMono > 0) s = lo2.run(lo.run(s, 0), 0);       // the side's lows out: the bass in the middle
        s *= w;
        l[i] = m + s; r[i] = m - s;
    }
}

} // namespace evk
