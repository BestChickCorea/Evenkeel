// SPDX-License-Identifier: AGPL-3.0-or-later
#include "MatrixPresets.h"
#include <algorithm>

namespace evk {
namespace {

// sync division indices (syncDivisionName)
enum Div { Bars4 = 0, Bars2 = 1, Bar1 = 2, Half = 3, QuarterDotted = 4, Quarter = 5, QuarterTriplet = 6, EighthDotted = 7, Eighth = 8,
           EighthTriplet = 9, SixteenthDotted = 10, Sixteenth = 11, SixteenthTriplet = 12, ThirtySecond = 13 };
const char* kRhythm = "Rhythm (in time with the song)";
const char* kPitch = "Pitch games";
const char* kChaos = "Texture and chaos";
const char* kPerform = "The Perform tab (macros and XY pad)";
const char* kPlaying = "Your playing";
void lane(StepLane& l, int division, std::initializer_list<int> steps, bool glide = false) {
    l.division = division; l.glide = glide; l.length = int(steps.size());
    int i = 0;
    for (int x : steps) l.step[size_t(i++)] = x;
}

ModSlot route(int source, int dest, int amount, int curve = ModSlot::Linear, int smooth = 0) {
    ModSlot s;
    s.source = source; s.dest = dest; s.amount = amount; s.curve = curve; s.smooth = smooth;
    return s;
}

std::vector<MatrixPreset> build() {
    std::vector<MatrixPreset> v;
    auto add = [&](const char* name, const char* what, std::initializer_list<ModSlot> routes) -> MatrixPreset& {
        MatrixPreset p;
        p.name = name; p.description = what;
        int k = 0;
        for (const auto& r : routes) p.matrix.slot[size_t(k++)] = r;
        v.push_back(p);
        return v.back();
    };
    {
        auto& p = add("Tempo wobble", "Tempo LFO 1 sweeps the filter every eighth note, in time with the song. Hold a low note.",
                      {route(ModSlot::Lfo3, ModSlot::Cutoff, 60, ModSlot::SCurve)});
        p.matrix.lfo[0] = {Eighth, SyncLfo::Sine, false};
    }
    {
        auto& p = add("Trance gate", "Step lane A chops the sound into sixteenths (the quiet steps drop 24 dB). Hold a chord.",
                      {route(ModSlot::LaneA, ModSlot::ElementLevel, 100, ModSlot::Linear, 5)});
        StepLane& l = p.matrix.lane[0];
        l.length = 16; l.division = Sixteenth;
        l.step = {0, -100, 0, 0, -100, 0, -100, 0, 0, -100, 0, 0, -100, 0, 0, -100};
    }
    {
        auto& p = add("Octave steps", "Step lane B jumps the pitch between octaves every eighth note. Hold one note.",
                      {route(ModSlot::LaneB, ModSlot::Pitch, 100)});
        StepLane& l = p.matrix.lane[1];
        l.length = 8; l.division = Eighth; l.glide = false;
        l.step = {0, 100, 0, -100, 0, 100, 100, -100};
    }
    {
        auto& p = add("Auto-pan", "Tempo LFO 2 swings the sound left and right once a bar, and Tempo LFO 1 adds a slow filter swell over four bars.",
                      {route(ModSlot::Lfo4, ModSlot::Pan, 90), route(ModSlot::Lfo3, ModSlot::Cutoff, 35, ModSlot::Linear)});
        p.matrix.lfo[0] = {Bars4, SyncLfo::Triangle, false};
        p.matrix.lfo[1] = {Bar1, SyncLfo::Triangle, false};
    }
    {
        auto& p = add("Random filter", "Tempo LFO 2 picks a new filter setting every sixteenth (sample and hold), with a little resonance on top.",
                      {route(ModSlot::Lfo4, ModSlot::Cutoff, 55), route(ModSlot::Lfo4, ModSlot::Resonance, 25)});
        p.matrix.lfo[1] = {Sixteenth, SyncLfo::SampleHold, false};
    }
    {
        auto& p = add("Macro brightness", "On the Perform tab: Macro 1 opens the filter (and adds a touch of resonance), Macro 2 adds FM bite. "
                      "Start with both down.",
                      {route(ModSlot::Macro1, ModSlot::Cutoff, 70, ModSlot::SCurve, 60), route(ModSlot::Macro1, ModSlot::Resonance, 30, ModSlot::Linear, 60),
                       route(ModSlot::Macro2, ModSlot::Feedback, 80, ModSlot::Linear, 60), route(ModSlot::Macro2, ModSlot::OpLevel, 25, ModSlot::Exponential, 60)});
        p.macroNames = {"Brightness", "Bite", "", ""};
        p.usesPerform = true;
    }
    {
        auto& p = add("XY morph", "On the Perform tab: the pad's X moves the sound across the stereo field, Y opens the filter and deepens "
                      "the vibrato. Drag around while holding a chord.",
                      {route(ModSlot::PadX, ModSlot::Pan, 80, ModSlot::Linear, 120), route(ModSlot::PadY, ModSlot::Cutoff, 60, ModSlot::Linear, 120),
                       route(ModSlot::PadY, ModSlot::VibratoDepth, 40, ModSlot::Exponential, 120)});
        p.usesPerform = true;
    }
    {
        auto& p = add("Rhythmic FM", "Step lane A accents the FM feedback in a triplet pattern while Tempo LFO 1 nudges the operators' levels "
                      "on the beat. Best on an FM voice.",
                      {route(ModSlot::LaneA, ModSlot::Feedback, 90), route(ModSlot::Lfo3, ModSlot::OpLevel, 30, ModSlot::Exponential)});
        StepLane& l = p.matrix.lane[0];
        l.length = 12; l.division = EighthTriplet;
        l.step = {100, -60, -20, 60, -60, -20, 100, -60, 20, 60, -100, -20, 0, 0, 0, 0};
        p.matrix.lfo[0] = {Quarter, SyncLfo::SawDown, true};
    }
    {
        add("Expressive keys", "Play harder for a brighter note, press into the keys for vibrato, and use Mod wheel 2 for resonance. "
            "Each note's pitch also drifts a hair, like an analog synth.",
            {route(ModSlot::Velocity, ModSlot::Cutoff, 45, ModSlot::Logarithmic), route(ModSlot::Aftertouch, ModSlot::VibratoDepth, 70, ModSlot::Linear, 80),
             route(ModSlot::ModWheel2, ModSlot::Resonance, 50), route(ModSlot::Random, ModSlot::Pitch, 1)});
    }
    {
        auto& p = add("Slow evolve", "Long Tempo LFOs (4 and 2 bars) drift the filter and the pan, so a held pad keeps changing. "
                      "Hold a chord for a while.",
                      {route(ModSlot::Lfo3, ModSlot::Cutoff, 40, ModSlot::SCurve), route(ModSlot::Lfo4, ModSlot::Pan, 50),
                       route(ModSlot::Lfo4, ModSlot::TremoloDepth, 20)});
        p.matrix.lfo[0] = {Bars4, SyncLfo::Sine, false};
        p.matrix.lfo[1] = {Bars2, SyncLfo::Triangle, false};
    }
    // the first ten, by what they use
    for (auto& p : v) {
        const bool synced = p.matrix.lfo != ModMatrix{}.lfo || p.matrix.lane != ModMatrix{}.lane;
        p.category = p.usesPerform ? kPerform : synced ? (p.name == "Octave steps" ? kPitch : kRhythm) : kPlaying;
    }
    auto more = [&](const char* cat, const char* name, const char* what, std::initializer_list<ModSlot> routes) -> MatrixPreset& {
        auto& p = add(name, what, routes);
        p.category = cat;
        p.usesPerform = std::string(cat) == kPerform;
        return p;
    };
    // ---- rhythm ----
    {
        auto& p = more(kRhythm, "Dubstep wobble", "Tempo LFO 1 opens and shuts the filter in eighth-note triplets, resonance riding along. "
                       "Hold a low note on a bass voice.",
                       {route(ModSlot::Lfo3, ModSlot::Cutoff, 85, ModSlot::SCurve), route(ModSlot::Lfo3, ModSlot::Resonance, 35)});
        p.matrix.lfo[0] = {EighthTriplet, SyncLfo::Sine, false};
    }
    {
        auto& p = more(kRhythm, "Sidechain pump", "The level ducks on every beat and swells back, like a compressor keyed by a kick drum. "
                       "Hold a pad under a four-on-the-floor beat.",
                       {route(ModSlot::Lfo3, ModSlot::ElementLevel, 75, ModSlot::Exponential)});
        p.matrix.lfo[0] = {Quarter, SyncLfo::SawUp, false};
    }
    {
        auto& p = more(kRhythm, "Stutter", "Step lane A chops the sound in thirty-second notes, with gaps that make it stammer. Hold a chord.",
                       {route(ModSlot::LaneA, ModSlot::ElementLevel, 100, ModSlot::Linear, 2)});
        lane(p.matrix.lane[0], ThirtySecond, {0, -100, 0, -100, 0, 0, 0, -100, 0, -100, -100, -100, 0, 0, -100, -100});
    }
    {
        auto& p = more(kRhythm, "Helicopter", "Tempo LFO 2 flicks the sound hard left and right in thirty-seconds while Tempo LFO 1 "
                       "chops its level in sixteenths.",
                       {route(ModSlot::Lfo4, ModSlot::Pan, 100), route(ModSlot::Lfo3, ModSlot::ElementLevel, 45)});
        p.matrix.lfo[0] = {Sixteenth, SyncLfo::Triangle, false};
        p.matrix.lfo[1] = {ThirtySecond, SyncLfo::Square, false};
    }
    {
        auto& p = more(kRhythm, "Three against four", "Tempo LFO 1 sweeps the filter in quarter-note triplets (3 per half bar) while "
                       "Tempo LFO 2 pulses the level on the beat (4): a polyrhythm from one held note.",
                       {route(ModSlot::Lfo3, ModSlot::Cutoff, 55, ModSlot::SCurve), route(ModSlot::Lfo4, ModSlot::ElementLevel, 40)});
        p.matrix.lfo[0] = {QuarterTriplet, SyncLfo::Triangle, false};
        p.matrix.lfo[1] = {Quarter, SyncLfo::Square, false};
    }
    {
        auto& p = more(kRhythm, "Morse code", "Step lane A is 13 steps long, so its dots and dashes slide against the 4/4 bar and only "
                       "line up again every 13 bars.",
                       {route(ModSlot::LaneA, ModSlot::ElementLevel, 100, ModSlot::Linear, 3)});
        lane(p.matrix.lane[0], Sixteenth, {0, -100, 0, 0, 0, -100, 0, -100, 0, 0, 0, -100, -100});
    }
    {
        auto& p = more(kRhythm, "Rhythmic resonance", "Step lane A plays a resonance melody in sixteenths while step lane B opens the "
                       "filter in eighths: the filter itself becomes a sequencer.",
                       {route(ModSlot::LaneA, ModSlot::Resonance, 80), route(ModSlot::LaneB, ModSlot::Cutoff, 55, ModSlot::Linear, 10)});
        lane(p.matrix.lane[0], Sixteenth, {100, 20, 60, -40, 100, -60, 40, 0, 80, -20, 100, -80, 60, 20, -40, 0});
        lane(p.matrix.lane[1], Eighth, {-60, 0, 40, 100, -60, 20, 80, -20});
    }
    {
        auto& p = more(kRhythm, "Reverse tape", "Each note swells in over half a bar, like tape played backwards (Tempo LFO 1 restarts "
                       "at every note). Play slow chords.",
                       {route(ModSlot::Lfo3, ModSlot::ElementLevel, 90, ModSlot::Exponential), route(ModSlot::Lfo3, ModSlot::Cutoff, 40)});
        p.matrix.lfo[0] = {Half, SyncLfo::SawUp, true};
    }
    // ---- pitch ----
    {
        auto& p = more(kPitch, "Diminished machine", "Step lane B climbs and falls in minor thirds every sixteenth, a diminished "
                       "arpeggio from one held note. Sounds great on bells and plucks.",
                       {route(ModSlot::LaneB, ModSlot::Pitch, 100)});
        lane(p.matrix.lane[1], Sixteenth, {0, 25, 50, 75, 100, 75, 50, 25, 0, -25, -50, -25, 0, 50, 100, -100});
    }
    {
        auto& p = more(kPitch, "Tritone flipper", "Step lane B jumps the note a tritone up and down in eighths, the devil's interval on a loop.",
                       {route(ModSlot::LaneB, ModSlot::Pitch, 100)});
        lane(p.matrix.lane[1], Eighth, {0, 0, 50, 0, -50, 0, 50, 100});
    }
    {
        auto& p = more(kPitch, "Laser zap", "Each note dives an octave every eighth note and the filter closes with it: pew pew. "
                       "Play short notes high up.",
                       {route(ModSlot::Lfo3, ModSlot::Pitch, 100, ModSlot::Exponential), route(ModSlot::Lfo3, ModSlot::Cutoff, 50)});
        p.matrix.lfo[0] = {Eighth, SyncLfo::SawDown, true};
    }
    {
        auto& p = more(kPitch, "Seasick", "Slow Tempo LFOs bend the pitch a little flat and sharp over two bars and roll the sound "
                       "around the stereo field. Hold a chord and feel queasy.",
                       {route(ModSlot::Lfo3, ModSlot::Pitch, 4, ModSlot::SCurve), route(ModSlot::Lfo4, ModSlot::Pan, 45),
                        route(ModSlot::Lfo4, ModSlot::TremoloDepth, 30)});
        p.matrix.lfo[0] = {Bars2, SyncLfo::Sine, false};
        p.matrix.lfo[1] = {Bar1, SyncLfo::Triangle, false};
    }
    {
        auto& p = more(kPitch, "Swarm", "Every note starts slightly detuned and panned somewhere new, and a sample-and-hold LFO jitters "
                       "the pitch in thirty-seconds. Play big chords for a cloud of bees.",
                       {route(ModSlot::Random, ModSlot::Pitch, 2), route(ModSlot::Random, ModSlot::Pan, 70),
                        route(ModSlot::Lfo4, ModSlot::Pitch, 2)});
        p.matrix.lfo[1] = {ThirtySecond, SyncLfo::SampleHold, false};
    }
    // ---- texture and chaos ----
    {
        auto& p = more(kChaos, "Broken radio", "Random pitch drift, a sample-and-hold filter, dropouts from step lane A and pan "
                       "flicks: a signal from far away. Try it on a voice or a pad.",
                       {route(ModSlot::Random, ModSlot::Pitch, 3), route(ModSlot::Lfo4, ModSlot::Cutoff, 70),
                        route(ModSlot::LaneA, ModSlot::ElementLevel, 60, ModSlot::Linear, 8), route(ModSlot::Lfo3, ModSlot::Pan, 60)});
        p.matrix.lfo[0] = {EighthTriplet, SyncLfo::Square, false};
        p.matrix.lfo[1] = {ThirtySecond, SyncLfo::SampleHold, false};
        lane(p.matrix.lane[0], Sixteenth, {0, 0, 0, -100, 0, 0, -60, 0, 0, -100, -100, 0, 0, 0, 0, -30});
    }
    {
        auto& p = more(kChaos, "Glass harmonics", "Step lane A plays the operators' levels like a melody of overtones while FM feedback "
                       "creeps up over four bars. Best on an FM voice; hold one note.",
                       {route(ModSlot::LaneA, ModSlot::OpLevel, 60), route(ModSlot::Lfo3, ModSlot::Feedback, 45, ModSlot::SCurve)});
        lane(p.matrix.lane[0], Eighth, {100, -40, 60, -100, 20, 80, -60, 40}, true);
        p.matrix.lfo[0] = {Bars4, SyncLfo::Triangle, false};
    }
    {
        auto& p = more(kChaos, "Circuit bent", "Sample-and-hold LFOs scramble the FM feedback and the operators' levels every sixteenth, "
                       "with resonance stepping along. Unpredictable on purpose.",
                       {route(ModSlot::Lfo4, ModSlot::Feedback, 100), route(ModSlot::Lfo3, ModSlot::OpLevel, 70, ModSlot::Stepped),
                        route(ModSlot::LaneB, ModSlot::Resonance, 70)});
        p.matrix.lfo[0] = {EighthTriplet, SyncLfo::SampleHold, false};
        p.matrix.lfo[1] = {Sixteenth, SyncLfo::SampleHold, false};
        lane(p.matrix.lane[1], SixteenthTriplet, {100, -100, 50, -50, 0, 100, -100, 75, -25, 25, 100, -75});
    }
    {
        auto& p = more(kChaos, "Breathing machine", "A slow four-bar inhale and exhale on the filter and level, with a faint wheeze of "
                       "vibrato. Hold a drone and let it live.",
                       {route(ModSlot::Lfo3, ModSlot::Cutoff, 50, ModSlot::SCurve), route(ModSlot::Lfo3, ModSlot::ElementLevel, 35),
                        route(ModSlot::Lfo4, ModSlot::VibratoDepth, 40)});
        p.matrix.lfo[0] = {Bars4, SyncLfo::Sine, false};
        p.matrix.lfo[1] = {Bar1, SyncLfo::Triangle, false};
    }
    // ---- the Perform tab ----
    {
        auto& p = more(kPerform, "Destroy and chaos", "Macro 3 destroys: it pushes FM feedback, resonance and the operators' levels "
                       "all at once. Macro 4 is chaos: it speeds up the voice's LFO and deepens the vibrato.",
                       {route(ModSlot::Macro3, ModSlot::Feedback, 100, ModSlot::Exponential, 80), route(ModSlot::Macro3, ModSlot::Resonance, 80, ModSlot::Linear, 80),
                        route(ModSlot::Macro3, ModSlot::OpLevel, 50, ModSlot::Linear, 80), route(ModSlot::Macro4, ModSlot::LfoSpeed, 100, ModSlot::Linear, 80),
                        route(ModSlot::Macro4, ModSlot::VibratoDepth, 80, ModSlot::Exponential, 80)});
        p.macroNames = {"", "", "Destroy", "Chaos"};
    }
    {
        auto& p = more(kPerform, "The drop", "Macro 4 is the drop: it dives the pitch an octave and closes the filter over a second and a half; "
                       "push it up at the end of a build. Macro 3 is the riser: it opens the filter with rising resonance for the build itself.",
                       {route(ModSlot::Macro4, ModSlot::Pitch, -100, ModSlot::Exponential, 1500), route(ModSlot::Macro4, ModSlot::Cutoff, -60, ModSlot::Linear, 1500),
                        route(ModSlot::Macro3, ModSlot::Cutoff, 90, ModSlot::Exponential, 2000), route(ModSlot::Macro3, ModSlot::Resonance, 70, ModSlot::Linear, 2000)});
        p.macroNames = {"", "", "Riser", "Drop"};
    }
    {
        more(kPerform, "XY metal", "On the pad, X is FM feedback (left clean, right screaming) and Y opens the filter. Draw circles while "
             "holding a chord on an FM voice.",
             {route(ModSlot::PadX, ModSlot::Feedback, 90, ModSlot::Linear, 60), route(ModSlot::PadY, ModSlot::Cutoff, 80, ModSlot::SCurve, 60),
              route(ModSlot::PadX, ModSlot::Pitch, 2, ModSlot::Linear, 60)});
    }
    {
        auto& p = more(kPerform, "Wah and shake", "Macro 1 is a wah pedal: it sweeps the filter with resonance. Macro 2 shakes: "
                       "it adds deep vibrato. Rock them in rhythm while you play.",
                       {route(ModSlot::Macro1, ModSlot::Cutoff, 80, ModSlot::SCurve, 30), route(ModSlot::Macro1, ModSlot::Resonance, 50, ModSlot::Linear, 30),
                        route(ModSlot::Macro2, ModSlot::VibratoDepth, 70, ModSlot::Exponential, 60)});
        p.macroNames = {"Wah", "Shake", "", ""};
    }
    // ---- into Space and Echo (the send effects' tabs set what they sound like; turn their Return up) ----
    {
        const char* kSends = "Into the FX buses (FX 1 starts as Space, FX 2 as Echo)";
        auto& p = more(kSends, "Dub throws", "Step lane A throws chosen sixteenths into FX 2 (and nudges them across the stereo field), "
                       "like a dub engineer riding the send. Put an Echo there on a dotted eighth or Tape echo.",
                       {route(ModSlot::LaneA, ModSlot::Send2, 100), route(ModSlot::LaneA, ModSlot::Pan, 25)});
        lane(p.matrix.lane[0], Sixteenth, {0, 0, 0, 100, 0, 0, 0, 0, 0, 0, 100, 0, 0, 0, 100, 100});
        more(kSends, "Play into space", "The harder you play, the further a note goes into FX 1 (Space, to start with) and the brighter it is: soft "
             "notes stay close and dry.", {route(ModSlot::Velocity, ModSlot::Send1, 100, ModSlot::Exponential), route(ModSlot::Velocity, ModSlot::Cutoff, 30)});
        more(kSends, "Random bloom", "Each note gets its own random share of FX 1 and FX 2, and its own place in the stereo field: "
             "some bloom, some stay dry.", {route(ModSlot::Random, ModSlot::Send1, 80), route(ModSlot::Random, ModSlot::Send2, 60),
                                            route(ModSlot::Random, ModSlot::Pan, 40)});
        more(kSends, "High notes float", "The higher the note, the more it floats off into FX 1 (Space, to start with); low notes stay solid.",
             {route(ModSlot::Key, ModSlot::Send1, 100), route(ModSlot::Key, ModSlot::Cutoff, 20)});
        auto& q = more(kSends, "Wheel to the stars", "Mod wheel 1 sends everything into FX 1 and FX 2 as you push it, and opens the filter: "
                       "a performance throw.", {route(ModSlot::ModWheel1, ModSlot::Send2, 100, ModSlot::Linear, 60),
                                                route(ModSlot::ModWheel1, ModSlot::Send1, 100, ModSlot::Linear, 60),
                                                route(ModSlot::ModWheel1, ModSlot::Cutoff, 25, ModSlot::Linear, 60)});
        (void) q;
    }
    // ---- your playing ----
    {
        more(kPlaying, "Stereo keyboard", "Low notes sit on the left, high notes on the right, and higher notes are brighter; play "
             "harder for more FM bite and a louder top end.",
             {route(ModSlot::Key, ModSlot::Pan, 90), route(ModSlot::Key, ModSlot::Cutoff, 35), route(ModSlot::Velocity, ModSlot::Feedback, 90), route(ModSlot::Velocity, ModSlot::OpLevel, 30, ModSlot::Exponential)});
    }
    {
        more(kPlaying, "Pressure cooker", "Press into the keys: aftertouch opens the filter, raises the resonance and adds tremolo. "
             "Soft notes stay dark.",
             {route(ModSlot::Aftertouch, ModSlot::Cutoff, 70, ModSlot::Linear, 60), route(ModSlot::Aftertouch, ModSlot::Resonance, 40, ModSlot::Linear, 60),
              route(ModSlot::Aftertouch, ModSlot::TremoloDepth, 50, ModSlot::Exponential, 60), route(ModSlot::Velocity, ModSlot::Cutoff, 30)});
    }
    return v;
}

} // namespace

namespace {
// ---- starter patterns: steps written as strings, one character per step (a sixteenth unless said otherwise):
// '.' rest, 'x' normal (velocity 90), 'X' accent (120), 'g' ghost (45),
// '?' plays half the time, 'h' a quarter of the time, 'r' a 2-hit ratchet, 'R' 3 hits, 'Q' 4 hits,
// '1' / '2' plays on pass 1 / 2 of every 2, '4' on pass 4 of every 4 (fills), 'f' the first time only, 'n' all but the first,
// 'p' if the previous conditional step played, 'q' if it was skipped,
// 'o' a parameter lock opening the filter (+50%), 'u' / 'd' a lock moving the pitch up / down a minor third
TrackEvent stepNote(char c, uint32_t tick, int key, uint32_t gate) {
    TrackEvent e;
    e.tick = tick; e.kind = TrackEvent::Note; e.a = uint8_t(key); e.gate = gate;
    e.b = c == 'X' ? 120 : c == 'g' ? 45 : c == '?' ? 80 : c == 'h' ? 70 : c == 'Q' ? 100 : c == '4' ? 105 : c == 'o' ? 110 : 90;
    switch (c) {
        case '?': e.chance = 50; break;
        case 'h': e.chance = 25; break;
        case 'r': e.ratchet = 2; break;
        case 'R': e.ratchet = 3; break;
        case 'Q': e.ratchet = 4; break;
        case '1': e.cond = TrackEvent::Every; e.condA = 1; e.condB = 2; break;
        case '2': e.cond = TrackEvent::Every; e.condA = 2; e.condB = 2; break;
        case '4': e.cond = TrackEvent::Every; e.condA = 4; e.condB = 4; break;
        case 'f': e.cond = TrackEvent::First; break;
        case 'n': e.cond = TrackEvent::NotFirst; break;
        case 'p': e.cond = TrackEvent::Pre; break;
        case 'q': e.cond = TrackEvent::NotPre; break;
        case 'o': e.locks[0] = {uint8_t(ModSlot::Cutoff), 50}; break;
        case 'u': e.locks[0] = {uint8_t(ModSlot::Pitch), 25}; break;
        case 'd': e.locks[0] = {uint8_t(ModSlot::Pitch), -25}; break;
        default: break;
    }
    return e;
}
// swing: every second step starts this many clocks late (and is that much shorter)
void addRow(Pattern& p, int key, const char* steps, uint32_t stepLen = 24, uint32_t swing = 0) {
    for (uint32_t i = 0; steps[i]; ++i) {
        const char c = steps[i];
        if (c == '.' || c == ' ') continue;
        const uint32_t late = (i % 2 == 1) ? swing : 0;
        p.events.push_back(stepNote(c, i * stepLen + late, key, stepLen - late));
    }
}
// a melodic line: notes (MIDI keys, 0 = rest) of `len` clocks each, gate `gatePct` %; `mods` (optional) gives each note a
// step character as above ('.' or ' ' = plain; 'l' = legato, gate 100%)
void addLine(Pattern& p, std::initializer_list<int> keys, uint32_t len, int gatePct = 80, int vel = 96, const char* mods = nullptr) {
    uint32_t t = 0;
    size_t i = 0;
    const size_t nm = mods ? std::char_traits<char>::length(mods) : 0;
    for (int k : keys) {
        const char c = i < nm ? mods[i] : '.';
        if (k > 0) {
            TrackEvent e = stepNote(c == 'l' ? '.' : c, t, k, std::max<uint32_t>(1, len * uint32_t(c == 'l' ? 100 : gatePct) / 100));
            if (c == '.' || c == ' ' || c == 'l') e.b = uint8_t(vel);
            p.events.push_back(e);
        }
        t += len; ++i;
    }
}
void chord(Pattern& p, uint32_t tick, std::initializer_list<int> keys, uint32_t gate, int vel = 90, char c = '.') {
    for (int k : keys) {
        TrackEvent e = stepNote(c, tick, k, gate);
        if (c == '.') e.b = uint8_t(vel);
        p.events.push_back(e);
    }
}
void finish(Pattern& p, int bars, const char* name, int beats = 4, int unit = 4) {
    p.bars = bars; p.name = name; p.beatsPerBar = beats; p.beatUnit = unit;
    std::stable_sort(p.events.begin(), p.events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
}

// General MIDI drum keys
enum Gm { Kick = 36, Rim = 37, Snare = 38, Clap = 39, Hat = 42, Pedal = 44, LowTom = 45, OpenHat = 46, HighTom = 48, Crash = 49,
          Ride = 51, Tamb = 54, Cowbell = 56, Shaker = 70 };

std::vector<StarterPattern> buildPatterns() {
    std::vector<StarterPattern> v;
    const char* cat = "";
    auto drums = [&](const char* name, const char* what) -> Pattern& { v.push_back({name, what, true, {}, cat}); return v.back().pattern; };
    auto melodic = [&](const char* name, const char* what) -> Pattern& { v.push_back({name, what, false, {}, cat}); return v.back().pattern; };

    cat = "Drums: classics";
    {
        Pattern& p = drums("Four on the floor", "Kick on every beat, clap on 2 and 4, open hi-hats on the off-beats, closed hats on the beat.");
        addRow(p, Kick, "X...x...X...x...");
        addRow(p, Clap, "....X.......X...");
        addRow(p, Hat, "x..gx..gx..gx..g");
        addRow(p, OpenHat, "..x...x...x...x.");
        finish(p, 1, "Four on the floor");
    }
    {
        Pattern& p = drums("Breakbeat", "A syncopated two-bar break with ghost snares.");
        addRow(p, Kick, "X.........x.....X.x.......x.....");
        addRow(p, Snare, "....X..g.g..X.......X..g....X..g");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.xx");
        addRow(p, Crash, "X...............................");
        finish(p, 2, "Breakbeat");
    }
    {
        Pattern& p = drums("Boom bap", "Nineties hip-hop: a lazy swung kick, a fat snare on 2 and 4 and swung hats. Try 90 bpm.");
        addRow(p, Kick, "X......x..X.....X......x..x.....", 24, 8);
        addRow(p, Snare, "....X.......X.......X.......X..g", 24, 8);
        addRow(p, Hat, "x.x.x.xgx.x.x.xgx.x.x.xgx.x.x.x.", 24, 8);
        finish(p, 2, "Boom bap");
    }
    {
        Pattern& p = drums("Rock", "A straight rock beat with a crash the first time through.");
        addRow(p, Kick, "X.....x.X.x.....");
        addRow(p, Snare, "....X.......X...");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.");
        addRow(p, Crash, "f...............");
        finish(p, 1, "Rock");
    }
    {
        Pattern& p = drums("Funk", "Two bars of ghost-note funk: busy snare, a tight hi-hat that opens on the 'and' of 4.");
        addRow(p, Kick, "X.x...x...x..x..X.x...x..x....x.");
        addRow(p, Snare, "....X..g.g.gX..g....X..g.g.gX.g.");
        addRow(p, Hat, "xgxgxgxgxgxgxg.gxgxgxgxgxgxgxg.g");
        addRow(p, OpenHat, "..............x...............x.");
        finish(p, 2, "Funk");
    }
    {
        Pattern& p = drums("Disco", "Four on the floor with sixteenth hats, open hats on the off-beats and a tambourine shimmer.");
        addRow(p, Kick, "X...X...X...X...");
        addRow(p, Clap, "....X.......X...");
        addRow(p, Hat, "xx.xxx.xxx.xxx.x");
        addRow(p, OpenHat, "..X...X...X...X.");
        addRow(p, Tamb, "gxgxgxgxgxgxgxgx");
        finish(p, 1, "Disco");
    }
    {
        Pattern& p = drums("Motorik", "The driving krautrock beat: steady eighths that never let up.");
        addRow(p, Kick, "X.x...x.X.x...x.");
        addRow(p, Snare, "....X.......X...");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.");
        finish(p, 1, "Motorik");
    }
    {
        Pattern& p = drums("Eighties pop", "Big kick and snare, and a tom fill on the fourth time through (play it on a loop or repeat it 4 times).");
        addRow(p, Kick, "X.....x.X.......");
        addRow(p, Snare, "....X.......X.44");
        addRow(p, Hat, "x.x.x.x.x.x.x...");
        addRow(p, HighTom, "............4...");
        addRow(p, LowTom, "..............4.");
        addRow(p, Crash, "n...............");
        finish(p, 1, "Eighties pop");
    }
    {
        Pattern& p = drums("Lo-fi", "Dusty, heavily swung hip-hop: soft ghosted hats, one of which only sometimes shows up.");
        addRow(p, Kick, "X......x..x.....X.......x.x.....", 24, 10);
        addRow(p, Snare, "....x.......x.......x.......x...", 24, 10);
        addRow(p, Hat, "xgxgxgxgxgxgxgxgxgxgxgxgxgxgx?xg", 24, 10);
        addRow(p, Rim, "..........g...................g.", 24, 10);
        finish(p, 2, "Lo-fi");
    }

    cat = "Drums: electronic";
    {
        Pattern& p = drums("Trap", "Half-time 808 kick, clap on 3 and rolling hi-hats with triplet and quad ratchets. Try 140 bpm.");
        addRow(p, Kick, "X......X..X.....");
        addRow(p, Clap, "........X.......");
        addRow(p, Hat, "x.x.x.xrx.x.Rx.Q");
        addRow(p, OpenHat, "...............?");
        finish(p, 1, "Trap");
    }
    {
        Pattern& p = drums("Drum and bass", "Two-step at 170: kick on 1 and the 'and' of 3, snare on 2 and 4, ghosts and a ride.");
        addRow(p, Kick, "X.........X.....X.........x.x...");
        addRow(p, Snare, "....X..g.g..X..g....X..g....X...");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.");
        addRow(p, Ride, "..x...x...x...x...x...x...x...x.");
        finish(p, 2, "Drum and bass");
    }
    {
        Pattern& p = drums("Jungle", "A chopped-up break: ratchet snare rolls, hats that thin out at random in the second bar.");
        addRow(p, Kick, "X.........X.....x.x.......x.....");
        addRow(p, Snare, "....X..r.g..X..g....X.g..R..X..g");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.?.?.?.?.?.?.?.?.");
        finish(p, 2, "Jungle");
    }
    {
        Pattern& p = drums("UK garage", "Shuffled two-step: skippy kicks, rim shots and off-beat hats.");
        addRow(p, Kick, "X......x..x.....X.........x.....", 24, 9);
        addRow(p, Snare, "....X.......X.......X.......X...", 24, 9);
        addRow(p, Hat, "..x...x...x...x...x...x...x..gx.", 24, 9);
        addRow(p, Rim, "...x..x....x..x....x..x....x....", 24, 9);
        finish(p, 2, "UK garage");
    }
    {
        Pattern& p = drums("Dubstep", "Half-time weight: kick, a snare on 3, sparse hats with one triplet roll.");
        addRow(p, Kick, "X.........x.....X.......x.x.....");
        addRow(p, Snare, "........X...............X.......");
        addRow(p, Clap, "........x...............x.......");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.x.x.x.x.x.R.x.x.");
        finish(p, 2, "Dubstep");
    }
    {
        Pattern& p = drums("Footwork", "Chicago footwork at 160: kicks in a three-against-four stutter under a steady clap.");
        addRow(p, Kick, "X..x..x.X..x..x.");
        addRow(p, Clap, "....X.......X...");
        addRow(p, Hat, "..x...x...x...xr");
        addRow(p, Rim, "x..x..x..x..x..x");
        finish(p, 1, "Footwork");
    }
    {
        Pattern& p = drums("Minimal techno", "A hypnotic loop: kick, a rim that wanders (some hits half the time) and a shaker that breathes.");
        addRow(p, Kick, "X...X...X...X...");
        addRow(p, Rim, "..x..?.x..?..x.?");
        addRow(p, Hat, "..x...x...x...x.");
        addRow(p, Shaker, "?g?g?g?g?g?g?g?g");
        addRow(p, Clap, "....h.......x...");
        finish(p, 1, "Minimal techno");
    }
    {
        Pattern& p = drums("Gabber", "Relentless hardcore: a pounding kick ending in a four-hit roll, off-beat hats. Try 180 bpm.");
        addRow(p, Kick, "X...X...X...X.Q.");
        addRow(p, Clap, "....X.......X...");
        addRow(p, OpenHat, "..X...X...X...X.");
        finish(p, 1, "Gabber");
    }
    {
        Pattern& p = drums("Industrial", "Clanging machinery: rolls on the clap, rim shots locked a minor third up and down.");
        addRow(p, Kick, "X..xX..xX..xX..x");
        addRow(p, Clap, "....X.r.....X..R");
        addRow(p, Rim, "..u...d...u...d.");
        addRow(p, Crash, "X...............");
        finish(p, 1, "Industrial");
    }

    cat = "Drums: around the world";
    {
        Pattern& p = drums("Dembow", "The reggaeton rhythm: steady kick, snare in the 3-3-2 pattern.");
        addRow(p, Kick, "X...X...X...X...");
        addRow(p, Snare, "...X..X....X..X.");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.");
        finish(p, 1, "Dembow");
    }
    {
        Pattern& p = drums("Afrobeat", "Two bars of interlocking kick, snare, hi-hat, shaker and cowbell. Try 110 bpm.");
        addRow(p, Kick, "X.....x...x.....X.....x.x.......");
        addRow(p, Snare, "....g...X..g.g......g...X..g..g.");
        addRow(p, Hat, "x.xxx.xxx.xxx.xxx.xxx.xxx.xxx.xx");
        addRow(p, OpenHat, ".x...x...x...x...x...x...x...x..");
        addRow(p, Shaker, "xgxgxgxgxgxgxgxgxgxgxgxgxgxgxgxg");
        addRow(p, Cowbell, "X.x.x.X.x.x.X.x.X.x.x.X.x.x.X.x.");
        finish(p, 2, "Afrobeat");
    }
    {
        Pattern& p = drums("Bossa nova", "The rim plays the bossa clave over a soft heartbeat kick and brushed hats.");
        addRow(p, Kick, "X..xX..xX..xX..xX..xX..xX..xX..x");
        addRow(p, Rim, "x..x..x...x..x....x..x...x..x...");
        addRow(p, Hat, "xgxgxgxgxgxgxgxgxgxgxgxgxgxgxgxg");
        finish(p, 2, "Bossa nova");
    }
    {
        Pattern& p = drums("Samba", "Busy carnival percussion: surdo kick, tambourine, snare and a cowbell 'agogo'.");
        addRow(p, Kick, "X..xX..xX..xX..x");
        addRow(p, Tamb, "xgxxxgxxxgxxxgxx");
        addRow(p, Snare, "x.gxx.gx.xgx.xg.");
        addRow(p, Cowbell, "X.x..x.x.x..x.x.");
        addRow(p, LowTom, "...X.......X....");
        finish(p, 1, "Samba");
    }
    {
        Pattern& p = drums("Son clave", "The 3-2 son clave on the rim with congas (the toms) and a cowbell on the beat.");
        addRow(p, Rim, "X.....x.....x.......x...x.......");
        addRow(p, HighTom, "..x.x...x.x...x...x.x...x.x...x.");
        addRow(p, LowTom, "......x.......x.......x.......x.");
        addRow(p, Cowbell, "x...x...x...x...x...x...x...x...");
        addRow(p, Kick, "...x..x....x..x....x..x....x..x.");
        finish(p, 2, "Son clave");
    }
    {
        Pattern& p = drums("One drop", "Reggae: kick and rim together on beat 3 only, swung hats.");
        addRow(p, Kick, "........X.......", 24, 8);
        addRow(p, Rim, "........X.......", 24, 8);
        addRow(p, Hat, "x.xgx.xgx.xgx.xg", 24, 8);
        finish(p, 1, "One drop");
    }
    {
        Pattern& p = drums("Second line", "New Orleans street parade: a rolling snare with ratchets over a march kick.");
        addRow(p, Kick, "X..x..X.....X...X..x..X...X.....");
        addRow(p, Snare, "x.gxg.x.g.xgx.g.x.gxg.x.r.xgX.g.");
        addRow(p, Crash, "......................X.........");
        finish(p, 2, "Second line");
    }

    cat = "Drums: odd meters";
    {
        Pattern& p = drums("Shuffle in 12/8", "A blues shuffle: four beats, each split in three (set the pattern's step to 1/8 to edit it).");
        addRow(p, Kick, "X.....X..x..", 48);
        addRow(p, Snare, "...X.....X..", 48);
        addRow(p, Ride, "x.xx.xx.xx.x", 48);
        finish(p, 1, "Shuffle in 12/8", 12, 8);
    }
    {
        Pattern& p = drums("Bembe in 12/8", "The Afro-Cuban 6/8 bell pattern, the 'mother rhythm', over shaker and low drum.");
        addRow(p, Cowbell, "X.x.xx.x.x.x", 48);
        addRow(p, Kick, "X.....X.....", 48);
        addRow(p, Shaker, "xgxxgxxgxxgx", 48);
        addRow(p, LowTom, "..x..x..x..x", 48);
        addRow(p, Rim, "...x.....x..", 48);
        finish(p, 1, "Bembe in 12/8", 12, 8);
    }
    {
        Pattern& p = drums("Five", "A 5/4 jazz feel: ride, a hi-hat foot on the backbeats and a kick that splits the bar 3 + 2.");
        addRow(p, Ride, "x..xx..xx..xx..xx..x");
        addRow(p, Pedal, "....x.......x.......");
        addRow(p, Kick, "X...........X.......");
        addRow(p, Snare, "......g.....g.....x.");
        finish(p, 1, "Five", 5, 4);
    }
    {
        Pattern& p = drums("Balkan 7/8", "Seven eighths grouped 2 + 2 + 3, quick-quick-slow, with a tambourine.");
        addRow(p, Kick, "X...x...X.....");
        addRow(p, Snare, "....X.......x.");
        addRow(p, Hat, "x.x.x.x.x.x.x.");
        addRow(p, Tamb, "xgxgxgxgxgxgxg");
        finish(p, 1, "Balkan 7/8", 7, 8);
    }
    {
        Pattern& p = drums("Polymeter 12 / 16 / 6", "Three bars where the kick repeats every 12 steps, the rim every 16 and the shaker every 6, "
                           "so they line up only at the start: listen to them drift.");
        const std::vector<bool> k = euclid(12, 5, 0), r = euclid(16, 7, 2), sh = euclid(6, 4, 1);
        for (uint32_t i = 0; i < 48; ++i) {
            if (k[i % 12]) p.events.push_back(stepNote(i % 12 == 0 ? 'X' : 'x', i * 24, Kick, 24));
            if (r[i % 16]) p.events.push_back(stepNote('x', i * 24, Rim, 24));
            if (sh[i % 6]) p.events.push_back(stepNote(i % 6 == 0 ? 'x' : 'g', i * 24, Shaker, 24));
            if (i % 8 == 4) p.events.push_back(stepNote('x', i * 24, Clap, 24));
        }
        finish(p, 3, "Polymeter 12/16/6");
    }

    cat = "Drums: wild (chance, ratchets, conditions)";
    {
        Pattern& p = drums("Living hi-hats", "A steady beat whose hi-hats use chance (dashed steps play half the time) and ratchets "
                           "(rolls), so no two bars are the same.");
        addRow(p, Kick, "X.....x...X.....");
        addRow(p, Snare, "....X.......X...");
        addRow(p, Hat, "x?x?x?r?x?x?x?Rx");
        addRow(p, OpenHat, "..............?.");
        finish(p, 1, "Living hi-hats");
    }
    {
        Pattern& p = drums("Glitch", "Almost everything is left to chance: kicks that come and go on alternate passes, ratchet bursts, "
                           "rim shots that answer each other, pitch-locked hits.");
        addRow(p, Kick, "X..?x.?.1..x?.2.");
        addRow(p, Snare, "....X..R....X.Qh");
        addRow(p, Hat, "?h?rh?h?R?h?h?Qh");
        addRow(p, Rim, "..u..h.p.d.q..u.");
        addRow(p, OpenHat, "h.......h.....h.");
        finish(p, 1, "Glitch");
    }
    {
        Pattern& p = drums("Call and response", "Conditions at work: the snare answers on pass 1, the clap on pass 2; on every fourth pass "
                           "the toms take over. Play it on a loop.");
        addRow(p, Kick, "X.....x.X.....x.");
        addRow(p, Snare, "....1.......1...");
        addRow(p, Clap, "....2.......2...");
        addRow(p, Hat, "x.x.x.x.x.x.x...");
        addRow(p, HighTom, "............4.4.");
        addRow(p, LowTom, ".............4.4");
        finish(p, 1, "Call and response");
    }
    {
        Pattern& p = drums("Either or", "Each fill is a coin toss: if the snare roll plays, the tom answer stays out, and the other way "
                           "round ('if the previous conditional step played / was skipped').");
        addRow(p, Kick, "X.....x...X.....");
        addRow(p, Snare, "....X.......X.?.");
        addRow(p, LowTom, "...............q");
        addRow(p, Hat, "x.x.x.x.x.x.x.x.");
        addRow(p, Crash, "...............p");
        finish(p, 1, "Either or");
    }
    {
        Pattern& p = drums("Blast beat", "Extreme metal: kick and snare trade sixteenths under a ride-crash wash.");
        addRow(p, Kick, "x.x.x.x.x.x.x.x.");
        addRow(p, Snare, ".x.x.x.x.x.x.x.x");
        addRow(p, Crash, "X.x.x.x.x.x.x.x.");
        finish(p, 1, "Blast beat");
    }
    {
        Pattern& p = drums("Machine gun", "Ratchets everywhere: quad-hit kicks, triplet snares, hats that roll in and out at random.");
        addRow(p, Kick, "Q...r...Q...r.R.");
        addRow(p, Snare, "....R.......R..Q");
        addRow(p, Hat, "r?R?r?Q?r?R?r?Qh");
        finish(p, 1, "Machine gun");
    }

    cat = "Lines";
    {
        Pattern& p = melodic("Bassline", "A two-bar octave-jumping bassline in C minor (low C2).");
        addLine(p, {36, 48, 36, 0, 36, 48, 39, 41, 36, 48, 36, 0, 43, 41, 39, 38}, 48, 70, 100);
        finish(p, 2, "Bassline");
    }
    {
        Pattern& p = melodic("Arpeggio", "C major and A minor broken chords in sixteenths, up then down.");
        addLine(p, {60, 64, 67, 72, 67, 64, 60, 64, 57, 60, 64, 69, 64, 60, 57, 60}, 24, 60, 90);
        finish(p, 1, "Arpeggio");
    }
    {
        Pattern& p = melodic("Chord stabs", "Off-beat chords (C minor 7 and F 7) for a pad or brass voice; some stabs play only half the time.");
        const uint32_t at[] = {48, 144, 240, 336, 432, 528, 624, 720};
        for (int i = 0; i < 8; ++i) {
            if (i < 4) chord(p, at[i], {60, 63, 67, 70}, 30, 92, i == 3 ? '?' : '.');
            else chord(p, at[i], {60, 63, 65, 69}, 30, 92, i == 7 ? '?' : '.');
        }
        finish(p, 2, "Chord stabs");
    }
    {
        Pattern& p = melodic("Walking bass", "A jazz walking line in quarter notes: C, F, G, C over two bars.");
        addLine(p, {36, 40, 43, 45, 41, 45, 48, 47, 43, 47, 50, 49, 48, 43, 40, 37}, 48, 85, 95, "...g...g...g...g");
        finish(p, 2, "Walking bass");
    }
    {
        Pattern& p = melodic("Funk bass", "Two bars of slap-style funk in E with ghost notes and an octave pop.");
        addLine(p, {40, 0, 40, 52, 0, 40, 0, 43, 0, 45, 0, 40, 52, 0, 47, 48, 40, 0, 40, 52, 0, 40, 0, 43, 45, 0, 47, 0, 48, 47, 45, 43},
                24, 70, 100, "X.gX.g.x.x.gX.xxX.gX.g.xx.x.Xggg");
        finish(p, 2, "Funk bass");
    }
    {
        Pattern& p = melodic("Italo octaves", "The eighties disco bass: octaves bouncing in sixteenths, C then F.");
        addLine(p, {36, 48, 36, 48, 36, 48, 36, 48, 36, 48, 36, 48, 36, 48, 36, 48, 41, 53, 41, 53, 41, 53, 41, 53, 43, 55, 43, 55, 43, 55, 43, 55},
                24, 50, 100, "X.x.X.x.X.x.X.x.X.x.X.x.X.x.X.x.");
        finish(p, 2, "Italo octaves");
    }
    {
        Pattern& p = melodic("Two-five-one", "Four bars of jazz harmony: D minor 9, G 13, then C major 9 held for two bars. A pad or "
                             "electric piano voice.");
        chord(p, 0, {50, 53, 57, 60, 64}, 380, 85);
        chord(p, 384, {43, 53, 59, 64, 69}, 380, 85);
        chord(p, 768, {48, 52, 55, 59, 62}, 760, 85);
        finish(p, 4, "Two-five-one");
    }
    {
        Pattern& p = melodic("Trap 808", "Long sub-bass notes for an 808-style voice in C minor, landing with the trap kick.");
        addLine(p, {36, 0, 0, 36, 0, 0, 36, 0, 34, 0, 0, 0, 39, 0, 41, 0}, 48, 95, 110);
        finish(p, 2, "Trap 808");
    }

    cat = "Lines: wild";
    {
        Pattern& p = melodic("Acid", "A squelchy sixteenth-note bassline: accents, notes with the filter locked open, notes that play "
                             "half the time and a ratchet. Best with a resonant filter.");
        addLine(p, {36, 36, 48, 36, 39, 36, 46, 36, 36, 43, 36, 48, 41, 36, 39, 46}, 24, 60, 90, "X.o.?.Xo.r?.X.o?");
        finish(p, 1, "Acid");
    }
    {
        Pattern& p = melodic("Dub chords", "A C minor 9 stab on the off-beats; the second plays on pass 2 only, the last half the time. "
                             "Pair it with the Rhythm matrices for echoey dub techno.");
        chord(p, 48, {48, 55, 58, 62, 63}, 20, 85);
        chord(p, 144, {48, 55, 58, 62, 63}, 20, 70, '2');
        chord(p, 240, {48, 55, 58, 62, 63}, 20, 85);
        chord(p, 336, {48, 55, 58, 62, 63}, 20, 80, '?');
        finish(p, 1, "Dub chords");
    }
    {
        Pattern& p = melodic("Berlin school", "A sixteenth-note sequencer loop in C minor; locked steps open the filter, so it pulses "
                             "and sweeps like a seventies modular.");
        addLine(p, {48, 55, 60, 63, 67, 63, 60, 55, 48, 55, 60, 65, 67, 65, 60, 55}, 24, 55, 90, "o..o..o..o..o.oo");
        finish(p, 1, "Berlin school");
    }
    {
        Pattern& p = melodic("Phase figure", "A 12-note figure in a 3/4 bar. Copy it to another pattern with 13 steps, or play it against "
                             "a 4/4 pattern, and the two drift apart and back.");
        addLine(p, {60, 67, 63, 70, 65, 67, 72, 63, 70, 65, 60, 67}, 24, 70, 90);
        finish(p, 1, "Phase figure", 3, 4);
    }
    {
        Pattern& p = melodic("Generative ambient", "Four bars of pentatonic notes that each play only some of the time, some on alternate "
                             "passes: it never repeats the same way. Long, soft notes for a pad; loop it.");
        addLine(p, {72, 0, 67, 0, 0, 74, 0, 69, 64, 0, 0, 76, 0, 67, 0, 0, 79, 0, 0, 72, 0, 62, 0, 0, 69, 0, 74, 0, 0, 67, 0, 60},
                48, 100, 70, "?.h..?.1?..h.2..?..h.?..2.h..1.?");
        for (auto& e : p.events) e.gate = std::min<uint32_t>(4 * 384 - e.tick, 160);
        finish(p, 4, "Generative ambient");
    }
    {
        Pattern& p = melodic("Pentatonic rain", "High, fast drops of C minor pentatonic: most notes have a chance, some fall as ratchets.");
        addLine(p, {84, 82, 79, 77, 75, 72, 70, 67, 84, 79, 82, 75, 77, 72, 70, 79, 87, 84, 82, 79, 77, 75, 79, 72, 70, 75, 77, 82, 79, 84, 75, 72},
                24, 40, 80, "X?h?r?h?x?R?h?h?X?h?r?h?x?h?R?h?");
        finish(p, 2, "Pentatonic rain");
    }
    {
        Pattern& p = melodic("Gamelan", "Interlocking parts in a pelog-like scale, with triplet ratchets like struck metal. A bell or "
                             "mallet voice.");
        addLine(p, {60, 63, 67, 68, 67, 63, 61, 63, 72, 68, 67, 63, 67, 68, 72, 75, 60, 61, 63, 67, 68, 67, 63, 61, 72, 0, 68, 67, 63, 0, 61, 60},
                24, 60, 90, "X..R...x.R..X..rX..R...x.R..X..r");
        finish(p, 2, "Gamelan");
    }
    {
        Pattern& p = melodic("Riff in 7/8", "A driving E-minor riff in seven eighths (2 + 2 + 3), for a bass or distorted voice.");
        addLine(p, {40, 40, 52, 40, 47, 40, 50, 40, 52, 40, 47, 50, 52, 55}, 24, 70, 100, "X.x.X.x.X.x.xx");
        finish(p, 1, "Riff in 7/8", 7, 8);
    }
    {
        Pattern& p = melodic("Chiptune", "An eight-bit arpeggio: C major then A minor in sixteenths, with quad ratchets for that "
                             "arcade trill.");
        addLine(p, {60, 64, 67, 72, 64, 67, 72, 76, 57, 60, 64, 69, 60, 64, 69, 72}, 24, 90, 95, "Q..R..Q.Q..R..QR");
        finish(p, 1, "Chiptune");
    }
    {
        Pattern& p = melodic("Minor-third ladder", "One note, moved by parameter locks: up and down in minor thirds. Change the note and "
                             "the whole ladder moves; works with any voice.");
        addLine(p, {60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60, 60}, 24, 60, 95, ".u.d.uu.d.ud.u.d");
        finish(p, 1, "Minor-third ladder");
    }
    return v;
}

// ---- randomizers ----
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 0x9E3779B9u) { if (s == 0) s = 1; next(); }
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double unit() { return (next() >> 8) / double(1u << 24); }
    bool chance(double p) { return unit() < p; }
    int range(int lo, int hi) { return lo + int(next() % uint32_t(hi - lo + 1)); }   // inclusive
};

void sortEvents(Pattern& p) {
    std::stable_sort(p.events.begin(), p.events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
}

} // namespace

const std::vector<StarterPattern>& starterPatterns() {
    static const std::vector<StarterPattern> p = buildPatterns();
    return p;
}

const std::vector<MatrixPreset>& matrixPresets() {
    static const std::vector<MatrixPreset> p = build();
    return p;
}

// ---------------------------------------------------------------- randomizers
Pattern randomDrums(uint32_t seed, int bars, int style) {
    Rng r(seed);
    Pattern p;
    bars = std::clamp(bars, 1, 8);
    style = std::clamp(style, 0, 2);
    const double busy = style == 0 ? 0.0 : style == 1 ? 1.0 : 0.6;
    // one bar's "feel", varied a little in each bar
    const bool halfTime = r.chance(style == 2 ? 0.35 : 0.15);
    const bool sixteenthHats = r.chance(0.3 + 0.4 * busy);
    const bool offbeatOpen = r.chance(0.4);
    const int perc = std::array<int, 5>{Rim, Shaker, Cowbell, Tamb, Clap}[size_t(r.range(0, 4))];
    const uint32_t swing = r.chance(0.3) ? uint32_t(r.range(4, 10)) : 0;
    std::array<double, 16> kickP{};
    for (int i = 0; i < 16; ++i)
        kickP[size_t(i)] = i == 0 ? 1.0 : i % 4 == 0 ? (halfTime && i == 8 ? 0.1 : 0.45) : i % 2 == 0 ? 0.22 + 0.1 * busy : 0.07 + 0.12 * busy;
    for (int b = 0; b < bars; ++b) {
        const uint32_t base = uint32_t(b) * 384;
        auto put = [&](int step, int key, char c) {
            const uint32_t late = (step % 2 == 1) ? swing : 0;
            p.events.push_back(stepNote(c, base + uint32_t(step) * 24 + late, key, 24 - late));
        };
        const bool last = b == bars - 1;
        for (int i = 0; i < 16; ++i) {
            const bool fill = last && i >= 12 && r.chance(0.35 + 0.3 * busy);
            // kick
            if (r.chance(kickP[size_t(i)]) && !(fill && i > 12)) put(i, Kick, i == 0 ? 'X' : 'x');
            // snare (backbeat, or beat 3 in half time) and ghosts
            const bool back = halfTime ? i == 8 : (i == 4 || i == 12);
            if (back) put(i, Snare, 'X');
            else if (fill) put(i, r.chance(0.5) ? Snare : (r.chance(0.5) ? HighTom : LowTom), style == 2 && r.chance(0.4) ? 'r' : 'x');
            else if (r.chance(0.05 + 0.12 * busy)) put(i, Snare, 'g');
            // hats
            const bool hatHere = i % 2 == 0 || sixteenthHats;
            if (offbeatOpen && i % 4 == 2 && r.chance(0.8)) put(i, OpenHat, 'x');
            else if (hatHere && r.chance(0.92)) put(i, Hat, i % 4 == 0 ? 'x' : (i % 2 == 1 ? 'g' : 'x'));
            // a percussion voice
            if (r.chance(0.04 + 0.2 * busy) && !back) put(i, perc, r.chance(0.5) ? 'g' : 'x');
        }
        if (b == 0 && r.chance(0.5)) put(0, Crash, style == 0 ? 'f' : 'x');
    }
    // style 2: throw in the tricks
    if (style == 2)
        for (auto& e : p.events) {
            if (e.a == Kick && e.tick % 384 == 0) continue;           // keep the downbeat solid
            const double x = r.unit();
            if (x < 0.18) e.chance = uint8_t(r.chance(0.5) ? 50 : 25);
            else if (x < 0.28) e.ratchet = uint8_t(r.range(2, 4));
            else if (x < 0.36) { e.cond = TrackEvent::Every; e.condB = 2; e.condA = uint8_t(r.range(1, 2)); }
            else if (x < 0.40) e.locks[0] = {uint8_t(ModSlot::Pitch), int8_t(r.chance(0.5) ? 25 : -25)};
        }
    // two notes of one key on one tick: keep the first
    sortEvents(p);
    std::vector<TrackEvent> keep;
    for (const auto& e : p.events) {
        bool dup = false;
        for (const auto& k : keep) dup = dup || (k.tick == e.tick && k.a == e.a);
        if (!dup) keep.push_back(e);
    }
    p.events = keep;
    p.bars = bars;
    p.name = style == 0 ? "Random steady" : style == 1 ? "Random busy" : "Random broken";
    return p;
}

const std::vector<std::string>& randomScaleNames() {
    static const std::vector<std::string> n = {"Minor pentatonic", "Major pentatonic", "Major", "Natural minor", "Dorian", "Phrygian",
                                               "Harmonic minor", "Blues", "Whole tone", "Diminished"};
    return n;
}

Pattern randomLine(uint32_t seed, int bars, int root, int scale, int style) {
    static const std::vector<std::vector<int>> scales = {
        {0, 3, 5, 7, 10}, {0, 2, 4, 7, 9}, {0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10},
        {0, 1, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 8, 11}, {0, 3, 5, 6, 7, 10}, {0, 2, 4, 6, 8, 10}, {0, 2, 3, 5, 6, 8, 9, 11}};
    Rng r(seed);
    Pattern p;
    bars = std::clamp(bars, 1, 8);
    root = ((root % 12) + 12) % 12;
    const auto& sc = scales[size_t(std::clamp(scale, 0, int(scales.size()) - 1))];
    style = std::clamp(style, 0, 3);
    const int base = (style == 0 ? 36 : style == 3 ? 48 : 60) + root;
    auto degree = [&](int d) {                    // scale degree (any integer) -> key
        const int n = int(sc.size());
        const int oct = d >= 0 ? d / n : -((-d + n - 1) / n);
        return base + oct * 12 + sc[size_t(d - oct * n)];
    };
    const uint32_t len = uint32_t(bars) * 384;
    if (style == 3) {                             // chords: a few per bar, stacked in thirds of the scale
        int deg = 0;
        for (uint32_t t = 0; t < len;) {
            const uint32_t dur = std::array<uint32_t, 4>{96, 192, 192, 384}[size_t(r.range(0, 3))];
            const uint32_t d = std::min(dur, len - t);
            const int voices = r.range(3, 4);
            for (int v = 0; v < voices; ++v) {
                TrackEvent e = stepNote('.', t, degree(deg + 2 * v), d - std::min<uint32_t>(d / 8, 12));
                e.b = uint8_t(r.range(70, 95));
                p.events.push_back(e);
            }
            deg = std::array<int, 6>{0, 3, 4, 5, -2, 2}[size_t(r.range(0, 5))];
            t += d;
        }
    } else {
        const uint32_t step = style == 2 ? 24 : (r.chance(0.5) ? 24 : 48);
        const double rest = style == 0 ? 0.3 : style == 1 ? 0.25 : 0.05;
        int deg = 0, dir = 1;
        std::vector<int> arp = {0, 2, 4, 7};
        if (r.chance(0.5)) arp.push_back(9);
        int ai = 0;
        for (uint32_t t = 0; t < len; t += step) {
            const bool down = t % 96 == 0;
            if (!down && r.chance(rest)) continue;
            int key;
            if (style == 2) {                     // arpeggio: up and down a chord, the chord moving each bar
                if (t % 384 == 0) deg = std::array<int, 5>{0, 3, 4, 5, -2}[size_t(r.range(0, 4))];
                key = degree(deg + arp[size_t(ai)]);
                ai += dir;
                if (ai >= int(arp.size()) || ai < 0) { dir = -dir; ai += 2 * dir; ai = std::clamp(ai, 0, int(arp.size()) - 1); }
            } else if (style == 0) {              // bass: mostly the root, octave jumps, passing notes
                const double x = r.unit();
                key = x < 0.45 || t % 384 == 0 ? degree(0) : x < 0.65 ? degree(0) + 12 : degree(r.range(-2, 4));
            } else {                              // melody: a random walk, small steps more likely
                const int jump = std::array<int, 7>{-2, -1, -1, 0, 1, 1, 2}[size_t(r.range(0, 6))];
                deg = std::clamp(deg + jump + (r.chance(0.08) ? (r.chance(0.5) ? 4 : -4) : 0), -3, 9);
                key = degree(deg);
            }
            TrackEvent e = stepNote(down ? 'x' : (r.chance(0.2) ? 'g' : 'x'), t, key,
                                    std::max<uint32_t>(6, step * uint32_t(r.range(45, 95)) / 100));
            if (down && r.chance(0.3)) e.b = 115;
            p.events.push_back(e);
        }
    }
    sortEvents(p);
    p.bars = bars;
    p.name = std::array<const char*, 4>{"Random bass", "Random melody", "Random arpeggio", "Random chords"}[size_t(style)];
    return p;
}

void mutatePattern(Pattern& p, uint32_t seed, int percent) {
    if (p.empty()) return;
    Rng r(seed);
    const double amt = std::clamp(percent, 1, 100) / 100.0;
    const uint32_t len = std::max<uint32_t>(1, Sequence::ticksPerBar(p.beatsPerBar, p.beatUnit) * uint32_t(p.bars));
    std::vector<int> keys;
    for (const auto& e : p.events) if (e.kind == TrackEvent::Note && std::find(keys.begin(), keys.end(), e.a) == keys.end()) keys.push_back(e.a);
    if (keys.empty()) return;
    std::vector<TrackEvent> out;
    for (auto e : p.events) {
        if (e.kind != TrackEvent::Note || !r.chance(amt)) { out.push_back(e); continue; }
        const double x = r.unit();
        if (x < 0.3) continue;                                                     // dropped
        if (x < 0.6) {                                                             // moved a step
            const int to = int(e.tick) + (r.chance(0.5) ? 24 : -24);
            if (to >= 0 && uint32_t(to) + e.gate <= len) e.tick = uint32_t(to);
        } else if (x < 0.85) e.b = uint8_t(std::clamp(int(e.b) + r.range(-40, 30), 20, 127));   // new velocity
        else e.a = uint8_t(keys[size_t(r.range(0, int(keys.size()) - 1))]);       // another of its rows
        out.push_back(e);
    }
    const int adds = std::max(1, int(p.events.size() * amt * 0.4));
    for (int i = 0; i < adds; ++i) {                                               // new notes on the pattern's own rows
        const uint32_t steps = len / 24;
        TrackEvent e = stepNote(r.chance(0.3) ? 'g' : 'x', uint32_t(r.range(0, int(steps) - 1)) * 24, keys[size_t(r.range(0, int(keys.size()) - 1))], 24);
        out.push_back(e);
    }
    p.events.clear();
    for (const auto& e : out) {                                                    // one note per key and tick
        bool dup = false;
        for (const auto& k : p.events) dup = dup || (k.kind == TrackEvent::Note && e.kind == TrackEvent::Note && k.tick == e.tick && k.a == e.a);
        if (!dup) p.events.push_back(e);
    }
    sortEvents(p);
}

void sprinklePattern(Pattern& p, uint32_t seed) {
    Rng r(seed);
    for (auto& e : p.events) {
        if (e.kind != TrackEvent::Note) continue;
        const double x = r.unit();
        if (x < 0.2) e.chance = uint8_t(std::array<int, 3>{75, 50, 25}[size_t(r.range(0, 2))]);
        else if (x < 0.3) e.ratchet = uint8_t(r.range(2, 4));
        else if (x < 0.38) { e.cond = TrackEvent::Every; e.condB = uint8_t(r.chance(0.6) ? 2 : 4); e.condA = uint8_t(r.range(1, e.condB)); }
    }
}

ModMatrix randomMatrix(uint32_t seed, int wildness) {
    Rng r(seed);
    wildness = std::clamp(wildness, 0, 2);
    ModMatrix m;
    // Tempo LFOs and step lanes, always set up (only used if a route picks them)
    const int shapes[] = {SyncLfo::Sine, SyncLfo::Triangle, SyncLfo::SawUp, SyncLfo::SawDown, SyncLfo::Square, SyncLfo::SampleHold};
    for (auto& l : m.lfo) {
        l.division = wildness == 0 ? r.range(0, 8) : r.range(wildness == 2 ? 5 : 2, kSyncDivisions - 1);
        l.shape = shapes[r.range(0, wildness == 0 ? 3 : 5)];
        l.retrigger = r.chance(0.2 + 0.15 * wildness);
    }
    for (auto& ln : m.lane) {
        ln.length = r.chance(0.3 * wildness) ? r.range(5, 15) : std::array<int, 3>{8, 12, 16}[size_t(r.range(0, 2))];
        ln.division = std::array<int, 5>{Eighth, Sixteenth, EighthTriplet, Sixteenth, ThirtySecond}[size_t(r.range(0, wildness == 2 ? 4 : 3))];
        ln.glide = r.chance(0.3);
        for (int i = 0; i < StepLane::kSteps; ++i) ln.step[size_t(i)] = i < ln.length ? r.range(-100, 100) : 0;
    }
    const int sources[] = {ModSlot::Lfo3, ModSlot::Lfo4, ModSlot::LaneA, ModSlot::LaneB, ModSlot::Velocity, ModSlot::Random,
                           ModSlot::Key, ModSlot::Aftertouch};
    const int dests[] = {ModSlot::Cutoff, ModSlot::Cutoff, ModSlot::Resonance, ModSlot::ElementLevel, ModSlot::Pan, ModSlot::TremoloDepth,
                         ModSlot::VibratoDepth, ModSlot::Feedback, ModSlot::OpLevel, ModSlot::Pitch};
    const int nRoutes = r.range(2, 3 + 2 * wildness);
    bool pitchLane = false;
    for (int i = 0; i < nRoutes; ++i) {
        ModSlot s;
        s.source = sources[r.range(0, i == 0 ? 3 : 7)];                         // the first route always moves in time
        s.dest = dests[r.range(0, wildness == 0 ? 8 : 9)];
        const int lo = wildness == 0 ? 20 : wildness == 1 ? 35 : 50, hi = wildness == 0 ? 50 : wildness == 1 ? 80 : 100;
        s.amount = r.range(lo, hi) * (r.chance(0.25) ? -1 : 1);
        s.curve = r.range(0, ModSlot::NumCurves - 1);
        s.smooth = r.chance(0.4) ? r.range(5, 120) : 0;
        if (s.dest == ModSlot::Pitch) {
            if ((s.source == ModSlot::LaneA || s.source == ModSlot::LaneB) && !pitchLane) {
                // a pitch lane in minor thirds and octaves (100% = an octave, so steps of 25 land on notes)
                auto& ln = m.lane[s.source == ModSlot::LaneA ? 0 : 1];
                for (int k = 0; k < ln.length; ++k) ln.step[size_t(k)] = 25 * r.range(-4, 4);
                ln.glide = false;
                s.amount = 100; s.curve = ModSlot::Linear; s.smooth = 0;
                pitchLane = true;
            } else s.amount = r.range(1, wildness == 2 ? 8 : 3) * (r.chance(0.5) ? -1 : 1);   // a little drift
        }
        m.slot[size_t(i)] = s;
    }
    return m;
}

} // namespace evk
