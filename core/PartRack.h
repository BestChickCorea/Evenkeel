// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - 16 parts (one per MIDI channel), each an FM synth playing the voice a multi assigns to it.
#pragma once
#include "FmEngine.h"
#include "SongPlayer.h"
#include "Dynamics.h"
#include <array>
#include <atomic>
#include <string>
#include <vector>

namespace evk {

class PartRack {
public:
    enum class Status { Playable, SampleOnly, NotOnDisk, Unassigned };
    struct Part {
        const Voice* voice = nullptr;
        int voiceIndex = -1;            // index into the disk's voices, or -1
        float volume = 1.0f;            // from the multi (0..1, squared-law)
        int noteShift = 0;
        int groups = 1;                 // output groups from the multi (bit 0 group 1, bit 1 group 2)
        float tuneCents = 0;            // part tuning (1.171875 cents per step, from the manual)
        int staticPan = -999;           // -31..+31, or -999 = the voice's own pan ("VC")
        Status status = Status::Unassigned;
        std::string reason;             // why it is silent, for display
    };

    void setSampleRate(double sr);
    // Assigns every part from a multi (voices taken from `disk`).
    void assignFromMulti(const DiskImage& disk, const Multi& m);
    // Takes a multi's part levels, tuning, shift, pan and output groups again (after an edit), keeping the voices.
    void updateFromMulti(const Multi& m);
    // Overrides one part's voice (voiceIndex into disk.voices, or -1 to clear).
    void assignVoice(const DiskImage& disk, int part, int voiceIndex);   // 1000 + n: the stand-in bank's voice n
    // Evenkeel's own bank, standing in for the SY77's preset voices (a multi's "preset voice": the same kind of
    // instrument from this bank) and offered beside the disk's voices; the caller keeps it alive
    void setStandIn(const DiskImage* standInBank) { standIn = standInBank; }
    static int standInFor(const DiskImage& bank, int presetBank, int number);   // its voice index, or -1
    // The SY77's own factory preset voices (P1 or P2), from a bulk dump of the synth: parts on those presets play
    // them instead of a stand-in. Voice indices 1100 + n (P1) and 1200 + n (P2). Null: back to the stand-ins.
    void setPresetBank(int presetBank, const DiskImage* voices) { if (presetBank == 1 || presetBank == 2) presets[size_t(presetBank - 1)] = voices; }
    const DiskImage* presetBank(int presetBank) const { return presetBank == 1 || presetBank == 2 ? presets[size_t(presetBank - 1)] : nullptr; }
    // A voice from somewhere else (one of your own voices, My voices: voice indices 1400 + n); the caller keeps it alive.
    void assignExternal(int part, const Voice* v, int voiceIndex, const std::string& reason);
    // The voice card in the card slot (null: none): parts on card voices play it. Voice indices 1300 + n.
    void setCard(const DiskImage* voices, const std::string& name) { card = voices; cardName = name; }
    // which factory bank a set of voices is (1 or 2), by its names in order (at least 56 of the 64 must match), or 0
    static int whichPresetBank(const DiskImage& voices);
    const Part& part(int i) const { return parts[size_t(i)]; }

    void clear();                   // no voices (the disk is going away)
    void setWaveBank(const WaveBank* b) { bank = b; for (auto& s : synths) s.setWaveBank(b); }
    void allNotesOff();
    void allNotesOff(int part);
    void voiceDataChanged() { for (auto& s : synths) s.voiceDataChanged(); }
    // the mod matrix's performance sources and clock, for every part
    void setPerform(const FmSynth::Perform& p) { for (auto& s : synths) s.setPerform(p); }
    void setMatrixBypass(bool off) { for (auto& s : synths) s.setMatrixBypass(off); }
    void setClock(double bpm, double beatNow = -1) { for (auto& s : synths) s.setClock(bpm, beatNow); }   // a voice was edited
    // Renders n samples, applying `events` (sorted by offset) on the way; adds into the four output-group channels
    // (group 1 L/R, group 2 L/R).
    void render(const std::vector<SeqEvent>& events, float* const* bus, int n);
    void render(const std::vector<SeqEvent>& events, float* out, int n);   // mono sum (tests)
    // a controller on a part now, outside a render (the Perform panel's links)
    void controller(int part, int cc, int value) { apply({0, part & 15, SeqEvent::Control, cc & 127, value & 127}); }
    std::array<float, 6> meterLevelsForVoice(int voiceIndex) const;
    float activity(int part) const { return act[size_t(part)]; }

    Status statusFor(const Voice* v) const;     // sample voices play once a wave bank is set
    const WaveBank* bank = nullptr;

private:
    const DiskImage* standIn = nullptr;
    std::array<const DiskImage*, 2> presets {};
    const DiskImage* card = nullptr;
    std::string cardName;
    void apply(const SeqEvent& e);
    void renderSegment(float* const* bus, int n, int from);
public:
    // The Space send: each part's output (after its volume, before the multi's effects) times its send, added to
    // L and R (the same length as the render's buses). Null: no send.
    // The FX sends: each part's output (after its volume, before the multi's effects) times its send to each bus, added
    // to that bus's L and R (twelve pointers, aligned with the render's buses; null: no sends).
    // keep: how much of each part stays in its own outputs (1 normally; less when an insert bus takes it)
    void setFxSends(float* const* buses, const std::array<std::array<float, 16>, 6>& sends, const std::array<float, 16>& keep)
    { fxBus = buses; fxSend = sends; dryKeep = keep; }
    // each part's output peak since the last read (for the Mixer's meters; read with exchange(0))
    std::array<std::atomic<float>, 16> peak{};
    // each part's output peak in the current block (audio thread only: the caller clears it each block)
    std::array<float, 16> levelNow{};
    // Rendering stems (Export to DAW): how much of each part reaches the mix and the FX buses (0 or 1), and whether the
    // parts' own dry sound does (0: only what they send to the FX buses). Levels and meters are taken before this, so
    // anything following a part's level moves the same in every stem.
    std::array<float, 16> stemGain{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    float stemDry = 1.0f;
    void setKeyMask(int part, const std::array<bool, 128>* m) { if (part >= 0 && part < 16) synths[size_t(part)].setKeyMask(m); }
    // Each part's channel compressor (an Evenkeel addition): before its volume and sends, like an insert on a desk's
    // channel. It listens to the part itself, or to another part (a sidechain: the bass ducking under the kick), before
    // that part's volume, so a part turned all the way down can still be the key.
    struct ChannelComp { bool on = false; CompSettings s; int key = -1; };     // key: -1 the part itself, 0-15 that part
    void setChannelComp(int part, const ChannelComp& c) { if (part >= 0 && part < 16) comp[size_t(part)] = c; }
    std::array<std::atomic<float>, 16> compGr{};                 // how much each is turning down (dB), the last block's most
    // each part's sound this block, before its volume (mono, the whole block): the sidechains' keys
    const float* keySignal(int part) const { return keys[size_t(part & 15)].data(); }
private:
    float* const* fxBus = nullptr;
    std::array<std::array<float, 16>, 6> fxSend{};
    std::array<float, 16> dryKeep{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    std::vector<float> monoTemp;

    std::array<FmSynth, 16> synths;
    std::array<Part, 16> parts;
    std::array<float, 16> cc7 {}, cc11 {}, act {};
    std::vector<float> temp;
    std::array<ChannelComp, 16> comp{};
    std::array<Compressor, 16> comps;
    std::array<std::vector<float>, 16> keys;
    std::vector<float> gainBuf, ownL, ownR;
    std::array<float, 16> grMost{};
    double sr = 44100.0;
};

} // namespace evk
