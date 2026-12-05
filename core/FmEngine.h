// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - FM synthesis engine.
// Routing follows the reverse-engineered SY77 FM description (Annex A, X-Factory "DX7 to SY77 Conversion"):
// operators computed 6 -> 1 each sample; inputs: 0 off, 1 previous operator, 2 WM, 3-5 registers (same sample),
// 6-8 feedback paths (previous sample), 9 accumulator, 10 noise; accumulator = IP0*current + IP1*accumulator.
// Curves (envelope speed, levels) are DX7-derived estimates. Search for "GUESS" for everything unverified.
#pragma once
#include "VoiceFileDisk.h"
#include "Modulation.h"
#include "WmWaves.h"
#include "Models.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace evk {

// ---- parameter curves (shared with the UI for drawing) ----
float egLevel127(int syLevel);                 // SY EG level 0..63 -> 0..127 log units (0.75 dB each)
float egSpeed(int syRate, float rateScaleDelta); // log units per second
float levelScaleOffset(const Operator& o, int note);
double operatorFrequency(const Operator& o, double keyHz);
const char* inputSourceName(int code);

// ---- routing analysis for display ----
struct Edge { int from = 0, to = 0, code = 0, level = 0, slot = 0; enum Kind { Thru, Register, Feedback, Accumulator, Wm, Noise } kind = Thru; };
struct Routing { std::vector<Edge> edges; std::vector<int> carriers; };
Routing analyseRouting(const FmElement& e);

