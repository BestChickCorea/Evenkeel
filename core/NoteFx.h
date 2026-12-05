// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - note effects that sit between the keyboard/MIDI input and the synth:
// scale lock (snap notes to a key/scale) and an arpeggiator. Plain C++, no JUCE.
#pragma once
#include <cstdint>
#include <vector>

namespace evk {

struct NoteEvent {
    int offset = 0;     // sample position within the block
    int note = 60;
    int velocity = 100;
    bool on = true;
};

struct ArpSettings {
    bool enabled = false;
    int mode = 0;               // see NoteFx::arpModeNames()
    double stepBeats = 0.25;    // length of one step in quarter notes (0.25 = 1/16)
    int octaves = 1;            // 1-4
    float gate = 0.6f;          // fraction of a step the note sounds (0.1-1.0)
    bool latch = false;         // keep playing after keys are released
};

class NoteFx {
public:
    NoteFx();
    void setSampleRate(double sr);
    void setScale(int root, int type);          // type 0 = off (chromatic)
    void setArp(const ArpSettings& s);

    // `in` must be sorted by offset. Appends output events (sorted) to `out`.
    void process(const std::vector<NoteEvent>& in, int numSamples, double bpm, std::vector<NoteEvent>& out);
    // Releases every sounding note (offset 0) and forgets held keys.
    void allNotesOff(std::vector<NoteEvent>& out);

    int quantize(int note) const;

    static int numScales();
    static const char* scaleName(int type);
    static int scaleSteps(int type, int* steps12);   // the scale's semitones above its root (fills up to 12); how many
    static int numArpModes();
    static const char* arpModeName(int mode);

    enum Mode { Up, Down, UpDown, DownUp, Random, AsPlayed, Chord };

private:
    struct Held { int note; int velocity; uint64_t order; };

    void handleInput(const NoteEvent& e, int pos, std::vector<NoteEvent>& out);
    void emitOn(int note, int vel, int pos, std::vector<NoteEvent>& out);
    void emitOff(int note, int pos, std::vector<NoteEvent>& out);
    void arpStep(int pos, double stepSamples, std::vector<NoteEvent>& out);
    void arpReleaseSounding(int pos, std::vector<NoteEvent>& out);
    void arpStop(int pos, std::vector<NoteEvent>& out);
    void rebuildArpListFromPhysical();
    bool anyPhysicalHeld() const;

    double sr = 44100.0;
    int scaleRoot = 0, scaleType = 0;
    ArpSettings arp, pendingArp;
    bool arpChanged = false;

    int physicalVel[128];       // >0 while the key is physically down (velocity)
    int mapped[128];            // pass-through: which output note each input key produced (-1 none)
    int outCount[128];          // how many sources keep an output note on
    std::vector<Held> arpNotes; // notes the arpeggiator cycles through
    std::vector<int> sounding;  // arp notes currently on
    uint64_t orderCounter = 0;
    bool running = false;
    double toStep = 0, gateLeft = -1;
    bool gateArmed = false;            // a gate is counting down (the notes of this step are sounding)
    long step = 0;
    uint32_t rng = 0x12345u;
    int lastRandom = -1;
};

} // namespace evk
