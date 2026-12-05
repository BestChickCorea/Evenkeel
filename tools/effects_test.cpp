// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks the effect section: every modulation and reverb type at the parameter values found on the disks and at
// the extremes stays finite and bounded, processes (changes) the sound, and reverbs and delays leave a tail.
// Also checks the four routing modes and stereo mix against the manual's diagram.
#include "../core/Effects.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace evk;

static float peakOf(const std::vector<float>& x, size_t from = 0) { float p = 0; for (size_t i = from; i < x.size(); ++i) p = std::max(p, std::fabs(x[i])); return p; }

int main() {
    const double sr = 48000; const int block = 256, len = int(sr * 3);
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) { if (!ok) { std::printf("FAIL %s\n", what.c_str()); ++fails; } };

    // input: a 0.2 s burst of a decaying chord on group 1 (left-leaning), silence after
    std::vector<float> in(size_t(len), 0.f);
    for (int i = 0; i < int(0.2 * sr); ++i) in[size_t(i)] = 0.5f * float(std::sin(i * 0.02) + std::sin(i * 0.031)) * float(std::exp(-i / (0.1 * sr)));

    auto run = [&](const EffectSettings& s, std::vector<float>& L1, std::vector<float>& R1, std::vector<float>& L2, std::vector<float>& R2,
                   bool onGroup2 = false) {
        EffectRack rack; rack.prepare(sr, block); rack.set(s);
        L1.assign(size_t(len), 0.f); R1 = L1; L2 = L1; R2 = L1;
        std::vector<float> z(size_t(block), 0.f); std::vector<float> g(size_t(block), 0.f);
        for (int p = 0; p < len; p += block) {
            const int n = std::min(block, len - p);
            for (int i = 0; i < n; ++i) g[size_t(i)] = in[size_t(p + i)];
            const float* gs[4] = {onGroup2 ? z.data() : g.data(), onGroup2 ? z.data() : g.data(), onGroup2 ? g.data() : z.data(), onGroup2 ? g.data() : z.data()};
            rack.process(gs, L1.data() + p, R1.data() + p, L2.data() + p, R2.data() + p, n);
        }
    };
    std::vector<float> L1, R1, L2, R2;

    for (int rev = 0; rev < 2; ++rev)
        for (int t = 1; t < fxTypeCount(rev); ++t)
            for (int variant = 0; variant < 3; ++variant) {
                EffectSettings s; s.mode = 1;
                EffectUnit u; u.type = t; u.balance = 100; u.level = 100;
                for (int i = 0; i < 4; ++i) {
                    const int mx = fxParamMax(rev, t, i);
                    u.p[i] = variant == 0 ? mx / 2 : variant == 1 ? mx : 0;
                    if (fxParamName(rev, t, i).find("Feedback") != std::string::npos && variant == 1) u.p[i] = 99;
                }
                (rev ? s.rev[0] : s.mod[0]) = u;
                run(s, L1, R1, L2, R2);
                const std::string nm = std::string(rev ? "reverb " : "mod ") + std::to_string(t) + " " + fxTypeName(rev, t) + " v" + std::to_string(variant);
                bool finite = true; for (size_t i = 0; i < L1.size(); ++i) finite &= std::isfinite(L1[i]) && std::isfinite(R1[i]);
                check(finite, nm + " is finite");
                const float pk = std::max(peakOf(L1), peakOf(R1));
                check(pk < 8.f, nm + " stays bounded (peak " + std::to_string(pk) + ")");
                float diff = 0; for (size_t i = 0; i < in.size(); ++i) diff = std::max(diff, std::fabs(L1[i] - in[i]) + std::fabs(R1[i] - in[i]));
                const bool tone = (rev && (t == 25 || t == 28 || t == 36) && variant == 0) || (!rev && t == 4 && variant == 2);   // flat settings, zero depth
                if (!tone) check(diff > 1e-3f, nm + " changes the sound");
                const bool tails = rev && ((t >= 1 && t <= 11) || t == 14 || (t >= 19 && t <= 24) || t == 31 || t == 38);
                if (tails && variant != 2) check(std::max(peakOf(L1, size_t(0.5 * sr)), peakOf(R1, size_t(0.5 * sr))) > 1e-4f, nm + " leaves a tail");
            }

    // routing
    EffectSettings s;
    s.mode = 0;
    run(s, L1, R1, L2, R2);
    check(peakOf(L1) > 0.1f && peakOf(L2) == 0.f, "mode off: group 1 goes to Out 1 only");
    s.mode = 1; s.rev[1].type = 1; s.rev[1].balance = 100; s.rev[1].p[0] = 20; s.rev[1].p[1] = 14; s.rev[1].p[2] = 10;
    run(s, L1, R1, L2, R2, true);
    check(peakOf(L2, size_t(0.5 * sr)) > 1e-4f && peakOf(L1) == 0.f, "mode 1: group 2 through Rev 2 to Out 2");
    s.mode = 2;
    run(s, L1, R1, L2, R2, false);
    check(peakOf(L1, size_t(0.5 * sr)) > 1e-4f, "mode 2: group 1 reaches Rev 2");
    run(s, L1, R1, L2, R2, true);
    check(peakOf(L2, size_t(0.5 * sr)) == 0.f && peakOf(L2) > 0.1f, "mode 2: group 2 skips the reverbs");
    s.mode = 3;
    run(s, L1, R1, L2, R2, true);
    // measured on the hardware (0.27.21): in mode 3 group 2 reaches neither the modulation effects nor the reverbs
    check(peakOf(R1, size_t(0.5 * sr)) == 0.f && peakOf(L1, size_t(0.5 * sr)) == 0.f, "mode 3: group 2 alone doesn't reach the reverbs");
    check(peakOf(L2) > 0.1f, "mode 3: group 2 also goes straight to Out 2");
    s.mode = 1; s.mix2 = true; s.rev[1].balance = 100;
    run(s, L1, R1, L2, R2, true);
    float dry = 0; for (int i = 0; i < 2000; ++i) dry = std::max(dry, std::fabs(L2[size_t(i)] - 0.f));
    check(dry > 0.05f, "stereo mix 2 adds the dry sound");

    std::printf("%s\n", fails ? "FAILURES" : "all effect tests passed");
    return fails ? 1 : 0;
}
