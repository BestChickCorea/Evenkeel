// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks how a multi's parts shape the sound (Multi edit jobs 2-6 in the manual):
// tuning in 1.171875-cent steps, static pan replacing the voice's pan ("VC" keeps it), output "off" silences a part,
// note shift, and that edits made through the parameter table reach the rack without re-picking voices.
// usage: multi_test DISK.T0x
#include "../core/PartRack.h"
#include "../core/VoiceParams.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }

struct Out { std::vector<float> l, r; };
static Out play(PartRack& rack, int part, int note, int n = 44100) {
    std::vector<float> b(size_t(4 * n), 0.f);
    float* bus[4] = {b.data(), b.data() + n, b.data() + 2 * n, b.data() + 3 * n};
    std::vector<SeqEvent> ev = {{0, part, SeqEvent::NoteOn, note, 100}};
    rack.allNotesOff();
    rack.render(ev, bus, n);
    Out o; o.l.resize(size_t(n)); o.r.resize(size_t(n));
    for (int i = 0; i < n; ++i) { o.l[size_t(i)] = bus[0][i] + bus[2][i]; o.r[size_t(i)] = bus[1][i] + bus[3][i]; }
    return o;
}
static double pitchHz(const std::vector<float>& x) {             // average period from upward zero crossings
    int first = -1, last = -1, count = 0;
    for (size_t i = 4410; i + 1 < x.size(); ++i)
        if (x[i] <= 0 && x[i + 1] > 0) { if (first < 0) first = int(i); last = int(i); ++count; }
    return count > 1 ? (count - 1) * 44100.0 / (last - first) : 0;
}
static double energy(const std::vector<float>& x) { double e = 0; for (float v : x) e += double(v) * v; return e; }

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: multi_test DISK.T0x"); return 1; }
    DiskImage d; std::string err;
    if (!DiskImage::load(argv[1], d, err)) { std::puts(err.c_str()); return 1; }
    // a plain voice with one FM element and its first operator as a sine-like carrier makes pitch easy to read:
    // build one from the disk's first single-element FM voice and route it through part 1 of multi 1
    int vi = -1;
    for (int i = 0; i < int(d.voices.size()) && vi < 0; ++i)
        if (d.voices[size_t(i)].mode == 3) vi = i;               // 1FM poly
    if (vi < 0) { std::puts("no 1FM voice on this disk"); return 1; }
    // turn it into a plain sine (operator 1 alone, no modulation, filters off) so pitch reads cleanly
    {
        Voice& v = d.voices[size_t(vi)];
        FmElement& e = v.elements[0].fm;
        for (int i = 0; i < 6; ++i) {
            Operator& o = e.ops[i];
            o.tl = i == 5 ? 127 : 0; o.src0 = o.src1 = 0; o.shift0 = o.shift1 = 0; o.dst = 0;
            o.oac0 = i == 5 ? 1 : 0; o.oac1 = i == 5 ? 0 : 1;
            o.pwave = 0; o.fpm = 0; o.fpc = 1; o.fpf = 0; o.fpd = 0; o.koe = 1; o.phase = 0; o.fmlpms = 0; o.FAMS = 0;
            o.R[0] = o.R[1] = o.R[2] = o.R[3] = 63; o.L[0] = o.L[1] = o.L[2] = o.L[3] = 63; o.L0 = 63; o.HT = 63; o.SLP = 3;
        }
        e.filter[0].mode = e.filter[1].mode = FilterParams::Thru;
        e.lfoPmd = e.lfoAmd = e.lfoFmd = e.subPmd = 0;
        for (int& l : e.pegL) l = 0;
        v.elements[0].sw.detune = 0; v.elements[0].sw.noteShift = 0;
        v.controllers.randomPitch = 0; v.controllers.portamentoTime = 0;
        v.elements[0].pan = PanMemory{}; v.elements[0].pan.depth = 0;
    }
    Multi m = d.multis[0];
    for (auto& p : m.parts) { p.memory = MultiPart::Internal; p.voiceNumber = vi + 1; p.volume = 127; p.tune = 0; p.noteShift = 0; p.panRaw = 0; p.out1 = true; p.out2 = false; }
    PartRack rack; rack.setSampleRate(44100); rack.assignFromMulti(d, m);

    const Out base = play(rack, 0, 57);
    const double f0 = pitchHz(base.l);
    m.parts[0].tune = 63; rack.updateFromMulti(m);
    const double f1 = pitchHz(play(rack, 0, 57).l);
    const double cents = 1200.0 * std::log2(f1 / f0);
    std::printf("     tune +63: %.1f cents (manual: 63 x 1.171875 = 73.8)\n", cents);
    check(std::fabs(cents - 73.8) < 6, "part tuning moves the pitch in 1.17-cent steps");
    m.parts[0].tune = 0;

    m.parts[0].noteShift = 12; rack.updateFromMulti(m);
    const double f2 = pitchHz(play(rack, 0, 57).l);
    check(std::fabs(1200.0 * std::log2(f2 / f0) - 1200) < 10, "part note shift transposes by semitones");
    m.parts[0].noteShift = 0;

    m.parts[0].panRaw = 1; rack.updateFromMulti(m);              // hard left (-31)
    const Out left = play(rack, 0, 57);
    m.parts[0].panRaw = 63; rack.updateFromMulti(m);             // hard right
    const Out right = play(rack, 0, 57);
    check(energy(left.r) < 0.01 * energy(left.l) && energy(right.l) < 0.01 * energy(right.r), "static pan places the part hard left / hard right");
    m.parts[0].panRaw = 0; rack.updateFromMulti(m);              // "VC": the voice's own pan
    const Out vc = play(rack, 0, 57);
    check(std::fabs(energy(vc.l) - energy(base.l)) < 0.02 * energy(base.l) && std::fabs(energy(vc.r) - energy(vc.l)) < 0.05 * energy(vc.l),
          "pan \"Voice\" keeps the voice's own pan (centred here)");

    m.parts[0].out1 = m.parts[0].out2 = false; rack.updateFromMulti(m);
    const Out off = play(rack, 0, 57);
    // (the 5 Hz DC blocker still lets out the last of the previous note for a moment: far below hearing)
    std::printf("     output off: %.1f dB below the part playing\n", 10.0 * std::log10((energy(base.l) + energy(base.r)) / std::max(1e-30, energy(off.l) + energy(off.r))));
    check(energy(off.l) + energy(off.r) < 1e-4 * (energy(base.l) + energy(base.r)), "output \"off\" silences the part (manual: it is not heard)");
    m.parts[0].out1 = true; rack.updateFromMulti(m);

    // the parameter table writes the disk's multi bytes; the decoded multi then drives the rack
    const ParamDef& tune = allParams()[size_t(findParam("m3Tune"))];
    setParam(d, 0, 0, tune, -20);
    check(d.multis[0].parts[2].tune == -20 && d.anyEdited(), "editing a part's tuning changes the multi on the disk image");
    std::printf("%s\n", fails ? "FAILURES" : "all multi tests passed");
    return fails ? 1 : 0;
}
