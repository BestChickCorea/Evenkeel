// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - waveforms for sample (WM) elements and drum sets.
//
// The SY77's 112 preset waves live in its wave ROM, which isn't on the disks and isn't Evenkeel's to ship.
// So every wave has two possible sources:
//   1. Your own samples: a folder of WAV files named by wave number, e.g. "026 Strings C3.wav"
//      (several files with the same number = a multi-sample, split between their root notes; a loop in the
//      file's sampler chunk is used; card waves are named "c003 ...").
//   2. A stand-in: a sound Evenkeel builds itself from the manual's description of the wave (strings, choir,
//      analog saw, piano, bass drum...). Close in kind so voices and songs are heard, not copies.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace evk {

struct WaveZone {
    std::vector<float> data;
    double rate = 44100;        // sample rate of `data`
    float rootNote = 60;        // MIDI note the sample sounds at when played at `rate` (C3 = 60, Yamaha naming)
    int loopStart = -1, loopEnd = -1;   // sustain loop [start, end), -1 = one-shot
    int keyLo = 0, keyHi = 127;
};

struct WaveSet {
    std::string name;
    std::vector<WaveZone> zones;        // sorted by key range
    bool standIn = true;
    std::string file;                   // the first file it came from (user samples)
    int unison = 1;                     // stand-ins: detuned copies played together (ensembles, choirs)
    float unisonCents = 0;
    const WaveZone* zoneFor(int note) const;
};

class WaveBank {
public:
    static constexpr int kPresets = 112;
    WaveBank();                                     // builds the stand-ins (about a quarter of a second)
    const WaveSet* preset(int index) const;         // 0-based (0 = preset 1, Piano)
    const WaveSet* card(int index) const;           // user-supplied card waves; a neutral stand-in otherwise
    bool hasCard(int index) const;                  // a real (user-supplied) card wave
    // Loads WAV files from a folder (see above). Returns how many waves were replaced; `report` lists problems.
    int loadFolder(const std::string& folder, std::string& report);
    int userWaveCount() const;
    static std::string presetName(int index);       // "Strings" (0-based index)
    // Where a preset wave sounds against the key, in octaves (0-based index). The original pitches some of its waves
    // as the instruments are written rather than as they sound: the guitars, basses, cello and contrabass, sitar and
    // a few synth waves an octave below the key, the piccolo, xylophone and glockenspiel an octave above (measured on
    // recordings of it). Evenkeel's waves do the same, so a voice plays in the octave the original plays it in.
    static int presetOctave(int index);
    // Card waves. The disks' card waves are from Yamaha's Drums 1 card (S7702), the only 12-wave SY77 drum card:
    // Kick, SD 1 Dry, SD 1 Rim, SD 2, SD 3, Tom 1, Tom 2, HH Light, HH Mid, HH Heavy, HH Open, HH Pedal.
    static constexpr int kDrumsCardWaves = 12;
    static std::string cardName(int index);         // "(Drums 1) Tom 2" for 0-11, "" otherwise
    static std::string waveLabel(int source, int index);   // "P026 Strings", "Card 4", "FM"

    // One bank shared by every Evenkeel in the process, built on first use.
    static std::shared_ptr<const WaveBank> standard();

private:
    std::vector<WaveSet> presets;
    std::vector<WaveSet> cards;
    WaveSet cardStandIn;
};

// Reads a WAV file (PCM 8/16/24/32-bit or 32-bit float, any channel count, mixed to mono), with the sampler
// chunk's root note and first loop if present. Returns false with a reason on failure.
bool readWav(const std::string& path, WaveZone& out, int& rootFromFile, std::string& error);

} // namespace evk
