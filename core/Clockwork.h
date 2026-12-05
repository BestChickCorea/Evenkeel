// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Clockwork: the sequencers that play by themselves (an Evenkeel addition; not on the original synth).
// Every engine is a pure function of the song position: the hits in any stretch of clocks can be worked out without
// playing up to it, so playing live, jumping around the song and printing into a pattern all give the same notes, and
// a song plays the same way every time. Plain C++, no JUCE.
//   Rhythm lanes   eight lanes, each Euclidean (hits spread as evenly as possible over its steps) or drawn step by step,
//                  each with its own length, speed (3 against 2 ...) and swing: polymeter and polyrhythm
//   Turing machine a looping random register: Lock fully on repeats, a little open slowly changes, fully open never repeats
//   Grids          a map of drum patterns moved through with X and Y, a density per drum, and some chaos
//   Bouncing ball  repeats that speed up (or slow down) like a dropped ball, for fills and rolls
//   Phasing        two voices on one figure, one a little faster (or a step further on every few bars), drifting
//                  out of step and back
//   Cellular       a row of cells growing by a rule (1D automata: rule 30, 90, 110 ...), each generation one cycle
//   Markov melody  a line that follows which-note-comes-next odds learned from a clip
//   Metamorph      one clip turning into another: A's notes drop away (weakest first), B's arrive (strongest first)
// The ones that read clips (Markov, Metamorph) get them as ClipData, made from the song by whoever owns it.
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include "Sequence.h"

