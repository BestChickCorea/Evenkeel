// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - ready-made mod matrices and patterns. Matrices: starting points that show what the matrix, the Tempo LFOs, the step lanes and the
// Perform tab's macros and XY pad can do. Any of them goes onto whichever voice is selected (one undo step) and can then
// be edited like any matrix.
#pragma once
#include "VoiceFileDisk.h"
#include "Sequence.h"
#include <array>
#include <string>
#include <vector>

namespace evk {

struct MatrixPreset {
    std::string name;                  // "Tempo wobble"
    std::string description;           // one line: what it does and what to play with
    ModMatrix matrix;
    std::array<std::string, 4> macroNames;   // names it gives the Perform tab's macros it uses ("" = leave the name alone)
    bool usesPerform = false;          // macros or the XY pad: the Perform tab is where to play it
    std::string category;              // the menu's section: "Rhythm (in time with the song)" ...
};

const std::vector<MatrixPreset>& matrixPresets();

// Ready-made patterns for the Patterns tab: drum grooves (General MIDI drum keys: kick 36, snare 38, clap 39, closed
// hi-hat 42, open hi-hat 46, crash 49) and melodic lines in C, some using the step grid's chance and ratchets.
struct StarterPattern {
    std::string name, description;
    bool drums = false;
    Pattern pattern;
    std::string category;              // the menu's section: "Drums: classics" ...
};
const std::vector<StarterPattern>& starterPatterns();

// ---- randomizers (seeded: the same seed gives the same result) ----
// A drum groove (General MIDI keys, as the starters) of `bars` bars in 4/4. style 0 steady, 1 busy, 2 broken (chance,
// ratchets, conditions and parameter locks thrown in).
Pattern randomDrums(uint32_t seed, int bars, int style);
// A line in `scale` (scaleNames()) on `root` (0 = C ... 11 = B). style 0 bassline, 1 melody, 2 arpeggio, 3 chords.
const std::vector<std::string>& randomScaleNames();
Pattern randomLine(uint32_t seed, int bars, int root, int scale, int style);
// Changes about `percent` % of a pattern's notes (moves, drops, adds on its own rows, new velocities); keeps its length.
void mutatePattern(Pattern& p, uint32_t seed, int percent);
// Gives some of a pattern's notes a chance, a ratchet or a play condition.
void sprinklePattern(Pattern& p, uint32_t seed);
// A random mod matrix: Tempo LFOs, step lanes, velocity and the like routed to filter, level, pan, FM, pitch.
// wildness 0 gentle, 1 bold, 2 unhinged.
ModMatrix randomMatrix(uint32_t seed, int wildness);

} // namespace evk
