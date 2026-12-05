// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - shaping the wave ROM towards the original synth's waves. Each wave Evenkeel synthesises (WaveRom.cpp) is
// measured the same way the original's waves were measured on recordings of them (WaveTargets.inc): its level in
// third-octave bands over the attack (0-40 ms), the settling (40-250 ms) and the sustain (250 ms on), and its overall
// level at ten moments from 2 ms to 1.28 s. A filter that changes over time then moves the brightness of each stretch
// and the level over time onto the original's, and the level onto the original's level. The sound underneath stays
// Evenkeel's own synthesis: only broad balances move, never fine detail. A wave that the original holds on (a sustain
// loop) where Evenkeel's dies away, or the other way round, is changed to do as the original does first.
// Plain C++, no JUCE. Deterministic.
#pragma once
#include <array>
#include <string>
#include "WaveRom.h"

namespace evk::rom {

constexpr int kBands = 27;              // third-octave bands, 40 Hz to 16 kHz
constexpr int kEnvPoints = 10;          // 2, 5, 10, 20, 40, 80, 160, 320, 640, 1280 ms
// The ROM's files sit this far under the measured level (room for peaks); the ROM folder's gain.txt adds it back.
constexpr double kFileGainDb = 10.2;

struct Profile {
    std::array<float, kBands> attack {}, settle {}, sustain {};   // dB (mean square in the band)
    std::array<float, kEnvPoints> env {};                          // dB (mean square around each moment)
    bool holds = false;                                            // the original holds on (a sustain loop) at this note
};

const std::array<double, kBands>& bandCentres();
const std::array<double, kEnvPoints>& envTimes();

// The original's wave `number` (1-112, 113-124 the card's) as it sounds at `note`, interpolated between the measured
// notes (and moved up or down beyond them). False if there's no measurement.
bool targetAt(int number, double note, Profile& out);

// A zone measured as it plays at its root (1.6 s, its loop repeating).
Profile measure(const Zone& z);

struct ShapeReport { double maxLevelCut = 0; };   // dB taken off a zone to keep its peaks in range (0 if none)

// Gives a zone a sustain loop from about `fromSeconds`, its level held steady through the loop (for a wave that dies
// away on its own where the original holds on).
void addLoop(Zone& z, double fromSeconds);

// Shapes every zone of `w` towards the original's wave of the same number. Returns false (and leaves `w` alone) if
// there's no measurement for it.
bool shape(Wave& w, ShapeReport* report = nullptr);

} // namespace evk::rom