namespace evk::clockwork {

constexpr int kEuclidLanes = 8, kTuringLanes = 4, kGridParts = 3, kBounceLanes = 2, kCellLanes = 2, kMarkovLanes = 2;
enum Engine { Euclidean, Turing, Grids, Bounce, Phasing, Cellular, Markov, Metamorph, NumEngines };   // Euclidean: the rhythm lanes
constexpr double kBar = 384;    // the clockwork's bar (4/4 at 96 clocks a quarter) for "every N bars"
const char* engineName(int e);

struct EuclidLane {
    bool on = false;
    uint64_t mask = 0;          // the hits over `steps` (bit k = step k): from evk::euclid, or drawn
    int steps = 16, division = 16;
    int ratioNum = 1, ratioDen = 1;   // speed: ratioNum steps in the time of ratioDen (3:2 plays 3 against the others' 2)
    int swing = 0;              // 0-100: every second step later, up to a triplet shuffle
    int note = 36, velocity = 100, accent = 0, gatePercent = 50, channel = 9;
};
struct TuringLane {
    bool on = false;
    int length = 8;             // 2-16: the loop length when locked
    int lock = 90;              // 0-100: 100 repeats exactly, 0 is random every time
    int density = 60;           // 0-100: how many steps play
    int note = 48;              // the lowest note (the scale's root)
    int octaves = 2;            // 1-3: the range above it
    int scale = 11;             // NoteFx scale type (11 = minor pentatonic)
    int division = 16;
    int velocity = 100, gatePercent = 50, channel = 0;
    int seed = 1;               // a different seed, a different sequence
};
struct GridsSettings {
    bool on = false;
    float x = 0.5f, y = 0.5f;   // 0-1: straight to broken, sparse to busy
    int chaos = 0;              // 0-100
    int seed = 1;
    int division = 16;
    int channel = 9;
    int accent = 20;            // added to the strongest hits
    std::array<int, kGridParts> density { 60, 50, 60 }, note { 36, 38, 42 }, velocity { 100, 100, 85 };
};
struct BounceLane {
    bool on = false;
    int everyBars = 1;          // a new drop every 1, 2, 4 or 8 bars
    int first = 96;             // the first gap, in clocks (a quarter = 96)
    int bounce = 70;            // 30-95: each gap this % of the last
    bool rising = false;        // the other way round: gaps that grow, arriving at the bar line
    int fade = 50;              // 0-100: how much quieter the last bounces are
    int note = 38, velocity = 110, gatePercent = 60, channel = 9;
};
struct PhasingSettings {
    bool on = false;
    int figure = 0;             // one of phasingFigures()
    int root = 64;              // the figure's first note
    int division = 16;
    bool stepwise = false;      // false: voice 2 a little faster all the time; true: a step further every few bars
    int drift = 20;             // 1-100: how much faster (0.1-10%)
    int everyBars = 4;          // stepwise: a step further every this many bars
    int velocity1 = 96, velocity2 = 90, channel1 = 0, channel2 = 0, gatePercent = 70;
};
struct CellLane {
    bool on = false;
    int rule = 90;              // 0-255 (Wolfram's numbering)
    bool randomStart = false;   // false: one live cell in the middle
    int seed = 1;
    int width = 16;             // cells = steps in a generation
    int restart = 0;            // start again after this many generations (0: never)
    int division = 16;
    bool scaleNotes = false;    // false: every cell plays `note`; true: cells left to right climb the scale from it
    int note = 42, scale = 11, velocity = 96, gatePercent = 50, channel = 9;
    // Life on a grid (Conway's): `rows` rows of `width` cells, each generation one cycle, its columns the steps; a
    // column's live cells play (Climb the scale: each row its own note, the bottom row lowest; one note: louder the more
    // cells are alive). One cell starts a glider; a grid that dies out starts again.
    bool life = false;
    int rows = 8;               // 3-16
};
struct ClipNote { uint32_t tick = 0; uint8_t note = 60, velocity = 100; uint32_t gate = 24; };
struct ClipData {               // a clip as the sequencers read it: its notes and length, and which note follows which
    std::vector<ClipNote> notes; // sorted by tick
    uint32_t length = 0;
    std::array<std::vector<std::pair<uint8_t, uint16_t>>, 128> next {};   // note -> (following note, how often)
    static ClipData from(const Pattern& p);
};
struct MarkovLane {
    bool on = false;
    const ClipData* source = nullptr;
    int division = 16;
    bool ownRhythm = true;      // the source's rhythm (its notes' steps), or every step
    int wild = 50;              // 0: always the likeliest next note; 100: as likely as in the source
    int seed = 1, transpose = 0;
    int velocity = 0;           // 0: the source's
    int gatePercent = 60, channel = 0;
};
struct MetamorphSettings {
    bool on = false;
    const ClipData* a = nullptr;
    const ClipData* b = nullptr;
    int mode = 0;               // 0 over Bars then back, 1 over Bars and stay, 2 held at `amount`
    int bars = 8;
    float amount = 0;           // mode 2: 0 = A, 1 = B (from the pad or a macro)
    int seed = 1, channel = 0;
};
struct Settings {
    std::array<EuclidLane, kEuclidLanes> eu {};
    std::array<TuringLane, kTuringLanes> turing {};
    GridsSettings grids {};
    std::array<BounceLane, kBounceLanes> bounce {};
    PhasingSettings phasing {};
    std::array<CellLane, kCellLanes> cell {};
    std::array<MarkovLane, kMarkovLanes> markov {};
    MetamorphSettings morph {};
    std::array<Humanize, NumEngines> human {};      // each sequencer's humanize (Sequence.h; none by default)
};

struct Hit {
    double tick = 0, gate = 1;  // when and how long, in clocks
    int note = 60, velocity = 100, channel = 0;
    int engine = 0, lane = 0;
};

// Every hit with from <= tick < to, appended to `out` in no particular order. Doesn't allocate when `out` has room.
void hits(const Settings& s, double from, double to, std::vector<Hit>& out);

// What one Turing machine lane does at step `index` (for the display)
struct TuringStep { bool hit = false; int note = 0; };
TuringStep turingAt(const TuringLane& l, long index);
// A Grids part's weight at a step (0-1, before density and chaos) and whether it plays there
float gridsWeight(const GridsSettings& g, int part, int step);
bool gridsHit(const GridsSettings& g, int part, long step, int* velocity = nullptr);
constexpr int kGridSteps = 32;
// Cellular: generation `g` of a lane (bit k = cell k)
uint32_t cellRow(const CellLane& l, long g);
// Life: generation `g` of a lane's grid, a row each (bit k = cell k), the top row first
std::vector<uint32_t> lifeGrid(const CellLane& l, long g);
// Phasing's figures: notes above the root (-1 rests), and their names
struct Figure { const char* name; std::vector<int> notes; };
const std::vector<Figure>& phasingFigures();
// Metamorph: how far from A to B at a clock (0-1)
double morphAmount(const MetamorphSettings& m, double tick);
// Swing's delay of an odd step, in clocks
double swingDelay(double step, int swing);
// the speeds offered for the rhythm lanes ("1:1", "3:2" ...)
struct Ratio { int num, den; const char* name; };
const std::vector<Ratio>& ratios();

} // namespace evk::clockwork
