// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - SY77 "ALL" disk image reader (.T01, .T02, ...)
// From an early investigation script (not kept). Read-only: never writes to the image.
#pragma once
#include "Models.h"
#include <cstdint>
#include <string>
#include <array>
#include <vector>

namespace evk {

struct Operator {
    int op = 0;                 // 6..1
    int R[4]{}, RR[2]{}, L[4]{}, RL[2]{};
    int L0 = 0;                 // envelope start level (the EG begins here at key-on)
    int SLP = 3, HT = 63, RS = 0, FAMS = 0, VSON = 0;   // HT stored 63..0 = hold time 0..63
    int src0 = 0, src1 = 0;     // input sources: 0 off, 1 thru, 2 WM, 3-5 reg, 6-8 feedback, 9 accumulator, 10 noise
    int dst = 0;                // store output in register/feedback path 1-3 (0 = none)
    int oac0 = 0, oac1 = 0;     // accumulator input selects (IP0, IP1)
    int shift0 = 0, shift1 = 0; // input levels 0-7 (0 = not connected)
    int cor = 0, pwave = 0, fmlpms = 0, pes = 0, fpm = 0, koe = 0, phase = 0, fpd = 0, tl = 0;
    int bp[4]{}, egos[4]{};
    int rvsw = 0, fpc = 1, fpf = 0;
    bool wmEg = false;         // (Evenkeel) the amplitude EG of a sample element, carried by an operator slot
};

struct Switches {
    int level = 127, detune = 0, noteShift = 0, noteLo = 0, noteHi = 127, velLo = 1, velHi = 127, panTable = 0;
    bool microTuning = false, out1 = true, out2 = false;   // output groups: an element on neither is not heard
};

// A dynamic pan memory (Voice common job 6). Internal memories 1-32 are on the disk; presets 1-64 are in the SY77's
// ROM (Evenkeel rebuilds them from the manual's descriptions). Element pan byte: 0-31 internal, 32-95 preset 1-64.
struct PanMemory {
    int source = 0;             // 0 velocity, 1 note number, 2 LFO
    int depth = 0;              // 0-127: how far the source moves the position
    int hold = 63;              // key-on delay, stored 63..0 (63 = none), as the operator EG
    int R[4]{63, 63, 63, 63}, RR[2]{63, 63};
    int L[5]{}, RL[2]{};        // -32 (full left) .. +31 (full right)
    int loop = 3;               // segment the EG repeats from (0-2), 3 = holds at level 4
    std::string name;
    bool fromDisk = false;      // false for presets rebuilt from the manual (GUESS)
};

// The four effect units (Voice common job 10 / Multi job 7). Bytes, in order: mode, mod 1 (type, balance, level,
// 4 parameters), mod 2, reverb 1 (type, balance, level, 3 parameters), reverb 2, stereo mix 1, stereo mix 2.
struct EffectUnit {
    int type = 0, balance = 0, level = 100;     // balance and level 0-100 %
    int p[4]{};                                 // raw parameters; meaning depends on the type
};
struct EffectSettings {
    int mode = 0;                               // 0 off, 1-3 (see Effects.h)
    bool mix1 = false, mix2 = false;            // add the dry group 1 / group 2 sound to the output
    EffectUnit mod[2], rev[2];
};
EffectSettings decodeEffects(const uint8_t* b29);

struct FilterParams {
    enum Mode { Thru = 0, LowPass = 1, HighPass = 2 };     // filter 2 is never high-pass
    enum Control { Eg = 0, Lfo = 1, EgVa = 2 };            // what moves the cutoff
    int mode = Thru, cutoff = 127, control = Eg;           // cutoff 0-127
    int R[4]{}, RR[2]{}, L[5]{}, RL[2]{};                  // filter EG: rates 0-63, levels -64..+63 (L0..L4)
    int rateScale = 0;                                     // -7..+7
    int bp[4]{0, 42, 84, 127}, os[4]{};                    // cutoff key scaling: break-point notes and offsets (-127..+127)
};

struct FmElement {
    Operator ops[6];            // ops[0] = OP6 ... ops[5] = OP1 (processing order)
    int algNum = 1;             // 1-based, as displayed
    // pitch EG: rates R1-R3 and release, levels L0-L3 and release (-64..+63)
    int pegR[3]{63, 63, 63}, pegRR = 63, pegL[4]{}, pegRL = 0;
    int pegRange = 0;           // 0 = 1/2 octave, 1 = 1 octave, 2 = 2 octaves, 3 = 8 octaves
    int pegRateScale = 0, pegVelSw = 0;
    // main LFO: wave 0 triangle, 1 saw down, 2 saw up, 3 square, 4 sine, 5 sample & hold
    int lfoSpeed = 0, lfoDelay = 0, lfoPmd = 0, lfoAmd = 0, lfoFmd = 0, lfoWave = 0, lfoPhase = 0;
    // sub LFO (pitch only, all operators): wave 0 triangle, 1 saw down, 2 square, 3 sample & hold; mode 0 delay, 1 decay
    int subWave = 0, subSpeed = 0, subMode = 0, subTime = 0, subPmd = 0;
    FilterParams filter[2];
    int resonance = 0;          // 0-99, both filters
    int filterVelSens = 0;      // -7..+7
    int filterLfoSens = 0;      // -7..+7
    const Operator& byNumber(int n) const { return ops[6 - n]; }
};

// A sample (WM) element: a waveform from the SY77's wave ROM (or a card), with its own amplitude EG, pitch EG,
// LFO and the same two filters as an FM element (WM element jobs 1-7 in the manual). 99 bytes on disk.
struct WmElement {
    enum Source { Preset = 0, Card = 1, Fm = 2 };
    int source = Preset;        // 0 preset ROM, 1 card, 2 "waveform = FM" (the FM element's output)
    int wave = 0;               // stored 0-based: 0 = preset 1 (Piano)
    int fixedPitch = 0;         // 0 normal (follows the keyboard), 1 fixed at `fixedNote`
    int fixedNote = 60;
    int fine = 0;               // -64..+63
    int pms = 0;                // pitch modulation sensitivity 0-7
    // pitch EG (as the FM element's, range 1/2, 1 or 2 octaves)
    int pegR[3]{63, 63, 63}, pegRR = 63, pegL[4]{}, pegRL = 0, pegRange = 2, pegRateScale = 0, pegVelSw = 0;
    // LFO: wave 0 triangle .. 5 sample & hold
    int lfoSpeed = 0, lfoDelay = 0, lfoPmd = 0, lfoAmd = 0, lfoFmd = 0, lfoWave = 0, lfoPhase = 0;
    FilterParams filter[2];
    int resonance = 0, filterVelSens = 0, filterLfoSens = 0;
    // amplitude EG: mode 0 attack (starts at 0), 1 hold (starts at maximum for the hold time). R[0] is R1 or the hold time.
    int egMode = 0, R[4]{63, 63, 63, 0}, RR = 63, L2 = 63, L3 = 63, rateScale = 0;
    int bp[4]{24, 43, 64, 96}, os[4]{};          // output level scaling: break-point notes and offsets (-127..+127)
    int velSens = 0, rateVel = 0, ams = 0;       // velocity -7..+7, rate velocity switch, amplitude mod sens -7..+7
};

// One key of a drum set (C1-C6, 61 keys): a waveform played as a one-shot at its own pitch, level and position.
struct DrumKey {
    int source = 0, wave = 0;   // as WmElement (wave 0-based)
    int level = 127;
    int fine = 0, noteShift = 0;    // -64..+63
    int pan = 0;                // static pan -31..+31
    bool out1 = true, out2 = false, alternate = false;   // output groups; alternate = the one choke group
};

struct Element {
    enum class Type { FM, WM } type = Type::FM;
    FmElement fm;
    WmElement wm;
    Switches sw;
    PanMemory pan;              // the element's dynamic pan memory, resolved when the voice is decoded
    int blockOffset = 0;        // byte offset of the element's data within the voice record
    int switchOffset = 0;       // byte offset of its level/detune/key-range block
};

// How the voice responds to wheels, pedals and other MIDI controllers (Voice common job 12 in the manual).
// assign = MIDI controller number 0-120, or 121 = aftertouch. Depths 0-127.
struct VoiceControllers {
    static constexpr int aftertouch = 121;
    int bendRange = 2;                          // pitch wheel range, semitones 0-12
    int aftertouchBend = 0;                     // aftertouch pitch bend, semitones -12..+12
    int pitchModAssign = 1, pitchModDepth = 0;  // adds vibrato (to the LFO's pitch depth)
    int ampModAssign = 0, ampModDepth = 0;      // adds tremolo
    int filterModAssign = 0, filterModDepth = 0;// adds LFO filter movement
    int panLfoAssign = 0, panLfoDepth = 0;      // pan LFO depth (pan arrives with the output stage)
    int cutoffAssign = 0, cutoffDepth = 0;      // raises filter cutoff
    int panBiasAssign = 0, panBiasDepth = 0;    // moves pan position (pan arrives with the output stage)
    int egBiasAssign = 0, egBiasDepth = 0;      // lowers operator levels, weighted by each operator's AModSens
    int volumeAssign = 0, volumeLowLimit = 0;   // controller volume, never below the low limit
    int microTuning = 0, randomPitch = 0;       // random pitch 0-7
    int portamentoMode = 0, portamentoTime = 0; // mode: 0 fingered, 1 full time (mono voices only); time 0-127
};

// Evenkeel's mod matrix (beyond the SY77): per voice, 8 routes from a source to a destination with an amount. It lives
// with the disk image in Evenkeel's sessions; SY77 files and SysEx don't carry it.
struct ModSlot {
    enum Source { None, MainLfo, SubLfo, PitchEg, FilterEg, Velocity, Key, ModWheel1, ModWheel2, Aftertouch, Breath, Foot,
                  Expression, PitchBend, Random,
                  Macro1, Macro2, Macro3, Macro4, PadX, PadY,      // the Perform tab (macros 0..1; the pad -1..1, centre 0)
                  Lfo3, Lfo4,                                       // the Tempo LFOs 1 and 2 (ModMatrix::lfo)
                  LaneA, LaneB,                                     // the matrix's step lanes
                  Piece1, Piece2, Piece3, Piece4, Piece5, Piece6, Piece7, Piece8,      // the Perform panel's pieces (0..1)
                  Piece9, Piece10, Piece11, Piece12, Piece13, Piece14, Piece15, Piece16,
                  NumSources };
    enum Dest { Off, Pitch, OpLevel, Cutoff, Resonance, ElementLevel, Pan, LfoSpeed, VibratoDepth, TremoloDepth, Feedback,
                Send1, Send2, Send3, Send4, Send5, Send6,         // how much of the note goes to each FX bus (Evenkeel's send effects)
                NumDests };
    enum Curve { Linear, Exponential, Logarithmic, SCurve, Stepped, NumCurves };
    int source = None, dest = Off;
    int amount = 0;             // -100..100 (% of the destination's range)
    int element = 0;            // 0 = every element, 1-4 = that element
    int op = 0;                 // pitch and operator level of an FM element: 0 = every operator, 1-6 = that operator
    int curve = Linear;         // how the source's travel maps onto the amount
    int smooth = 0;             // lag, ms (0-2000): the route glides to new values
    bool active() const { return source != None && dest != Off && amount != 0; }
    bool operator==(const ModSlot& o) const { return source == o.source && dest == o.dest && amount == o.amount && element == o.element
                                                     && op == o.op && curve == o.curve && smooth == o.smooth; }
};
// A parameter lock: a step's own offset to one of the matrix's destinations, for that note only (amount -100..100,
// the destination's range as in the matrix; dest Off = unused).
struct NoteLock {
    uint8_t dest = 0;
    int8_t amount = 0;
    bool operator==(const NoteLock& o) const { return dest == o.dest && amount == o.amount; }
};
constexpr int kNoteLocks = 4;
using NoteLocks = std::array<NoteLock, kNoteLocks>;
inline bool anyLocks(const NoteLocks& l) { for (const auto& x : l) if (x.dest != 0 && x.amount != 0) return true; return false; }

// A Tempo LFO (1 and 2) of the matrix: one cycle per `division` (syncDivisionBeats), locked to the song
// position (or, with `retrigger`, starting at each note).
struct SyncLfo {
    enum Shape { Sine, Triangle, SawUp, SawDown, Square, SampleHold, NumShapes };
    int division = 5;           // index into the sync divisions (5 = 1/4)
    int shape = Sine;
    bool retrigger = false;
    bool operator==(const SyncLfo& o) const { return division == o.division && shape == o.shape && retrigger == o.retrigger; }
};
// A step lane: up to 16 values (-100..100) stepped through at `division`, locked to the song position.
struct StepLane {
    static constexpr int kSteps = 16;
    int length = 16;            // 1-16
    int division = 11;          // index into the sync divisions (11 = 1/16)
    bool glide = false;         // slide from each step to the next instead of jumping
    std::array<int, kSteps> step{};
    bool operator==(const StepLane& o) const { return length == o.length && division == o.division && glide == o.glide && step == o.step; }
};
constexpr int kSyncDivisions = 14;
double syncDivisionBeats(int division);   // length in beats (quarter notes): "1 bar" = 4
const char* syncDivisionName(int division);   // "4 bars" ... "1/4" "1/8T" ... "1/32"
const char* syncLfoShapeName(int shape);
const char* modCurveName(int curve);
struct ModMatrix {
    static constexpr int kSlots = 8;
    std::array<ModSlot, kSlots> slot{};
    std::array<SyncLfo, 2> lfo{};       // Tempo LFO 1, 2
    std::array<StepLane, 2> lane{};     // lane A, lane B
    VoiceModels models;                 // the model engines standing in for operators' sines and elements' waves
    bool any() const { for (auto& s : slot) if (s.active()) return true; return false; }   // a route does something
    bool isDefault() const { return *this == ModMatrix{}; }                                  // nothing set at all
    bool operator==(const ModMatrix& o) const { return slot == o.slot && lfo == o.lfo && lane == o.lane && models == o.models; }
};
const char* modSourceName(int source);   // "Main LFO", "Mod wheel 2" ...
const char* modDestName(int dest);       // "Pitch", "Operator level" ...
std::string modDestRange(int dest);      // what 100% means: "12 semitones", "24 dB" ...
// A matrix as text, for sessions and the disk's sidecar file: "source,dest,amount,element,op[,curve,smooth]" per route,
// ';' between, then (when set) "|L1=division,shape,retrigger", "|L2=...", "|A=length,division,glide,v1,...,v16", "|B=..."
// and "|M<element><slot>=type,s0,...,s11" for each model (Models.h) (older Evenkeel versions read the routes and ignore
// the rest)
std::string matrixToText(const ModMatrix& m);
bool matrixFromText(const std::string& text, ModMatrix& m);   // false (m empty) when the text doesn't parse
// The sidecar file that carries a disk's mod matrices beside it ("<disk file>.evkmod"); SY77 files can't hold them
std::string matrixSidecarPath(const std::string& diskPath);

struct Voice {
    int slot = 0;               // 1-based
    std::string name;
    int mode = 0;
    std::string modeName;
    bool isDrumSet = false;
    bool decoded = false;
    std::vector<Element> elements;
    std::vector<DrumKey> drumKeys;  // drum sets: 61 keys, C1 (36) .. C6 (96)
    int volume = 127;               // voice volume (Voice common)
    VoiceControllers controllers;
    ModMatrix matrix;               // Evenkeel's mod matrix (beyond the SY77; empty unless set)
    // The pitch each MIDI note plays (in semitones, 60 = C3) under the voice's micro tuning (Voice common 11):
    // used by the elements whose micro tuning switch is on; the others play equal temperament.
    float micro[128];
    Voice() { for (int n = 0; n < 128; ++n) micro[n] = float(n); }
    EffectSettings effects;
    bool isMono() const { return mode >= 0 && mode <= 2; }
    bool hasFM() const;
    bool hasSamples() const;
};

// A multi: which voice plays on each of the 16 MIDI channels.
struct MultiPart {
    enum Memory { Internal = 0, Card = 1, Preset1 = 2, Preset2 = 3 };
    int memory = Internal;      // only Internal voices are on the disk
    int voiceNumber = 1;        // 1-based
    int volume = 100, tune = 0, noteShift = 0, panRaw = 0;
    bool out1 = true, out2 = false;             // output groups for this part
};
struct Multi {
    int number = 1;             // 1-based
    std::string name;
    MultiPart parts[16];
    EffectSettings effects;
};

// The song in the disk's sequencer area (format reverse-engineered).
struct SongEvent {
    enum Kind : uint8_t { Note, Control, Aftertouch, Bend, Unknown };
    uint32_t tick = 0;
    Kind kind = Note;
    uint8_t a = 0, b = 0;       // note: key, velocity | control: number, value | bend: lsb, msb
    uint16_t gate = 0;          // note length in ticks (the disk keeps it in 4s)
};
struct SongTrack {
    int number = 0;             // 0-15 (plays on Song::channels[number])
    std::vector<SongEvent> events;
    uint32_t lengthTicks = 0;
    int notes = 0, unknownEvents = 0;
};
// A pattern stored on the disk: its blocks are tagged like track 16 after the song's tracks; the table at 0x10C26 (9 bytes
// per pattern number 1-99: in use, time signature, bars, start, end; 0x10C23: the area's size) says which block is which.
struct SongPattern {
    int number = 0;             // 1-99
    int bars = 0;               // 1-32
    int beatsPerBar = 4, beatUnit = 4;
    SongTrack track;
};
// A time signature byte (the song's per-measure map at 0x1083C and the pattern table): (beats - 1) * 8 + sixteenths per
// beat, so 0x1C = 4/4 and 0x04 = 1/4. Only quarter-note beats appear on the disks; 8ths and 16ths are inferred.
bool decodeMeter(uint8_t v, int& beats, int& unit);
struct Song {
    static constexpr int ppq = 96;
    int tempoGuess = 120;       // byte 0x1C of the song header, in BPM (confirmed by the synth's clock in 0.27.3)
    std::array<int, 16> channels {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};   // each track's output channel
    std::vector<SongTrack> tracks;
    std::vector<SongPattern> patterns;
    bool patternsByTable = true;    // false: the table didn't match the blocks, so they're numbered in the order stored
    // The song's time signature, one byte per measure 1-999 (decodeMeter); empty if not readable.
    std::vector<uint8_t> meters;
    // Track 16, the pattern track (0x10FA1, when the header's track flags say it holds something): pattern numbers 1-99,
    // 0x80 = repeat start, 0x80 + n = repeat end (n times), 0xFF = end.
    std::vector<uint8_t> patternTrack;
    uint32_t lengthTicks = 0;
    bool empty() const { return tracks.empty() && patterns.empty(); }
};

struct DiskImage {
    std::string path, title;
    std::vector<Voice> voices;
    std::vector<Multi> multis;
    Song song;
    std::vector<uint8_t> raw;          // the whole file, including any edits (edits are written here, byte for byte)
    std::vector<uint8_t> original;     // as loaded (or last saved): for "edited" marks and revert
    bool synthAll = false;             // a "Synth All" file (.J01 ...): voices, multis, pans, micro tunings, no song
    PanMemory pans[32];                // internal dynamic pan memories 1-32 (disk 0x800, 27 bytes each)
    // The two internal micro tunings (disk 0x200 and 0x310): per MIDI note a 16-bit pitch (1/1024 octave above C#-2),
    // then a 10-character name. Here: semitones (60 = C3).
    float microTables[2][128];
    std::string microNames[2];
    PanMemory panMemory(int elementPanByte) const;   // 0-31 internal, 32-95 preset
    // Returns false and fills err on failure.
    static bool load(const std::string& path, DiskImage& out, std::string& err);
    static bool parse(const std::vector<uint8_t>& data, DiskImage& out, std::string& err);

