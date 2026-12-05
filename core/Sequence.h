// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the sequencer, organised like the SY77's (Song mode and Pattern mode in the manual):
//   tracks 1-15 hold recorded data; track 16 is the pattern track: a chain of the 99 patterns with repeat marks.
//   96 clocks per quarter note (the SY77's resolution), one time signature per song or pattern.
// Plain C++, no JUCE. The edit jobs follow Song edit jobs 1-16 and Pattern edit jobs 1-3.
// Also: Euclidean rhythm lanes (not on the SY77), recording merge, standard MIDI file export, and a compact
// binary form for saving in sessions.
#pragma once
#include "VoiceFileDisk.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace evk {

struct TrackEvent {
    enum Kind : uint8_t { Note, Control, Bend, Aftertouch, Tempo };
    uint32_t tick = 0;
    Kind kind = Note;
    uint8_t a = 0, b = 0;       // note: key, velocity | control: number, value | bend: lsb, msb | aftertouch: value | tempo: percent/2 (5-100 = 10-200%)
    uint32_t gate = 0;          // notes: duration in clocks (0-8188 on the SY77)
    // Evenkeel additions for notes (not on the SY77): the chance it plays each time through (1-100%), and ratchets:
    // the note's length split into 1-4 quick repeats
    uint8_t chance = 100, ratchet = 1;
    // when the note plays (Evenkeel): every time; on pass A of every B (A:B); only the first time; all but the first;
    // only if the last conditional note on its channel played (Pre), or didn't (NotPre)
    enum Cond : uint8_t { Always, Every, First, NotFirst, Pre, NotPre, NumConds };
    uint8_t cond = Always, condA = 1, condB = 2;
    NoteLocks locks{};          // parameter locks: this note's own offsets to matrix destinations
    // set while a pattern is laid into the song by the pattern track: which time this is (0-based) of how many times
    // the pattern occurs there, so A:B and First count the pattern's own repeats
    uint16_t occ = 0, occN = 1;
    bool conditional() const { return chance < 100 || cond != Always; }
};
std::string condName(uint8_t cond, int a, int b);     // "Always", "2:4", "The first time only", ... (reads after "plays ")
// Step-grid editing of a pattern. A step is the span [at, at + len) in clocks.
// The note of `note` that starts in the step (the one on its first clock if there is one), as an index into the
// pattern's events, or -1; `onGrid` says whether it starts exactly on the step.
int findStepNote(const struct Pattern& p, int note, uint32_t at, uint32_t len, bool* onGrid = nullptr);
// on: a note at the step's start (one step long, `velocity`), unless one already starts in the step;
// off: every note of `note` starting in the step goes. True when anything changed.
bool setStep(struct Pattern& p, int note, uint32_t at, uint32_t len, bool on, int velocity);
// A note's ratchet hits: (start tick, gate) of each of its `ratchet` repeats, spread evenly over its length.
std::vector<std::pair<uint32_t, uint32_t>> ratchetHits(const TrackEvent& note);

// ---- humanize (an Evenkeel addition): notes on the grid loosened the way a player would ----
// Not plain randomness: the timing drifts smoothly (a little ahead or behind over a phrase, less from beat to beat), notes
// that land together move together, fast runs stay more even, strong beats are played harder and weak ones softer, and
// lengths vary a little. It depends only on where the note lands in the song and the seed, so a song plays the same way
// every time (a new seed is a new take). Amounts 0-100; feel -50 (ahead of the beat) to +50 (behind it).
struct Humanize {
    uint8_t timing = 0, velocity = 0, length = 0;
    int8_t feel = 0;
    uint16_t seed = 1;
    bool any() const { return timing != 0 || velocity != 0 || length != 0 || feel != 0; }
    bool operator==(const Humanize& o) const { return timing == o.timing && velocity == o.velocity && length == o.length && feel == o.feel && seed == o.seed; }
};
struct HumanizeShift { double ticks = 0; double velocity = 1, gate = 1; };
// What humanize does to a note landing at song clock `at`, `inBar` clocks into a bar `barLength` long, played on `key`;
// `evenness` 0.35-1 (1: a lone note; less in a fast run, from humanizeEvenness)
HumanizeShift humanizeAt(const Humanize& h, uint32_t at, uint32_t inBar, uint32_t barLength, int key, float evenness);
float humanizeEvenness(uint32_t gapToNeighbour);       // from the clocks to the nearest note at another time
std::vector<float> humanizeEvenness(const std::vector<struct TrackEvent>& events);   // per event (sorted events)
// A note already placed at its song clock: moved and shaded (not before `floorTick`). `inPattern` is its clock in its
// pattern (for the beat it's on).
void humanizeNote(struct TrackEvent& n, const Humanize& h, uint32_t inPattern, uint32_t barLength, float evenness, uint32_t floorTick);

