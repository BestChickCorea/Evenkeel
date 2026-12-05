// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - its own wave ROM: 112 waves that follow the SY77's preset wave list (piano, trumpet, strings, choir,
// analog saw, drums...) but are Evenkeel's own sounds, synthesised offline and written as ordinary WAV files.
//
// The SY77's ROM isn't on the disks and isn't Evenkeel's to ship, so this is the next best thing: the same list,
// the same jobs (multi-sampled pitched waves with sustain loops, one-shot transients and drums), built with
// slower, more careful methods than the instant stand-ins in WmWaves (physical string models, modal bars and
// bells, a piano with stretched and beating partials, bowed and blown tones with formants, ensembles and
// crossfaded loops, analog-style drums).
//
// The files use the same naming as your own samples ("026 Strings C3.wav", root note in the name and in the sampler
// chunk, loop points in the sampler chunk), so the WAV loader reads them, and any of them can be replaced by
// dropping your own file with the same number into your sample folder.
// Deterministic: the same version always writes the same files.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace evk::rom {

constexpr const char* kVersion = "1.3";
constexpr int kWaves = 112 + 12;    // the 112 preset waves, then the 12 waves of the Drums 1 card (S7702)
constexpr double kRate = 44100.0;

struct Zone {
    std::vector<float> data;
    int root = 60;                  // MIDI note (C3 = 60, Yamaha naming)
    int loopStart = -1, loopEnd = -1;
};

struct Wave {
    int number = 0;                 // 1-112, the manual's wave number; 113-124 = card waves 1-12 ("c001" ...)
    bool card() const { return number > 112; }
    std::string name;
    std::vector<Zone> zones;
};

Wave make(int number);                                                   // builds one wave (all its zones)
std::string fileName(const Wave& w, const Zone& z);                      // "026 Strings C3.wav"
bool writeWav(const std::string& path, const Zone& z, std::string& error);   // 16-bit mono 44.1 kHz + sampler chunk

// Writes the whole ROM (and a short README) into `folder`, creating it. `progress` gets 1..kWaves as waves finish and
// may return false to stop. Returns the number of files written; problems go to `report`.
int writeRom(const std::string& folder, std::string& report, const std::function<bool(int)>& progress = {});

// True if `folder` holds a complete ROM of this version (its stamp file says so).
bool isInstalled(const std::string& folder);

} // namespace evk::rom
