// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SongGen.h"
#include "WmWaves.h"
#include "FxRack.h"
#include "Clockwork.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace evk {

namespace {

constexpr uint32_t kBar = 384, kBeat = 96, kStep = 24;

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 0x9E3779B9u) { if (s == 0) s = 1; for (int i = 0; i < 4; ++i) next(); }
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double unit() { return (next() >> 8) / double(1u << 24); }
    bool chance(double p) { return unit() < p; }
    int range(int lo, int hi) { return hi <= lo ? lo : lo + int(next() % uint32_t(hi - lo + 1)); }   // inclusive
    template <class T> const T& pick(const std::vector<T>& v) { return v[size_t(range(0, int(v.size()) - 1))]; }
};
uint32_t mix(uint32_t a, uint32_t b) { return a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2)); }

// the modes harmony is built in
const int kModes[7][7] = {{0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10}, {0, 1, 3, 5, 7, 8, 10},
                          {0, 2, 4, 5, 7, 9, 10}, {0, 2, 3, 5, 7, 8, 11}, {0, 2, 4, 6, 7, 9, 11}};
enum Mode { Major, Minor, Dorian, Phrygian, Mixolydian, HarmMinor, Lydian };

enum Bass { BOff, BRoll, BDrive, BReese, B808, BDub, BFunk, BWalk, BPop, BPedal, BLofi, BOct, BBossa, BTwo };
enum Chords { CPad, CStab, CComp, CPulse, CRhodes, CSkank, CNone };
enum Lead { LNone, LHook, LLyric, LRiff, LSparse };
enum Family { FamEdm, FamSong, FamAmbient, FamBlues };   // FamBlues: twelve-bar sections
enum Kind { KIntro, KVerse, KBuild, KDrop, KBreak, KOutro };

// one bar of drums: 16 steps per sound. X accent, x hit, g ghost, ? 50% chance, r / R ratchet 2 / 3, Q ratchet 4
struct Drums { const char *k, *s, *c, *h, *o, *f, *r, *p, *t, *rim; int pKey; };

using Words = std::vector<std::string>;
const Words wBass = {"bass", "bs"}, wKeys = {"piano", "pno", "e.p", "ep ", "rhodes", "key", "clav", "organ", "org"},
            wPad = {"pad", "string", "str", "choir", "heaven", "angel", "air", "vox", "shimmer", "ensm"},
            wLead = {"lead", "saw", "square", "synth", "sq", "brass", "sax"},
            wArp = {"pluck", "bell", "arp", "mallet", "harp", "vib", "glock", "marimba", "synth"},
            wCounter = {"string", "flute", "brass", "horn", "sax", "bell", "vib", "gtr", "guitar"};

struct Spec {
    const char* name; const char* desc;
    int tLo, tHi; float swing;
    std::vector<int> modes;
    std::vector<std::vector<int>> progA, progB;
    int chordBars; bool sevenths; int family;
    Drums drums; bool hasDrums;
    int bass, chords, lead; int arp;          // arp: ticks per note (0 none)
    unsigned roles;                           // bit per GenRole
    Words bassW, chordW, padW, leadW, arpW, counterW;
    float feel = 0;                           // 0-1: how much it's humanized (played by people)
    unsigned clock = 0;                       // the Clockwork sequencers it uses (Ck...)
};
// Clockwork in a genre: each plays a part, switched on in the sections it suits by an automation lane
enum Ck : unsigned { CkTuringArp = 1, CkTuringBass = 2, CkEuclidPerc = 4, CkBounceBuild = 8, CkPhasing = 16, CkCellular = 32,
                     CkGrids = 64, CkMarkov = 128 };
constexpr unsigned R(int r) { return 1u << r; }
constexpr unsigned kAll = 0xFF;
// the first genres' humanize and Clockwork (added after them)
std::vector<Spec> withExtras(std::vector<Spec> v) {
    static const std::map<std::string, std::pair<float, unsigned>> x = {
        {"House", {0.1f, CkBounceBuild}}, {"Techno", {0.0f, CkEuclidPerc | CkTuringArp}}, {"Trance", {0.0f, CkBounceBuild}},
        {"Synthwave", {0.05f, 0}}, {"Synth-pop", {0.1f, 0}}, {"Drum & bass", {0.1f, CkBounceBuild}},
        {"Breakbeat / IDM", {0.0f, CkGrids | CkCellular | CkTuringArp}}, {"Industrial", {0.0f, CkEuclidPerc}},
        {"Lo-fi hip hop", {0.6f, CkMarkov}}, {"Trap", {0.0f, 0}}, {"Dub", {0.4f, 0}}, {"Funk", {0.5f, 0}},
        {"Jazz fusion", {0.8f, CkMarkov}}, {"Ambient", {0.2f, CkCellular | CkMarkov}}, {"Cinematic", {0.3f, 0}}};
    for (auto& s : v) if (auto it = x.find(s.name); it != x.end()) { s.feel = it->second.first; s.clock = it->second.second; }
    return v;
}