struct Pattern {
    int bars = 0;               // 1-32; 0 = empty (not recorded)
    int beatsPerBar = 4, beatUnit = 4;
    std::vector<TrackEvent> events;
    std::string name;           // Evenkeel's: "Verse", "Fill" (kept in sessions; the disk format has no names), up to 24 characters
    Humanize humanize;          // Evenkeel's: how its notes are loosened as they play (none by default)
    bool empty() const { return bars == 0; }
};

struct ChainStep {               // one part of track 16
    enum Kind : uint8_t { Play, RepeatBegin, RepeatEnd };
    Kind kind = Play;
    int value = 1;              // Play: pattern 1-99; RepeatEnd: times (2-99); RepeatBegin: unused
};

// ---- blocks (an Evenkeel addition): the song as blocks on the parts' rows, like Caustic's song window ----
// A clip is a pattern that belongs to one part; a block places a clip on the song at a bar for a number of bars,
// repeating it when the block is longer than the clip (copies of a clip stay linked: editing it edits every block that
// plays it). Sections name stretches of bars ("Verse", "Chorus"). Blocks play along with the tracks; the SY77 has no
// blocks, so a MIDI file (and anything that needs plain tracks) gets them laid into the tracks (Sequence::withBlocks).
struct Clip { Pattern pattern; int part = 0; };          // part 0-15
struct Block { int clip = 0; int startBar = 1; int bars = 1; };
struct SongSection { std::string name; int startBar = 1; int bars = 4; };

// ---- automation (an Evenkeel addition): a control's value drawn over the song ----
// A lane is a target and its points (clock, value 0..1), joined by straight lines; before the first point the lane
// holds the first point's value, after the last, the last's. Targets: "cc:<part 0-15>:<controller>" (a MIDI
// controller on a part: laid into the song as controller events, so a MIDI file and the hardware get them too) or one
// of Evenkeel's own controls by its parameter id ("macro1", "padX", "fx1ret", "fx2s1mix", "fx2s1v0", "fx1send3").
struct AutoPoint { uint32_t tick = 0; float value = 0; };
struct AutoLane {
    std::string target;
    std::vector<AutoPoint> points;              // sorted by tick
    float valueAt(double tick) const;
    bool isController(int* part = nullptr, int* cc = nullptr) const;
};

// A time signature change: from `bar` on (until the next change), bars are `beats` x 1/`unit`.
struct MeterChange {
    int bar = 1, beats = 4, unit = 4;
    bool operator==(const MeterChange& o) const { return bar == o.bar && beats == o.beats && unit == o.unit; }
};

