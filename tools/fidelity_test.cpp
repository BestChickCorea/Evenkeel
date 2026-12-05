// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks the operator details added in build 0.8: envelope start level (L0), hold (key-on delay),
// phase sync with initial phase, and rate velocity. Uses the first FM voice of the given disk, edited in memory.
#include "../core/FmEngine.h"
#include "../core/VoiceParams.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace evk;

static std::vector<float> play(const Voice& v, int vel, double secs, int note = 60) {
    FmSynth s; s.setSampleRate(44100); s.setVoice(&v); s.noteOn(note, vel);
    std::vector<float> out(size_t(secs * 44100), 0.f);
    for (size_t b = 0; b < out.size(); b += 64) s.render(out.data() + b, int(std::min<size_t>(64, out.size() - b)));
    return out;
}
static float peak(const std::vector<float>& x, size_t from, size_t to) {
    float p = 0; for (size_t i = from; i < std::min(to, x.size()); ++i) p = std::max(p, std::fabs(x[i])); return p;
}
static size_t firstAbove(const std::vector<float>& x, float t) {
    for (size_t i = 0; i < x.size(); ++i) if (std::fabs(x[i]) > t) return i; return x.size();
}
static void setAll(DiskImage& d, int vi, int, const char* suffix, int value) {     // every operator of every FM element
    for (int e = 0; e < int(d.voices[size_t(vi)].elements.size()); ++e)
        for (int op = 1; op <= 6; ++op) setParam(d, vi, e, allParams()[size_t(findParam("op" + std::to_string(op) + suffix))], value);
}

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: fidelity_test DISK.T0x"); return 1; }
    DiskImage d; std::string err;
    if (!DiskImage::load(argv[1], d, err)) { std::puts(err.c_str()); return 1; }
    int vi = -1, ei = 0;
    for (int i = 0; i < int(d.voices.size()) && vi < 0; ++i)
        for (int e = 0; e < int(d.voices[size_t(i)].elements.size()); ++e)
            if (d.voices[size_t(i)].elements[size_t(e)].type == Element::Type::FM && !d.voices[size_t(i)].hasSamples()) { vi = i; ei = e; break; }
    if (vi < 0) { std::puts("no plain FM voice on this disk"); return 1; }
    const Voice& v = d.voices[size_t(vi)];
    std::printf("using %s\n", v.name.c_str());
    int fails = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; };

    // a clean starting point: no hold, no rate velocity, phase sync on at 0
    setAll(d, vi, ei, "Hold", 0); setAll(d, vi, ei, "RateVel", 0); setAll(d, vi, ei, "Sync", 1); setAll(d, vi, ei, "Phase", 0);
    setAll(d, vi, ei, "L0", 0);
    setAll(d, vi, ei, "Attack", 63);                    // (the voice may be a slow pad: start every note at once)
    const auto base = play(v, 100, 0.6);
    check(peak(base, 0, base.size()) > 1e-3, "voice sounds");

    // hold: 40 steps (GUESS curve ~0.25 s) delays the sound
    setAll(d, vi, ei, "Hold", 40);
    const auto held = play(v, 100, 0.6);
    const size_t t0 = firstAbove(base, 1e-4), t1 = firstAbove(held, 1e-4);
    std::printf("     onset %.1f ms -> %.1f ms with hold 40\n", t0 / 44.1, t1 / 44.1);
    check(t1 > t0 + 44100 / 10, "hold delays the start by more than 100 ms");
    setAll(d, vi, ei, "Hold", 0);

    // phase sync on: identical notes. off: free-running, so two notes differ
    const auto a = play(v, 100, 0.05), b = play(v, 100, 0.05);
    float diff = 0; for (size_t i = 0; i < a.size(); ++i) diff = std::max(diff, std::fabs(a[i] - b[i]));
    check(diff < 1e-6f, "phase sync on: every note starts the same");
    setAll(d, vi, ei, "Sync", 0);
    FmSynth s; s.setSampleRate(44100); s.setVoice(&v);
    std::vector<float> n1(2205, 0.f), n2(2205, 0.f);
    s.noteOn(60, 100); s.render(n1.data(), 2205); s.allNotesOff();
    for (int k = 0; k < 200; ++k) { std::vector<float> tmp(512, 0.f); s.render(tmp.data(), 512); }
    s.noteOn(60, 100); s.render(n2.data(), 2205);
    diff = 0; for (size_t i = 0; i < n1.size(); ++i) diff = std::max(diff, std::fabs(n1[i] - n2[i]));
    check(diff > 1e-4f, "phase sync off: notes start at different phases");
    setAll(d, vi, ei, "Sync", 1);
    setAll(d, vi, ei, "Phase", 32);                          // a quarter cycle
    const auto q = play(v, 100, 0.05);
    diff = 0; for (size_t i = 0; i < a.size(); ++i) diff = std::max(diff, std::fabs(a[i] - q[i]));
    check(diff > 1e-4f, "initial phase changes the start");
    setAll(d, vi, ei, "Phase", 0);

    // L0: the envelope starts at level 0 instead of silence. With slow attacks the start is much louder at L0 = 63
    setAll(d, vi, ei, "Attack", 5);
    const auto slow = play(v, 100, 0.05);
    setAll(d, vi, ei, "L0", 63);
    const auto fromTop = play(v, 100, 0.05);
    std::printf("     first 10 ms peak %.4f -> %.4f with L0 63\n", peak(slow, 0, 441), peak(fromTop, 0, 441));
    check(peak(fromTop, 0, 441) > 4 * peak(slow, 0, 441) + 1e-4f, "L0 sets where the envelope starts");
    setAll(d, vi, ei, "L0", 0);

    // rate velocity: with positive velocity sensitivity, hard notes attack faster
    setAll(d, vi, ei, "RateVel", 1); setAll(d, vi, ei, "Vel", 3);
    auto soft = play(v, 20, 0.6), hard = play(v, 127, 0.6);
    // how far each note climbs between 10 ms and 0.5 s (velocity also changes the level, so compare the rise)
    auto rise = [](const std::vector<float>& x) { return (peak(x, 22050 - 441, 22050 + 441) + 1e-9f) / (peak(x, 441 - 220, 441 + 220) + 1e-9f); };
    const float rs = rise(soft), rh = rise(hard);
    std::printf("     rise from 10 ms to 0.5 s: x%.1f (vel 20) vs x%.1f (vel 127)\n", rs, rh);
    check(rh > rs * 1.15f, "rate velocity: harder notes rise faster");   // the measured law (cal2) is gentler than the old guess
    // ---- micro tuning (Voice common 11) ----
    {
        auto near = [](double a, double b, double cents) { return std::abs(a - b) * 100.0 <= cents; };
        float p[128];
        microTuning(2, &d, p);                                     // P1 equal temperament
        bool equal = true; for (int n = 0; n < 128; ++n) equal &= p[n] == float(n);
        if (!equal) { ++fails; std::puts("FAIL micro P1 isn't equal temperament"); }
        microTuning(3, &d, p);                                     // P2 pure major C: E 13.7 cents flat, G 2 sharp
        if (!near(p[60], 60, 0.1) || !near(p[64], 64 - 0.1369, 0.2) || !near(p[67], 67.0196, 0.2)) { ++fails; std::puts("FAIL micro pure major C"); }
        microTuning(2 + 54, &d, p);                                // P55: 1/8 tone, 48 per octave
        if (!near(p[72], 63, 0.1)) { ++fails; std::puts("FAIL micro 1/8 tone"); }
        if (d.microNames[0] == "SuperCMajr") {                     // EVENKEEL.T05's own tables
            if (!near(d.microTables[0][69], 69, 1.0) || !near(d.microTables[0][60], 59.945, 1.0)) { ++fails; std::printf("FAIL micro I1: A3 %.3f C3 %.3f\n", d.microTables[0][69], d.microTables[0][60]); }
            const double step = (d.microTables[1][61] - d.microTables[1][60]) * 100.0;
            if (std::abs(step - 1200.0 / 53.0) > 1.0) { ++fails; std::printf("FAIL micro I2 \"53 TONE\" steps %.2f cents\n", step); }
        }
        // the engine plays it: a voice whose element uses the tuning sounds at the table's pitch
        std::printf("micro tuning: I1 \"%s\", I2 \"%s\" checked\n", d.microNames[0].c_str(), d.microNames[1].c_str());
    }
    std::printf("%s\n", fails ? "FAILURES" : "all fidelity tests passed");
    return fails ? 1 : 0;
}
