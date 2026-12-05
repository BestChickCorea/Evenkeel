// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Perform panel: a set of pieces you put together yourself (an Evenkeel addition).
//   Controls  knob, fader, button (on while held), toggle, XY pad: you move them (or MIDI, or an automation lane)
//   Movers    LFO, random drift, envelope follower (how loud a part is playing), step sequencer: they move by themselves,
//             locked to the song's beat
//   Scenes    up to 8 snapshots of every control: one press jumps (or glides) the whole panel there
// Each piece's value (0-1; an XY pad has two) goes out along links. A link has a target and the range the value
// covers there (lo at 0, hi at 1; hi below lo turns it round). Targets are anything an automation lane can move
// (macros, the pad, FX returns, sends, mixes and controls, Clockwork's controls), a part's controller ("cc:<part>:<n>":
// volume, pan, expression, mod wheel ...), the tempo, or another piece ("piece:<id>", "piece:<id>:y" its Y, "piece:<id>:depth"
// a mover's depth, "piece:<id>:rate" a mover's speed). Every piece is also a mod matrix source (Piece 1-16, in panel
// order), which is how a voice's own parameters are reached. Plain C++, no JUCE.
#pragma once
#include <array>
#include <string>
#include <vector>

namespace evk::rig {

constexpr int kMaxPieces = 16, kMaxScenes = 8, kSteps = 16, kMaxLinks = 96;
constexpr int kCols = 8;                      // the panel's grid: 8 columns, as many rows as it needs

enum Kind { Knob, Fader, Button, Toggle, XY, Lfo, Drift, Follower, Steps, Scenes, NumKinds };
const char* kindName(int kind);               // "Knob", "LFO" ...
bool isMover(int kind);                       // LFO, drift, follower, step sequencer
bool isControl(int kind);                     // knob, fader, button, toggle, XY pad
int defaultWidth(int kind), defaultHeight(int kind);   // in grid cells

enum LfoShape { Sine, Triangle, SawUp, SawDown, Square, RandomSteps, NumLfoShapes };
const char* lfoShapeName(int shape);

struct Piece {
    int id = 0;                               // stable (links and scenes refer to it)
    int kind = Knob;
    std::string name;
    int col = 0, row = 0, w = 1, h = 1;       // where it sits on the grid
    float value = 0, valueY = 0;              // a control's position (0-1); a mover's output (worked out as it plays)
    // movers
    int shape = Sine;                         // LFO
    int division = 5;                         // sync division (syncDivisionName): an LFO's cycle, a drift's wander, a step's length
    float depth = 1.0f, centre = 0.5f;        // the output swings centre +- depth / 2 (kept within 0-1)
    float rate = 1.0f;                        // a speed factor on top of the division (0.25-4), what "piece:<id>:rate" moves
    int part = 0;                             // follower: the part it listens to (0-15)
    float attack = 0.01f, release = 0.4f;     // follower: seconds
    int seed = 1;                             // drift, random steps
    int length = 8;                           // step sequencer: 1-16 steps
    bool glide = false;                       // step sequencer: slide from step to step
    std::array<float, kSteps> step{};         // step sequencer: 0-1 each
    // scenes
    struct Snap { int id; float v, vy; };
    std::array<std::vector<Snap>, kMaxScenes> scene;   // empty: not stored yet
    float glideSeconds = 0.5f;                // how long a recall takes (0: a jump)
    int lastScene = -1;
};

struct Link {
    int piece = 0;                            // the piece's id
    int out = 0;                              // 0 its value, 1 an XY pad's Y
    std::string target;
    float lo = 0, hi = 1;
};

struct Rig {
    std::vector<Piece> pieces;                // in panel order: piece n is mod matrix source "Piece n+1"
    std::vector<Link> links;
    int nextId = 1;
    int indexOf(int id) const;                // -1 if gone
    Piece* find(int id);
    const Piece* find(int id) const;
    // a new piece of `kind` in the first free place on the grid; its id, or 0 if the panel's full
    int add(int kind);
    void remove(int id);                      // with its links, and its place in the scenes
    bool fits(int col, int row, int w, int h, int ignoreId) const;   // on the grid and not over another piece
    int rows() const;                         // the rows the pieces use
};

// A mover's output (0-1) at `beat` (quarter notes along the song, or a free-running clock when stopped). The LFO,
// drift and step sequencer are pure functions of the beat (the same every time the song passes); the follower
// isn't: `level` is the part's level now (0-1) and `seconds` the time since the last call, and it keeps its own state.
float moverValue(const Piece& p, double beat);
float followerStep(float current, float level, float seconds, const Piece& p);

// Scenes: a snapshot of every control's position, and the positions to move to
std::vector<Piece::Snap> snapshot(const Rig& r);

std::string toText(const Rig& r);
bool fromText(const std::string& text, Rig& out);

} // namespace evk::rig