struct Sequence {
    static constexpr int ppq = 96;
    static constexpr int kTracks = 15;          // tracks 1-15; the pattern track is separate
    std::string name;
    int tempo = 120;                            // quarter notes per minute (30-250)
    int beatsPerBar = 4, beatUnit = 4;
    std::array<std::vector<TrackEvent>, kTracks> tracks;   // each sorted by tick
    std::array<int, 16> channel {};             // MIDI channel 0-15 each track plays (index 15 = the pattern track)
    std::array<Pattern, 99> patterns;
    std::vector<ChainStep> chain;
    int barsMin = 0;                            // the song is at least this many bars (empty measures count)
    // Time signature changes, sorted by bar (the disk keeps one time signature per bar). Empty: beatsPerBar/beatUnit
    // throughout. COREA_1, for example, opens with a 1/4 bar: {bar 1: 1/4}, {bar 2: 4/4}.
    std::vector<MeterChange> meterChanges;
    std::vector<Clip> clips;                    // blocks' patterns (Evenkeel)
    std::vector<Block> blocks;
    std::vector<SongSection> sections;
    std::vector<AutoLane> automation;

    Sequence();
    bool hasBlocks() const { return !blocks.empty(); }
    bool needsLaying() const;                   // blocks or controller lanes: withBlocks() is what plays
    // the track that plays a part's blocks: the one on that part's channel (track n first), else an empty one given
    // that channel; -1 when every track is taken
    int trackForPart(int part) const;
    // the song with every block's notes laid into the tracks (and no blocks left), and the controller lanes as
    // controller events on their parts' tracks: what plays, and what a MIDI file gets
    Sequence withBlocks() const;
    uint32_t blocksEnd() const;                 // where the last block ends (0: none)
    // a pattern by id: 1-99 the pattern track's patterns, 1000 + n clip n (nullptr: none)
    Pattern* patternAt(int id);
    const Pattern* patternAt(int id) const;
    uint32_t ticksPerBar() const { return uint32_t(ppq * 4 * beatsPerBar / beatUnit); }   // the song's main time signature
    static uint32_t ticksPerBar(int beats, int unit) { return uint32_t(ppq * 4 * beats / unit); }
    void meterAt(int bar, int& beats, int& unit) const;     // the time signature of a bar
    uint32_t barLength(int bar) const;                      // clocks in a bar
    uint32_t barStart(int bar) const;                       // where a bar starts (bars are 1-based)
    int barAt(uint32_t tick) const;                         // the bar a clock falls in
    // Sets bars from..to to beats/unit (to >= 999: to the end); the bar after keeps its own. Events stay where they are.
    void setMeter(int from, int to, int beats, int unit);
    void tidyMeters();
    uint32_t lengthTicks() const;               // end of the last bar with data (tracks and pattern chain)
    int lengthBars() const;
    bool empty() const;
    // The pattern track flattened: every chained pattern placed one after another, repeats unrolled (nested
    // repeats work; an unmatched end repeat repeats from the start). `length` gets its total length.
    std::vector<TrackEvent> expandChain(uint32_t* length = nullptr) const;

    static Sequence fromDisk(const Song& song);          // the disk's song (tracks 1-15), tempo from the disk
};

