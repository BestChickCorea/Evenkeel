// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the SY77's 64 preset dynamic pan memories.
// The ROM data doesn't ship with Evenkeel; these are rebuilt from the owner's manual's table (names as the synth shows
// them). A dump of the synth's own pans (collect2.sh steps 4-5) replaces them: see PresetData.cpp.
// P63 "R&L 1" and P64 "R&L 2" follow copies on two of the owner's disks (internal memories 1 and 2); the synth's own
// dump (0.27.16) showed those copies had been edited (LFO source, other levels).
// Hold times and "narrow" widths are GUESSES; the rates and the note/velocity "wide" depth (100, from the 0.27.16
// recordings on the measured pan law) were measured.
#include "VoiceFileDisk.h"
#include <algorithm>
#include <array>

namespace evk {

namespace {
// Rates from the 0.27.8 recordings, on the pan EG's own rate curve (Modulation.cpp): "L>R slow" crosses the field in
// 3.6 s, "L<>R" swings at 0.26 Hz, "L>R fast" in 0.45 s and "L<>R Fast" at 1.46 Hz. Back-and-forth runs at the
// one-way speeds.
constexpr int SLOW = 26, NORMAL = 30, FAST = 40;          // one-way sweeps
constexpr int LSLOW = SLOW, LNORMAL = NORMAL, LFAST = FAST;   // back-and-forth
constexpr int PAUSE = 18;                                 // hold stored 63..0: 18 = 45 steps, about 0.4 s (GUESS)

PanMemory fixed(const char* name, int pos) {
    PanMemory p; p.name = name;
    for (int& l : p.L) l = pos;
    for (int& l : p.RL) l = pos;
    return p;
}
PanMemory sweep(const char* name, int from, int to, int rate, bool pause) {
    PanMemory p; p.name = name;
    p.L[0] = from;
    for (int i = 1; i < 5; ++i) p.L[i] = to;
    p.R[0] = rate;
    p.RL[0] = p.RL[1] = to;
    if (pause) p.hold = PAUSE;
    return p;
}
PanMemory between(const char* name, int start, int first, int width, int rate, bool pause) {
    PanMemory p; p.name = name;
    p.L[0] = start;
    for (int i = 1; i < 5; ++i) p.L[i] = (i % 2 == 1) == (first > 0) ? width : -width;
    for (int& r : p.R) r = rate;
    p.loop = 0;                                    // repeat from segment 1 while the key is held
    p.RL[0] = p.RL[1] = 0; p.RR[0] = p.RR[1] = 30;
    if (pause) p.hold = PAUSE;
    return p;
}
PanMemory bySource(const char* name, int source, int depth, int egWidth) {
    PanMemory p = egWidth ? between(name, 0, 1, egWidth, LNORMAL, false) : fixed(name, 0);
    p.name = name; p.source = source; p.depth = depth;
    return p;
}
PanMemory raw(const char* name, int src, int depth, int hold, std::array<int, 6> rates, std::array<int, 7> levels, int loop) {
    PanMemory p; p.name = name; p.source = src; p.depth = depth; p.hold = hold;
    for (int i = 0; i < 4; ++i) p.R[i] = rates[size_t(i)];
    p.RR[0] = rates[4]; p.RR[1] = rates[5];
    for (int i = 0; i < 5; ++i) p.L[i] = levels[size_t(i)] - 32;
    p.RL[0] = levels[5] - 32; p.RL[1] = levels[6] - 32;
    p.loop = loop; p.fromDisk = true;
    return p;
}

std::array<PanMemory, 64> build() {
    std::array<PanMemory, 64> t;
    int i = 0;
    t[size_t(i++)] = fixed("Center", 0);
    const int steps[] = {31, 26, 21, 16, 10, 5};
    const char* rn[] = {"Right 6", "Right 5", "Right 4", "Right 3", "Right 2", "Right 1"};
    const char* ln[] = {"Left 6", "Left 5", "Left 4", "Left 3", "Left 2", "Left 1"};
    for (int k = 0; k < 6; ++k) t[size_t(i++)] = fixed(rn[k], steps[k]);
    for (int k = 0; k < 6; ++k) t[size_t(i++)] = fixed(ln[k], -steps[k] - (k == 0 ? 1 : 0));
    t[size_t(i++)] = sweep("L>R slow", -32, 31, SLOW, false);
    t[size_t(i++)] = sweep("L>R", -32, 31, NORMAL, false);
    t[size_t(i++)] = sweep("L>R fast", -32, 31, FAST, false);
    t[size_t(i++)] = sweep("R>L slow", 31, -32, SLOW, false);
    t[size_t(i++)] = sweep("R>L", 31, -32, NORMAL, false);
    t[size_t(i++)] = sweep("R>L fast", 31, -32, FAST, false);
    t[size_t(i++)] = sweep("C>R slow", 0, 31, SLOW, false);
    t[size_t(i++)] = sweep("C>R", 0, 31, NORMAL, false);
    t[size_t(i++)] = sweep("C>R fast", 0, 31, FAST, false);
    t[size_t(i++)] = sweep("C->R slow", 0, 31, SLOW, true);
    t[size_t(i++)] = sweep("C->R", 0, 31, NORMAL, true);
    t[size_t(i++)] = sweep("C->R fast", 0, 31, FAST, true);
    t[size_t(i++)] = sweep("C>L slow", 0, -32, SLOW, false);
    t[size_t(i++)] = sweep("C>L", 0, -32, NORMAL, false);
    t[size_t(i++)] = sweep("C>L fast", 0, -32, FAST, false);
    t[size_t(i++)] = sweep("C->L slow", 0, -32, SLOW, true);
    t[size_t(i++)] = sweep("C->L", 0, -32, NORMAL, true);
    t[size_t(i++)] = sweep("C->L fast", 0, -32, FAST, true);
    t[size_t(i++)] = between("L<>R slow", -32, 1, 31, LSLOW, false);
    t[size_t(i++)] = between("L<>R", -32, 1, 31, LNORMAL, false);
    t[size_t(i++)] = between("L<>R Narrw", -14, 1, 14, LNORMAL, false);
    t[size_t(i++)] = between("L<>R Fast", -32, 1, 31, LFAST, false);
    t[size_t(i++)] = between("R<>L Slow", 31, -1, 31, LSLOW, false);
    t[size_t(i++)] = between("R<>L", 31, -1, 31, LNORMAL, false);
    t[size_t(i++)] = between("R<>L Narrw", 14, -1, 14, LNORMAL, false);
    t[size_t(i++)] = between("R<>L Fast", 31, -1, 31, LFAST, false);
    t[size_t(i++)] = between("C>R<>L Slw", 0, 1, 31, LSLOW, false);
    t[size_t(i++)] = between("C>R<>L S&N", 0, 1, 14, LSLOW, false);
    t[size_t(i++)] = between("C>R<>L", 0, 1, 31, LNORMAL, false);
    t[size_t(i++)] = between("C>R<>L Fst", 0, 1, 31, LFAST, false);
    t[size_t(i++)] = between("C->R<>L Sl", 0, 1, 31, LSLOW, true);
    t[size_t(i++)] = between("C->R<>L", 0, 1, 31, LNORMAL, true);
    t[size_t(i++)] = between("C->R<>L Fs", 0, 1, 31, LFAST, true);
    t[size_t(i++)] = between("C>L<>R Slw", 0, -1, 31, LSLOW, false);
    t[size_t(i++)] = between("C>L<>R S&N", 0, -1, 14, LSLOW, false);
    t[size_t(i++)] = between("C>L<>R", 0, -1, 31, LNORMAL, false);
    t[size_t(i++)] = between("C>L<>R Fst", 0, -1, 31, LFAST, false);
    t[size_t(i++)] = between("C->L<>R Sl", 0, -1, 31, LSLOW, true);
    t[size_t(i++)] = between("C->L<>R", 0, -1, 31, LNORMAL, true);
    t[size_t(i++)] = between("C->L<>R Fs", 0, -1, 31, LFAST, true);
    t[size_t(i++)] = bySource("LFO", 2, 0, 0);      // width comes from the voice's pan LFO controller
    t[size_t(i++)] = bySource("LFO Wide", 2, 100, 0);
    t[size_t(i++)] = bySource("Note Wide", 1, 100, 0);
    t[size_t(i++)] = bySource("Note Narrw", 1, 40, 0);
    t[size_t(i++)] = bySource("NoteW+EG N", 1, 127, 10);
    t[size_t(i++)] = bySource("NoteN+EG W", 1, 50, 28);
    t[size_t(i++)] = bySource("Vel Wide", 0, 100, 0);
    t[size_t(i++)] = bySource("Vel Narrow", 0, 40, 0);
    t[size_t(i++)] = bySource("Vel W+EG N", 0, 127, 10);
    // real data (copied into internal memories on the EVENKEEL and HIGHSIDE disks)
    t[size_t(i++)] = raw("R&L 1", 2, 127, 40, {36, 36, 36, 36, 40, 40}, {32, 56, 8, 56, 8, 56, 8}, 0);
    t[size_t(i++)] = raw("R&L 2", 2, 127, 40, {32, 30, 32, 28, 31, 33}, {32, 0, 63, 0, 63, 0, 63}, 1);
    return t;
}
}

const PanMemory& builtInPresetPan(int index) {
    static const std::array<PanMemory, 64> table = build();
    return table[size_t(std::clamp(index, 0, 63))];
}

const PanMemory* realPresetPan(int index);   // PresetData.cpp: from the owner's dump, if one was given

const PanMemory& presetPan(int index) {
    if (const PanMemory* real = realPresetPan(index)) return *real;
    return builtInPresetPan(index);
}

std::string panMemoryLabel(const DiskImage* d, int b) {
    if (b >= 0 && b < 32) {
        std::string n = d ? d->pans[b].name : std::string();
        while (!n.empty() && n.back() == ' ') n.pop_back();
        return "I" + std::to_string(b + 1) + (n.empty() ? std::string(" (unnamed)") : " " + n);
    }
    const int k = std::clamp(b - 32, 0, 63);
    return "P" + std::to_string(k + 1) + " " + presetPan(k).name;
}

} // namespace evk