class FmSynth {
public:
    static constexpr int kMaxVoices = 16;
    void setSampleRate(double sr);
    void setVoice(const Voice* v);              // the voice played by new notes (caller keeps it alive)
    // Waveforms for sample elements and drum sets (caller keeps it alive; change only with no notes sounding).
    void setWaveBank(const WaveBank* b) { bank = b; }
    void noteOn(int note, int velocity);
    // parameter locks for the next note-on only (a sequencer step's own settings); cleared by that note-on
    void setNextNoteLocks(const NoteLocks& l) { pendingLocks = l; }
    void noteOff(int note);
    void setSustain(bool down);
    void allNotesOff();
    // MIDI controller input, routed through the voice's controller settings (wheel, aftertouch, CCs)
    void controller(int number, int value);     // 0-127
    void pitchBend(int value14);                // 0..16383, centre 8192
    void channelPressure(int value);            // aftertouch 0-127
    void resetControllers();
    void setChannelVolumeHandledOutside(bool outside) { useChannelVolume = !outside; updateInputs(); }
    // The voice's data was edited: sounding notes pick up levels, pitches, LFO, filter and depth changes at once.
    void voiceDataChanged();
    const ModInputs& inputs() const { return in; }
    // Adds into the four output-group channels: bus[0] group 1 left, [1] group 1 right, [2] group 2 left, [3] group 2 right.
    // Each element is placed by its dynamic pan and sent to its output group(s), as on the SY77.
    void render(float* const* bus, int n);
    // Where the notes' own FX sends (the matrix's FX 1-6 send) go: twelve buses aligned with the render's (FX 1 L, R,
    // FX 2 L, R ...), or null for none. The caller adds them to the FX buses.
    void setSendOut(float* const* s) { sendOut = s; }
    // Only these keys are heard (a drum stem per sound): every note still plays, chokes and takes its voice as always,
    // the others' sound just goes nowhere. nullptr: all heard.
    void setKeyMask(const std::array<bool, 128>* m) { keyMask = m; }
    // with a key mask: the sound of the keys not heard, this render (outputs 0-3), so a sidechain still hears the whole part
    const float* unheard(int ch) const { return keyMask != nullptr && !junk.empty() ? junk.data() + size_t(ch) * size_t(junkLen) : nullptr; }
    // "Original only": the mod matrix and the sequencer's parameter locks (Evenkeel additions) do nothing while set
    void setMatrixBypass(bool off) { matrixOff = off; }
    // The selected voice's song-wide movers, now: 0 Tempo LFO 1, 1 Tempo LFO 2 (-1..1, as if not retriggered),
    // 2 step lane A, 3 lane B (-1..1), 4 mod wheel 1 (0..1), 5 aftertouch (0..1). For the send effects' mapping.
    float clockSource(int which) const;
    // a matrix's Tempo LFO (which 0, 1) or step lane (2, 3) at a beat, -1..1 (the FX section's own movers use this)
    static float moverValue(const ModMatrix& m, int which, double beat);
    // Mono convenience (tests): adds the sum of everything.
    void render(float* out, int n);
    // Multi parts route the whole voice to the part's output groups (bit 0 group 1, bit 1 group 2); -1 = per element.
    void setGroupOverride(int mask) { groupOverride = mask; }
    // Multi parts: tuning in cents, and a static pan (-31..+31) replacing the voice's own pan (-999 = the voice's pan).
    void setPartTuning(float cents) { partCents = cents; }
    void setStaticPan(int pan) { staticPan = pan; }
    // The mod matrix's performance sources: the Perform tab's macros (0..1) and XY pad (-1..1, centre 0).
    struct Perform { float macro[4]{}; float padX = 0, padY = 0; float piece[16]{}; };   // piece: the Perform panel's (0..1)
    void setPerform(const Perform& p) { perf = p; }
    // The clock for the matrix's synced LFOs and step lanes: the tempo, and where the song is (in beats) at the start of
    // the next render; a negative position keeps the synth's own clock running on at the tempo.
    void setClock(double bpm, double beatNow = -1);
    double clockBeat() const { return beat; }
    // Envelope level (0..1) of each operator of the most recent note, index 0 = OP1 .. 5 = OP6. For meters.
    std::array<float, 6> meterLevels() const;

private:
    void renderRaw(float* const* bus, int n);   // render() without the output's DC blocking
    std::vector<float> scratch;                 // render()'s own buses before the DC blocking (4 outputs + 12 sends)
    const std::array<bool, 128>* keyMask = nullptr;
    std::vector<float> junk;                    // where the keys not heard play into
    int junkLen = 0;
    std::array<float, 16> dcX{}, dcY{};         // DC blockers' state
    struct OpState {
        const Operator* o = nullptr;
        double phase = 0, inc = 0;
        double baseInc = 0;                 // phase increment before pitch modulation
        float lv = 0, target = 0, up = 0, dn = 0, outAmp = 0, g0 = 0, g1 = 0, rsd = 0, am = 1;
        float kl[4]{}, rl[2]{};
        float rvd = 0;                      // rate velocity: extra attack (R1) speed from velocity
        float cor = 1;                      // output level correction: lowers the operator's output (carriers, feedback included)
        int hold = 0;                       // samples left before the EG starts (hold time)
        int stage = 0;
        const float* wave = nullptr;
    };
    struct ElemState {
        FmElement data;                         // copy, so the voice can change while notes ring
        OpState ops[6];
        float reg[4]{}, fb[4]{};
        float ncar = 1, level = 1;
        ElementMod mod;                         // LFOs, pitch EG, filters
        int ctrl = 0;                           // samples until the next control-rate update
        float portaCents = 0, portaDecay = 1;   // portamento glide (cents from the target, decay per control block)
        int elementIndex = 0, note = 60, velocity = 100;
        int startDelay = 0;                     // samples before this element starts (the synth staggers its elements)
        double keyHz = 440;
        // dynamic pan (pan memory EG + source) and output groups
        SegmentEg panEg;
        PanMemory pan;
        int panHold = 0;                        // control blocks before the pan EG starts
        float panSrc = 0;                       // fixed part from velocity or note (-1..1)
        float gL = 0, gR = 0, dL = 0, dR = 0;   // current pan gains and per-sample steps
        bool toG1 = true, toG2 = false;
        // sample (WM) elements and drum keys: element 0's "operator" is the amplitude EG, the wave plays through it
        bool wm = false;
        const WaveSet* ws = nullptr;
        const WaveZone* zone = nullptr;
        double spos[3]{}, uniRatio[3]{1, 1, 1};
        double sBase = 0;                       // sample increment at the played pitch, before modulation
        float pitchRatio = 1, amGain = 1, uniGain = 1;
        int nUni = 1, amsNeg = 0;
        float drumFade = 1, drumFadeMul = 1;   // drum keys: some looping waves fade from the strike
        bool uniEnded[3]{};
        bool fromFm = false;                   // sample element whose waveform is the FM element ("waveform = FM", XM)
        // the mod matrix's results for this element (element level, pan offset, feedback scale) and its random source
        float mxLevel = 1, mxPan = 0, mxFb = 1, mxRandom = 0;
        float mxSend[6]{};                      // the note's own sends to the six FX buses (0-1, from the matrix or a lock)
        float mxSm[8]{};                        // each route's smoothed value
        bool mxSmInit = false;
        double mxStart = 0;                     // the clock (beats) when the note started: retriggered LFOs count from it
        NoteLocks locks{};                      // the note's parameter locks (from its sequencer step)
        // model engines (Models.h) standing in for operators' sines (index = processing order, as ops) or, at 6, a
        // sample element's wave; modelOn: a bit for each that plays
        ModelVoice model[7];
        unsigned modelOn = 0;
        double modelHz = 0;                     // a sample element's model: its pitch before modulation
    };
    static constexpr int kChunk = 64;          // sample elements run a chunk ahead of FM elements (they can feed them)
    struct Note {
        bool active = false, released = false, sustained = false;
        int note = 0;
        uint64_t started = 0;
        std::vector<ElemState> elems;
        bool drum = false, alternate = false;   // drum keys are one-shots; one alternate (choke) group per voice
        bool drumLoops = false;                 // a drum key whose wave loops: fades out after a while
        int drumLeft = 0;                       // samples until such a key fades (it ignores its release)
        float wmOut[kChunk]{};                 // this note's sample-element output, for FM input source 2
        float fmOut[kChunk]{};                 // its FM elements' output before their filters (for "waveform = FM")
        float xmLast = 0;                      // last output of a "waveform = FM" sample element (looped XM)
    };