    // Where voice k sits in an SY77 file (bank A-C records are 720 bytes, bank D 1376).
    static size_t voiceOffset(int k);
    static size_t voiceSize(int k);
    // Where voice k's record is now. A voice in A-C that has grown past what its slot holds (more than two elements:
    // the SY77 keeps those in D1-D16 only) lives in a full-size record (bank D layout) past the end of the file data;
    // saving for the SY77 (disk file, SysEx) writes it back into its slot cut to two elements.
    size_t recordOffset(int k) const { return k >= 0 && k < 64 && wideAt[size_t(k)] ? wideAt[size_t(k)] : voiceOffset(k); }
    size_t recordSize(int k) const { return k >= 0 && k < 64 && wideAt[size_t(k)] ? voiceSize(48) : voiceSize(k); }
    int layoutSlot(int k) const { return k >= 0 && k < 64 && wideAt[size_t(k)] ? 48 : k; }   // which slot's layout the record has
    bool isWide(int k) const { return k >= 0 && k < 64 && wideAt[size_t(k)] != 0; }
    void widenVoice(int k);            // gives an A-C voice a full-size record (the same voice, re-packed); no-op otherwise
    void dropWide();                   // back to the file's own records only
    std::vector<uint8_t> hwRecord(int k) const;   // voice k as an SY77 slot holds it (cut to two elements if wide)
    size_t fileSize = 0;               // the file's own bytes; raw and original may run past it (wide records)
    std::array<size_t, 64> wideAt{};
    std::array<ModMatrix, 64> matrices{};   // Evenkeel's mod matrix per voice (copied into Voice::matrix)
    std::array<ModMatrix, 64> originalMatrices{};   // as last loaded or saved (for "edited")
    void reparseVoice(int k);
    void reparseMultis();              // after changing raw bytes of the multis          // after changing raw bytes of voice k (keeps the Voice object's address)
    bool voiceEdited(int k) const;
    bool anyEdited() const;
    void revertVoice(int k);
    bool save(const std::string& toPath, std::string& err);   // writes the file (wide voices cut to fit) and the matrices'
                                                              // sidecar; on success it becomes the new baseline
};

const char* presetWaveName(int wave);    // 1-based preset wave names from the owner's manual, or nullptr

// Micro tuning (Voice common 11). Selection byte: 0, 1 = internal 1, 2; 2-65 = preset 1-64; 66, 67 = card 1, 2.
std::string microTuningName(int selection, const DiskImage* d = nullptr);   // "P2 Pure major C", "I1 SuperCMajr"
bool microTuningKnown(int selection);        // false for the presets the manual names but doesn't describe (GUESS: equal)
// Fills `pitch` (semitones per MIDI note). Card tunings and unknown presets give equal temperament.
void microTuning(int selection, const DiskImage* d, float pitch[128]);

// A micro tuning table as stored (per note a pitch in 1/1024 octave above C#-2) into semitones. The synth keeps only the
// position within the octave for pitches below C#-2 (C-2, or the low end of a reversed table), so those are unwrapped
// by following the neighbouring notes.
void decodeMicroTable(const int raw[128], float pitch[128]);

const PanMemory& presetPan(int index);   // 0-63 = preset P1-P64
std::string panMemoryLabel(const DiskImage* d, int elementPanByte);   // "P1 Center", "I1 R&L 1"

// ---- the synth's own preset pans and micro tunings, from the owner's dumps (none ship with Evenkeel) ----
// collect2.sh copies them into internal memory and dumps them; each one is recognised by its name. A preset with real
// data replaces the rebuilt one everywhere (voices decoded after loading). Pure major/minor and mean tone keys that
// weren't dumped are the dumped key's table moved to the new key, A kept where the synth keeps it (GUESS).
struct PresetDataCount { int pans = 0, tunings = 0; };
PresetDataCount loadPresetData(const std::vector<uint8_t>& syx);   // adds what it recognises; call before decoding voices
void clearPresetData();
bool presetPanReal(int index);           // 0-63
bool presetTuningReal(int preset);       // 1-64: this preset (not a key derived from another)
int presetPanCount();
int presetTuningCount();

} // namespace evk