const std::vector<Spec>& specs() {
    static const std::vector<Spec> v = withExtras({
        {"House", "Four on the floor, offbeat bass and organ stabs, a hook on top. Warm and bouncing.", 120, 126, 0.12f,
         {Dorian, Minor}, {{0, 3}, {0, 6, 5, 6}, {0, 5, 2, 6}}, {{5, 6, 0, 0}, {3, 4, 0, 0}}, 1, true, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "x...x...x...x...", "..X...X...X...X.", "", "", "gxgxgxgxgxgxgxgx", "", "", 70},
         true, BOff, CStab, LRiff, 0, kAll & ~R(GenCounter), wBass, {"organ", "org", "piano", "e.p", "stab", "key"}, wPad, wLead, wArp, wCounter},
        {"Techno", "Driving kicks, rolling sixteenth bass and a hypnotic riff over one dark chord.", 128, 134, 0.0f,
         {Minor, Phrygian}, {{0}, {0, 0, 5, 5}, {0, 1}}, {{0, 6}, {0, 5}}, 2, false, FamEdm,
         {"X...X...X...X...", "", "....x.......x...", "xgxgxgxgxgxgxgxg", "..x...x...x...x.", "", "", "...x..x....x..x.", "", "", 56},
         true, BRoll, CPulse, LRiff, 24, R(GenDrums) | R(GenBass) | R(GenPad) | R(GenLead) | R(GenArp) | R(GenPerc) | R(GenChords),
         wBass, {"stab", "synth", "organ", "brass"}, {"pad", "string", "air", "choir"}, {"synth", "lead", "saw", "sq", "metal"}, wArp, wCounter},
        {"Trance", "Big minor chords pulsing in eighths, a soaring lead and arpeggios, long builds and drops.", 136, 140, 0.0f,
         {Minor}, {{0, 5, 2, 6}, {5, 6, 0, 0}, {0, 6, 5, 4}}, {{5, 6, 0, 2}, {0, 5, 2, 6}}, 1, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "xgxgxgxgxgxgxgxg", "..X...X...X...X.", "", "", "", "", "", 70},
         true, BRoll, CPulse, LHook, 24, kAll, wBass, {"saw", "synth", "brass", "string"}, {"pad", "string", "choir", "heaven", "air"},
         {"lead", "saw", "synth", "sq"}, {"pluck", "bell", "arp", "synth"}, {"string", "choir", "brass"}},
        {"Synthwave", "Eighties night drive: gated drums, driving eighth bass, lush chords and a singing lead.", 92, 110, 0.0f,
         {Minor, Dorian}, {{0, 5, 2, 6}, {0, 6, 5, 6}, {5, 6, 0, 0}}, {{3, 4, 0, 5}, {5, 3, 0, 4}}, 1, false, FamSong,
         {"X.......X.......", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BDrive, CPad, LHook, 24, kAll, wBass, {"brass", "synth", "saw", "string", "pad"}, {"pad", "string", "str", "choir", "saw"},
         {"lead", "saw", "square", "sq", "synth", "brass"}, {"pluck", "bell", "arp", "synth"}, wCounter},
        {"Synth-pop", "Bright major hooks, punchy drums, chords that lift into a chorus.", 112, 124, 0.0f,
         {Major, Mixolydian}, {{0, 4, 5, 3}, {5, 3, 0, 4}, {0, 5, 3, 4}}, {{3, 4, 0, 5}, {0, 4, 5, 3}}, 1, false, FamSong,
         {"X.....X.X.......", "....X.......X...", "....x.......x...", "xgxgxgxgxgxgxgxg", "", "", "", "", "", "", 54},
         true, BPop, CPulse, LHook, 0, kAll, wBass, {"piano", "e.p", "synth", "brass", "key"}, wPad, wLead, wArp, wCounter},
        {"Drum & bass", "Fast breakbeats, a deep rolling reese bass and wide pads floating over the top.", 170, 176, 0.0f,
         {Minor, Dorian}, {{0, 5, 2, 6}, {0, 3, 5, 6}, {0, 0, 5, 6}}, {{5, 2, 6, 0}}, 2, true, FamEdm,
         {"X.........X.....", "..g.X....g..X.g.", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BReese, CPad, LSparse, 0, kAll & ~R(GenArp), wBass, {"e.p", "piano", "rhodes", "pad"}, {"pad", "string", "air", "choir", "heaven"},
         {"bell", "lead", "synth", "flute"}, wArp, wCounter},
        {"Breakbeat / IDM", "Chopped, glitching breaks with chances and ratchets, odd melodies and stuttering effects.", 128, 140, 0.0f,
         {Minor, Phrygian, Lydian}, {{0, 5, 3, 6}, {0, 1, 0, 6}, {0, 4}}, {{5, 6, 3, 1}}, 2, true, FamEdm,
         {"X.X.......X..X..", "....X..g.g..X...", "", "x.xxx.x.x.xxx.x.", "", "", "", "..?...?...?..?.", "", "", 56},
         true, BDub, CComp, LRiff, 32, kAll, wBass, {"bell", "mallet", "e.p", "glass", "synth"}, {"pad", "air", "string"},
         {"synth", "bell", "lead", "pluck"}, {"pluck", "bell", "mallet", "marimba", "glock"}, wCounter},
        {"Industrial", "Hammering kicks, metallic percussion and a snarling Phrygian riff.", 124, 132, 0.0f,
         {Phrygian, HarmMinor}, {{0, 1}, {0, 0, 1, 0}, {0, 4}}, {{0, 1, 0, 6}}, 2, false, FamEdm,
         {"X..xX...X..xX...", "", "....X.......X...", "x.xx.x.xx.x.x.xx", "", "", "", "..x...x...x..x.x", "", "", 56},
         true, BDrive, CStab, LRiff, 0, kAll & ~R(GenArp) & ~R(GenCounter), wBass, {"brass", "metal", "synth", "stab"},
         {"pad", "choir", "string"}, {"metal", "synth", "saw", "lead", "brass"}, wArp, wCounter},
        {"Lo-fi hip hop", "Lazy swung drums, jazzy seventh chords on an electric piano and a mellow melody.", 72, 88, 0.38f,
         {Major, Dorian}, {{1, 4, 0, 5}, {3, 2, 1, 0}, {0, 5, 1, 4}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X......x..X.....", "....X.......X...", "", "x.x.x?x.x.x.x?x.", "", "", "", "", "", "........x.......", 70},
         true, BLofi, CRhodes, LLyric, 0, kAll & ~R(GenArp), wBass, {"e.p", "rhodes", "piano", "ep ", "key", "vib"}, {"pad", "string", "vox", "air"},
         {"flute", "vib", "bell", "e.p", "sax", "lead"}, wArp, {"vib", "bell", "flute", "gtr", "guitar", "string"}},
        {"Trap", "Half-time drums with rattling hi-hat rolls, booming bass under dark minor chords.", 136, 148, 0.0f,
         {Minor, HarmMinor}, {{0, 0, 5, 5}, {0, 3}, {0, 5, 6, 4}}, {{5, 6, 0, 0}}, 1, false, FamSong,
         {"X......X..X.....", "........X.......", "........X.......", "x.x.x.x.x.xrx.x.", "", "", "", "", "", "", 56},
         true, B808, CPad, LRiff, 0, kAll & ~R(GenArp), wBass, {"bell", "piano", "string", "choir"}, {"string", "choir", "pad", "str"},
         {"bell", "flute", "synth", "lead"}, wArp, {"string", "choir", "brass"}},
        {"Dub", "One-drop drums, a deep melodic bass, offbeat skanks and everything thrown into the echo.", 70, 80, 0.15f,
         {Minor, Dorian}, {{0, 3}, {0, 6}, {0, 3, 0, 4}}, {{3, 0, 3, 4}}, 2, false, FamSong,
         {"........X.......", "", "", "..x...x...x...x.", "", "", "", "", "", "........X.......", 56},
         true, BDub, CSkank, LSparse, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"organ", "org", "piano", "e.p", "gtr", "guitar", "clav"},
         {"organ", "pad", "string"}, {"brass", "horn", "sax", "flute", "lead"}, wArp, wCounter},
        {"Funk", "Syncopated drums, a popping bassline, funky keyboard chops and horn stabs.", 98, 112, 0.1f,
         {Dorian, Mixolydian}, {{0, 3}, {0}, {0, 0, 3, 3}}, {{3, 4, 0, 0}}, 1, true, FamSong,
         {"X..x..X...X..x..", "....X..g.g..X..g", "", "xgxgxgxgxgxgxgxg", "..............x.", "", "", "", "", "", 56},
         true, BFunk, CComp, LRiff, 0, kAll & ~R(GenArp), wBass, {"clav", "gtr", "guitar", "e.p", "rhodes", "organ"}, {"organ", "string", "pad"},
         {"brass", "horn", "sax", "trp", "lead"}, wArp, {"brass", "horn", "sax", "string"}},
        {"Jazz fusion", "Swung ride, walking bass, rich seventh chords and a melody that wanders. Very much the early-'90s workstation era.", 112, 132, 0.33f,
         {Dorian, Lydian, Major}, {{1, 4, 0, 0}, {1, 4, 2, 5}, {0, 3, 2, 5}}, {{3, 2, 1, 4}}, 1, true, FamSong,
         {"g...g...g...g...", "......g.....g..g", "", "", "", "....x.......x...", "X...X..xX...X..x", "", "", "", 56},
         true, BWalk, CComp, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"e.p", "rhodes", "piano", "vib", "ep "},
         {"string", "pad", "choir"}, {"sax", "lead", "brass", "flute", "synth", "gtr"}, wArp, {"vib", "bell", "gtr", "guitar", "string"}},
        {"Ambient", "No beat: slow chords breathing in and out, glassy notes drifting and huge reverbs.", 64, 80, 0.0f,
         {Lydian, Major, Dorian}, {{0, 1}, {0, 3}, {0, 4, 5, 3}}, {{5, 3}}, 2, true, FamAmbient,
         {"", "", "", "", "", "", "", "?.?.?.?.?.?.?.?.", "", "", 70},
         false, BPedal, CPad, LSparse, 32, R(GenBass) | R(GenPad) | R(GenLead) | R(GenArp) | R(GenCounter) | R(GenChords) | R(GenPerc),
         wBass, {"pad", "string", "e.p", "bell"}, {"pad", "choir", "heaven", "air", "angel", "string", "shimmer"},
         {"bell", "glass", "chime", "vib", "mallet", "flute"}, {"bell", "harp", "pluck", "glock", "vib"}, {"string", "choir", "flute", "pad"}},
        {"Cinematic", "Pounding toms, a low ostinato, strings and brass building to a wide finale.", 84, 100, 0.0f,
         {Minor, HarmMinor}, {{0, 5, 2, 6}, {0, 3, 5, 4}, {0, 5, 3, 4}}, {{5, 3, 0, 4}}, 2, false, FamAmbient,
         {"X.......X.......", "", "", "", "", "", "", "", "X..x..X.x.x.X...", "", 56},
         true, BPedal, CPad, LLyric, 24, kAll & ~R(GenPerc), wBass, {"string", "str", "brass", "orch", "piano"},
         {"string", "str", "choir", "orch", "pad"}, {"horn", "brass", "string", "flute", "orch"}, {"harp", "piano", "pluck", "string"},
         {"brass", "horn", "string", "choir"}},
        // ---- added in 0.27.47
        {"Deep house", "Warm and late-night: seventh chords on an electric piano, a round offbeat bass, shakers and a lot of air.", 118, 124, 0.15f,
         {Minor, Dorian}, {{0, 3}, {1, 4}, {0, 5, 3, 4}}, {{5, 6, 0, 0}}, 2, true, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "..x...x...x...x.", "", "", "", "g.g.g.gxg.g.g.gx", "", "......x.......x.", 70},
         true, BOff, CRhodes, LSparse, 0, kAll & ~R(GenArp) & ~R(GenCounter), wBass, {"e.p", "rhodes", "piano", "organ", "key"}, wPad,
         {"bell", "flute", "vib", "synth", "lead"}, wArp, wCounter, 0.15f, 0},
        {"Tech house", "Tight and rolling: a busy sixteenth bass, chopped stabs and percussion that turns over in odd lengths.", 124, 128, 0.08f,
         {Minor, Dorian}, {{0}, {0, 0, 5, 5}}, {{0, 6}}, 2, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "x.x.x.x.x.x.x.x.", "..x...x...x...x.", "", "", "...x..x....x..x.", "", "...x......x.x...", 56},
         true, BRoll, CStab, LRiff, 0, kAll & ~R(GenArp) & ~R(GenCounter), wBass, {"stab", "organ", "synth", "brass"}, wPad, wLead, wArp, wCounter,
         0.1f, CkEuclidPerc | CkBounceBuild},
        {"Acid house", "A squelching acid line from a Turing machine that slowly changes its mind, over a four-on-the-floor jack.", 120, 128, 0.1f,
         {Minor, Phrygian}, {{0}, {0, 1}}, {{0, 6}}, 2, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "..x...x...x...x.", "", "", "", "x.x.x.x.x.x.x.x.", "", "", 70},
         true, BRoll, CStab, LSparse, 0, R(GenDrums) | R(GenBass) | R(GenPad) | R(GenLead) | R(GenPerc), {"acid", "303", "bass", "saw", "synth", "bs"},
         {"stab", "synth"}, {"pad", "string", "air"}, {"synth", "lead", "saw", "sq"}, wArp, wCounter, 0.05f, CkTuringBass | CkBounceBuild},
        {"Disco", "Hi-hats opening on every offbeat, an octave-jumping bass, chicken-scratch guitar and sweeping strings.", 112, 122, 0.06f,
         {Dorian, Minor, Mixolydian}, {{0, 3}, {1, 4, 0, 0}, {0, 5, 1, 4}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X...X...X...X...", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "..X...X...X...X.", "", "", "xgxgxgxgxgxgxgxg", "", "", 54},
         true, BOct, CComp, LHook, 0, kAll & ~R(GenArp), wBass, {"gtr", "guitar", "clav", "piano", "e.p"}, {"string", "str", "pad"},
         {"string", "brass", "synth", "lead", "flute"}, wArp, {"string", "str", "brass", "horn"}, 0.3f, 0},
        {"Nu-disco", "Disco's octave bass and offbeat hats, filtered and looped the French way, with a build into every drop.", 116, 124, 0.08f,
         {Dorian, Minor}, {{0, 3}, {1, 4, 0, 0}}, {{3, 4, 2, 5}}, 1, true, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "x.x.x.x.x.x.x.x.", "..X...X...X...X.", "", "", "gxgxgxgxgxgxgxgx", "", "", 54},
         true, BOct, CStab, LHook, 0, kAll & ~R(GenCounter), wBass, {"gtr", "guitar", "organ", "e.p", "stab", "key"}, wPad, wLead, wArp, wCounter,
         0.12f, CkBounceBuild},
        {"Progressive house", "Long builds, a Turing-machine arpeggio that grows with the track, rolling bass and big minor chords.", 122, 128, 0.0f,
         {Minor}, {{0, 5, 2, 6}, {5, 3, 0, 4}}, {{5, 6, 0, 4}}, 1, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "xgxgxgxgxgxgxgxg", "..x...x...x...x.", "", "", "...x...x...x...x", "", "", 70},
         true, BRoll, CPulse, LHook, 24, kAll, wBass, {"saw", "synth", "brass", "string", "pad"}, {"pad", "string", "choir", "air"},
         {"lead", "saw", "synth", "sq"}, {"pluck", "bell", "arp", "synth"}, {"string", "choir", "brass"}, 0.0f, CkTuringArp | CkBounceBuild},
        {"Psytrance", "A galloping sixteenth bass under every kick, a hypnotic Phrygian riff and a Turing machine twisting over it.", 138, 146, 0.0f,
         {Phrygian, HarmMinor}, {{0}, {0, 1}}, {{0, 6}}, 2, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "..x...x...x...x.", "..X...X...X...X.", "", "", "..x...x..x.x..x.", "", "", 56},
         true, BRoll, CStab, LRiff, 0, kAll & ~R(GenChords) & ~R(GenCounter), wBass, {"stab", "synth"}, {"pad", "air", "choir"},
         {"synth", "lead", "saw", "sq", "metal"}, {"pluck", "synth", "arp", "bell"}, wCounter, 0.0f, CkTuringArp | CkBounceBuild},
        {"Minimal techno", "Almost nothing, changing slowly: clicks, rim shots and percussion in odd cycles, a cellular pattern ticking.", 124, 130, 0.0f,
         {Minor}, {{0}}, {{0, 6}}, 4, false, FamEdm,
         {"X...X...X...X...", "", "", "..x...x...x...x.", "", "", "", "......x.......x.", "", "...x......x.....", 56},
         true, BRoll, CStab, LSparse, 0, R(GenDrums) | R(GenBass) | R(GenChords) | R(GenPerc) | R(GenArp), wBass, {"stab", "synth", "organ", "e.p"},
         wPad, wLead, {"pluck", "bell", "mallet", "marimba", "synth"}, wCounter, 0.0f, CkEuclidPerc | CkCellular},
        {"Dub techno", "Deep, hazy chord stabs dissolving into the echo, a sub bass, and hiss-like percussion in the distance.", 116, 124, 0.0f,
         {Minor, Dorian}, {{0}, {0, 3}}, {{0, 5}}, 4, true, FamEdm,
         {"X...X...X...X...", "", "", "..x...x...x...x.", "", "", "", "g.g.g.g.g.g.g.g.", "", "....x.......x...", 70},
         true, BDub, CStab, LSparse, 0, R(GenDrums) | R(GenBass) | R(GenChords) | R(GenPad) | R(GenPerc), wBass,
         {"stab", "e.p", "organ", "pad", "string"}, {"pad", "air", "string"}, wLead, wArp, wCounter, 0.0f, CkEuclidPerc},
        {"Electro", "Robotic 808-style breaks, a funky driving bass and staccato synths; Grids plays a second drummer.", 126, 134, 0.0f,
         {Minor, Phrygian}, {{0, 0, 5, 5}, {0, 6}}, {{0, 5, 6, 0}}, 2, false, FamEdm,
         {"X......X..X.....", "....X.......X...", "", "x.xxx.x.x.xxx.x.", "", "", "", "", "", "", 56},
         true, BDrive, CStab, LRiff, 24, kAll & ~R(GenCounter), wBass, {"synth", "stab", "brass", "sq"}, wPad, {"synth", "sq", "lead", "saw"},
         {"pluck", "synth", "bell", "sq"}, wCounter, 0.0f, CkGrids},
        {"Future bass", "Huge detuned major-seventh chords pumping in half time, bright plucks and a rising roll into every drop.", 140, 160, 0.0f,
         {Major, Lydian}, {{3, 4, 2, 5}, {5, 3, 0, 4}}, {{3, 4, 5, 5}}, 1, true, FamEdm,
         {"X.........X.....", "........X.......", "........X.......", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, B808, CPulse, LHook, 0, kAll & ~R(GenArp), wBass, {"saw", "synth", "brass", "pad", "string"}, {"pad", "string", "choir", "air"},
         {"pluck", "bell", "lead", "synth"}, wArp, {"choir", "vox", "string"}, 0.0f, CkBounceBuild},
        {"Dubstep", "Half-time drums, a growling bass riff, dark pads and a long roll into the drop.", 138, 142, 0.0f,
         {Minor, Phrygian}, {{0}, {0, 5}, {0, 1}}, {{0, 5, 6, 4}}, 2, false, FamEdm,
         {"X.........X.....", "........X.......", "", "x...x...x...x.x.", "", "", "", "", "", "", 70},
         true, BReese, CPad, LRiff, 0, kAll & ~R(GenArp) & ~R(GenCounter), {"bass", "bs", "growl", "saw", "synth"}, {"pad", "string", "choir"},
         {"pad", "string", "air", "choir"}, {"synth", "saw", "lead", "metal"}, wArp, wCounter, 0.0f, CkBounceBuild},
        {"UK garage", "Shuffled two-step drums, skippy organ chords and a bass that bounces around the kick.", 130, 134, 0.3f,
         {Minor, Dorian}, {{1, 4, 0, 0}, {0, 5, 3, 4}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X......X..X.....", "....X.......X...", "", "..x...x...x...x.", "", "", "", "....x..x.x..x..x", "", "...x......x.....", 70},
         true, BFunk, CStab, LHook, 0, kAll & ~R(GenArp) & ~R(GenCounter), wBass, {"organ", "org", "e.p", "piano", "stab"}, wPad,
         {"vox", "synth", "bell", "lead"}, wArp, wCounter, 0.2f, 0},
        {"Jungle", "Chopped breakbeats at full speed, a sub bass rolling half as fast, dreamy pads and dub siren echoes.", 160, 172, 0.0f,
         {Minor, Dorian}, {{0, 5}, {0, 3, 5, 6}}, {{5, 2, 6, 0}}, 2, true, FamEdm,
         {"X.........X.....", "....X..g.g..X..g", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BPedal, CPad, LSparse, 0, kAll & ~R(GenArp), wBass, {"pad", "string", "e.p", "piano"}, {"pad", "string", "air", "choir"},
         {"bell", "flute", "synth", "lead"}, wArp, wCounter, 0.15f, CkBounceBuild},
        {"Boom bap", "Hard swung kicks and snares, a jazzy piano loop, a walking-ish bass and a few horn stabs.", 86, 96, 0.32f,
         {Minor, Dorian}, {{0, 3}, {0, 5, 3, 4}}, {{3, 4, 0, 0}}, 1, true, FamSong,
         {"X.....X...X.....", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BLofi, CComp, LSparse, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"piano", "e.p", "rhodes", "string", "vib"}, {"string", "pad", "vox"},
         {"brass", "horn", "sax", "flute", "vib"}, wArp, {"string", "brass", "vib"}, 0.5f, 0},
        {"Neo-soul", "Laid-back drums behind the beat, lush electric piano chords, a melodic bass and a lead that improvises.", 70, 86, 0.35f,
         {Dorian, Major}, {{1, 4, 0, 0}, {3, 2, 1, 4}, {0, 5, 1, 4}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X.......X.x.....", "....X.......X...", "", "x.xgx.xgx.xgx.xg", "", "", "", "", "", "", 70},
         true, BLofi, CRhodes, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"e.p", "rhodes", "piano", "ep ", "key"}, {"string", "pad", "vox"},
         {"synth", "lead", "sax", "flute", "vib", "e.p"}, wArp, {"vib", "gtr", "guitar", "string"}, 0.75f, CkMarkov},
        {"Reggae", "The one drop: kick and rim on beat three, offbeat skanks, a deep melodic bass and a simple song on top.", 70, 82, 0.2f,
         {Major, Minor}, {{0, 3}, {0, 4, 3, 4}, {0, 5, 3, 4}}, {{3, 4, 0, 0}}, 1, false, FamSong,
         {"........X.......", "", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "........X.......", 70},
         true, BDub, CSkank, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"organ", "org", "gtr", "guitar", "piano", "clav"},
         {"organ", "pad", "string"}, {"brass", "horn", "sax", "flute", "lead"}, wArp, {"brass", "horn", "organ"}, 0.45f, 0},
        {"Reggaeton", "The dembow rhythm, a booming bass under minor chords, and a catchy riff.", 88, 98, 0.0f,
         {Minor, HarmMinor}, {{0, 5, 2, 6}, {0, 3, 4, 0}}, {{5, 6, 0, 0}}, 1, false, FamSong,
         {"X...X...X...X...", "...X..X....X..X.", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 56},
         true, B808, CPulse, LRiff, 0, kAll & ~R(GenArp) & ~R(GenCounter), wBass, {"piano", "synth", "gtr", "guitar", "string"}, wPad,
         {"synth", "lead", "bell", "flute", "pluck"}, wArp, wCounter, 0.1f, 0},
        {"Afrobeat", "Interlocking guitars and horns over a busy, swinging groove; a bell pattern and shakers in Euclidean cycles.", 100, 118, 0.15f,
         {Dorian, Mixolydian}, {{0}, {0, 3}, {0, 0, 6, 6}}, {{3, 3, 0, 0}}, 2, true, FamSong,
         {"X.....X...X.....", "....X..g....X..g", "", "x.xxx.xxx.xxx.xx", "", "", "", "x.xx.x.xx.x.x.x.", "", "", 56},
         true, BFunk, CComp, LRiff, 0, kAll & ~R(GenArp), wBass, {"gtr", "guitar", "clav", "organ", "e.p"}, {"organ", "pad", "string"},
         {"brass", "horn", "sax", "trp", "lead"}, wArp, {"brass", "horn", "sax", "gtr"}, 0.55f, CkEuclidPerc},
        {"Afro house / Amapiano", "A log-drum bass, airy piano chords and shakers, rim and bell turning over in Euclidean cycles.", 110, 118, 0.12f,
         {Minor, Dorian}, {{0, 3}, {1, 4, 0, 0}}, {{3, 4, 0, 0}}, 2, true, FamEdm,
         {"X...X...X...X...", "", "", "..x...x...x...x.", "", "", "", "x..x..x.x..x..x.", "", "...x..x....x..x.", 56},
         true, B808, CRhodes, LSparse, 0, kAll & ~R(GenArp), {"bass", "bs", "log", "drum", "808"}, {"piano", "e.p", "rhodes", "key"}, wPad,
         {"flute", "bell", "vox", "sax", "lead"}, wArp, wCounter, 0.2f, CkEuclidPerc},
        {"Bossa nova", "Brushed rim clave, nylon guitar chords with sevenths and ninths, a soft root-fifth bass and a gentle melody.", 120, 140, 0.0f,
         {Major, Dorian}, {{1, 4, 0, 0}, {0, 5, 1, 4}, {3, 2, 1, 4}}, {{1, 4, 2, 5}}, 1, true, FamSong,
         {"X..X....X..X....", "", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "x..x..x...x..x..", 70},
         true, BBossa, CComp, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"gtr", "guitar", "nylon", "piano", "e.p"}, {"string", "pad"},
         {"flute", "sax", "vib", "lead"}, wArp, {"string", "flute", "vib"}, 0.6f, 0},
        {"Rock", "A straight backbeat, driving eighth-note bass, power chords on guitar and a riff that answers.", 110, 140, 0.0f,
         {Major, Mixolydian, Minor}, {{0, 4, 5, 3}, {0, 3, 4, 3}, {0, 6, 3, 0}}, {{3, 4, 0, 0}, {5, 3, 0, 4}}, 1, false, FamSong,
         {"X.......X.X.....", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BDrive, CPulse, LRiff, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"gtr", "guitar", "dist", "drive", "rock", "organ"},
         {"organ", "string", "pad"}, {"gtr", "guitar", "lead", "dist"}, wArp, {"organ", "string", "gtr"}, 0.4f, 0},
        {"Punk", "Fast and loud: a pounding beat, eighth-note bass and three chords as hard as they go.", 160, 190, 0.0f,
         {Major}, {{0, 3, 4, 4}, {0, 4, 5, 3}}, {{3, 4, 0, 0}}, 1, false, FamSong,
         {"X.X...X.X.X...X.", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BDrive, CPulse, LRiff, 0, R(GenDrums) | R(GenBass) | R(GenChords) | R(GenLead), wBass, {"gtr", "guitar", "dist", "drive"},
         wPad, {"gtr", "guitar", "lead", "dist"}, wArp, wCounter, 0.3f, 0},
        {"Metal", "Double kick drums, a ride, chugging Phrygian riffs and a minor lead.", 140, 180, 0.0f,
         {Phrygian, HarmMinor, Minor}, {{0, 1}, {0, 5, 6, 0}}, {{5, 6, 0, 0}}, 1, false, FamSong,
         {"XxXxXxXxXxXxXxXx", "....X.......X...", "", "", "", "", "x.x.x.x.x.x.x.x.", "", "", "", 70},
         true, BDrive, CPulse, LRiff, 0, R(GenDrums) | R(GenBass) | R(GenChords) | R(GenLead) | R(GenPad), wBass, {"dist", "gtr", "guitar", "drive", "rock"},
         {"choir", "string", "pad", "organ"}, {"gtr", "guitar", "lead", "dist"}, wArp, wCounter, 0.15f, 0},
        {"Blues", "A twelve-bar shuffle: swung drums, a walking bass, seventh chords on piano or organ and a lead that answers.", 70, 110, 0.45f,
         {Mixolydian}, {{0, 0, 0, 0, 3, 3, 0, 0, 4, 3, 0, 4}}, {{0, 0, 0, 0, 3, 3, 0, 0, 4, 3, 0, 4}}, 1, true, FamBlues,
         {"X.....x.X.....x.", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BWalk, CComp, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc) & ~R(GenPad), wBass, {"piano", "organ", "org", "e.p", "gtr", "guitar"},
         wPad, {"gtr", "guitar", "harmonica", "sax", "organ", "lead"}, wArp, {"organ", "brass", "horn", "piano"}, 0.7f, 0},
        {"Gospel", "Organ and piano chords full of sevenths, a walking bass, swung drums, and a choir behind.", 70, 96, 0.3f,
         {Major}, {{0, 3, 0, 4}, {3, 2, 1, 4}, {0, 5, 1, 4}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X.......X.x.....", "....X.......X...", "", "x.xgx.xgx.xgx.xg", "", "", "", "", "", "", 70},
         true, BWalk, CComp, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"organ", "org", "piano", "e.p"}, {"choir", "vox", "string", "pad"},
         {"organ", "piano", "lead", "brass"}, wArp, {"choir", "vox", "brass"}, 0.65f, 0},
        {"Country", "A train beat, a two-beat bass from root to fifth, strummed guitar and a fiddle or steel melody.", 100, 130, 0.08f,
         {Major, Mixolydian}, {{0, 3, 4, 0}, {0, 0, 3, 4}}, {{3, 0, 4, 0}}, 1, false, FamSong,
         {"X.......X.......", "g.g.X.g.g.g.X.g.", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BTwo, CComp, LLyric, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"gtr", "guitar", "steel", "piano"}, {"string", "organ", "pad"},
         {"fiddle", "violin", "steel", "gtr", "guitar", "harmonica", "lead"}, wArp, {"steel", "gtr", "string", "organ"}, 0.4f, 0},
        {"Chillwave", "Washed-out drums, warm major-seventh pads, a soft bass and a lazy arpeggio, all soaked in echo.", 76, 96, 0.1f,
         {Major, Lydian}, {{0, 5, 3, 4}, {3, 4, 0, 0}}, {{3, 4, 2, 5}}, 1, true, FamSong,
         {"X.......X.......", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BPop, CPad, LSparse, 48, kAll & ~R(GenPerc), wBass, {"pad", "e.p", "synth", "string"}, {"pad", "string", "air", "choir"},
         {"synth", "bell", "vox", "lead"}, {"pluck", "bell", "synth", "arp"}, wCounter, 0.2f, 0},
        {"Trip hop", "Slow, heavy, dusty breaks, a deep dub bass, dark strings and a melody that drifts; a Markov line answers it.", 76, 92, 0.2f,
         {Minor, HarmMinor}, {{0, 5}, {0, 3, 5, 4}}, {{5, 3, 0, 4}}, 2, true, FamSong,
         {"X......X..X.....", "....X.......X...", "", "x.x.x?x.x.x.x?x.", "", "", "", "", "", "", 70},
         true, BDub, CPad, LSparse, 0, kAll & ~R(GenArp) & ~R(GenPerc), wBass, {"string", "pad", "e.p", "piano"}, {"string", "str", "pad", "choir"},
         {"vox", "flute", "bell", "string", "lead"}, wArp, {"string", "vib", "bell"}, 0.4f, CkMarkov},
        {"Chiptune", "Game-console square waves: octave-jumping bass, fast arpeggios and a bright, bouncy tune.", 130, 160, 0.0f,
         {Major}, {{0, 5, 3, 4}, {0, 4, 5, 3}}, {{3, 4, 0, 5}}, 1, false, FamSong,
         {"X...X...X...X...", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BOct, CPulse, LHook, 24, kAll & ~R(GenPad) & ~R(GenPerc), {"square", "sq", "pulse", "bass", "synth"}, {"square", "sq", "pulse", "synth"},
         wPad, {"square", "sq", "pulse", "synth", "lead"}, {"square", "sq", "pluck", "synth"}, wCounter, 0.0f, 0},
        {"Italo disco", "Octave-bouncing synth bass, gated chords, sixteenth hats and a melancholy minor hook.", 116, 128, 0.0f,
         {Minor}, {{0, 5, 2, 6}, {0, 6, 5, 6}}, {{5, 6, 0, 0}}, 1, false, FamSong,
         {"X...X...X...X...", "....X.......X...", "", "xgxgxgxgxgxgxgxg", "", "", "", "", "", "", 70},
         true, BOct, CPulse, LHook, 24, kAll & ~R(GenPerc), wBass, {"synth", "brass", "saw", "string"}, {"pad", "string", "choir"},
         {"lead", "saw", "synth", "sq"}, {"pluck", "bell", "synth"}, wCounter, 0.0f, 0},
        {"Berlin school", "No drums: two Turing machines sequencing a bass and an arpeggio that loop and slowly mutate, under long pads.", 100, 124, 0.0f,
         {Minor, Dorian}, {{0}, {0, 5}, {0, 3}}, {{0, 6}}, 4, false, FamAmbient,
         {"", "", "", "", "", "", "", "", "", "", 70},
         false, BPedal, CPad, LSparse, 24, R(GenBass) | R(GenPad) | R(GenArp) | R(GenLead) | R(GenCounter), {"bass", "bs", "synth", "saw", "moog"},
         {"pad", "string"}, {"pad", "string", "choir", "air"}, {"synth", "lead", "sq", "flute"}, {"synth", "pluck", "sq", "saw", "arp"},
         {"string", "choir", "flute"}, 0.0f, CkTuringArp | CkTuringBass},
        {"Minimalism", "Steve Reich's phasing: two instruments play the same figure, one slowly pulling ahead, over pedal notes and soft chords.", 100, 130, 0.0f,
         {Major, Mixolydian, Lydian}, {{0}, {0, 3}, {0, 4}}, {{3, 4}}, 4, false, FamAmbient,
         {"", "", "", "", "", "", "", "", "", "", 70},
         false, BPedal, CPad, LNone, 0, R(GenBass) | R(GenPad), {"bass", "bs", "piano", "string"}, {"pad", "string", "organ"},
         {"pad", "string", "organ", "choir"}, wLead, wArp, {"marimba", "mallet", "piano", "vib", "glock", "bell"}, 0.0f, CkPhasing},
        {"Motorik", "Krautrock's endless straight beat, a driving one-chord bass and a riff that repeats until it hypnotises.", 130, 150, 0.0f,
         {Mixolydian, Dorian}, {{0}, {0, 6}}, {{0, 3}}, 4, false, FamEdm,
         {"X.X.....X.X.....", "....X.......X...", "", "x.x.x.x.x.x.x.x.", "", "", "", "", "", "", 70},
         true, BDrive, CPulse, LRiff, 0, kAll & ~R(GenPerc) & ~R(GenArp), wBass, {"gtr", "guitar", "organ", "synth"}, {"organ", "pad", "string"},
         {"synth", "gtr", "guitar", "lead"}, wArp, wCounter, 0.3f, 0},
        {"Glitch", "Broken beats that stutter and skip, Grids and a cellular automaton making the rhythm, odd melodies.", 110, 130, 0.0f,
         {Minor, Phrygian}, {{0, 5, 3, 6}, {0, 1}}, {{5, 6, 3, 1}}, 2, true, FamEdm,
         {"X..X......X..X..", "....X..?.?..X...", "", "x?x?x?x?x?x?x?x?", "", "", "", "", "", "", 56},
         true, BDub, CComp, LRiff, 32, kAll, wBass, {"bell", "mallet", "e.p", "glass", "synth"}, {"pad", "air", "string"},
         {"synth", "bell", "lead", "pluck"}, {"pluck", "bell", "mallet", "glock"}, wCounter, 0.0f, CkGrids | CkCellular},
        {"Big room", "Stadium four-on-the-floor, a short punchy lead, huge pads and a snare roll that speeds up into each drop.", 126, 130, 0.0f,
         {Minor}, {{0, 5, 2, 6}, {0, 6, 5, 6}}, {{5, 6, 0, 0}}, 1, false, FamEdm,
         {"X...X...X...X...", "", "....X.......X...", "..x...x...x...x.", "", "", "", "", "", "", 70},
         true, BOff, CPulse, LHook, 0, kAll & ~R(GenCounter) & ~R(GenArp), wBass, {"saw", "synth", "brass", "stab"}, {"pad", "string", "choir"},
         {"lead", "saw", "synth", "brass"}, wArp, wCounter, 0.0f, CkBounceBuild},
    });
    return v;
}

struct Section { Kind kind; int bars; std::string name; int startBar; };

std::vector<Section> sectionsFor(int family, int length, const std::vector<int>* forced) {
    (void) forced;
    struct S { Kind k; int bars; };
    std::vector<S> t;
    if (family == FamEdm) {
        if (length == 0) t = {{KIntro, 8}, {KDrop, 16}, {KBreak, 8}, {KDrop, 16}, {KOutro, 8}};
        else if (length == 1) t = {{KIntro, 8}, {KBuild, 8}, {KDrop, 16}, {KBreak, 8}, {KBuild, 8}, {KDrop, 16}, {KOutro, 8}};
        else t = {{KIntro, 16}, {KBuild, 8}, {KDrop, 16}, {KBreak, 16}, {KBuild, 8}, {KDrop, 32}, {KOutro, 16}};
    } else if (family == FamSong) {
        if (length == 0) t = {{KIntro, 4}, {KVerse, 8}, {KDrop, 8}, {KVerse, 8}, {KDrop, 8}, {KOutro, 4}};
        else if (length == 1) t = {{KIntro, 4}, {KVerse, 8}, {KDrop, 8}, {KVerse, 8}, {KDrop, 8}, {KBreak, 8}, {KDrop, 8}, {KOutro, 4}};
        else t = {{KIntro, 8}, {KVerse, 16}, {KDrop, 8}, {KVerse, 16}, {KDrop, 8}, {KBreak, 8}, {KDrop, 16}, {KOutro, 8}};
    } else if (family == FamBlues) {                  // whole choruses of twelve bars, between a four-bar intro and ending
        if (length == 0) t = {{KIntro, 4}, {KVerse, 12}, {KDrop, 12}, {KVerse, 12}, {KOutro, 4}};
        else if (length == 1) t = {{KIntro, 4}, {KVerse, 12}, {KVerse, 12}, {KDrop, 12}, {KVerse, 12}, {KOutro, 4}};
        else t = {{KIntro, 4}, {KVerse, 12}, {KVerse, 12}, {KDrop, 12}, {KDrop, 12}, {KVerse, 12}, {KVerse, 12}, {KOutro, 4}};
    } else {
        if (length == 0) t = {{KIntro, 8}, {KBuild, 8}, {KDrop, 8}, {KOutro, 8}};
        else if (length == 1) t = {{KIntro, 8}, {KBuild, 16}, {KDrop, 16}, {KBreak, 8}, {KOutro, 8}};
        else t = {{KIntro, 16}, {KBuild, 16}, {KDrop, 16}, {KBreak, 16}, {KDrop, 16}, {KOutro, 16}};
    }
    auto name = [&](Kind k) -> std::string {
        if (family == FamEdm) { const char* n[] = {"Intro", "Verse", "Build", "Drop", "Break", "Outro"}; return n[k]; }
        if (family == FamSong) { const char* n[] = {"Intro", "Verse", "Build", "Chorus", "Bridge", "Outro"}; return n[k]; }
        if (family == FamBlues) { const char* n[] = {"Intro", "Verse", "Build", "Solo", "Break", "Outro"}; return n[k]; }
        const char* n[] = {"Dawn", "Verse", "Swell", "Peak", "Drift", "Fade"}; return n[k];
    };
    std::vector<Section> out;
    int bar = 0;
    for (auto& s : t) { out.push_back({s.k, s.bars, name(s.k), bar}); bar += s.bars; }
    return out;
}

// ---------------------------------------------------------------- the song being made
struct Gen {
    const Spec& g;
    const GenSettings& st;
    GenResult& res;
    Rng sr, dr;                      // structure, detail
    const int* mode = kModes[0];
    int root = 0, swingTicks = 0;
    double dens = 0.5, weird = 0.3;
    std::vector<Section> secs;
    std::vector<int> progA, progB;
    const std::function<int(int)>& kit;
    std::array<bool, GenNumRoles> on{};

    Gen(const Spec& sp, const GenSettings& s, GenResult& r, const std::function<int(int)>& k)
        : g(sp), st(s), res(r), sr(s.seed), dr(s.detailSeed), kit(k) {}

    static int mod7(int d) { return ((d % 7) + 7) % 7; }
    static int div7(int d) { return d >= 0 ? d / 7 : -((-d + 6) / 7); }
    int pc(int deg) const { return (root + mode[mod7(deg)]) % 12; }
    int key(int deg, int base) const { return base + root + div7(deg) * 12 + mode[mod7(deg)]; }   // base: a C
    // a pitch class placed in [lo, lo + 12)
    static int place(int pcl, int lo) { return lo + (((pcl - lo) % 12) + 12) % 12; }
    // the chord on a scale degree: pitch classes, root first
    std::vector<int> chordPcs(int deg, bool sev) const {
        std::vector<int> v = {pc(deg), pc(deg + 2), pc(deg + 4)};
        if (sev) v.push_back(pc(deg + 6));
        return v;
    }
    // the chord under a bar of the song
    int chordAt(int bar) const {
        for (const auto& s : secs)
            if (bar >= s.startBar && bar < s.startBar + s.bars) {
                const auto& p = (s.kind == KDrop && !progB.empty()) ? progB : progA;
                const int i = ((bar - s.startBar) / std::max(1, g.chordBars)) % int(p.size());
                return p[size_t(i)];
            }
        return progA.front();
    }
    uint32_t swing(uint32_t t) const { return (t % 48 == 24) ? t + uint32_t(swingTicks) : t; }
    int vel(int v) { return std::clamp(v + dr.range(-6, 6), 20, 127); }
    TrackEvent note(uint32_t t, int k, int v, uint32_t gate) {
        TrackEvent e; e.tick = t; e.kind = TrackEvent::Note; e.a = uint8_t(std::clamp(k, 0, 127)); e.b = uint8_t(std::clamp(v, 1, 127));
        e.gate = std::max<uint32_t>(4, gate);
        return e;
    }
    void add(int track, uint32_t t, int k, int v, uint32_t gate) { res.seq.tracks[size_t(track)].push_back(note(swing(t), k, v, gate)); }
    TrackEvent& last(int track) { return res.seq.tracks[size_t(track)].back(); }

    // ---- drums
    // a 16-step line into a pattern bar
    void line(Pattern& p, uint32_t at, const char* s, int gm, double velScale = 1, bool weirdOk = true) {
        if (s == nullptr || *s == 0) return;
        const int k = kit(gm);
        if (k < 0) return;
        for (int i = 0; i < 16 && s[i]; ++i) {
            const char c = s[i];
            if (c == '.') continue;
            int v = c == 'X' ? 118 : c == 'g' ? 46 : c == '?' ? 80 : 92;
            TrackEvent e = note(swing(at + uint32_t(i) * kStep), k, int(vel(v) * velScale), 14);
            if (c == '?') e.chance = 50;
            if (c == 'r') e.ratchet = 2;
            if (c == 'R') e.ratchet = 3;
            if (c == 'Q') e.ratchet = 4;
            if (weirdOk && (gm == 42 || gm == 70 || gm == 56 || gm == 54) && c != 'X') {   // the strange side: hats that come and go, rolls
                if (dr.chance(weird * 0.35)) e.chance = uint8_t(dr.range(40, 85));
                else if (dr.chance(weird * 0.12)) e.ratchet = uint8_t(dr.range(2, 3));
            }
            p.events.push_back(e);
        }
    }
    // the hats made busier or thinner by the density
    std::string hats(const char* h) {
        std::string s = h ? h : "";
        if (s.empty()) return s;
        if (dens > 0.68) for (size_t i = 1; i < s.size(); i += 2) if (s[i] == '.') s[i] = dr.chance(0.6) ? 'g' : '.';
        if (dens < 0.3) for (size_t i = 0; i < s.size(); ++i) if (i % 4 != 0) s[i] = '.';
        return s;
    }
    void drumBar(Pattern& p, uint32_t at, Kind k, bool second, bool fill) {
        const Drums& d = g.drums;
        const bool edm = g.family == FamEdm;
        auto all = [&](bool kick, bool snare, bool hat, bool extra) {
            if (kick) line(p, at, d.k, 36);
            if (snare) { line(p, at, d.s, 38); line(p, at, d.c, 39); line(p, at, d.rim, 37); }
            if (hat) { const auto h = hats(d.h); line(p, at, h.c_str(), 42); line(p, at, d.f, 44); line(p, at, d.r, 51); }
            if (extra) { line(p, at, d.o, 46); line(p, at, d.t, 45); }
        };
        switch (k) {
            case KIntro: case KOutro:
                if (g.family == FamAmbient) { line(p, at, d.t, 45, 0.7); break; }
                all(edm, !edm && second, true, false);
                break;
            case KBreak:
                if (g.family == FamAmbient) break;
                if (edm) { line(p, at, d.h, 42, 0.7); if (second) line(p, at, "....X.......X...", 39, 0.8); }
                else all(false, true, true, false), line(p, at, "X.......X.......", 36, 0.8);
                break;
            case KBuild:
                all(true, false, true, false);
                line(p, at, second ? "x.x.x.x.x.x.x.x." : "X...X...X...X...", 38, second ? 0.8 : 0.7);
                break;
            default:
                all(true, true, true, true);
                break;
        }
        // a second bar that differs a little: a pickup kick, an open hat, a ghost
        if (second && !fill && (k == KDrop || k == KVerse)) {
            if (dr.chance(0.5)) p.events.push_back(note(at + 15 * kStep, kit(36) >= 0 ? kit(36) : 36, vel(84), 12));
            if (dr.chance(0.4) && kit(46) >= 0) p.events.push_back(note(at + 14 * kStep, kit(46), vel(80), 20));
        }
        if (fill) {   // the last beat as a fill: snare and toms, ratchets when strange
            p.events.erase(std::remove_if(p.events.begin(), p.events.end(), [&](const TrackEvent& e) {
                return e.tick >= at + 12 * kStep && e.tick < at + kBar && e.a != kit(42); }), p.events.end());
            const int sn = kit(38) >= 0 ? kit(38) : 38, tHi = kit(48), tLo = kit(45);
            for (int i = 12; i < 16; ++i) {
                const int useTom = dens > 0.45 && tHi >= 0 && tLo >= 0 && i >= 13 ? (i < 15 ? tHi : tLo) : sn;
                TrackEvent e = note(at + uint32_t(i) * kStep, useTom, vel(70 + (i - 12) * 14), 14);
                if (dr.chance(0.25 + weird * 0.5)) e.ratchet = uint8_t(dr.range(2, k == KBuild ? 4 : 3));
                p.events.push_back(e);
            }
        }
        if (k == KBuild && fill)                 // the roll into the drop
            for (int i = 0; i < 12; ++i) {
                TrackEvent e = note(at + uint32_t(i) * kStep, kit(38) >= 0 ? kit(38) : 38, vel(60 + i * 4), 10);
                if (i >= 8) e.ratchet = 2;
                p.events.push_back(e);
            }
    }

    void drums() {
        auto& s = res.seq;
        std::map<std::string, int> made;
        int next = 1;
        auto pattern = [&](const std::string& name, Kind k, bool fill) -> int {
            if (auto it = made.find(name); it != made.end()) return it->second;
            if (next > 99) return 1;
            Pattern p;
            p.bars = 2; p.beatsPerBar = 4; p.beatUnit = 4; p.name = name;
            drumBar(p, 0, k, false, false);
            drumBar(p, kBar, k, true, fill);
            if ((k == KDrop || k == KVerse) && !fill && kit(49) >= 0) {   // a crash the first time it comes round
                TrackEvent c = note(0, kit(49), 110, 60);
                c.cond = TrackEvent::First;
                p.events.push_back(c);
            }
            std::stable_sort(p.events.begin(), p.events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
            s.patterns[size_t(next - 1)] = p;
            made[name] = next;
            return next++;
        };
        s.chain.clear();
        for (const auto& sec : secs) {
            const bool silent = sec.kind == KBreak && g.family == FamAmbient;
            const int halves = std::max(1, sec.bars / 2);
            if (silent || (g.family == FamAmbient && !g.drums.t[0])) {   // bars of rest: an empty pattern
                const int rest = pattern("Rest", KBreak, false);
                s.patterns[size_t(rest - 1)].events.clear();
                if (halves > 1) { s.chain.push_back({ChainStep::RepeatBegin, 0}); s.chain.push_back({ChainStep::Play, rest}); s.chain.push_back({ChainStep::RepeatEnd, halves}); }
                else s.chain.push_back({ChainStep::Play, rest});
                continue;
            }
            const int main = pattern(sec.name + " beat", sec.kind, false);
            const int fill = pattern(sec.name + (sec.kind == KBuild ? " roll" : " fill"), sec.kind, true);
            const int reps = halves - 1;
            if (reps >= 2) { s.chain.push_back({ChainStep::RepeatBegin, 0}); s.chain.push_back({ChainStep::Play, main}); s.chain.push_back({ChainStep::RepeatEnd, reps}); }
            else if (reps == 1) s.chain.push_back({ChainStep::Play, main});
            s.chain.push_back({ChainStep::Play, sec.kind == KOutro ? main : fill});
        }
        s.channel[15] = 9;
    }

    // ---- extra percussion (track 10, the drum part)
    void perc(int track) {
        const int sh = kit(g.drums.pKey) >= 0 ? kit(g.drums.pKey) : kit(70) >= 0 ? kit(70) : kit(54);
        if (sh < 0) return;
        for (const auto& sec : secs) {
            if (!(sec.kind == KDrop || sec.kind == KVerse || (g.family == FamAmbient && sec.kind != KOutro))) continue;
            const char* pl = g.drums.p && *g.drums.p ? g.drums.p : "gxgxgxgxgxgxgxgx";
            for (int b = 0; b < sec.bars; ++b)
                for (int i = 0; i < 16; ++i) {
                    const char c = pl[i];
                    if (c == '.') continue;
                    const uint32_t t = uint32_t(sec.startBar + b) * kBar + uint32_t(i) * kStep;
                    add(track, t, sh, vel(c == 'X' ? 100 : c == 'g' ? 50 : 75), 10);
                    auto& e = last(track);
                    if (c == '?') e.chance = 50;
                    if (dr.chance(weird * 0.3)) { e.cond = TrackEvent::Every; e.condA = uint8_t(dr.range(1, 2)); e.condB = 2; }
                }
        }
    }

    // ---- bass
    void bass(int track) {
        const auto ks = g.drums.k ? std::string(g.drums.k) : std::string();
        for (const auto& sec : secs) {
            if (sec.kind == KIntro && g.family != FamAmbient) continue;
            if (sec.kind == KBreak && g.family == FamEdm) continue;
            const double fade = sec.kind == KOutro ? 0.75 : 1.0;
            for (int b = 0; b < sec.bars; ++b) {
                const int bar = sec.startBar + b;
                if (sec.kind == KOutro && b >= sec.bars - 1 && g.bass != BPedal) { add(track, uint32_t(bar) * kBar, rootKey(chordAt(bar)), vel(96), kBar - 12); continue; }
                const int deg = chordAt(bar), nextDeg = chordAt(bar + 1);
                const int r = rootKey(deg), f = r + 7, o = r + 12;
                const uint32_t at = uint32_t(bar) * kBar;
                const int v = int(100 * fade);
                auto hit = [&](int step, int k, int vv, int lenSteps) { add(track, at + uint32_t(step) * kStep, k, vel(vv), uint32_t(lenSteps) * kStep - 4); };
                switch (g.bass) {
                    case BOff:
                        for (int i = 2; i < 16; i += 4) hit(i, (i == 14 && dr.chance(0.35)) ? o : r, v, 1);
                        if (dens > 0.6 && dr.chance(0.5)) hit(15, r, v - 30, 1);
                        break;
                    case BRoll:
                        for (int i = 0; i < 16; ++i) if (i % 4 != 0) hit(i, (dr.chance(weird * 0.2)) ? (dr.chance(0.5) ? f : o) : r, i % 4 == 2 ? v : v - 22, 1);
                        break;
                    case BDrive:
                        for (int i = 0; i < 16; i += 2) {
                            int k = (g.name == std::string("Industrial") && i % 4 == 2) ? r + 1 : (i % 4 == 2 && dens > 0.5 ? o : r);
                            if (i == 14 && b % 2 == 1 && nextDeg != deg) k = rootKey(nextDeg) + (dr.chance(0.5) ? 0 : 12);
                            hit(i, k, i % 4 == 0 ? v : v - 14, 2);
                        }
                        break;
                    case BReese:
                        hit(0, r, v, 9);
                        hit(10, dr.chance(0.3) ? f : r, v - 10, b % 2 ? 6 : 5);
                        break;
                    case B808: {
                        std::vector<int> hits;
                        for (int i = 0; i < 16 && i < int(ks.size()); ++i) if (ks[size_t(i)] != '.') hits.push_back(i);
                        if (hits.empty()) hits = {0};
                        if (dens > 0.6 && dr.chance(0.5)) hits.push_back(14);
                        std::sort(hits.begin(), hits.end());
                        for (size_t h = 0; h < hits.size(); ++h) {
                            const int len = (h + 1 < hits.size() ? hits[h + 1] : 16) - hits[h];
                            hit(hits[h], h > 0 && dr.chance(0.3) ? (dr.chance(0.5) ? o : f) : r, v, len);
                        }
                        break;
                    }
                    case BDub:
                        hit(0, r, v, 5);
                        if (dr.chance(0.8)) hit(6, f, v - 12, 2);
                        if (dr.chance(0.7)) hit(8, key(deg + 2, 36) < r ? key(deg + 2, 48) : key(deg + 2, 36), v - 8, 3);
                        if (dens > 0.4) hit(11, r, v - 14, 2);
                        if (dr.chance(0.5)) hit(14, key(deg - 1, 36) < r - 5 ? key(deg - 1, 48) : key(deg - 1, 36), v - 18, 2);
                        break;
                    case BFunk: {
                        const int slots[] = {0, 3, 6, 7, 10, 12, 14};
                        for (int sl : slots) {
                            if (sl != 0 && !dr.chance(0.45 + dens * 0.4)) continue;
                            const bool pop = sl == 7 || sl == 3;
                            hit(sl, pop ? o : (sl == 14 && dr.chance(0.5) ? f : r), pop ? v - 6 : (sl == 0 ? v : v - 20), sl == 0 ? 2 : 1);
                        }
                        break;
                    }
                    case BWalk: {
                        const std::vector<int> tones = {r, key(deg + 2, 36), key(deg + 4, 36), key(deg + 2, 48)};
                        int k0 = r;
                        for (int q = 0; q < 4; ++q) {
                            int k = q == 0 ? r : q == 3 ? rootKey(nextDeg) + (dr.chance(0.5) ? 1 : -1) : tones[size_t(dr.range(1, 3))];
                            while (k > 52) k -= 12;
                            while (k < 31) k += 12;
                            hit(q * 4, k, q == 0 ? v : v - 10, 4);
                            k0 = k;
                        }
                        (void) k0;
                        break;
                    }
                    case BPop: {
                        for (int i = 0; i < 16 && i < int(ks.size()); ++i)
                            if (ks[size_t(i)] != '.') hit(i, r, v, i == 0 ? 3 : 2);
                        if (sec.kind == KDrop) for (int i = 2; i < 16; i += 4) if (ks.size() > size_t(i) && ks[size_t(i)] == '.') hit(i, dr.chance(0.3) ? o : r, v - 18, 1);
                        break;
                    }
                    case BPedal:
                        if (b % std::max(1, g.chordBars) == 0) {
                            const int len = std::min(g.chordBars, sec.bars - b);
                            add(track, at, r - (r > 40 ? 12 : 0), vel(int(84 * fade)), uint32_t(len) * kBar - 8);
                        }
                        if (g.name == std::string("Cinematic") && (sec.kind == KBuild || sec.kind == KDrop))   // the ostinato
                            for (int i = 0; i < 16; i += 2) hit(i, i % 4 == 0 ? r + 12 : (i % 8 == 6 ? f + 12 : r + 12), v - 22, 1);
                        break;
                    case BOct:                                     // disco: the root and its octave in eighths
                        for (int i = 0; i < 16; i += 2) {
                            int k = i % 4 == 0 ? r : o;
                            if (i == 14 && nextDeg != deg && dr.chance(0.5)) k = rootKey(nextDeg) + 12;
                            hit(i, k, i % 4 == 0 ? v : v - 10, 1);
                        }
                        if (dens > 0.6) hit(15, o, v - 24, 1);
                        break;
                    case BBossa:                                   // root on one, fifth on the and of two, fifth, root
                        hit(0, r, v, 3); hit(6, f - 12 >= 28 ? f - 12 : f, v - 10, 2); hit(8, f - 12 >= 28 ? f - 12 : f, v - 6, 3); hit(14, r, v - 14, 2);
                        break;
                    case BTwo:                                     // country two-beat: root, fifth below
                        hit(0, r, v, 4); hit(8, f - 12 >= 28 ? f - 12 : f, v - 8, 4);
                        if (dens > 0.6 && dr.chance(0.4)) hit(14, rootKey(nextDeg) + (dr.chance(0.5) ? -1 : 1), v - 20, 2);
                        break;
                    case BLofi: {
                        std::vector<int> hits;
                        for (int i = 0; i < 16 && i < int(ks.size()); ++i) if (ks[size_t(i)] != '.') hits.push_back(i);
                        if (hits.empty()) hits = {0, 10};
                        for (size_t h = 0; h < hits.size(); ++h) {
                            const int len = (h + 1 < hits.size() ? hits[h + 1] : 16) - hits[h];
                            hit(hits[h], h == 0 ? r : (dr.chance(0.5) ? f : key(deg + 2, 36) + (key(deg + 2, 36) < r ? 12 : 0)), v - 6, len);
                        }
                        if (dr.chance(0.4)) hit(15, rootKey(nextDeg) - 1, v - 30, 1);
                        break;
                    }
                }
            }
        }
    }
    int rootKey(int deg) const {
        int k = key(deg, 36);
        while (k > 45) k -= 12;
        while (k < 33) k += 12;
        return k;
    }

    // ---- chords (keys) and pad
    std::vector<int> voicing(int deg, int lo, bool sev, int maxNotes) const {
        auto pcs = chordPcs(deg, sev);
        std::vector<int> v;
        for (int p : pcs) v.push_back(place(p, lo));
        std::sort(v.begin(), v.end());
        while (int(v.size()) > maxNotes) v.erase(v.begin() + 1);
        return v;
    }
    void chords(int track) {
        for (const auto& sec : secs) {
            if (sec.kind == KIntro && g.family == FamEdm) continue;
            if (sec.kind == KBreak && g.family != FamAmbient && g.chords != CPad) continue;
            const double vs = sec.kind == KVerse ? 0.85 : sec.kind == KOutro ? 0.75 : 1.0;
            for (int b = 0; b < sec.bars; ++b) {
                const int bar = sec.startBar + b, deg = chordAt(bar);
                const uint32_t at = uint32_t(bar) * kBar;
                const auto ch = voicing(deg, 57, g.sevenths, 4);
                auto stab = [&](int step, int lenSteps, int v, int strum = 0) {
                    for (size_t n = 0; n < ch.size(); ++n)
                        add(track, at + uint32_t(step) * kStep + uint32_t(strum) * uint32_t(n), ch[n], vel(int(v * vs)), uint32_t(lenSteps) * kStep - 6);
                };
                const bool chordStart = b % std::max(1, g.chordBars) == 0;
                switch (g.chords) {
                    case CPad:
                        if (chordStart) stab(0, 16 * std::min(g.chordBars, sec.bars - b), 78);
                        break;
                    case CStab:
                        for (int i = 2; i < 16; i += 4) if (i != 10 || dens > 0.35) stab(i, 1, 92);
                        if (dens > 0.6 && dr.chance(0.4)) stab(15, 1, 70);
                        break;
                    case CComp: {
                        const int slots[] = {0, 3, 6, 8, 10, 13, 14};
                        int n = 0;
                        for (int sl : slots) if (dr.chance(0.25 + dens * 0.35) && n < 4) { stab(sl, dr.range(1, 3), sl == 0 ? 88 : 76); ++n; }
                        if (n == 0) stab(dr.chance(0.5) ? 3 : 6, 2, 80);
                        break;
                    }
                    case CPulse:
                        for (int i = 0; i < 16; i += 2) stab(i, 2, i % 4 == 0 ? 90 : 66);
                        break;
                    case CRhodes:
                        stab(0, 6, 82, 5);
                        if (dens > 0.35) stab(10, 5, 64, 4);
                        break;
                    case CSkank:
                        stab(4, 1, 90); stab(12, 1, 90);
                        if (dens > 0.6) { stab(6, 1, 58); stab(14, 1, 58); }
                        break;
                    default: break;
                }
            }
        }
    }
    void pad(int track) {
        for (const auto& sec : secs) {
            if (sec.kind == KVerse && dens < 0.5) continue;
            const bool legato = g.family == FamAmbient;
            for (int b = 0; b < sec.bars; b += std::max(1, g.chordBars)) {
                const int bar = sec.startBar + b, deg = chordAt(bar);
                const int len = std::min(std::max(1, g.chordBars), sec.bars - b);
                const auto ch = voicing(deg, 64, g.sevenths && g.family != FamEdm, 3);
                for (int k : ch) add(track, uint32_t(bar) * kBar, k, vel(sec.kind == KDrop ? 74 : 64), uint32_t(len) * kBar + (legato ? 48 : 0) - 8);
            }
        }
    }

    // ---- melody: a one-bar motif (rhythm and contour) that follows the chords, phrased in fours
    struct MNote { int step, len, rel, vel; };
    std::vector<MNote> motif(Rng& r, int style) {
        std::vector<MNote> m;
        std::vector<int> slots;
        switch (style) {
            case LRiff: for (int i = 0; i < 16; ++i) if (r.chance(i % 4 == 0 ? 0.7 : 0.35 + dens * 0.3)) slots.push_back(i); break;
            case LHook: for (int i = 0; i < 16; i += (r.chance(0.3 + dens * 0.3) ? 1 : 2)) if (r.chance(i % 4 == 0 ? 0.8 : 0.5)) slots.push_back(i); break;
            case LLyric: for (int i = 0; i < 16; i += 2) if (r.chance(i % 8 == 0 ? 0.75 : 0.3 + dens * 0.2)) slots.push_back(i); break;
            default: slots.push_back(r.range(0, 1) * 4); if (r.chance(0.5 + dens * 0.3)) slots.push_back(r.range(2, 3) * 4); break;
        }
        if (slots.empty()) slots.push_back(0);
        int rel = r.pick(std::vector<int>{0, 2, 4, 7});
        for (size_t i = 0; i < slots.size(); ++i) {
            const int nextStep = i + 1 < slots.size() ? slots[i + 1] : 16;
            int len = style == LRiff ? 1 : std::max(1, nextStep - slots[i] - (r.chance(0.3) ? 1 : 0));
            if (style == LSparse) len = std::max(len, 6);
            m.push_back({slots[i], len, rel, slots[i] % 4 == 0 ? 100 : 84});
            const int jump = r.pick(std::vector<int>{-2, -1, -1, 1, 1, 2, 0, 3, -3});
            rel = std::clamp(rel + jump + (r.chance(weird * 0.15) ? (r.chance(0.5) ? 7 : -7) : 0), -4, 11);
        }
        return m;
    }
    // the motif over a bar's chord: strong beats on the chord's notes
    void playMotif(int track, const std::vector<MNote>& m, int bar, int lo, int hi, int velShift, bool cadence, bool riffKeep) {
        const int deg = chordAt(bar);
        const auto pcs = chordPcs(deg, g.sevenths);
        for (size_t i = 0; i < m.size(); ++i) {
            const auto& n = m[i];
            if (cadence && i + 1 < m.size() && n.step >= 8) continue;
            int d = (riffKeep ? 0 : deg) + n.rel;
            int k = key(d, 60);
            if (n.step % 8 == 0 && !riffKeep) {                // a strong beat: the nearest chord note
                int best = k, bestDist = 99;
                for (int p : pcs) for (int o = -1; o <= 1; ++o) { const int c = place(p, k - 6) + o * 12; if (std::abs(c - k) < bestDist) { bestDist = std::abs(c - k); best = c; } }
                k = best;
            }
            while (k > hi) k -= 12;
            while (k < lo) k += 12;
            int len = n.len;
            if (cadence && (i + 1 == m.size() || n.step >= 8)) len = 16 - n.step;
            add(track, uint32_t(bar) * kBar + uint32_t(n.step) * kStep, k, vel(n.vel + velShift), uint32_t(len) * kStep - 6);
            auto& e = last(track);
            if (dr.chance(weird * 0.12)) e.ratchet = uint8_t(dr.range(2, 3));
            if (dr.chance(weird * 0.1)) e.chance = uint8_t(dr.range(50, 85));
        }
    }
    void melody(int track, bool counter) {
        std::map<int, std::vector<MNote>> motifs;
        for (const auto& sec : secs) {
            int style = g.lead;
            bool play = false;
            if (!counter) {
                play = sec.kind == KDrop || (sec.kind == KVerse) || (sec.kind == KBreak && g.family != FamEdm) ||
                       (g.family == FamAmbient && sec.kind != KIntro);
                if (sec.kind == KVerse && style == LHook) style = LLyric;
                if (sec.kind == KBreak) style = LSparse;
            } else {
                play = sec.kind == KBreak || (sec.kind == KDrop && dens > 0.55) || (sec.kind == KVerse && dens > 0.7)
                       || (g.family == FamAmbient && sec.kind == KBuild);
                style = sec.kind == KBreak ? LLyric : LSparse;
            }
            if (!play) continue;
            const int key_ = int(sec.kind) * 10 + style;
            if (!motifs.count(key_)) { Rng r(mix(st.detailSeed, uint32_t(key_ + (counter ? 777 : 0)))); motifs[key_] = motif(r, style); }
            const auto& m = motifs[key_];
            Rng vr(mix(st.detailSeed, uint32_t(key_ * 31 + 5)));
            auto varied = m;                                  // the answering bar: the end moves
            for (size_t i = varied.size() / 2; i < varied.size(); ++i) varied[i].rel += vr.pick(std::vector<int>{-2, -1, 1, 2});
            const int lo = counter ? 55 : 64, hi = counter ? 74 : 86;
            for (int b = 0; b < sec.bars; ++b) {
                const int ph = b % 4;
                if (counter && ph % 2 == 0 && sec.kind == KDrop) continue;   // the counter line answers in the gaps
                playMotif(track, ph == 1 ? varied : m, sec.startBar + b, lo, hi, counter ? -14 : 0, ph == 3, style == LRiff && g.chordBars > 1);
            }
        }
    }

    // ---- arpeggio
    void arp(int track) {
        const uint32_t rate = uint32_t(g.arp ? g.arp : (dens > 0.6 ? 24 : 48));
        const int pattern = weird > 0.6 ? 2 : dr.range(0, 1);     // up, up-down, random
        for (const auto& sec : secs) {
            if (!(sec.kind == KBuild || sec.kind == KDrop || (sec.kind == KIntro && dens > 0.55) || (sec.kind == KBreak && g.family == FamEdm)
                  || (g.family == FamAmbient && sec.kind != KOutro))) continue;
            for (int b = 0; b < sec.bars; ++b) {
                const int bar = sec.startBar + b;
                auto notes = voicing(chordAt(bar), 60, g.sevenths, 4);
                const size_t n0 = notes.size();
                for (size_t i = 0; i < n0; ++i) notes.push_back(notes[i] + 12);
                int idx = 0, dir = 1;
                for (uint32_t t = 0; t + rate <= kBar; t += rate) {
                    int k;
                    if (pattern == 2) k = notes[size_t(dr.range(0, int(notes.size()) - 1))];
                    else {
                        k = notes[size_t(idx)];
                        idx += dir;
                        if (idx >= int(notes.size()) || idx < 0) {
                            if (pattern == 1) { dir = -dir; idx += 2 * dir; idx = std::clamp(idx, 0, int(notes.size()) - 1); } else idx = 0;
                        }
                    }
                    add(track, uint32_t(bar) * kBar + t, k, vel((t % kBeat == 0) ? 88 : 70), rate * 6 / 10);
                    if (dr.chance(weird * 0.15)) last(track).chance = 70;
                }
            }
        }
    }

    // ---- the FX buses, their sends and what moves them
    void fx() {
        auto& f = res.fx;
        auto setBus = [&](int b, int type, const char* preset, float ret, const char* why) {
            f[size_t(b)].slot[0] = {type, preset, -1};
            f[size_t(b)].ret = ret;
            f[size_t(b)].why = why;
        };
        auto send = [&](int b, std::initializer_list<std::pair<int, float>> s) { for (auto& [r, v] : s) f[size_t(b)].send[size_t(r)] = v; };
        auto insert = [&](int b, int type, const char* preset, int role, const char* why) {
            f[size_t(b)].slot[0] = {type, preset, 0.5f};
            f[size_t(b)].insert = true;
            f[size_t(b)].ret = 1.0f;
            f[size_t(b)].send[size_t(role)] = 1.0f;
            f[size_t(b)].why = why;
        };
        const std::string n = g.name;
        // FX 1: the reverb, FX 2: the delay, FX 3: a chorus, flanger or phaser as an insert on one part, FX 4: something special
        struct Plan { const char* space; const char* echo; float sR, eR; };
        static const std::map<std::string, Plan> plans = {
            {"House", {"Bright plate", "Dotted eighth", 0.6f, 0.5f}}, {"Techno", {"Dub chamber", "Ping-pong eighths", 0.55f, 0.5f}},
            {"Trance", {"Concert hall", "Dotted eighth", 0.65f, 0.5f}}, {"Synthwave", {"Big drums", "Tape echo", 0.6f, 0.5f}},
            {"Synth-pop", {"Bright plate", "Quarter notes", 0.55f, 0.45f}}, {"Drum & bass", {"Concert hall", "Dotted eighth", 0.6f, 0.45f}},
            {"Breakbeat / IDM", {"Rain on glass", "Shattered", 0.55f, 0.5f}}, {"Industrial", {"Big drums", "Worn cassette", 0.55f, 0.5f}},
            {"Lo-fi hip hop", {"Lo-fi space", "Worn cassette", 0.55f, 0.45f}}, {"Trap", {"Bright plate", "Ping-pong eighths", 0.5f, 0.45f}},
            {"Dub", {"Dub chamber", "Dub siren", 0.6f, 0.65f}}, {"Funk", {"Small room", "Slapback", 0.5f, 0.4f}},
            {"Jazz fusion", {"Concert hall", "Chorus echo", 0.55f, 0.4f}}, {"Ambient", {"Endless pad", "Ghost trails", 0.75f, 0.55f}},
            {"Cinematic", {"Cathedral", "Reverse swell", 0.65f, 0.4f}}};
        static const std::map<std::string, Plan> more = {
            {"Deep house", {"Bright plate", "Dotted eighth", 0.6f, 0.45f}}, {"Tech house", {"Small room", "Ping-pong eighths", 0.5f, 0.45f}},
            {"Acid house", {"Dub chamber", "Dotted eighth", 0.5f, 0.5f}}, {"Disco", {"Bright plate", "Quarter notes", 0.55f, 0.4f}},
            {"Nu-disco", {"Bright plate", "Dotted eighth", 0.55f, 0.45f}}, {"Progressive house", {"Concert hall", "Dotted eighth", 0.6f, 0.5f}},
            {"Psytrance", {"Dub chamber", "Ping-pong eighths", 0.5f, 0.5f}}, {"Minimal techno", {"Small room", "Ping-pong eighths", 0.45f, 0.5f}},
            {"Dub techno", {"Dub chamber", "Dub siren", 0.65f, 0.65f}}, {"Electro", {"Big drums", "Ping-pong eighths", 0.45f, 0.45f}},
            {"Future bass", {"Concert hall", "Dotted eighth", 0.6f, 0.45f}}, {"Dubstep", {"Big drums", "Dotted eighth", 0.5f, 0.45f}},
            {"UK garage", {"Bright plate", "Ping-pong eighths", 0.5f, 0.4f}}, {"Jungle", {"Concert hall", "Dub siren", 0.55f, 0.5f}},
            {"Boom bap", {"Small room", "Slapback", 0.45f, 0.35f}}, {"Neo-soul", {"Lo-fi space", "Tape echo", 0.5f, 0.4f}},
            {"Reggae", {"Dub chamber", "Dub siren", 0.55f, 0.55f}}, {"Reggaeton", {"Bright plate", "Ping-pong eighths", 0.45f, 0.4f}},
            {"Afrobeat", {"Small room", "Slapback", 0.5f, 0.4f}}, {"Afro house / Amapiano", {"Bright plate", "Dotted eighth", 0.55f, 0.45f}},
            {"Bossa nova", {"Small room", "Chorus echo", 0.5f, 0.35f}}, {"Rock", {"Big drums", "Slapback", 0.5f, 0.35f}},
            {"Punk", {"Small room", "Slapback", 0.4f, 0.3f}}, {"Metal", {"Big drums", "Quarter notes", 0.5f, 0.35f}},
            {"Blues", {"Small room", "Slapback", 0.5f, 0.35f}}, {"Gospel", {"Cathedral", "Quarter notes", 0.6f, 0.35f}},
            {"Country", {"Small room", "Slapback", 0.5f, 0.35f}}, {"Chillwave", {"Lo-fi space", "Tape echo", 0.65f, 0.55f}},
            {"Trip hop", {"Lo-fi space", "Worn cassette", 0.55f, 0.45f}}, {"Chiptune", {"Small room", "Quarter notes", 0.35f, 0.35f}},
            {"Italo disco", {"Big drums", "Tape echo", 0.55f, 0.45f}}, {"Berlin school", {"Concert hall", "Tape echo", 0.65f, 0.55f}},
            {"Minimalism", {"Concert hall", "Quarter notes", 0.55f, 0.3f}}, {"Motorik", {"Small room", "Tape echo", 0.45f, 0.4f}},
            {"Glitch", {"Rain on glass", "Shattered", 0.55f, 0.5f}}, {"Big room", {"Concert hall", "Dotted eighth", 0.6f, 0.45f}}};
        const Plan fallback = {"Bright plate", "Dotted eighth", 0.55f, 0.45f};
        const auto pit = plans.find(n), mit = more.find(n);
        const auto& p = pit != plans.end() ? pit->second : mit != more.end() ? mit->second : fallback;
        setBus(0, FxSpace, p.space, p.sR, "reverb");
        setBus(1, FxEcho, p.echo, p.eR, "echo");
        const bool amb = g.family == FamAmbient;
        send(0, {{GenDrums, amb ? 0.35f : 0.12f}, {GenBass, 0.0f}, {GenChords, 0.3f}, {GenPad, 0.5f}, {GenLead, 0.4f}, {GenArp, 0.35f},
                 {GenCounter, 0.45f}, {GenPerc, 0.25f}});
        send(1, {{GenLead, 0.35f}, {GenArp, 0.3f}, {GenCounter, 0.2f}, {GenPerc, 0.15f}});
        if (n == "Synthwave") send(0, {{GenDrums, 0.35f}});                 // the big gated eighties snare room
        if (n == "Dub") { send(1, {{GenChords, 0.45f}, {GenDrums, 0.25f}, {GenLead, 0.6f}}); f[1].slot[0].mix = -1; }
        if (n == "Trap" || n == "House" || n == "Techno") send(1, {{GenDrums, 0.05f}});
        // FX 3: a modulation effect as an insert on the part that suits it
        struct Mod { int type; const char* preset; int role; };
        static const std::map<std::string, Mod> mods = {
            {"House", {FxPhaser, "Classic swirl", GenChords}}, {"Techno", {FxFlanger, "Jet plane", GenArp}},
            {"Trance", {FxChorus, "Classic ensemble", GenPad}}, {"Synthwave", {FxChorus, "Classic ensemble", GenChords}},
            {"Synth-pop", {FxChorus, "Gentle thickening", GenPad}}, {"Drum & bass", {FxPhaser, "Deep twelve", GenPad}},
            {"Breakbeat / IDM", {FxFlanger, "Metallic", GenArp}}, {"Industrial", {FxFlanger, "Metallic", GenLead}},
            {"Lo-fi hip hop", {FxChorus, "Seasick", GenChords}}, {"Trap", {FxPhaser, "Stereo spin", GenPad}},
            {"Dub", {FxPhaser, "Bubbles", GenChords}}, {"Funk", {FxPhaser, "Classic swirl", GenChords}},
            {"Jazz fusion", {FxChorus, "Classic ensemble", GenChords}}, {"Ambient", {FxChorus, "String machine", GenPad}},
            {"Cinematic", {FxChorus, "Gentle thickening", GenCounter}}};
        static const std::map<std::string, Mod> moreMods = {
            {"Deep house", {FxChorus, "Gentle thickening", GenChords}}, {"Tech house", {FxPhaser, "Classic swirl", GenChords}},
            {"Acid house", {FxPhaser, "Stereo spin", GenBass}}, {"Disco", {FxPhaser, "Classic swirl", GenChords}},
            {"Nu-disco", {FxPhaser, "Classic swirl", GenChords}}, {"Progressive house", {FxChorus, "Classic ensemble", GenPad}},
            {"Psytrance", {FxFlanger, "Jet plane", GenLead}}, {"Minimal techno", {FxFlanger, "Metallic", GenChords}},
            {"Dub techno", {FxChorus, "Seasick", GenChords}}, {"Electro", {FxFlanger, "Jet plane", GenArp}},
            {"Future bass", {FxChorus, "Classic ensemble", GenChords}}, {"Dubstep", {FxPhaser, "Deep twelve", GenPad}},
            {"UK garage", {FxPhaser, "Classic swirl", GenChords}}, {"Jungle", {FxPhaser, "Deep twelve", GenPad}},
            {"Boom bap", {FxChorus, "Seasick", GenChords}}, {"Neo-soul", {FxChorus, "Classic ensemble", GenChords}},
            {"Reggae", {FxPhaser, "Bubbles", GenChords}}, {"Reggaeton", {FxChorus, "Gentle thickening", GenPad}},
            {"Afrobeat", {FxPhaser, "Classic swirl", GenChords}}, {"Afro house / Amapiano", {FxChorus, "Gentle thickening", GenChords}},
            {"Bossa nova", {FxChorus, "Gentle thickening", GenChords}}, {"Rock", {FxChorus, "Gentle thickening", GenChords}},
            {"Punk", {FxFlanger, "Jet plane", GenChords}}, {"Metal", {FxChorus, "Gentle thickening", GenPad}},
            {"Blues", {FxPhaser, "Classic swirl", GenChords}}, {"Gospel", {FxChorus, "Classic ensemble", GenChords}},
            {"Country", {FxChorus, "Gentle thickening", GenChords}}, {"Chillwave", {FxChorus, "Seasick", GenPad}},
            {"Trip hop", {FxPhaser, "Deep twelve", GenPad}}, {"Chiptune", {FxChorus, "Gentle thickening", GenArp}},
            {"Italo disco", {FxChorus, "Classic ensemble", GenChords}}, {"Berlin school", {FxPhaser, "Deep twelve", GenArp}},
            {"Minimalism", {FxChorus, "Gentle thickening", GenPad}}, {"Motorik", {FxPhaser, "Stereo spin", GenChords}},
            {"Glitch", {FxFlanger, "Metallic", GenArp}}, {"Big room", {FxChorus, "Classic ensemble", GenPad}}};
        const Mod modFallback = {FxChorus, "Gentle thickening", GenPad};
        const auto m1 = mods.find(n), m2 = moreMods.find(n);
        const auto& md = m1 != mods.end() ? m1->second : m2 != moreMods.end() ? m2->second : modFallback;
        if (on[size_t(md.role)]) insert(2, md.type, md.preset, md.role, "insert");
        // FX 4: echoes into a shimmering wash (ambient, cinematic, trance) or the dub echo into the chamber
        if (amb || n == "Trance") {
            setBus(3, FxSpace, n == "Cinematic" ? "Starfield" : "Heaven", 0.5f, "shimmer");
            send(3, {{GenLead, 0.45f}, {GenArp, 0.35f}, {GenCounter, 0.3f}});
        }
        if (n == "Dub" || amb || n == "Lo-fi hip hop") res.fx[1].ret = std::max(res.fx[1].ret, 0.5f);
        // the echo into the reverb, so its repeats sit in the room
        if (n == "Dub" || amb || n == "Synthwave" || n == "Lo-fi hip hop") { f[1].into = 0; f[1].intoAmt = 0.45f; }

        // ---- what moves what: the macros play the FX, and strange settings add FX LFOs and lanes
        auto route = [&](int src, int bus, int what, float amt, const char* why) { res.routes.push_back({src, bus, what, amt, why}); };
        route(0, 1, 91, 0.6f, "Macro 1 throws everything into the echo");
        route(1, 0, 0, 0.5f, "Macro 2 makes the reverb longer");
        if (f[2].insert) route(2, 2, 0, 0.6f, "Macro 3 speeds up the insert's sweep");
        route(4, 0, 90, -0.6f, "Pad X dries the reverb out (left) ");
        auto divIndex = [](const char* name) { for (int i = 0; i < kSyncDivisions; ++i) if (std::string(syncDivisionName(i)) == name) return i; return 5; };
        auto& mv = res.movers;
        mv.lfo[0].division = divIndex(amb ? "4 bars" : "1 bar");
        mv.lfo[0].shape = SyncLfo::Sine;
        mv.lfo[1].division = divIndex("2 bars");
        mv.lfo[1].shape = SyncLfo::Triangle;
        if (amb) route(6, 0, 1, 0.25f, "FX LFO 1 slowly breathes the reverb's size");
        if (n == "Dub" || weird > 0.45) {                       // FX lane A: rhythmic throws into the echo
            mv.lane[0].division = divIndex(n == "Dub" ? "1/8" : "1/16");
            mv.lane[0].length = 16;
            for (int i = 0; i < 16; ++i) mv.lane[0].step[size_t(i)] = (sr.chance(n == "Dub" ? 0.2 : 0.25) || i == 7) ? 100 : 0;
            route(8, 1, 91, n == "Dub" ? 0.7f : 0.5f, "FX lane A throws hits into the echo in rhythm");
        }
        if (weird > 0.7) {                                      // FX lane B gating the reverb's freeze: stutters
            mv.lane[1].division = divIndex("1/8");
            mv.lane[1].length = 8;
            for (int i = 0; i < 8; ++i) mv.lane[1].step[size_t(i)] = sr.chance(0.3) ? 100 : 0;
            route(9, 0, 12, 1.0f, "FX lane B freezes the reverb in stutters");
            if (f[2].insert) route(7, 2, 20, -0.4f, "FX LFO 2 swells the insert in and out");
        }
    }
};

} // namespace

const char* genRoleName(int r) {
    static const char* n[] = {"Drums", "Bass", "Chords", "Pad", "Lead", "Arpeggio", "Counter melody", "Percussion"};
    return n[std::clamp(r, 0, GenNumRoles - 1)];
}
const std::vector<std::string>& genGroups() {
    static const std::vector<std::string> g = {"Club and dance", "Bass music and breaks", "Synths and electronics", "Hip hop, soul and groove",
                                               "Bands", "Caribbean, African and Latin", "Ambient and film"};
    return g;
}
const std::vector<GenGenre>& genGenres() {
    static const std::vector<GenGenre> v = [] {
        static const std::map<std::string, int> group = {
            {"House", 0}, {"Deep house", 0}, {"Tech house", 0}, {"Acid house", 0}, {"Techno", 0}, {"Minimal techno", 0}, {"Dub techno", 0},
            {"Trance", 0}, {"Progressive house", 0}, {"Psytrance", 0}, {"Big room", 0}, {"Nu-disco", 0}, {"Afro house / Amapiano", 0},
            {"UK garage", 0}, {"Electro", 0}, {"Disco", 0}, {"Italo disco", 0},
            {"Drum & bass", 1}, {"Jungle", 1}, {"Breakbeat / IDM", 1}, {"Glitch", 1}, {"Dubstep", 1}, {"Future bass", 1}, {"Trap", 1},
            {"Synthwave", 2}, {"Synth-pop", 2}, {"Chiptune", 2}, {"Chillwave", 2}, {"Industrial", 2}, {"Berlin school", 2}, {"Motorik", 2},
            {"Lo-fi hip hop", 3}, {"Boom bap", 3}, {"Neo-soul", 3}, {"Trip hop", 3}, {"Funk", 3}, {"Gospel", 3},
            {"Rock", 4}, {"Punk", 4}, {"Metal", 4}, {"Blues", 4}, {"Country", 4}, {"Jazz fusion", 4},
            {"Dub", 5}, {"Reggae", 5}, {"Reggaeton", 5}, {"Afrobeat", 5}, {"Bossa nova", 5},
            {"Ambient", 6}, {"Cinematic", 6}, {"Minimalism", 6}};
        std::vector<GenGenre> o;
        for (const auto& s : specs()) {
            const auto it = group.find(s.name);
            o.push_back({s.name, s.desc, s.tLo, s.tHi, genGroups()[size_t(it != group.end() ? it->second : 2)]});
        }
        return o;
    }();
    return v;
}
const std::vector<std::string>& genScaleNames() {
    static const std::vector<std::string> n = {"Major", "Minor", "Dorian", "Phrygian", "Mixolydian", "Harmonic minor", "Lydian"};
    return n;
}
std::string genKeyName(int r) {
    static const char* n[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    return n[((r % 12) + 12) % 12];
}

int genEstimateKey(const std::array<double, 12>& w) {
    static const double maj[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    static const double mnr[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    double total = 0; int used = 0;
    for (double v : w) { total += v; used += v > 0; }
    if (total <= 0 || used < 3) return -1;
    auto corr = [&](const double* prof, int root) {
        double mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) { mx += w[size_t((i + root) % 12)]; my += prof[i]; }
        mx /= 12; my /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i) { const double a = w[size_t((i + root) % 12)] - mx, b = prof[i] - my; sxy += a * b; sxx += a * a; syy += b * b; }
        return sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : -1.0;
    };
    int best = -1; double bestR = -2;
    for (int r = 0; r < 12; ++r) {
        if (const double c = corr(maj, r); c > bestR) { bestR = c; best = r; }
        if (const double c = corr(mnr, r); c > bestR) { bestR = c; best = r + 12; }
    }
    return best;
}

int kitKeyFor(const Voice* v, int gm) {
    if (v == nullptr || !v->isDrumSet) return gm;
    struct Want { int key; std::vector<const char*> words; };
    static const Want wants[] = {{36, {"bd", "kick"}}, {38, {"sd", "snare"}}, {39, {"clap"}},
                                 {42, {"hh closed", "hh cl", "closed", "hh light", "hh mid", "hh pedal", "hihat", "hh"}},
                                 {46, {"hh open", "open"}}, {44, {"hh pedal", "pedal", "hh closed", "hh"}},
                                 {49, {"crash", "cymbal"}}, {51, {"ride", "crash", "cymbal"}}, {37, {"rim", "sd 1 rim", "clap"}},
                                 {48, {"tom 1", "tom1", "hi tom", "tom"}}, {45, {"tom 2", "tom2", "low tom", "tom"}},
                                 {54, {"tamb", "shaker"}}, {56, {"cowbell", "bell", "analg perc", "perc"}},
                                 {70, {"shaker", "tamb", "maraca"}}};
    for (const auto& w : wants) {
        if (w.key != gm) continue;
        for (auto* word : w.words)
            for (int k = 0; k < int(v->drumKeys.size()); ++k) {
                const auto& dk = v->drumKeys[size_t(k)];
                std::string name = dk.source == 1 ? WaveBank::cardName(dk.wave) : WaveBank::presetName(dk.wave);
                for (auto& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
                if (name.find(word) != std::string::npos && name.find("roll") == std::string::npos) return 36 + k;
            }
        return -1;
    }
    return -1;
}

GenSettings keepOnlyWhatsThere(const GenSettings& in, const Sequence& current, std::array<bool, GenNumRoles>* madeNew) {
    static const int track[GenNumRoles] = {-1, 1, 2, 3, 0, 4, 5, 10};
    static const int part[GenNumRoles] = {9, 1, 2, 3, 0, 4, 5, 10};
    auto notes = [](const std::vector<TrackEvent>& ev) {
        for (const auto& e : ev) if (e.kind == TrackEvent::Note) return true;
        return false;
    };
    GenSettings s = in;
    if (madeNew) madeNew->fill(false);
    for (int r = 0; r < GenNumRoles; ++r) {
        if (!s.keep[size_t(r)]) continue;
        bool there = false;
        if (r == GenDrums) for (const auto& pt : current.patterns) there = there || (!pt.empty() && notes(pt.events));
        if (track[r] >= 0 && track[r] < int(current.tracks.size())) there = there || notes(current.tracks[size_t(track[r])]);
        for (const auto& b : current.blocks)
            if (b.clip >= 0 && b.clip < int(current.clips.size()) && current.clips[size_t(b.clip)].part == part[r])
                there = there || notes(current.clips[size_t(b.clip)].pattern.events);
        if (!there) { s.keep[size_t(r)] = false; s.make[size_t(r)] = true; if (madeNew) (*madeNew)[size_t(r)] = true; }
    }
    return s;
}

GenResult generateSong(const GenSettings& asked, const Sequence& current, const std::function<int(int)>& kitKey) {
    const GenSettings s = keepOnlyWhatsThere(asked, current);
    GenResult res;
    const auto& all = specs();
    const Spec& g = all[size_t(std::clamp(s.genre, 0, int(all.size()) - 1))];
    std::function<int(int)> kit = kitKey ? kitKey : [](int k) { return k; };
    Gen gen(g, s, res, kit);
    gen.dens = std::clamp(s.density, 0, 100) / 100.0;
    gen.weird = std::clamp(s.weirdness, 0, 100) / 100.0;

    // the shape: tempo, key, mode, chords, sections, which parts play
    auto& sr = gen.sr;
    res.tempo = s.tempo > 0 ? std::clamp(s.tempo, 30, 250) : sr.range(g.tLo, g.tHi);
    res.root = s.key >= 0 ? s.key % 12 : sr.range(0, 11);
    const int modeIdx = sr.pick(g.modes);
    if (gen.weird > 0.75 && sr.chance(0.35)) res.scale = sr.pick(std::vector<int>{Phrygian, Lydian, HarmMinor}); else res.scale = modeIdx;
    gen.root = res.root;
    gen.progA = sr.pick(g.progA);
    gen.progB = g.progB.empty() ? gen.progA : sr.pick(g.progB);
    // no diminished chords where the genre's chords don't want them: a mode that suits the progression
    auto hasDim = [&](int m) {
        for (const auto* p : {&gen.progA, &gen.progB})
            for (int d : *p) if ((kModes[m][(d + 4) % 7] - kModes[m][d % 7] + 12) % 12 == 6) return true;
        return false;
    };
    if (g.name != std::string("Jazz fusion") && hasDim(res.scale)) {
        std::vector<int> cands = g.modes;
        for (int m : {Minor, Major, Phrygian, Dorian, Mixolydian, Lydian}) cands.push_back(m);
        for (int m : cands) if (!hasDim(m)) { res.scale = m; break; }
    }
    gen.mode = kModes[res.scale];
    res.minorKey = res.scale == Minor || res.scale == Dorian || res.scale == Phrygian || res.scale == HarmMinor;
    gen.swingTicks = int(std::lround(g.swing * 24 * (0.6 + 0.8 * sr.unit())));
    if (g.family == FamAmbient && g.name == std::string("Ambient")) gen.progB = gen.progA;
    gen.secs = sectionsFor(g.family, std::clamp(s.length, 0, 2), nullptr);
    for (int r = 0; r < GenNumRoles; ++r) gen.on[size_t(r)] = (g.roles >> r) & 1u;
    if (gen.dens < 0.35) { gen.on[GenCounter] = false; if (g.arp == 0) gen.on[GenArp] = false; gen.on[GenPerc] = false; }
    if (gen.dens < 0.55 && g.arp == 0) gen.on[GenArp] = false;
    if (gen.dens < 0.5) gen.on[GenCounter] = gen.on[GenCounter] && g.family == FamAmbient;

    // the song
    auto& q = res.seq;
    q = Sequence();
    q.name = g.name + std::string(" ") + std::to_string(s.seed % 10000);
    q.tempo = res.tempo;
    q.beatsPerBar = 4; q.beatUnit = 4;
    int bars = 0;
    for (auto& sec : gen.secs) bars += sec.bars;
    q.barsMin = bars;
    // roles to tracks and parts: lead 1, bass 2, chords 3, pad 4, arpeggio 5, counter 6, drums 10, percussion 11
    // (percussion has its own row and part, 11, played by the same drum set, so its blocks don't sit on the drums')
    const int track[GenNumRoles] = {-1, 1, 2, 3, 0, 4, 5, 10};
    const int part[GenNumRoles] = {9, 1, 2, 3, 0, 4, 5, 10};
    for (int r = 0; r < GenNumRoles; ++r) res.part[size_t(r)] = part[r];
    for (int t = 0; t < 15; ++t) q.channel[size_t(t)] = t;

    // parts Clockwork plays instead of notes (switched on section by section further down)
    if (!s.keep[GenArp] && (g.clock & CkTuringArp)) { res.clockPlays[GenArp] = true; gen.on[GenArp] = true; }
    if (!s.keep[GenBass] && (g.clock & CkTuringBass)) { res.clockPlays[GenBass] = true; gen.on[GenBass] = true; }
    if (!s.keep[GenPerc] && g.hasDrums && (g.clock & (CkEuclidPerc | CkGrids))) { res.clockPlays[GenPerc] = true; gen.on[GenPerc] = true; }
    if (!s.keep[GenCounter] && (g.clock & CkPhasing)) { res.clockPlays[GenCounter] = true; gen.on[GenCounter] = true; }
    for (int r = 0; r < GenNumRoles; ++r)                  // the parts asked for: left out unless made or kept
        if (!s.make[size_t(r)] && !s.keep[size_t(r)]) { gen.on[size_t(r)] = false; res.clockPlays[size_t(r)] = false; }
    for (int r = 0; r < GenNumRoles; ++r) {
        res.used[size_t(r)] = gen.on[size_t(r)] && (r != GenDrums || g.hasDrums);
        if (s.keep[size_t(r)]) {                           // kept from the song that's there
            if (r == GenDrums) { q.patterns = current.patterns; q.chain = current.chain; q.channel[15] = current.channel[15]; }
            else q.tracks[size_t(track[r])] = current.tracks[size_t(track[r])];
            res.used[size_t(r)] = true;
            continue;
        }
        if (!res.used[size_t(r)] || res.clockPlays[size_t(r)]) continue;
        switch (r) {
            case GenDrums:
                gen.drums();
                chainToBlocks(q);                          // the drums as blocks too: one model for the whole song
                for (auto& pt : q.patterns) pt = {};
                break;
            case GenBass: gen.bass(track[r]); break;
            case GenChords: gen.chords(track[r]); break;
            case GenPad: gen.pad(track[r]); break;
            case GenLead: if (g.lead != LNone) gen.melody(track[r], false); else res.used[size_t(r)] = false; break;
            case GenArp: gen.arp(track[r]); break;
            case GenCounter: gen.melody(track[r], true); break;
            case GenPerc: gen.perc(track[r]); break;
        }
    }
    if (!res.used[GenDrums] && !s.keep[GenDrums]) { q.channel[15] = 9; }
    for (int r = 1; r < GenNumRoles; ++r)                 // a part that ended up with nothing to play isn't used
        if (res.used[size_t(r)] && !s.keep[size_t(r)] && !res.clockPlays[size_t(r)] && q.tracks[size_t(track[r])].empty()) res.used[size_t(r)] = false;
    for (auto& t : q.tracks)
        std::stable_sort(t.begin(), t.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    // nothing past the end
    const uint32_t end = uint32_t(bars) * kBar;
    for (auto& t : q.tracks)
        for (auto& e : t) if (e.kind == TrackEvent::Note && e.tick + e.gate > end) e.gate = end > e.tick + 8 ? end - e.tick - 4 : 4;

    // ---- playing it: tone, movement and expression. All in the notes (Evenkeel's parameter locks: a note's own offset
    // to its voice's filter cutoff, resonance, level and FM feedback), bends and the mod wheel, so the disk's voices
    // stay as they are; the mod matrix routes for each role's voice come further down.
    {
        const double mov = std::clamp(s.movement, 0, 100) / 100.0, expr = std::clamp(s.expression, 0, 100) / 100.0;
        const double tone = std::clamp(s.tone, -50, 50) / 50.0;
        const std::string nm = g.name;
        const bool played = g.feel > 0.01f || g.family == FamBlues, edm = g.family == FamEdm;
        Rng pr(mix(s.detailSeed, 0xE5u));
        auto sectionAt = [&](uint32_t tick) -> const Section* {
            for (const auto& sec : gen.secs) if (tick >= uint32_t(sec.startBar) * kBar && tick < uint32_t(sec.startBar + sec.bars) * kBar) return &sec;
            return nullptr;
        };
        auto bendEvent = [](uint32_t tick, double semis) {
            TrackEvent e; e.tick = tick; e.kind = TrackEvent::Bend;
            const int v = std::clamp(int(std::lround(8192 + semis / GenResult::kGenBendRange * 8192)), 0, 16383);
            e.a = uint8_t(v & 127); e.b = uint8_t(v >> 7);
            return e;
        };
        auto wheelEvent = [](uint32_t tick, int v) { TrackEvent e; e.tick = tick; e.kind = TrackEvent::Control; e.a = 1; e.b = uint8_t(std::clamp(v, 0, 127)); return e; };
        int scoops = 0, falls = 0, slides = 0, vibratos = 0, accented = 0, locked = 0;
        bool crescendo = false;
        for (int r : {GenBass, GenChords, GenPad, GenLead, GenArp, GenCounter}) {
            if (!res.used[size_t(r)] || s.keep[size_t(r)] || res.clockPlays[size_t(r)]) continue;
            auto& t = q.tracks[size_t(track[r])];
            // how much the section shape moves this role's filter
            const double shapeAmt = r == GenPad || r == GenChords || r == GenArp ? 1.0 : r == GenBass || r == GenCounter ? 0.6 : 0.4;
            const bool accents = (r == GenBass || r == GenArp) && (edm || nm == "Disco" || nm == "Funk") && expr > 0.05;
            std::array<bool, 16> accentAt{};
            for (int i = 0; i < 16; ++i) accentAt[size_t(i)] = pr.chance(i % 4 == 0 ? 0.2 : i % 2 ? 0.3 : 0.4);
            std::vector<size_t> notes;
            for (size_t i = 0; i < t.size(); ++i) if (t[i].kind == TrackEvent::Note) notes.push_back(i);
            std::vector<TrackEvent> extra;
            for (size_t ni = 0; ni < notes.size(); ++ni) {
                TrackEvent& e = t[notes[ni]];
                const Section* sec = sectionAt(e.tick);
                const double pos = sec ? double(e.tick - uint32_t(sec->startBar) * kBar) / double(uint32_t(sec->bars) * kBar) : 0.0;
                double cut = tone * 0.35, lvl = 0, res2 = 0, fb = tone * 0.3, vel = e.b;
                if (sec && mov > 0.01) {
                    double c = 0;
                    switch (sec->kind) {
                        case KIntro: c = -0.3 * (1 - pos); break;
                        case KVerse: c = -0.12; break;
                        case KBuild: c = -0.3 + 0.42 * pos; break;
                        case KDrop: c = 0.06; break;
                        case KBreak: c = -0.22; break;
                        case KOutro: c = -0.32 * pos; break;
                    }
                    cut += c * mov * shapeAmt;
                }
                if (sec && sec->kind == KBuild && expr > 0.01) {          // a crescendo through each build
                    vel *= 1 - 0.3 * expr * (1 - pos);
                    lvl -= 0.35 * expr * (1 - pos);
                    crescendo = true;
                }
                if (accents) {
                    const int step = int((e.tick % kBar) / kStep);
                    if ((e.tick % kStep) == 0 && accentAt[size_t(step % 16)]) { vel += 18 * expr; cut += 0.18 * expr; res2 += 0.3 * expr; ++accented; }
                    else vel -= 8 * expr;
                }
                if (played && (r == GenLead || r == GenCounter) && expr > 0.01)   // phrased: a gentle swell over each two bars
                    vel *= 1 + 0.1 * expr * std::sin(M_PI * double(e.tick % (2 * kBar)) / double(2 * kBar)) - 0.05 * expr;
                e.b = uint8_t(std::clamp(int(std::lround(vel)), 1, 127));
                NoteLocks L{};
                int k = 0;
                auto lock = [&](int dest, double a) { const int v = std::clamp(int(std::lround(a * 100)), -100, 100); if (v != 0 && k < kNoteLocks) L[size_t(k++)] = {uint8_t(dest), int8_t(v)}; };
                lock(ModSlot::Cutoff, cut); lock(ModSlot::ElementLevel, lvl); lock(ModSlot::Resonance, res2); lock(ModSlot::Feedback, fb);
                if (k > 0) { e.locks = L; ++locked; }
                // bends and the wheel: the line's own notes only (lead, counter and bass play one note at a time)
                if (expr < 0.05 || !(r == GenLead || r == GenCounter || r == GenBass)) continue;
                const TrackEvent* prev = ni > 0 ? &t[notes[ni - 1]] : nullptr;
                const TrackEvent* next = ni + 1 < notes.size() ? &t[notes[ni + 1]] : nullptr;
                const bool alone = (!prev || prev->tick + prev->gate <= e.tick) && (!next || next->tick >= e.tick + e.gate - 2);
                if (!alone) continue;
                const uint32_t gapBefore = prev ? e.tick - std::min(e.tick, prev->tick + prev->gate) : kBar;
                const uint32_t gapAfter = next ? next->tick - std::min(next->tick, e.tick + e.gate) : kBar;
                bool bent = false;
                if (r != GenBass && played && e.gate >= kBeat / 2 && gapBefore >= kStep && pr.chance(0.35 * expr)) {   // a scoop up into the note
                    const double d = pr.chance(0.6) ? -1.0 : -0.5;
                    for (int i = 0; i <= 4; ++i) extra.push_back(bendEvent(e.tick + uint32_t(3 * i), d * (1 - i / 4.0) * (1 - i / 4.0)));
                    ++scoops; bent = true;
                }
                if (r != GenBass && played && !bent && e.gate >= kBeat / 2 && gapAfter >= kBar / 2 && pr.chance(0.4 * expr)) {   // a fall off the end of a phrase
                    const uint32_t from = e.tick + e.gate * 6 / 10, len = e.gate - e.gate * 6 / 10;
                    const double d = pr.chance(0.5) ? -2.0 : -3.0;
                    for (int i = 0; i <= 5; ++i) extra.push_back(bendEvent(from + len * uint32_t(i) / 6, d * (i / 5.0) * (i / 5.0)));
                    extra.push_back(bendEvent(std::min(e.tick + e.gate, end - 1), 0));
                    ++falls; bent = true;
                }
                if (!bent && !played && next && next->tick <= e.tick + e.gate + 6 && e.gate >= kStep) {             // a slide into the next note
                    const int iv = int(next->a) - int(e.a);
                    if (iv != 0 && std::abs(iv) <= 2 && pr.chance(0.35 * expr)) {
                        const uint32_t len = std::min<uint32_t>(18, e.gate / 3), from = e.tick + e.gate - len;
                        for (int i = 1; i <= 4; ++i) extra.push_back(bendEvent(from + len * uint32_t(i) / 4 - 1, iv * i / 4.0));
                        extra.push_back(bendEvent(next->tick, 0));
                        ++slides; bent = true;
                    }
                }
                if (r != GenBass && e.gate >= kBeat && pr.chance(0.3 + 0.5 * expr)) {                          // vibrato coming in
                    const int depth = int(std::lround(std::min(100.0, 30 + 60 * expr)));
                    extra.push_back(wheelEvent(e.tick, 0));
                    for (int i = 1; i <= 5; ++i) extra.push_back(wheelEvent(e.tick + e.gate * uint32_t(35 + 8 * i) / 100, depth * i / 5));
                    extra.push_back(wheelEvent(std::min(e.tick + e.gate, end - 1), 0));
                    ++vibratos;
                }
            }
            t.insert(t.end(), extra.begin(), extra.end());
            // (a bend or the wheel set back at a note's start comes before the note)
            std::stable_sort(t.begin(), t.end(), [](const TrackEvent& a, const TrackEvent& b) {
                return a.tick != b.tick ? a.tick < b.tick : (a.kind != TrackEvent::Note) > (b.kind != TrackEvent::Note); });
        }
        if (tone != 0) res.features.push_back(std::string("Tone: ") + (tone > 0 ? "brighter" : "darker") + ", the filters " + (tone > 0 ? "opened" : "closed")
                                              + " by " + std::to_string(int(std::lround(std::abs(tone) * 0.35 * 64))) + " steps on every note (and the FM feedback "
                                              + (tone > 0 ? "up" : "down") + ")");
        if (mov > 0.05) res.features.push_back("Movement: the filters follow the song, darker in the intro and breaks and opening through each build");
        {
            std::vector<std::string> w;
            if (accented) w.push_back("accents on " + std::to_string(accented) + " notes (louder, brighter, a little resonance)");
            if (crescendo) w.push_back("a crescendo through each build");
            if (scoops) w.push_back(std::to_string(scoops) + " scoops up into notes");
            if (falls) w.push_back(std::to_string(falls) + " falls off the ends of phrases");
            if (slides) w.push_back(std::to_string(slides) + " slides into the next note");
            if (vibratos) w.push_back("vibrato coming in on " + std::to_string(vibratos) + " long notes (the mod wheel)");
            if (!w.empty()) {
                std::string l = "Expression: ";
                for (size_t i = 0; i < w.size(); ++i) l += (i ? (i + 1 == w.size() ? " and " : ", ") : "") + w[i];
                res.features.push_back(l);
            }
        }
        (void) locked;

        // each role's mod matrix (for the voice the player picks: only one with an empty matrix gets it)
        Rng mr(mix(s.seed, 0x3A7u));
        auto route = [](ModMatrix& m, int src, int dst, int amt, int curve = ModSlot::Linear) {
            for (auto& sl : m.slot) if (!sl.active()) { sl.source = src; sl.dest = dst; sl.amount = std::clamp(amt, -100, 100); sl.curve = curve; return; }
        };
        auto usedHere = [&](int r) { return res.used[size_t(r)] && !s.keep[size_t(r)]; };
        const bool wobble = nm == "Dubstep" || nm == "Drum & bass";
        const bool acid = nm.find("Acid") != std::string::npos || nm == "Techno";
        if (mov > 0.1 && usedHere(GenPad)) {
            ModMatrix m;
            m.lfo[0].division = g.family == FamAmbient ? 0 : edm ? 1 : 2; m.lfo[0].shape = SyncLfo::Sine;
            m.lfo[1].division = 0; m.lfo[1].shape = SyncLfo::Triangle;
            route(m, ModSlot::Lfo3, ModSlot::Cutoff, int(std::lround(15 + 35 * mov)), ModSlot::SCurve);
            route(m, ModSlot::Lfo4, ModSlot::Pan, int(std::lround(35 * mov)));
            res.matrix[GenPad] = m;
            res.matrixWhy[GenPad] = std::string("the filter breathes over ") + syncDivisionName(m.lfo[0].division) + " (Tempo LFO 1) and it drifts across the stereo field";
        }
        if (mov > 0.3 && usedHere(GenChords) && nm.find("Trance") != std::string::npos) {
            ModMatrix m;
            m.lane[0].length = 16; m.lane[0].division = 11;
            for (int i = 0; i < 16; ++i) m.lane[0].step[size_t(i)] = (i % 4 == 0 || mr.chance(0.55)) ? 0 : -100;
            route(m, ModSlot::LaneA, ModSlot::ElementLevel, int(std::lround(35 + 40 * mov)));
            res.matrix[GenChords] = m; res.matrixWhy[GenChords] = "a trance gate (step lane A, in sixteenths)";
        } else if (mov > 0.3 && usedHere(GenChords) && edm) {
            ModMatrix m; route(m, ModSlot::Velocity, ModSlot::Cutoff, int(std::lround(30 * mov)));
            res.matrix[GenChords] = m; res.matrixWhy[GenChords] = "harder chords are brighter (velocity on the filter)";
        }
        if (mov > 0.1 && usedHere(GenBass)) {
            ModMatrix m;
            if (wobble) {
                m.lfo[0].division = mr.pick(std::vector<int>{5, 8, 9}); m.lfo[0].shape = SyncLfo::Sine;
                route(m, ModSlot::Lfo3, ModSlot::Cutoff, int(std::lround(40 + 45 * mov)));
                route(m, ModSlot::Lfo3, ModSlot::Resonance, int(std::lround(20 * mov)));
                res.matrixWhy[GenBass] = std::string("a wobble (Tempo LFO 1 at ") + syncDivisionName(m.lfo[0].division) + " on the filter)";
            } else if (acid) {
                route(m, ModSlot::Velocity, ModSlot::Cutoff, int(std::lround(25 + 45 * mov)), ModSlot::Exponential);
                route(m, ModSlot::Velocity, ModSlot::Resonance, int(std::lround(25 * mov)));
                res.matrixWhy[GenBass] = "the accents open the filter and make it squelch (velocity on cutoff and resonance)";
            } else if (mov > 0.2) {
                route(m, ModSlot::Velocity, ModSlot::Cutoff, int(std::lround(25 * mov)));
                res.matrixWhy[GenBass] = "harder notes are brighter (velocity on the filter)";
            }
            res.matrix[GenBass] = m;
        }
        if (mov > 0.25 && usedHere(GenArp) && edm) {
            ModMatrix m;
            m.lane[1].length = mr.chance(0.5) ? 8 : 16; m.lane[1].division = 11; m.lane[1].glide = mr.chance(0.3);
            for (int i = 0; i < 16; ++i) m.lane[1].step[size_t(i)] = mr.range(-60, 80);
            route(m, ModSlot::LaneB, ModSlot::Cutoff, int(std::lround(25 + 35 * mov)));
            res.matrix[GenArp] = m; res.matrixWhy[GenArp] = "a stepped filter pattern (step lane B, " + std::to_string(m.lane[1].length) + " sixteenths)";
        }
        for (int r : {GenLead, GenCounter})
            if (expr > 0.05 && usedHere(r) && !res.clockPlays[size_t(r)]) {
                ModMatrix m; route(m, ModSlot::ModWheel1, ModSlot::VibratoDepth, int(std::lround(40 + 40 * expr)));
                if (mov > 0.4 && edm) route(m, ModSlot::Random, ModSlot::Pan, int(std::lround(20 * mov)));
                res.matrix[size_t(r)] = m; res.matrixWhy[size_t(r)] = std::string("the mod wheel brings in vibrato (it's played in the notes)") + (mov > 0.4 && edm ? ", each note a little off centre" : "");
            }
    }

    // each part laid out as blocks: per section, the shortest stretch that repeats (1, 2, 4 or 8 bars) becomes a clip,
    // and clips that come out the same (a chorus that returns) are shared, so editing one edits them all
    auto same = [](const TrackEvent& a, const TrackEvent& b) {
        return a.tick == b.tick && a.kind == b.kind && a.a == b.a && a.gate == b.gate && a.chance == b.chance
               && a.ratchet == b.ratchet && a.cond == b.cond && a.condA == b.condA && a.condB == b.condB
               && (a.kind == TrackEvent::Note || a.b == b.b) && a.locks == b.locks;   // (a bend's or controller's value, a note's locks)
    };
    auto window = [&](const std::vector<TrackEvent>& ev, uint32_t from, uint32_t to) {
        std::vector<TrackEvent> w;
        for (const auto& e : ev) if (e.tick >= from && e.tick < to) { TrackEvent x = e; x.tick -= from; w.push_back(x); }
        return w;
    };
    auto equal = [&](const std::vector<TrackEvent>& a, const std::vector<TrackEvent>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (!same(a[i], b[i])) return false;
        return true;
    };
    for (int r = 1; r < GenNumRoles; ++r) {
        if (!res.used[size_t(r)] || s.keep[size_t(r)]) continue;
        auto ev = std::move(q.tracks[size_t(track[r])]);
        q.tracks[size_t(track[r])].clear();
        std::map<std::string, int> bySection;              // a section that comes back plays the same clip
        for (const auto& sec : gen.secs) {
            if (auto it = bySection.find(sec.name); it != bySection.end() && sec.bars % q.clips[size_t(it->second)].pattern.bars == 0) {
                q.blocks.push_back({it->second, sec.startBar + 1, sec.bars});
                continue;
            }
            const uint32_t s0 = uint32_t(sec.startBar) * kBar;
            const auto all = window(ev, s0, s0 + uint32_t(sec.bars) * kBar);
            if (all.empty()) continue;
            int period = sec.bars;
            for (int p : {1, 2, 4, 8}) {
                if (p >= sec.bars || sec.bars % p) continue;
                const auto first = window(all, 0, uint32_t(p) * kBar);
                bool repeats = true;
                for (int k = 1; k < sec.bars / p && repeats; ++k) repeats = equal(first, window(all, uint32_t(k * p) * kBar, uint32_t((k + 1) * p) * kBar));
                if (repeats) { period = p; break; }
            }
            Pattern pat;
            pat.bars = std::min(period, 32); pat.beatsPerBar = 4; pat.beatUnit = 4;
            pat.events = window(all, 0, uint32_t(pat.bars) * kBar);
            pat.name = (sec.name + " " + genRoleName(r)).substr(0, 24);
            int clip = -1;
            for (int c = 0; c < int(q.clips.size()) && clip < 0; ++c)
                if (q.clips[size_t(c)].part == part[r] && q.clips[size_t(c)].pattern.bars == pat.bars && equal(q.clips[size_t(c)].pattern.events, pat.events)) clip = c;
            if (clip < 0) { q.clips.push_back({pat, part[r]}); clip = int(q.clips.size()) - 1; }
            q.blocks.push_back({clip, sec.startBar + 1, sec.bars});
            bySection[sec.name] = clip;
        }
    }
    for (int r = 0; r < GenNumRoles; ++r) {                 // kept parts keep their blocks too
        if (!s.keep[size_t(r)]) continue;
        for (const auto& b : current.blocks) {
            if (b.clip < 0 || b.clip >= int(current.clips.size()) || current.clips[size_t(b.clip)].part != part[r]) continue;
            int clip = -1;
            for (int c = 0; c < int(q.clips.size()) && clip < 0; ++c)
                if (q.clips[size_t(c)].part == part[r] && q.clips[size_t(c)].pattern.name == current.clips[size_t(b.clip)].pattern.name
                    && equal(q.clips[size_t(c)].pattern.events, current.clips[size_t(b.clip)].pattern.events)) clip = c;
            if (clip < 0) { q.clips.push_back(current.clips[size_t(b.clip)]); clip = int(q.clips.size()) - 1; }
            q.blocks.push_back({clip, b.startBar, b.bars});
        }
    }
    for (const auto& sec : gen.secs) q.sections.push_back({sec.name, sec.startBar + 1, sec.bars});

    // ---- humanize: genres played by people get their clips loosened (each part its own way, the same every time)
    if (g.feel > 0.01f) {
        const float f = g.feel;
        const std::string nm = g.name;
        const bool behind = nm == "Lo-fi hip hop" || nm == "Neo-soul" || nm == "Boom bap" || nm == "Dub" || nm == "Reggae" || nm == "Gospel"
                            || nm == "Trip hop" || nm == "Blues" || nm == "Jazz fusion";
        const bool ahead = nm == "Punk" || nm == "Metal";
        auto human = [&](int role) {
            Humanize h;
            const float t = role == GenDrums || role == GenPerc ? 35 : role == GenBass ? 45 : role == GenChords || role == GenPad ? 60 : 65;
            const float v = role == GenDrums || role == GenPerc ? 45 : role == GenBass ? 35 : 42;
            const float l = role == GenDrums || role == GenPerc ? 0 : role == GenBass ? 30 : 38;
            h.timing = uint8_t(std::lround(std::min(100.0f, t * f * 1.4f)));
            h.velocity = uint8_t(std::lround(std::min(100.0f, v * f * 1.4f)));
            h.length = uint8_t(std::lround(std::min(100.0f, l * f * 1.4f)));
            h.feel = int8_t(behind ? std::lround(6 + 14 * f) : ahead ? -std::lround(4 + 6 * f) : 0);
            h.seed = uint16_t(1 + mix(s.detailSeed, uint32_t(role * 97)) % 998);
            return h;
        };
        int loosened = 0;
        for (auto& c : q.clips)
            for (int r = 0; r < GenNumRoles; ++r)
                if (part[r] == c.part && res.used[size_t(r)] && !s.keep[size_t(r)]) { c.pattern.humanize = human(r); ++loosened; break; }
        if (loosened > 0) {
            const auto h = human(GenChords);
            res.features.push_back("Humanize on " + std::to_string(loosened) + " clips: played a little loose (chords' timing " + std::to_string(h.timing)
                                   + "%)" + (behind ? ", laid back behind the beat" : ahead ? ", pushing ahead of the beat" : ""));
        }
    }

    // ---- Clockwork: sequencers that play a part, switched on in the sections they suit by automation lanes
    {
        const uint32_t songEnd = uint32_t(bars) * kBar;
        auto set = [&](const std::string& id, float v) { res.clock.push_back({id, v}); };
        auto switchOn = [&](const std::string& id, const std::function<bool(const Section&)>& active) {
            bool any = false, all = true;
            for (const auto& sec : gen.secs) { const bool a = active(sec); any = any || a; all = all && a; }
            if (!any) return false;
            set(id, 1);
            if (!all) {
                AutoLane l; l.target = id;
                float prev = -1;
                for (const auto& sec : gen.secs) {
                    const float v = active(sec) ? 1.0f : 0.0f;
                    const uint32_t t = uint32_t(sec.startBar) * kBar;
                    if (prev < 0) l.points.push_back({0, v});
                    else if (v != prev) { l.points.push_back({t - 1, prev}); l.points.push_back({t, v}); }
                    prev = v;
                }
                l.points.push_back({songEnd, prev});
                q.automation.push_back(l);
            }
            return true;
        };
        auto sectionsSaid = [&](const std::function<bool(const Section&)>& active) {
            std::vector<std::string> names;
            for (const auto& sec : gen.secs) if (active(sec) && std::find(names.begin(), names.end(), sec.name) == names.end()) names.push_back(sec.name);
            std::string o;
            for (size_t i = 0; i < names.size(); ++i) { std::string n = names[i]; for (auto& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
                o += (i == 0 ? "" : i + 1 == names.size() ? " and " : ", ") + n + "s"; }
            return o;
        };
        auto partName = [](int p) { return "part " + std::to_string(p + 1); };
        static const int noteFxScale[7] = {1, 2, 5, 6, 8, 3, 7};      // the harmony's modes as NoteFx scales
        const int scaleIdx = noteFxScale[std::clamp(res.scale, 0, 6)];
        const bool minorish = res.scale == Minor || res.scale == Dorian || res.scale == Phrygian || res.scale == HarmMinor;
        const bool amb = g.family == FamAmbient;
        auto human = [&](int engine) {                                // Clockwork's own humanize, for the genres played by people
            if (g.feel < 0.05f) return;
            static const char* key[8] = {"Eu", "Tm", "Gr", "Bb", "Ph", "Ca", "Mk", "Mm"};
            const std::string k = std::string("hu") + key[engine];
            set(k + "T", std::round(40 * g.feel)); set(k + "V", std::round(35 * g.feel)); set(k + "L", std::round(25 * g.feel));
            set(k + "S", float(1 + sr.range(0, 997)));
        };
        bool any = false;
        std::vector<int> freeParts = {6, 7, 8, 11, 12};
        auto extraPart = [&](const Words& words, const std::string& what, int pan) {
            if (freeParts.empty()) return -1;
            const int p = freeParts.front(); freeParts.erase(freeParts.begin());
            res.extras.push_back({p, 88, pan, words, what});
            return p;
        };
        if (g.clock & CkTuringArp && res.clockPlays[GenArp]) {
            auto active = [&](const Section& sec) { return amb ? sec.kind != KIntro : sec.kind == KBuild || sec.kind == KDrop || (g.family != FamEdm && sec.kind == KVerse); };
            set("tm1len", float(sr.pick(std::vector<int>{8, 8, 16})));
            set("tm1lock", float(std::clamp(int(100 - gen.weird * 35 - sr.range(0, 8)), 55, 100)));
            set("tm1dens", float(std::clamp(int(55 + gen.dens * 35), 40, 95)));
            set("tm1note", float(Gen::place(res.root, 57)));
            set("tm1oct", 2); set("tm1scale", float(scaleIdx)); set("tm1div", g.arp >= 48 ? 1.0f : 3.0f);
            set("tm1vel", 92); set("tm1gate", 45); set("tm1ch", float(part[GenArp] + 1)); set("tm1seed", float(sr.range(1, 999)));
            if (switchOn("tm1on", active)) { human(clockwork::Turing); any = true;
                res.features.push_back("Clockwork: a Turing machine plays the arpeggio (" + partName(part[GenArp]) + ") in the " + sectionsSaid(active)
                                       + ", looping and slowly changing"); }
        }
        if (g.clock & CkTuringBass && res.clockPlays[GenBass]) {
            auto active = [&](const Section& sec) { return amb ? sec.kind != KOutro || sec.bars > 0 : sec.kind != KIntro && sec.kind != KOutro && !(sec.kind == KBreak && g.family == FamEdm); };
            set("tm2len", 16);
            set("tm2lock", float(std::clamp(int(96 - gen.weird * 25), 60, 100)));
            set("tm2dens", float(std::clamp(int(65 + gen.dens * 25), 50, 95)));
            set("tm2note", float(gen.rootKey(0)));
            set("tm2oct", amb ? 1.0f : 2.0f); set("tm2scale", minorish ? 11.0f : 10.0f); set("tm2div", 3);
            set("tm2vel", 104); set("tm2gate", amb ? 70.0f : 55.0f); set("tm2ch", float(part[GenBass] + 1)); set("tm2seed", float(sr.range(1, 999)));
            if (switchOn("tm2on", active)) { any = true;
                res.features.push_back("Clockwork: a Turing machine plays the bass line (" + partName(part[GenBass]) + ") in the " + sectionsSaid(active)); }
        }
        if (g.clock & CkEuclidPerc && res.clockPlays[GenPerc]) {
            auto active = [&](const Section& sec) { return sec.kind == KDrop || sec.kind == KVerse || (g.family == FamEdm && sec.kind == KBuild); };
            std::vector<int> keys;
            for (int gm : {56, 54, 70, 37, 39, 75}) { const int k = gen.kit(gm); if (k >= 0 && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k); }
            const bool afro = std::string(g.name).find("Afro") != std::string::npos;
            struct L { int steps, pulses, rot, div, speed, vel; };
            // Afro: the standard bell (7 of 12, in triplets) and a shaker; otherwise cycles of 16 and 13 against each other
            const std::vector<L> plan = afro ? std::vector<L>{{12, 7, 0, 4, 0, 84}, {16, 11, 2, 3, 0, 62}, {16, 3, 4, 3, 0, 90}}
                                             : std::vector<L>{{16, 5, 2, 3, 0, 80}, {13, 4, 1, 3, 0, 70}, {16, 7, 1, 3, 1, 60}};
            int n = 0;
            for (size_t i = 0; i < plan.size() && i < keys.size(); ++i) {
                const std::string id = "eu" + std::to_string(i + 1);
                const auto& l = plan[i];
                set(id + "steps", float(l.steps)); set(id + "pulses", float(l.pulses)); set(id + "rot", float(l.rot)); set(id + "div", float(l.div));
                set(id + "note", float(keys[i])); set(id + "vel", float(l.vel)); set(id + "acc", 16); set(id + "gate", 25); set(id + "ch", float(part[GenPerc] + 1));
                set(id + "mode", 0); set(id + "speed", float(l.speed)); set(id + "swing", float(std::lround(g.swing * 100)));
                if (switchOn(id + "on", active)) ++n;
            }
            if (n > 0) { human(clockwork::Euclidean); any = true;
                res.features.push_back("Clockwork: " + std::to_string(n) + " Euclidean rhythm lanes play percussion (" + partName(part[GenPerc]) + ") in the "
                                       + sectionsSaid(active) + (afro ? ", the bell pattern in twelve" : ", turning over in different lengths")); }
        }
        if (g.clock & CkGrids && res.clockPlays[GenPerc]) {
            auto active = [&](const Section& sec) { return sec.kind == KDrop || sec.kind == KVerse; };
            set("grX", float(std::clamp(0.3 + gen.weird * 0.6, 0.0, 1.0))); set("grY", float(std::clamp(0.3 + gen.dens * 0.5, 0.0, 1.0)));
            set("grXfrom", 0); set("grYfrom", 0); set("grChaos", float(std::lround(gen.weird * 60))); set("grSeed", float(sr.range(1, 999)));
            set("grDiv", 3); set("grCh", float(part[GenPerc] + 1)); set("grAcc", 18);
            set("grKdens", 22); set("grSdens", 35); set("grHdens", 70);
            set("grKnote", float(gen.kit(36) >= 0 ? gen.kit(36) : 36)); set("grSnote", float(gen.kit(37) >= 0 ? gen.kit(37) : gen.kit(38) >= 0 ? gen.kit(38) : 38));
            set("grHnote", float(gen.kit(42) >= 0 ? gen.kit(42) : 42));
            set("grKvel", 80); set("grSvel", 70); set("grHvel", 72);
            if (switchOn("grOn", active)) { any = true;
                res.features.push_back("Clockwork: Grids plays a second drummer (" + partName(part[GenPerc]) + ") in the " + sectionsSaid(active)
                                       + "; Pad X and Y can move it if you set Grids to follow them"); }
        }
        const bool hasBuild = std::any_of(gen.secs.begin(), gen.secs.end(), [](const Section& x) { return x.kind == KBuild; });
        if (g.clock & CkBounceBuild && hasBuild && res.used[GenDrums] && !s.keep[GenDrums]) {
            auto active = [&](const Section& sec) { return sec.kind == KBuild; };
            const bool trap = g.name == std::string("Trap");
            set("bb1every", 0); set("bb1first", 1); set("bb1bounce", 74); set("bb1rise", 0); set("bb1fade", 15);
            set("bb1note", float(gen.kit(trap ? 42 : 38) >= 0 ? gen.kit(trap ? 42 : 38) : 38)); set("bb1vel", 104); set("bb1gate", 50);
            set("bb1ch", float(part[GenDrums] + 1));
            if (switchOn("bb1on", active)) { any = true;
                res.features.push_back("Clockwork: a bouncing ball rolls the " + std::string(trap ? "hats" : "snare") + " faster and faster through the builds"); }
        }
        if (g.clock & CkPhasing && res.clockPlays[GenCounter]) {
            auto active = [&](const Section&) { return true; };
            const int second = extraPart(g.counterW, "Phasing, the second voice", 44);
            if (second >= 0) {
                set("phFig", float(sr.range(0, int(clockwork::phasingFigures().size()) - 1))); set("phRoot", float(Gen::place(res.root, 60)));
                set("phDiv", 3); set("phMode", sr.chance(0.5) ? 1.0f : 0.0f); set("phDrift", float(sr.range(8, 30))); set("phEvery", 4);
                set("phVel1", 92); set("phVel2", 86); set("phCh1", float(part[GenCounter] + 1)); set("phCh2", float(second + 1)); set("phGate", 70);
                switchOn("phOn", active); any = true;
                res.features.push_back("Clockwork: Phasing plays one figure on " + partName(part[GenCounter]) + " and " + partName(second)
                                       + ", the second slowly pulling ahead and coming round again");
            }
        }
        if (g.clock & CkCellular) {
            if (g.hasDrums && res.used[GenPerc]) {
                auto active = [&](const Section& sec) { return sec.kind == KBreak || sec.kind == KDrop; };
                set("ca1rule", float(sr.pick(std::vector<int>{30, 90, 110, 150}))); set("ca1start", 1); set("ca1seed", float(sr.range(1, 999)));
                set("ca1width", 16); set("ca1restart", 8); set("ca1div", 3); set("ca1play", 0);
                set("ca1note", float(gen.kit(37) >= 0 ? gen.kit(37) : gen.kit(42) >= 0 ? gen.kit(42) : 42)); set("ca1vel", 64); set("ca1gate", 25);
                set("ca1ch", float(part[GenPerc] + 1));
                if (switchOn("ca1on", active)) { any = true;
                    res.features.push_back("Clockwork: a cellular automaton ticks on the rim (" + partName(part[GenPerc]) + ") in the " + sectionsSaid(active)); }
            } else if (s.make[GenArp] && !s.keep[GenArp]) {
                auto active = [&](const Section& sec) { return sec.kind == KBuild || sec.kind == KBreak || sec.kind == KDrop; };
                const int p = extraPart(g.arpW, "Cellular, climbing the scale", 20);
                if (p >= 0) {
                    set("ca2rule", float(sr.pick(std::vector<int>{30, 90, 110}))); set("ca2start", 1); set("ca2seed", float(sr.range(1, 999)));
                    set("ca2width", 12); set("ca2restart", 16); set("ca2div", 1); set("ca2play", 1);
                    set("ca2note", float(Gen::place(res.root, 64))); set("ca2scale", float(scaleIdx)); set("ca2vel", 64); set("ca2gate", 80);
                    set("ca2ch", float(p + 1));
                    if (switchOn("ca2on", active)) { any = true;
                        res.features.push_back("Clockwork: a cellular automaton climbs the scale on " + partName(p) + " in the " + sectionsSaid(active)); }
                }
            }
        }
        if (g.clock & CkMarkov && res.used[GenLead] && !s.keep[GenLead]) {
            int src = -1;                                      // the lead's clip in the first drop or chorus, else its first
            for (const auto& b : q.blocks) {
                if (b.clip < 0 || b.clip >= int(q.clips.size()) || q.clips[size_t(b.clip)].part != part[GenLead]) continue;
                if (src < 0) src = b.clip;
                for (const auto& sec : gen.secs) if (sec.kind == KDrop && b.startBar == sec.startBar + 1) { src = b.clip; break; }
            }
            auto active = [&](const Section& sec) { return sec.kind == KBreak || sec.kind == KOutro; };
            if (src >= 0) {
                const int p = extraPart(g.counterW, "Markov melody, a variation on the lead", 24);
                if (p >= 0) {
                    set("mk1src", float(src + 1)); set("mk1div", 1); set("mk1rhythm", 0); set("mk1wild", float(std::lround(35 + gen.weird * 45)));
                    set("mk1seed", float(sr.range(1, 999))); set("mk1trans", 0); set("mk1vel", 0); set("mk1gate", 60); set("mk1ch", float(p + 1));
                    if (switchOn("mk1on", active)) { human(clockwork::Markov); any = true;
                        res.features.push_back("Clockwork: a Markov melody improvises on the lead's tune (" + partName(p) + ") in the " + sectionsSaid(active)); }
                }
            }
        }
        if (any) set("euRun", 1);                              // with the sequencer
    }

    // each role's part: a level and pan of its own (not whatever the multi had there)
    {
        const bool amb = g.family == FamAmbient;
        const int lv[GenNumRoles] = {110, 104, 92, amb ? 96 : 84, 100, 86, 86, 88};
        const int pn[GenNumRoles] = {0, 32, 26, 0, 32, 40, 24, 40};      // 0: the voice's own (a drum set's key pans), 32 centre
        for (int r = 0; r < GenNumRoles; ++r) { res.level[size_t(r)] = lv[r]; res.pan[size_t(r)] = pn[r]; }
    }
    // dynamics: the drums and bass compressed, a sidechain pump in the dance styles (bass, pads and chords ducking under
    // the kick, letting go in time with the beat), and the master glued and limited, how hard by style
    {
        const std::string nm = g.name;
        auto any = [&](std::initializer_list<const char*> l) { for (auto* x : l) if (nm == x) return true; return false; };
        const int pump = any({"House", "Trance", "Progressive house", "Future bass", "Big room", "Nu-disco", "Tech house", "Psytrance"}) ? 3
                       : any({"Deep house", "Techno", "Electro", "UK garage", "Dubstep", "Disco", "Italo disco", "Afro house / Amapiano", "Acid house"}) ? 2
                       : any({"Synthwave", "Synth-pop", "Drum & bass", "Chillwave", "Minimal techno", "Reggaeton"}) ? 1 : 0;
        const bool loud = any({"Big room", "Dubstep", "Metal", "Punk", "Trap", "Drum & bass", "Jungle", "Psytrance", "Industrial", "Electro", "Techno", "Rock"});
        const bool gentle = g.family == FamAmbient || any({"Bossa nova", "Jazz fusion", "Minimalism", "Ambient", "Cinematic", "Berlin school", "Neo-soul",
                                                           "Lo-fi hip hop", "Blues", "Gospel", "Country", "Chillwave", "Dub techno", "Dub", "Reggae"});
        auto on = [&](int r) { return res.used[size_t(r)] && !s.keep[size_t(r)]; };
        auto setc = [&](int r, float th, float ra, float at, float rl, float mk) {
            if (!on(r)) return;
            auto& c = res.comp[size_t(part[r])];
            c.on = true; c.threshold = th; c.ratio = ra; c.attack = at; c.release = rl; c.makeup = mk; c.key = -1; c.keyFilter = 0;
        };
        const int drumPart = part[GenDrums];
        const bool kick = on(GenDrums) || (res.used[GenDrums] && s.keep[GenDrums]);
        // the pump: down fast on each kick, back up by the next off-beat
        const float beatMs = 60000.f / float(std::max(60, res.tempo));
        auto pumpOn = [&](int r, int depth) {
            if (!on(r) || depth <= 0 || !kick) return false;
            auto& c = res.comp[size_t(part[r])];
            c.on = true; c.key = drumPart; c.keyFilter = 1;
            // (a kick's lows key at about -14 dB: these duck about 9, 6 and 4 dB)
            c.threshold = depth >= 3 ? -26.f : depth == 2 ? -23.f : -20.f;
            c.ratio = depth >= 3 ? 4.f : depth == 2 ? 3.f : 2.5f;
            c.attack = 0.5f; c.release = std::clamp(beatMs * 0.45f, 80.f, 350.f); c.makeup = 0;
            return true;
        };
        if (on(GenDrums)) {
            if (gentle) setc(GenDrums, -16, 2.5f, 25, 150, 1.5f);
            else if (loud) setc(GenDrums, -24, 6, 10, 80, 5);
            else setc(GenDrums, -20, 4, 20, 120, 3);
        }
        if (on(GenPerc) && !gentle) setc(GenPerc, -18, 3, 15, 100, 2);
        bool pumped = false;
        if (pump > 0) {
            pumped |= pumpOn(GenBass, pump);
            pumped |= pumpOn(GenPad, std::min(3, pump + 1));
            pumped |= pumpOn(GenChords, pump);
            if (pump >= 2) { pumpOn(GenArp, pump - 1); pumpOn(GenCounter, pump - 1); }
        }
        if (!(pump > 0 && kick)) {
            setc(GenBass, -20, gentle ? 2.f : 3.f, 8, 160, 2);
            if (!gentle) setc(GenChords, -18, 2, 20, 200, 1);
        }
        if (!gentle) setc(GenLead, -18, 2.5f, 8, 150, 1.5f);
        auto& m = res.master;
        m.comp = true; m.limit = true; m.ceiling = -1;
        if (gentle) { m.threshold = -14; m.ratio = 1.5f; m.attack = 30; m.release = 300; m.makeup = 0.5f; m.drive = 3; m.target = -16; }
        else if (loud) { m.threshold = -18; m.ratio = 3; m.attack = 15; m.release = 120; m.makeup = 2; m.drive = 9; m.target = -11; }
        else { m.threshold = -16; m.ratio = 2; m.attack = 30; m.release = 200; m.makeup = 1; m.drive = 6; m.target = -14; }
        // the rest of the master: a low cut for the rumble, air on top for the bright styles, the bass in mono for the
        // club ones, a little width for the synth ones, and tape or tube warmth for the played ones
        m.lowCut = gentle ? 20.f : 30.f;
        const std::string grp = genGenres()[size_t(std::clamp(s.genre, 0, int(genGenres().size()) - 1))].group;
        const bool club = grp == "Club and dance" || grp == "Bass music and breaks";
        const bool synth = grp == "Synths and electronics";
        m.highShelf = (club || synth || any({"Synth-pop", "Future bass", "Reggaeton"})) ? 1.5f : 0.f;
        m.bassMono = club || any({"Trap", "Reggaeton", "Afrobeat"}) ? 120.f : 0.f;
        m.width = synth || any({"Ambient", "Cinematic", "Chillwave", "Trance", "Progressive house", "Future bass"}) ? 1.15f : 1.f;
        if (any({"Lo-fi hip hop", "Rock", "Funk", "Blues", "Boom bap", "Synthwave", "Chillwave", "Punk", "Country", "Dub", "Reggae", "Trip hop"})) {
            m.saturation = 0; m.satDrive = any({"Lo-fi hip hop", "Punk"}) ? 0.45f : 0.25f;
        } else if (any({"Jazz fusion", "Gospel", "Neo-soul", "Bossa nova", "Motorik"})) {
            m.saturation = 1; m.satDrive = 0.2f;
        }
        std::string said = "Dynamics: ";
        if (pumped) said += "a sidechain pump (the bass, pads and chords duck under the kick and are back up within "
                            + std::to_string(int(std::lround(std::clamp(beatMs * 0.45f, 80.f, 350.f)))) + " ms); ";
        said += "the drums and bass compressed; the master ";
        said += gentle ? "glued gently" : loud ? "glued hard" : "glued";
        said += " and limited at -1 dB true peak; the EQ cuts the rumble under " + std::to_string(int(m.lowCut)) + " Hz";
        if (m.highShelf > 0) said += " and adds a little air";
        if (m.bassMono > 0) said += "; the bass kept in mono under " + std::to_string(int(m.bassMono)) + " Hz";
        if (m.width > 1.01f) said += "; the stereo a little wider";
        if (m.saturation >= 0) said += std::string("; ") + (m.saturation == 0 ? "tape" : "tube") + " warmth";
        res.features.push_back(said);
    }
    // the voices each role looks for
    res.voiceWords[GenBass] = g.bassW; res.voiceWords[GenChords] = g.chordW; res.voiceWords[GenPad] = g.padW;
    res.voiceWords[GenLead] = g.leadW; res.voiceWords[GenArp] = g.arpW; res.voiceWords[GenCounter] = g.counterW;
    gen.fx();
    // automation to show what it does: each part fades out over the outro (expression), the pad fades in over the
    // intro, and the reverb's return swells through every build
    {
        const uint32_t songEnd = uint32_t(bars) * kBar;
        uint32_t introEnd = 0, outroStart = songEnd;
        for (const auto& sec : gen.secs) {
            if (sec.kind == KIntro) introEnd = uint32_t(sec.startBar + sec.bars) * kBar;
            if (sec.kind == KOutro) outroStart = uint32_t(sec.startBar) * kBar;
        }
        for (int pr = 0; pr < 16; ++pr)                      // (in part order)
        for (int r = 1; r < GenNumRoles; ++r) {
            if (part[r] != pr || !res.used[size_t(r)] || s.keep[size_t(r)]) continue;
            AutoLane l;
            l.target = "cc:" + std::to_string(part[r]) + ":11";
            const bool fadeIn = r == GenPad && introEnd > 0;
            l.points.push_back({0, fadeIn ? 0.3f : 1.0f});
            if (fadeIn) l.points.push_back({introEnd, 1.0f});
            if (outroStart < songEnd) { l.points.push_back({outroStart, 1.0f}); l.points.push_back({songEnd - 1, 0.25f}); }
            if (l.points.size() > 1) q.automation.push_back(l);
        }
        AutoLane rv;
        rv.target = "fx1ret";
        const float base = res.fx[0].ret;
        rv.points.push_back({0, base});
        for (const auto& sec : gen.secs)
            if (sec.kind == KBuild) {
                const uint32_t a = uint32_t(sec.startBar) * kBar, e = uint32_t(sec.startBar + sec.bars) * kBar;
                rv.points.push_back({a, base});
                rv.points.push_back({e - 24, std::min(1.0f, base + 0.35f)});
                rv.points.push_back({e, base});
            }
        if (rv.points.size() > 1) q.automation.push_back(rv);
    }
    for (auto& b : res.fx)                                 // sends only for the parts that play
        for (int r = 0; r < GenNumRoles; ++r) if (!res.used[size_t(r)]) b.send[size_t(r)] = 0;

    // what it made, in words
    for (auto& sec : gen.secs) res.sections.push_back({sec.name, sec.bars});
    auto roman = [&](int deg) {
        static const char* up[] = {"I", "II", "III", "IV", "V", "VI", "VII"};
        const int third = (gen.mode[(deg + 2) % 7] - gen.mode[deg % 7] + 12) % 12, fifth = (gen.mode[(deg + 4) % 7] - gen.mode[deg % 7] + 12) % 12;
        std::string r = up[deg % 7];
        if (third == 3) { for (auto& c : r) c = char(std::tolower(static_cast<unsigned char>(c))); }
        if (fifth == 6) r += "dim";
        return r;
    };
    auto prog = [&](const std::vector<int>& p) { std::string o; for (size_t i = 0; i < p.size(); ++i) o += (i ? " - " : "") + roman(p[i]); return o; };
    res.progression = prog(gen.progA) + (gen.progB != gen.progA ? "  (" + std::string(g.family == FamEdm ? "drops" : "choruses") + ": " + prog(gen.progB) + ")" : "");
    const int secsTotal = int(std::lround(bars * 4 * 60.0 / res.tempo));
    char head[200];
    std::snprintf(head, sizeof head, "%s, %d bpm, %s %s, %d bars (%d:%02d).", g.name, res.tempo, genKeyName(res.root).c_str(),
                  genScaleNames()[size_t(res.scale)].c_str(), bars, secsTotal / 60, secsTotal % 60);
    std::string sum = head;
    sum += "\nSections: ";
    for (size_t i = 0; i < res.sections.size(); ++i) sum += (i ? ", " : "") + res.sections[i].first + " " + std::to_string(res.sections[i].second);
    sum += "\nChords: " + res.progression;
    res.summary = sum;
    if (res.fx[1].into >= 0) res.fx[1].why = "echo, into the reverb";
    return res;
}

} // namespace evk