// ---- Song edit jobs (manual: Song edit jobs 1-16). Bars are 1-based and inclusive. ----
struct BarRange { int from = 1, to = 999; };
uint32_t quantizeTicks(int division);                    // 4 -> 96 (1/4), 6 -> 64 (1/6 = quarter triplets) ... 48 -> 8
void jobQuantize(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int division, bool gateToo);
void jobModifyGate(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int ratePercent, int offset);
void jobModifyVelocity(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int ratePercent, int offset);
void jobCrescendo(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int range);
void jobTranspose(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int semitones);
void jobThinOut(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, bool aftertouch, bool bend, bool controls);
void jobEraseEvents(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, bool aftertouch, bool bend, bool controls);
void jobNoteShift(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int fromNote, int toNote);
void jobMoveClock(std::vector<TrackEvent>& t, const Sequence& s, BarRange r, int clocks);
void jobCopyMeasures(const std::vector<TrackEvent>& src, std::vector<TrackEvent>& dst, const Sequence& s, BarRange r, int destBar, int times);
void jobEraseMeasures(std::vector<TrackEvent>& t, const Sequence& s, BarRange r);
void jobDeleteMeasures(Sequence& s, BarRange r);         // every track: following bars move up
void jobCreateMeasures(Sequence& s, int atBar, int count); // every track: empty bars inserted, following bars move down
// ---- blocks and sections (an Evenkeel addition): the measure jobs above move blocks and sections too ----
// Bars from..from+count-1 (blocks and recorded notes) copied over the same span at `to`, replacing what was there.
void copyBars(Sequence& s, int from, int count, int to);
void sectionDuplicate(Sequence& s, int index);          // a copy right after it; what follows moves down
void sectionDelete(Sequence& s, int index);             // its bars go, with everything in them
bool sectionMove(Sequence& s, int index, int dir);      // swaps it with the section before (dir -1) or after (+1)
int chainToBlocks(Sequence& s);                         // the pattern track's chain as blocks on its part; returns blocks made
// A track's recorded notes as blocks on its part: cut into windows of `windowBars`, a window the same as an earlier
// one playing that one's clip (named "<name> A", "<name> B" ...), the same window again straight after making one
// longer block. The track is left empty. Returns blocks made.
int tapeToBlocks(Sequence& s, int track, const std::string& name, int windowBars = 4);
int tracksToBlocks(Sequence& s);                         // every track, then the pattern track: the whole song as blocks
void clearBlocks(Sequence& s, int part, int fromBar, int toBar);   // a part's blocks cut away from bars [from, to)
void jobMixTrack(const std::vector<TrackEvent>& src, std::vector<TrackEvent>& dst, const Sequence& s, BarRange r);
void jobEraseTrack(std::vector<TrackEvent>& t);
void jobClearSong(Sequence& s);
// Pattern jobs 1-3
void jobCopyPattern(Sequence& s, int from, int to);                                  // patterns 1-99
void jobGetPattern(Sequence& s, int track, BarRange r, int pattern);                 // track 1-15 bars -> pattern
void jobPutPattern(Sequence& s, int pattern, int track, int atBar);                  // pattern -> track at bar
void sortEvents(std::vector<TrackEvent>& t);

// ---- recording ----
// Merges a recorded take into a track. Replace erases what was there between `from` and `to` (punch range or the
// recorded span) before adding; overdub keeps it. Notes are quantized to `quantize` clocks (0 = off) as recorded.
void mergeTake(std::vector<TrackEvent>& track, std::vector<TrackEvent> take, uint32_t from, uint32_t to, bool replace, uint32_t quantize);

// ---- Euclidean lanes (an Evenkeel addition) ----
// `pulses` hits spread as evenly as possible over `steps` (Bjorklund / Toussaint), turned by `rotation` steps.
std::vector<bool> euclid(int steps, int pulses, int rotation);
struct EuclidLane {
    bool on = false;
    int steps = 16, pulses = 4, rotation = 0;
    int division = 16;          // step length: 4 = quarter, 8, 12 (eighth triplet), 16, 24, 32
    int note = 36;              // the note (for drum sets: the key) it plays
    int velocity = 100, accent = 0;   // accent: added to the first hit of each cycle
    int gatePercent = 50;       // of the step length
    int channel = 0;            // 0-15 (with Incoming MIDI = multi, the multi part); the selected voice otherwise
};
// The lanes rendered as note events over `bars` bars (for "print to pattern / track").
std::vector<TrackEvent> printLanes(const std::vector<EuclidLane>& lanes, uint32_t ticksPerBar, int bars, int onlyChannel = -1);

// ---- files ----
std::vector<uint8_t> toMidiFile(const Sequence& s);       // standard MIDI file, type 1: tempo track + 16 tracks
                                                          // (ratchets written out as notes; every note included,
                                                          // whatever its chance)
std::vector<uint8_t> serialize(const Sequence& s);         // compact binary (sessions)
bool deserialize(const std::vector<uint8_t>& bytes, Sequence& s);

} // namespace evk