    void setStage(OpState& s, int stage) const;
    void nextStage(OpState& s) const;
    void initOp(OpState& s, const Operator& o, int note, int vel, double keyHz, int scaleNote = -1);
    void release(Note& n);
    void drumNoteOn(int note, int vel);
    void setupSample(ElemState& es, const Element* e, const DrumKey* dk, int note, bool resetPosition);
    void stepEg(OpState& s) const;
    void renderFm(ElemState& e, float* const* bus, int off, int m, const float* wmIn, float* fmOut);
    void matrixFor(ElemState& e, MatrixMods& m, int sampleOffset);   // the voice's mod matrix for one element of one note
    float* const* sendOut = nullptr;
    float syncLfoValue(int which, const ElemState& e, double beatNow) const;
    float laneValue(int which, double beatNow) const;
    Perform perf;
    NoteLocks pendingLocks{};
    double beat = 0, beatsPerSecond = 2;
    void renderWm(ElemState& e, float* const* bus, int off, int m, float* wmOut, const float* fmIn = nullptr);
    const WaveBank* bank = nullptr;

    double sr = 44100.0;
    const Voice* voice = nullptr;
    std::array<Note, kMaxVoices> notes;
    uint64_t counter = 0;
    int lastNote = -1;
    bool sustain = false;
    uint32_t rng = 22222;
    void updateInputs();
    float controllerValue(int assign) const;
    float cc[128]{};
    bool ccSeen[128]{};
    float pressure = 0, bend = 0, volume = 1;   // bend -1..1; volume from the voice's volume controller
    float channelVolume = 1;                    // controller 7 (squared law), always received (MIDI data format 2.2.2.2)
    bool useChannelVolume = true;               // off where the caller applies controller 7 itself (the multi parts)
    bool portamentoOn = true;                   // controller 65, portamento switch
    ModInputs in;
    int lastPitch = -1;                         // for portamento
    bool matrixOff = false;
    int groupOverride = -1;
    float partCents = 0;
    int staticPan = -999;
    std::vector<float> mixTemp;
    void panTargets(ElemState& e, float& l, float& r) const;
};

} // namespace evk
