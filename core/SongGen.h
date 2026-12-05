// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the song generator: a whole arranged song in a genre from a few dials, to show how the parts, patterns,
// FX buses and their modulation go together. Everything it makes is ordinary Evenkeel material: blocks of clips on
// the parts (with chance, ratchets and play conditions where the genre suits them, and humanize where the genre is
// played by people), FX bus settings and sends, the FX section's own LFOs and lanes and its route table, automation
// lanes, and Clockwork sequencers that play parts of it (a Turing machine's acid line, Euclidean percussion, a
// bouncing-ball roll into each drop, Steve Reich phasing ...), switched on and off section by section by automation
// lanes. Each part it plays on gets a level and pan of its own. Seeded: the same settings give the same song.
#pragma once
#include "Sequence.h"
#include "VoiceFileDisk.h"
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace evk {

enum GenRole { GenDrums, GenBass, GenChords, GenPad, GenLead, GenArp, GenCounter, GenPerc, GenNumRoles };
const char* genRoleName(int role);              // "Drums", "Bass", "Chords" ...

struct GenGenre { std::string name, description; int tempoLo = 120, tempoHi = 120; std::string group; };   // group: "Club and dance" ...
const std::vector<std::string>& genGroups();     // the groups, in the order to show them
const std::vector<GenGenre>& genGenres();
const std::vector<std::string>& genScaleNames(); // the harmony's modes: "Major", "Minor", "Dorian" ...
std::string genKeyName(int root);                // "C", "C#" ... "B"
// A song's key from how long each pitch class sounds (Krumhansl-Kessler: the major and minor key profiles, the best
// correlation of the 24): root 0-11, + 12 when minor; -1 when there's too little to tell.
int genEstimateKey(const std::array<double, 12>& weight);

struct GenSettings {
    int genre = 0;
    uint32_t seed = 1;                           // the song's shape: tempo, key, sections, chords, sounds, FX
    uint32_t detailSeed = 1;                     // the notes within it: "Mutate" changes only this
    int length = 1;                              // 0 short, 1 medium, 2 long
    int tempo = 0;                               // 0: the genre's own pick
    int key = -1;                                // 0-11; -1: pick one
    int density = 50, weirdness = 30;            // 0-100: how busy; how strange (chance, ratchets, odd moves, FX tricks)
    int movement = 50;                           // 0-100: how much the sounds move (filters following the sections, each
                                                 // role's mod matrix: LFO sweeps, wobble, a trance gate, a stepped filter)
    int expression = 50;                         // 0-100: how played it sounds (accents, crescendos, scoops, falls, slides,
                                                 // vibrato coming in on long notes)
    int tone = 0;                                // -50 (darker) .. +50 (brighter): a filter offset on every note
    std::array<bool, GenNumRoles> keep{};        // keep these roles' notes from the current song
    std::array<bool, GenNumRoles> make{{true, true, true, true, true, true, true, true}};   // make these new (a role neither made
                                                 // nor kept is left out: only drums, only chords, drums and chords ...)
};

struct GenFxSlot { int type = 0; std::string preset; float mix = -1; };   // preset "": the type's defaults; mix -1: the preset's
struct GenFxBus {
    std::array<GenFxSlot, 3> slot;
    bool insert = false;
    float ret = 0.5f;
    int into = -1; float intoAmt = 0;            // feeds another bus (as the FX tab's Into)
    std::array<float, GenNumRoles> send{};       // each role's send into the bus
    std::string why;                             // "reverb for the pads and lead" ...
};
struct GenRoute { int source = -1, bus = 0, what = 0; float amount = 0; std::string why; };   // as the FX route table

struct GenExtra {                                // a part only Clockwork plays (Phasing's second voice, a Markov variation)
    int part = 0, level = 100, pan = 32;
    std::vector<std::string> words;              // what its voice's name may contain, best first
    std::string what;                            // "Phasing, voice 2"
};

// a part's channel compressor, and the master's compressor and limiter, as the generator sets them
struct GenComp { bool on = false; float threshold = -20, ratio = 4, attack = 10, release = 150, makeup = 0; int key = -1, keyFilter = 0; };
struct GenMaster { bool comp = false; float threshold = -16, ratio = 2, attack = 30, release = 200, makeup = 0;
                   bool limit = false; float drive = 0, ceiling = -1;
                   float target = -14;          // the loudness to aim for (LUFS): the player measures the song and sets the drive
                   float lowCut = 30, highShelf = 0;                 // the EQ: a low cut (Hz), air on top (dB at 10 kHz)
                   int saturation = -1; float satDrive = 0;           // -1 none, 0 tape, 1 tube
                   float width = 1, bassMono = 0; };                  // stereo: width, the bass in mono under (Hz)

struct GenResult {
    Sequence seq;
    int tempo = 120, root = 0, scale = 0;
    bool minorKey = false;                       // its scale is a minor one (minor, Dorian, Phrygian, harmonic minor)
    std::array<int, GenNumRoles> part{};         // the part (0-15) each role plays on
    std::array<bool, GenNumRoles> used{};
    std::array<std::vector<std::string>, GenNumRoles> voiceWords;   // what its voice's name may contain, best first
    std::array<GenFxBus, 6> fx;
    ModMatrix movers;                            // the FX section's own Tempo LFOs and step lanes
    std::vector<GenRoute> routes;
    std::vector<std::pair<std::string, int>> sections;   // name, bars
    std::string progression;                     // "i - VI - III - VII"
    std::string summary;                         // a few lines saying what it made
    std::array<int, GenNumRoles> level{}, pan{}; // each role's part: the multi's volume (0-127) and pan (0 the voice's own, 32 centre)
    std::vector<GenExtra> extras;
    std::vector<std::pair<std::string, float>> clock;   // Clockwork's controls by id, in their own units ("euRun" 1, "tm1on" 1 ...)
    std::vector<std::string> features;           // what it used besides notes: "Clockwork: ...", "Humanize: ..."
    std::array<bool, GenNumRoles> clockPlays{};  // roles whose part Clockwork plays rather than notes
    std::array<GenComp, 16> comp{};              // each part's channel compressor (its key: another part, a sidechain)
    GenMaster master;
    // each role's mod matrix (Movement and Expression), for the voice the player picks for it: set only on a voice whose
    // matrix is empty (routes add to the voice; Undo takes them off), with what it does
    std::array<ModMatrix, GenNumRoles> matrix{};
    std::array<std::string, GenNumRoles> matrixWhy;
    // pitch bends in the clips are written for a wheel range of kGenBendRange semitones: the player rescales each part's
    // to its voice's own range
    static constexpr int kGenBendRange = 12;
};

// kitKey: a General MIDI drum key (36 kick, 38 snare, 42 closed hi-hat ...) to the drum set's own key
// Keep with nothing to keep (no notes for that part in the song now) makes the part new instead: these settings with
// those Keeps turned into New, and which roles that happened to.
GenSettings keepOnlyWhatsThere(const GenSettings& s, const Sequence& current, std::array<bool, GenNumRoles>* madeNew = nullptr);
GenResult generateSong(const GenSettings& s, const Sequence& current, const std::function<int(int)>& kitKey);

// the drum set's key for a General MIDI drum sound, found by the names of its waves (identity when nothing fits)
int kitKeyFor(const Voice* kit, int gm);

} // namespace evk
