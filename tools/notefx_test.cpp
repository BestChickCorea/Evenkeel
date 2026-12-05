// SPDX-License-Identifier: AGPL-3.0-or-later
// Quick self-test for NoteFx: scale lock and each arpeggiator mode. Prints the generated note sequences.
#include "../core/NoteFx.h"
#include <cstdio>
#include <string>

using namespace evk;

static std::string names(const std::vector<NoteEvent>& v) {
    static const char* pc[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    std::string s;
    for (auto& e : v) if (e.on) { s += pc[e.note % 12]; s += std::to_string(e.note / 12 - 2); s += " "; }
    return s;
}

int main() {
    int fails = 0;
    NoteFx fx; fx.setSampleRate(48000);
    // scale lock: C major, C# -> C (tie goes down), F# -> F
    fx.setScale(0, 1);
    if (fx.quantize(61) != 60 || fx.quantize(66) != 65 || fx.quantize(64) != 64) { std::printf("FAIL quantize\n"); ++fails; }
    // A minor pentatonic: B (71) -> A (69)? nearest is C (72) at distance 1 vs A at 2 -> C
    fx.setScale(9, 11);
    if (fx.quantize(71) != 72) { std::printf("FAIL pentatonic %d\n", fx.quantize(71)); ++fails; }
    fx.setScale(0, 0);

    for (int mode = 0; mode < NoteFx::numArpModes(); ++mode) {
        NoteFx a; a.setSampleRate(48000);
        ArpSettings s; s.enabled = true; s.mode = mode; s.stepBeats = 0.25; s.octaves = 2; s.gate = 0.5f;
        a.setArp(s);
        std::vector<NoteEvent> out, in = {{0, 60, 100, true}, {0, 64, 100, true}, {0, 67, 100, true}};
        a.process(in, 512, 120, out);
        for (int b = 0; b < 140; ++b) { std::vector<NoteEvent> none; a.process(none, 512, 120, out); }  // ~0.65 s: 1/16 at 120 = 6000 samples
        int ons = 0, offs = 0; for (auto& e : out) (e.on ? ons : offs)++;
        std::printf("%-10s %s\n", NoteFx::arpModeName(mode), names(out).c_str());
        if (ons == 0 || ons - offs > 3) { std::printf("FAIL mode %d ons %d offs %d\n", mode, ons, offs); ++fails; }
        // release all keys: everything must stop
        std::vector<NoteEvent> rel = {{0, 60, 0, false}, {0, 64, 0, false}, {0, 67, 0, false}}, out2;
        a.process(rel, 512, 120, out2);
        for (int b = 0; b < 20; ++b) { std::vector<NoteEvent> none; a.process(none, 512, 120, out2); }
        int balance = 0; for (auto& e : out) balance += e.on ? 1 : -1; for (auto& e : out2) balance += e.on ? 1 : -1;
        if (mode == NoteFx::Chord) balance = balance;   // chord emits several ons per step; balance still must reach 0
        if (balance != 0) { std::printf("FAIL mode %d stuck notes %d\n", mode, balance); ++fails; }
    }
    // latch keeps playing after release
    {
        NoteFx a; a.setSampleRate(48000);
        ArpSettings s; s.enabled = true; s.latch = true; a.setArp(s);
        std::vector<NoteEvent> out, in = {{0, 60, 100, true}, {100, 60, 0, false}};
        a.process(in, 512, 120, out);
        std::vector<NoteEvent> later; for (int b = 0; b < 40; ++b) { std::vector<NoteEvent> none; a.process(none, 512, 120, later); }
        int ons = 0; for (auto& e : later) ons += e.on;
        if (ons < 2) { std::printf("FAIL latch\n"); ++fails; }
    }
    std::printf(fails ? "%d FAILED\n" : "all NoteFx tests passed\n", fails);
    return fails ? 1 : 0;
}
