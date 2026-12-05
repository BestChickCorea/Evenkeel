// SPDX-License-Identifier: AGPL-3.0-or-later
#include "VoiceParams.h"
#include "Modulation.h"
#include "WmWaves.h"
#include "Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace evk {

namespace {
using S = ParamDef::Scope;
using E = ParamDef::Enc;
using V = ParamDef::Show;
constexpr int C = 234;             // FM element common block
constexpr int FB[2] = {260, 285};  // filter blocks (25 bytes each)
constexpr int FC = 310;            // filter common

// job names (Edit tab pages), in SY77 order: voice common first, then FM element jobs 1-8
const char* J_ELEMENT = "Element level and key range";
const char* J_CTRL    = "Voice controllers";
const char* J_PORTA   = "Voice pitch, portamento, volume";
const char* J_FX      = "Effects";
const char* J_ALG     = "1 Algorithm and inputs";
const char* J_OSC     = "2 Oscillator";
const char* J_EG      = "3 Envelope";
const char* J_OUT     = "4 Output level and scaling";
const char* J_SENS    = "5 Sensitivity";
const char* J_LFO     = "6 LFO";
const char* J_PEG     = "7 Pitch envelope";
const char* J_FILT    = "8 Filters";
// sample (WM) element jobs 1-7 and the drum set's keys
const char* J_SWAVE   = "Sample 1 Wave";
const char* J_SEG     = "Sample 2 Envelope";
const char* J_SOUT    = "Sample 3 Output scaling";
const char* J_SSENS   = "Sample 4 Sensitivity";
const char* J_SLFO    = "Sample 5 LFO";
const char* J_SPEG    = "Sample 6 Pitch envelope";
const char* J_SFILT   = "Sample 7 Filters";
const char* J_DRUM    = "Drum keys";
// multis (edited in the Song tab, not the Edit tab)
const char* J_MULTI   = "Multi parts";
const char* J_MFX     = "Multi effects";

struct B {   // tiny builder so the table below reads like a list
    std::vector<ParamDef> v;
    ParamDef& add(std::string id, std::string name, std::string label, const char* job, std::string section,
                  S scope, int op, int offset, int min, int max, V show = V::Plain, E enc = E::U) {
        ParamDef p;
        p.id = std::move(id); p.name = std::move(name); p.label = std::move(label); p.job = job; p.section = std::move(section);
        p.scope = scope; p.op = op; p.offset = offset; p.min = min; p.max = max; p.show = show; p.enc = enc;
        v.push_back(std::move(p));
        return v.back();
    }
};
ParamDef& choice(ParamDef& p, std::vector<std::string> c) { p.show = V::Choice; p.choices = std::move(c); return p; }
ParamDef& field(ParamDef& p, int shift, int bits) { p.shift = shift; p.bits = bits; return p; }
ParamDef& card(ParamDef& p, const char* group) { p.group = group; return p; }

std::vector<ParamDef> build() {
    B b;
    const std::vector<std::string> offOn {"Off", "On"};
    const std::vector<std::string> lfoWaves {"Triangle", "Saw down", "Saw up", "Square", "Sine", "Sample & hold"};
    const std::vector<std::string> subWaves {"Triangle", "Saw down", "Square", "Sample & hold"};
    const std::vector<std::string> ranges {"8 octaves", "2 octaves", "1 octave", "1/2 octave"};   // (measured on the hardware, 0.27)
    const std::vector<std::string> controls {"Envelope", "LFO", "Envelope + velocity"};
    const std::vector<std::string> sources {"Off", "Previous operator", "Sample element", "Register 1", "Register 2", "Register 3",
                                            "Feedback 1", "Feedback 2", "Feedback 3", "Accumulator", "Noise", "(11)", "(12)", "(13)", "(14)", "(15)"};
    std::vector<std::string> waves;
    for (int i = 1; i <= 16; ++i) waves.push_back(std::to_string(i));

    // ---------------- Voice-tab core controls first (stable ids from build 0.7) ----------------
    card(b.add("lfoSpeed", "LFO speed", "Speed", J_LFO, "Main LFO", S::Element, 0, C + 13, 0, 99, V::LfoHz), "Main LFO");
    card(b.add("lfoDelay", "LFO delay", "Delay", J_LFO, "Main LFO", S::Element, 0, C + 14, 0, 99, V::DelaySec), "Main LFO");
    card(choice(b.add("lfoWave", "LFO wave", "Wave", J_LFO, "Main LFO", S::Element, 0, C + 18, 0, 5), lfoWaves), "Main LFO");
    card(b.add("lfoPmd", "LFO pitch depth", "Pitch depth", J_LFO, "Main LFO", S::Element, 0, C + 15, 0, 127), "Main LFO");
    card(b.add("lfoAmd", "LFO amplitude depth", "Amp depth", J_LFO, "Main LFO", S::Element, 0, C + 16, 0, 127), "Main LFO");
    card(b.add("lfoFmd", "LFO filter depth", "Filter depth", J_LFO, "Main LFO", S::Element, 0, C + 17, 0, 127), "Main LFO");
    // manual says 0-99; the disks hold up to 127, so keep the full byte range
    card(b.add("subSpeed", "Sub LFO speed", "Speed", J_LFO, "Sub LFO", S::Element, 0, C + 22, 0, 127, V::SubLfoHz), "Sub LFO");
    card(b.add("subPmd", "Sub LFO pitch depth", "Pitch depth", J_LFO, "Sub LFO", S::Element, 0, C + 25, 0, 127), "Sub LFO");
    card(b.add("pegL0", "Pitch envelope start level", "Level 0", J_PEG, "Envelope", S::Element, 0, C + 5, -64, 63, V::Signed, E::Off64), "Pitch envelope");
    card(b.add("pegR1", "Pitch envelope rate 1", "Rate 1", J_PEG, "Envelope", S::Element, 0, C + 1, 0, 63), "Pitch envelope");
    card(choice(b.add("pegRange", "Pitch envelope range", "Range", J_PEG, "Range and response", S::Element, 0, C + 10, 0, 3), ranges), "Pitch envelope");
    card(choice(b.add("f1Type", "Filter 1 type", "Type", J_FILT, "Filter 1", S::Element, 0, FB[0] + 0, 0, 2), {"Off", "Low-pass", "High-pass"}), "Filter 1");
    card(b.add("f1Cutoff", "Filter 1 cutoff", "Cutoff", J_FILT, "Filter 1", S::Element, 0, FB[0] + 1, 0, 127, V::CutoffHz), "Filter 1");
    card(choice(b.add("f1Control", "Filter 1 moved by", "Moved by", J_FILT, "Filter 1", S::Element, 0, FB[0] + 2, 0, 2), controls), "Filter 1");
    card(b.add("f1Rate1", "Filter 1 envelope rate 1", "EG rate 1", J_FILT, "Filter 1 envelope", S::Element, 0, FB[0] + 3, 0, 63), "Filter 1");
    card(b.add("f1Level1", "Filter 1 envelope level 1", "EG level 1", J_FILT, "Filter 1 envelope", S::Element, 0, FB[0] + 10, -64, 63, V::Signed, E::Off64), "Filter 1");
    card(b.add("resonance", "Resonance", "Resonance", J_FILT, "Both filters", S::Element, 0, FC + 0, 0, 99), "Filter 1");
    card(choice(b.add("f2Type", "Filter 2 type", "Type", J_FILT, "Filter 2", S::Element, 0, FB[1] + 0, 0, 1), {"Off", "Low-pass"}), "Filter 2");
    card(b.add("f2Cutoff", "Filter 2 cutoff", "Cutoff", J_FILT, "Filter 2", S::Element, 0, FB[1] + 1, 0, 127, V::CutoffHz), "Filter 2");
    card(b.add("filterVel", "Filter velocity sensitivity", "Velocity", J_FILT, "Both filters", S::Element, 0, FC + 1, -7, 7, V::Signed, E::Sm3), "Filter 2");
    card(b.add("elementLevel", "Element level", "Level", J_ELEMENT, "Level and tuning", S::Switch, 0, 0, 0, 127), "Filter 2");
    for (int op = 6; op >= 1; --op) {
        const std::string o = "op" + std::to_string(op), on = "Operator " + std::to_string(op), g = on, sec = on;
        static const char* groups[] = {"", "Operator 1", "Operator 2", "Operator 3", "Operator 4", "Operator 5", "Operator 6"};
        card(b.add(o + "Level", on + " output level", "Level", J_OUT, sec, S::Operator, op, 27, 0, 127), groups[op]);
        card(b.add(o + "Coarse", on + " coarse frequency", "Coarse", J_OSC, sec, S::Operator, op, 37, 0, 31, V::Coarse), groups[op]);
        card(b.add(o + "Fine", on + " fine frequency", "Fine", J_OSC, sec, S::Operator, op, 38, 0, 99, V::FinePct), groups[op]);
        card(b.add(o + "Detune", on + " detune", "Detune", J_OSC, sec, S::Operator, op, 26, -15, 15, V::Detune, E::Sm4), groups[op]);
        card(choice(b.add(o + "Wave", on + " wave", "Wave", J_OSC, sec, S::Operator, op, 23, 0, 15), waves), groups[op]);
        card(b.add(o + "Attack", on + " envelope rate 1 (attack)", "Rate 1", J_EG, sec, S::Operator, op, 0, 0, 63), groups[op]);
        card(b.add(o + "Release", on + " envelope release rate 1", "Release 1", J_EG, sec, S::Operator, op, 4, 0, 63), groups[op]);
    }

    // ---------------- everything else (Edit tab) ----------------
    // Element level block (voice common job: element switches)
    b.add("elDetune", "Element detune", "Detune", J_ELEMENT, "Level and tuning", S::Switch, 0, 1, -7, 7, V::Signed, E::Sm3);
    b.add("elShift", "Element note shift", "Note shift", J_ELEMENT, "Level and tuning", S::Switch, 0, 2, -64, 63, V::Signed, E::Off64);
    b.add("elNoteLo", "Element lowest note", "Lowest note", J_ELEMENT, "Key and velocity range", S::Switch, 0, 3, 0, 127, V::Note);
    b.add("elNoteHi", "Element highest note", "Highest note", J_ELEMENT, "Key and velocity range", S::Switch, 0, 4, 0, 127, V::Note);
    b.add("elVelLo", "Element lowest velocity", "Lowest velocity", J_ELEMENT, "Key and velocity range", S::Switch, 0, 5, 1, 127);
    b.add("elVelHi", "Element highest velocity", "Highest velocity", J_ELEMENT, "Key and velocity range", S::Switch, 0, 6, 1, 127);
    b.add("elPan", "Element dynamic pan", "Dynamic pan", J_ELEMENT, "Pan and outputs", S::Switch, 0, 7, 0, 95, V::PanMemory);
    choice(field(b.add("elMicro", "Element micro tuning", "Micro tuning", J_ELEMENT, "Pan and outputs", S::Switch, 0, 8, 0, 1), 0, 1), offOn);
    choice(field(b.add("elOut1", "Element to output group 1", "Output 1", J_ELEMENT, "Pan and outputs", S::Switch, 0, 8, 0, 1), 1, 1), offOn);
    choice(field(b.add("elOut2", "Element to output group 2", "Output 2", J_ELEMENT, "Pan and outputs", S::Switch, 0, 8, 0, 1), 2, 1), offOn);

    // Voice controllers (voice common job 12)
    b.add("vBend", "Pitch wheel range", "Wheel range", J_CTRL, "Pitch bend", S::Common, 0, 40, 0, 12);
    b.add("vAtBend", "Aftertouch pitch bend", "Aftertouch bend", J_CTRL, "Pitch bend", S::Common, 0, 41, -12, 12, V::Signed, E::Sm4);
    const struct { const char* id; const char* name; const char* label; int a; int d; const char* sec; const char* dlabel; } ctl[] = {
        {"vPm", "Vibrato", "Vibrato", 42, 43, "Modulation", "depth"}, {"vAm", "Tremolo", "Tremolo", 44, 45, "Modulation", "depth"},
        {"vFm", "Filter modulation", "Filter mod", 46, 47, "Modulation", "depth"}, {"vPanLfo", "Pan LFO", "Pan LFO", 48, 49, "Pan", "depth"},
        {"vCutoff", "Brightness (cutoff)", "Brightness", 50, 51, "Other", "depth"}, {"vPanBias", "Pan position", "Pan position", 52, 53, "Pan", "depth"},
        {"vEgBias", "EG bias", "EG bias", 54, 55, "Other", "depth"}, {"vVol", "Volume", "Volume", 56, 57, "Other", "lowest"}};
    for (auto& c : ctl) {
        b.add(std::string(c.id) + "Src", std::string(c.name) + " controller", std::string(c.label) + " by", J_CTRL, c.sec, S::Common, 0, c.a, 0, 121, V::Controller);
        b.add(std::string(c.id) + "Amt", std::string(c.name) + " " + c.dlabel, std::string(c.label) + " " + c.dlabel, J_CTRL, c.sec, S::Common, 0, c.d, 0, 127);
    }
    // Voice common: micro tuning, random pitch, portamento, volume
    {
        std::vector<std::string> tunings;
        for (int i = 0; i <= 67; ++i) tunings.push_back(microTuningName(i) + (microTuningKnown(i) || i >= 66 ? "" : " (as equal)"));
        choice(b.add("vMicro", "Micro tuning table", "Micro tuning", J_PORTA, "Pitch", S::Common, 0, 58, 0, 67), tunings);
    }
    b.add("vRandom", "Random pitch", "Random pitch", J_PORTA, "Pitch", S::Common, 0, 59, 0, 7);
    choice(b.add("vPortaMode", "Portamento mode (mono voices)", "Portamento", J_PORTA, "Portamento", S::Common, 0, 60, 0, 1), {"Fingered", "Full time"});
    b.add("vPortaTime", "Portamento time", "Time", J_PORTA, "Portamento", S::Common, 0, 61, 0, 127);
    b.add("vVolume", "Voice volume", "Volume", J_PORTA, "Volume", S::Common, 0, 63, 0, 127);

    // Effects (Voice common job 10): bytes 11-39
    {
        std::vector<std::string> modTypes, revTypes;
        for (int t = 0; t < fxTypeCount(false); ++t) modTypes.push_back(std::to_string(t) + " " + fxTypeName(false, t));
        for (int t = 0; t < fxTypeCount(true); ++t) revTypes.push_back(std::to_string(t) + " " + fxTypeName(true, t));
        card(choice(b.add("fxMode", "Effect mode", "Mode", J_FX, "Routing", S::Common, 0, 11, 0, 3),
                    {"Off", "1: two chains", "2: Rev 1+2 on group 1", "3: Mod 1 L + Mod 2 R into Revs"}), "Effects");
        choice(b.add("fxMix1", "Stereo mix 1 (dry group 1 added)", "Stereo mix 1", J_FX, "Routing", S::Common, 0, 38, 0, 1), offOn);
        choice(b.add("fxMix2", "Stereo mix 2 (dry group 2 added)", "Stereo mix 2", J_FX, "Routing", S::Common, 0, 39, 0, 1), offOn);
        const char* unitName[4] = {"Modulation effect 1", "Modulation effect 2", "Reverb effect 1", "Reverb effect 2"};
        const char* unitId[4] = {"mod1", "mod2", "rev1", "rev2"};
        for (int u = 0; u < 4; ++u) {
            const bool rev = u >= 2;
            const int base = effectByteOffset(u);
            const std::string id = unitId[u], un = unitName[u];
            auto& t = choice(b.add(id + "Type", un + " type", "Type", J_FX, un, S::Common, 0, base, 0, rev ? 40 : 4), rev ? revTypes : modTypes);
            auto& bal = b.add(id + "Bal", un + " balance (processed sound)", "Balance", J_FX, un, S::Common, 0, base + 1, 0, 100, V::Percent);
            b.add(id + "Lvl", un + " output level", "Level", J_FX, un, S::Common, 0, base + 2, 0, 100, V::Percent);
            if (u == 0 || u == 2) { card(t, "Effects"); card(bal, "Effects"); }
            for (int i = 0; i < (rev ? 3 : 4); ++i) {
                auto& q = b.add(id + "P" + std::to_string(i + 1), un + " parameter " + std::to_string(i + 1), "Parameter " + std::to_string(i + 1),
                                J_FX, un, S::Common, 0, base + 3 + i, 0, 127, V::FxParam);
                q.fx = u; q.fxIndex = i;
                if (u == 2 && i == 0) card(q, "Effects");
            }
        }
    }

    for (int op = 6; op >= 1; --op) {
        const std::string o = "op" + std::to_string(op), on = "Operator " + std::to_string(op), sec = on;
        // 1 Algorithm and inputs (input sources and the accumulator are MIDI-only on the SY77; levels are on the panel)
        choice(field(b.add(o + "In1", on + " input 1 source", "Input 1 from", J_ALG, sec, S::Operator, op, 19, 0, 15), 0, 4), sources);
        field(b.add(o + "In1Lvl", on + " input 1 level", "Input 1 level", J_ALG, sec, S::Operator, op, 21, 0, 7), 0, 3);
        choice(field(b.add(o + "In2", on + " input 2 source", "Input 2 from", J_ALG, sec, S::Operator, op, 19, 0, 15), 4, 4), sources);
        field(b.add(o + "In2Lvl", on + " input 2 level", "Input 2 level", J_ALG, sec, S::Operator, op, 21, 0, 7), 3, 3);
        choice(field(b.add(o + "Store", on + " output stored for feedback", "Stores to", J_ALG, sec, S::Operator, op, 20, 0, 3), 0, 2),
               {"Nothing", "Register / feedback 1", "Register / feedback 2", "Register / feedback 3"});
        choice(field(b.add(o + "AccIn", on + " output into the accumulator", "To accumulator", J_ALG, sec, S::Operator, op, 20, 0, 3), 2, 2),
               {"No", "Yes", "(2)", "(3)"});
        choice(field(b.add(o + "AccKeep", on + " keeps the accumulator", "Keeps accumulator", J_ALG, sec, S::Operator, op, 20, 0, 1), 4, 1), {"No", "Yes"});
        // 2 Oscillator
        choice(field(b.add(o + "FreqMode", on + " frequency mode", "Mode", J_OSC, sec, S::Operator, op, 24, 0, 1), 0, 1), {"Ratio", "Fixed"});
        choice(field(b.add(o + "Sync", on + " phase sync", "Phase sync", J_OSC, sec, S::Operator, op, 25, 0, 1), 7, 1), offOn);
        field(b.add(o + "Phase", on + " initial phase", "Initial phase", J_OSC, sec, S::Operator, op, 25, 0, 127, V::Phase127), 0, 7);
        // 3 Envelope
        b.add(o + "Hold", on + " envelope key-on delay", "Delay", J_EG, sec, S::Operator, op, 13, 0, 63, V::Hold, E::Rev63);   // stored 63-value
        b.add(o + "R2", on + " envelope rate 2", "Rate 2", J_EG, sec, S::Operator, op, 1, 0, 63);
        b.add(o + "R3", on + " envelope rate 3", "Rate 3", J_EG, sec, S::Operator, op, 2, 0, 63);
        b.add(o + "R4", on + " envelope rate 4", "Rate 4", J_EG, sec, S::Operator, op, 3, 0, 63);
        b.add(o + "L0", on + " envelope level 0 (start)", "Level 0", J_EG, sec, S::Operator, op, 14, 0, 63);
        b.add(o + "L1", on + " envelope level 1", "Level 1", J_EG, sec, S::Operator, op, 6, 0, 63);
        b.add(o + "L2", on + " envelope level 2", "Level 2", J_EG, sec, S::Operator, op, 7, 0, 63);
        b.add(o + "L3", on + " envelope level 3", "Level 3", J_EG, sec, S::Operator, op, 8, 0, 63);
        b.add(o + "L4", on + " envelope level 4", "Level 4", J_EG, sec, S::Operator, op, 9, 0, 63);
        b.add(o + "RR2", on + " envelope release rate 2", "Release 2", J_EG, sec, S::Operator, op, 5, 0, 63);
        b.add(o + "RL1", on + " envelope release level 1", "Release level 1", J_EG, sec, S::Operator, op, 10, 0, 63);
        b.add(o + "RL2", on + " envelope release level 2", "Release level 2", J_EG, sec, S::Operator, op, 11, 0, 63);
        choice(b.add(o + "Loop", on + " envelope loop point", "Loop point", J_EG, sec, S::Operator, op, 12, 0, 3), {"S1", "S2", "S3", "S4 (hold)"});
        b.add(o + "RateScale", on + " envelope rate scaling", "Rate scaling", J_EG, sec, S::Operator, op, 15, -7, 7, V::Signed, E::Sm3);
        // 4 Output level and scaling
        b.add(o + "Corr", on + " output level correction", "Correction", J_OUT, sec, S::Operator, op, 22, 0, 7);
        for (int k = 0; k < 4; ++k) {
            b.add(o + "Bp" + std::to_string(k + 1), on + " break point " + std::to_string(k + 1), "Break point " + std::to_string(k + 1),
                  J_OUT, sec, S::Operator, op, 28 + k, 0, 127, V::Note);
            b.add(o + "Off" + std::to_string(k + 1), on + " break point " + std::to_string(k + 1) + " offset", "Offset " + std::to_string(k + 1),
                  J_OUT, sec, S::Operator, op, 32 + k, -128, 127, V::Signed, E::Off128);
        }
        // 5 Sensitivity
        b.add(o + "Vel", on + " velocity sensitivity", "Velocity", J_SENS, sec, S::Operator, op, 17, -7, 7, V::Signed, E::Sm3);
        choice(b.add(o + "RateVel", on + " rate velocity", "Rate velocity", J_SENS, sec, S::Operator, op, 36, 0, 1), offOn);
        b.add(o + "Ams", on + " amplitude modulation sensitivity", "AMod sens", J_SENS, sec, S::Operator, op, 16, 0, 7);
        field(b.add(o + "Pms", on + " pitch modulation sensitivity", "PMod sens", J_SENS, sec, S::Operator, op, 24, 0, 7), 2, 3);
        choice(field(b.add(o + "Peg", on + " pitch envelope on", "Pitch EG", J_SENS, sec, S::Operator, op, 24, 0, 1), 1, 1), offOn);
    }

    // 6 LFO (rest)
    b.add("lfoPhase", "LFO initial phase", "Initial phase", J_LFO, "Main LFO", S::Element, 0, C + 19, 0, 99, V::Phase99);
    choice(b.add("subWave", "Sub LFO wave", "Wave", J_LFO, "Sub LFO", S::Element, 0, C + 21, 0, 3), subWaves);
    choice(b.add("subMode", "Sub LFO mode", "Mode", J_LFO, "Sub LFO", S::Element, 0, C + 23, 0, 1), {"Delay", "Decay"});
    b.add("subTime", "Sub LFO delay or decay time", "Time", J_LFO, "Sub LFO", S::Element, 0, C + 24, 0, 99, V::DelaySec);
    // 7 Pitch envelope (rest)
    b.add("pegR2", "Pitch envelope rate 2", "Rate 2", J_PEG, "Envelope", S::Element, 0, C + 2, 0, 63);
    b.add("pegR3", "Pitch envelope rate 3", "Rate 3", J_PEG, "Envelope", S::Element, 0, C + 3, 0, 63);
    b.add("pegRR", "Pitch envelope release rate", "Release", J_PEG, "Envelope", S::Element, 0, C + 4, 0, 63);
    for (int k = 1; k <= 3; ++k)
        b.add("pegL" + std::to_string(k), "Pitch envelope level " + std::to_string(k), "Level " + std::to_string(k), J_PEG, "Envelope",
              S::Element, 0, C + 5 + k, -64, 63, V::Signed, E::Off64);
    b.add("pegRL", "Pitch envelope release level", "Release level", J_PEG, "Envelope", S::Element, 0, C + 9, -64, 63, V::Signed, E::Off64);
    b.add("pegRateScale", "Pitch envelope rate scaling", "Rate scaling", J_PEG, "Range and response", S::Element, 0, C + 11, -7, 7, V::Signed, E::Sm3);
    choice(b.add("pegVel", "Pitch envelope velocity switch", "Velocity", J_PEG, "Range and response", S::Element, 0, C + 12, 0, 1), offOn);
    // 8 Filters (rest)
    for (int f = 0; f < 2; ++f) {
        const std::string fi = "f" + std::to_string(f + 1), fn = "Filter " + std::to_string(f + 1), env = fn + " envelope", key = fn + " key scaling";
        for (int k = 1; k <= 4; ++k) {
            if (f == 0 && k == 1) continue;     // f1Rate1 is a core control above
            b.add(fi + "Rate" + std::to_string(k), fn + " envelope rate " + std::to_string(k), "EG rate " + std::to_string(k), J_FILT, env,
                  S::Element, 0, FB[f] + 2 + k, 0, 63);
        }
        for (int k = 1; k <= 2; ++k)
            b.add(fi + "Rel" + std::to_string(k), fn + " envelope release rate " + std::to_string(k), "Release " + std::to_string(k), J_FILT, env,
                  S::Element, 0, FB[f] + 6 + k, 0, 63);
        for (int k = 0; k <= 4; ++k) {
            if (f == 0 && k == 1) continue;     // f1Level1 is a core control above
            b.add(fi + "Level" + std::to_string(k), fn + " envelope level " + std::to_string(k), "EG level " + std::to_string(k), J_FILT, env,
                  S::Element, 0, FB[f] + 9 + k, -64, 63, V::Signed, E::Off64);
        }
        for (int k = 1; k <= 2; ++k)
            b.add(fi + "RelLevel" + std::to_string(k), fn + " envelope release level " + std::to_string(k), "Release level " + std::to_string(k),
                  J_FILT, env, S::Element, 0, FB[f] + 13 + k, -64, 63, V::Signed, E::Off64);
        b.add(fi + "RateScale", fn + " envelope rate scaling", "Rate scaling", J_FILT, env, S::Element, 0, FB[f] + 16, -7, 7, V::Signed, E::Sm3);
        if (f == 1)
            choice(b.add("f2Control", "Filter 2 moved by", "Moved by", J_FILT, fn, S::Element, 0, FB[1] + 2, 0, 2), controls);
        for (int k = 1; k <= 4; ++k) {
            b.add(fi + "Bp" + std::to_string(k), fn + " break point " + std::to_string(k), "Break point " + std::to_string(k), J_FILT, key,
                  S::Element, 0, FB[f] + 16 + k, 0, 127, V::Note);
            b.add(fi + "Off" + std::to_string(k), fn + " break point " + std::to_string(k) + " offset", "Offset " + std::to_string(k), J_FILT, key,
                  S::Element, 0, FB[f] + 20 + k, -128, 127, V::Signed, E::Off128);
        }
    }
    b.add("filterLfo", "Filter LFO cutoff sensitivity", "LFO sens", J_FILT, "Both filters", S::Element, 0, FC + 2, -7, 7, V::Signed, E::Sm3);

    // ---------------- multis: 16 parts (7 bytes each from byte 58) and the multi's own effects (bytes 20-48) ----------------
    {
        const auto Mp = S::MultiPart;
        for (int c = 1; c <= 16; ++c) {
            const std::string id = "m" + std::to_string(c), pn = "Part " + std::to_string(c), sec = pn;
            b.add(id + "Vol", pn + " volume", "Volume", J_MULTI, sec, Mp, c, 3, 0, 127).show = V::Plain;
            b.add(id + "Tune", pn + " tuning", "Tune", J_MULTI, sec, Mp, c, 4, -63, 63, V::Detune, E::Off64);
            b.add(id + "Shift", pn + " note shift", "Note shift", J_MULTI, sec, Mp, c, 5, -64, 63, V::Signed, E::Off64);
            b.add(id + "Pan", pn + " static pan (Voice = the voice's own pan)", "Pan", J_MULTI, sec, Mp, c, 6, 0, 63, V::MultiPan);
            choice(field(b.add(id + "Out", pn + " output groups", "Output", J_MULTI, sec, Mp, c, 0, 0, 3), 0, 2), {"Off", "Group 1", "Group 2", "Both"});
        }
        std::vector<std::string> modTypes, revTypes;
        for (int t = 0; t < fxTypeCount(false); ++t) modTypes.push_back(std::to_string(t) + " " + fxTypeName(false, t));
        for (int t = 0; t < fxTypeCount(true); ++t) revTypes.push_back(std::to_string(t) + " " + fxTypeName(true, t));
        const auto Mc = S::MultiCommon;
        const int shift = 20 - 11;                                  // multi effects sit 9 bytes later than a voice's
        choice(b.add("mfxMode", "Multi effect mode", "Mode", J_MFX, "Routing", Mc, 0, 11 + shift, 0, 3),
               {"Off", "1: two chains", "2: Rev 1+2 on group 1", "3: Mod 1 L + Mod 2 R into Revs"});
        choice(b.add("mfxMix1", "Multi stereo mix 1 (dry group 1 added)", "Stereo mix 1", J_MFX, "Routing", Mc, 0, 38 + shift, 0, 1), offOn);
        choice(b.add("mfxMix2", "Multi stereo mix 2 (dry group 2 added)", "Stereo mix 2", J_MFX, "Routing", Mc, 0, 39 + shift, 0, 1), offOn);
        const char* unitName[4] = {"Multi modulation effect 1", "Multi modulation effect 2", "Multi reverb effect 1", "Multi reverb effect 2"};
        const char* unitSec[4] = {"Modulation effect 1", "Modulation effect 2", "Reverb effect 1", "Reverb effect 2"};
        const char* unitId[4] = {"mmod1", "mmod2", "mrev1", "mrev2"};
        for (int u = 0; u < 4; ++u) {
            const bool rev = u >= 2;
            const int base = effectByteOffset(u) + shift;
            const std::string id = unitId[u], un = unitName[u], sec = unitSec[u];
            choice(b.add(id + "Type", un + " type", "Type", J_MFX, sec, Mc, 0, base, 0, rev ? 40 : 4), rev ? revTypes : modTypes);
            b.add(id + "Bal", un + " balance (processed sound)", "Balance", J_MFX, sec, Mc, 0, base + 1, 0, 100, V::Percent);
            b.add(id + "Lvl", un + " output level", "Level", J_MFX, sec, Mc, 0, base + 2, 0, 100, V::Percent);
            for (int i = 0; i < (rev ? 3 : 4); ++i) {
                auto& q = b.add(id + "P" + std::to_string(i + 1), un + " parameter " + std::to_string(i + 1), "Parameter " + std::to_string(i + 1),
                                J_MFX, sec, Mc, 0, base + 3 + i, 0, 127, V::FxParam);
                q.fx = u + 4; q.fxIndex = i;                       // units 4-7: the multi's
            }
        }
    }

    // ---------------- sample (WM) elements: 99-byte block (layout in VoiceFileDisk.cpp decodeWm) ----------------
    {
        std::vector<std::string> waveNames;
        for (int i = 0; i < 112; ++i) {
            char buf[40]; std::snprintf(buf, sizeof buf, "%d %s", i + 1, WaveBank::presetName(i).c_str());
            waveNames.push_back(buf);
        }
        const auto Sm = S::Sample;
        choice(b.add("sSource", "Sample wave source", "Source", J_SWAVE, "Wave", Sm, 0, 0, 0, 2), {"Preset", "Card", "FM element"});
        choice(b.add("sWave", "Sample wave", "Wave", J_SWAVE, "Wave", Sm, 0, 1, 0, 111), waveNames);
        choice(b.add("sFixed", "Sample frequency mode", "Frequency", J_SWAVE, "Pitch", Sm, 0, 2, 0, 1), {"Normal (follows keys)", "Fixed"});
        b.add("sFixedNote", "Sample fixed note", "Fixed note", J_SWAVE, "Pitch", Sm, 0, 3, 0, 127, V::Note);
        b.add("sFine", "Sample fine tuning", "Fine", J_SWAVE, "Pitch", Sm, 0, 4, -64, 63, V::Signed, E::Off64);

        choice(b.add("sEgMode", "Sample envelope mode", "Mode", J_SEG, "Envelope", Sm, 0, 79, 0, 1), {"Attack (starts at 0)", "Hold (starts at maximum)"});
        b.add("sR1", "Sample envelope rate 1, or hold time in hold mode (0 = longest hold)", "Rate 1 / hold", J_SEG, "Envelope", Sm, 0, 80, 0, 63);
        b.add("sR2", "Sample envelope rate 2", "Rate 2", J_SEG, "Envelope", Sm, 0, 81, 0, 63);
        b.add("sL2", "Sample envelope level 2", "Level 2", J_SEG, "Envelope", Sm, 0, 85, 0, 63);
        b.add("sR3", "Sample envelope rate 3", "Rate 3", J_SEG, "Envelope", Sm, 0, 82, 0, 63);
        b.add("sL3", "Sample envelope level 3", "Level 3", J_SEG, "Envelope", Sm, 0, 86, 0, 63);
        b.add("sR4", "Sample envelope rate 4 (0 = sustain at level 3)", "Rate 4", J_SEG, "Envelope", Sm, 0, 83, 0, 63);
        b.add("sRR", "Sample envelope release rate", "Release", J_SEG, "Envelope", Sm, 0, 84, 0, 63);
        b.add("sRateScale", "Sample envelope rate scaling", "Rate scaling", J_SEG, "Envelope", Sm, 0, 87, -7, 7, V::Signed, E::Sm3);

        for (int k = 0; k < 4; ++k) {
            const std::string n = std::to_string(k + 1);
            b.add("sBp" + n, "Sample level break point " + n, "Break point " + n, J_SOUT, "Level across the keyboard", Sm, 0, 88 + k, 0, 127, V::Note);
            b.add("sOff" + n, "Sample level break point " + n + " offset", "Offset " + n, J_SOUT, "Level across the keyboard", Sm, 0, 92 + k, -128, 127, V::Signed, E::Off128);
        }

        b.add("sVel", "Sample velocity sensitivity", "Velocity", J_SSENS, "Velocity", Sm, 0, 96, -7, 7, V::Signed, E::Sm3);
        choice(b.add("sRateVel", "Sample rate velocity (velocity changes the attack)", "Rate velocity", J_SSENS, "Velocity", Sm, 0, 97, 0, 1), offOn);
        b.add("sAms", "Sample amplitude modulation sensitivity (negative: EG bias only, reversed)", "AMod sens", J_SSENS, "Modulation", Sm, 0, 98, -7, 7, V::Signed, E::Sm3);
        b.add("sPms", "Sample pitch modulation sensitivity", "PMod sens", J_SSENS, "Modulation", Sm, 0, 5, 0, 7);

        choice(b.add("sLfoWave", "Sample LFO wave", "Wave", J_SLFO, "LFO", Sm, 0, 23, 0, 5), lfoWaves);
        b.add("sLfoSpeed", "Sample LFO speed", "Speed", J_SLFO, "LFO", Sm, 0, 18, 0, 99, V::LfoHz);
        b.add("sLfoDelay", "Sample LFO delay", "Delay", J_SLFO, "LFO", Sm, 0, 19, 0, 99, V::DelaySec);
        b.add("sLfoPmd", "Sample LFO pitch depth", "Pitch depth", J_SLFO, "LFO", Sm, 0, 20, 0, 127);
        b.add("sLfoAmd", "Sample LFO amplitude depth", "Amp depth", J_SLFO, "LFO", Sm, 0, 21, 0, 127);
        b.add("sLfoFmd", "Sample LFO filter depth", "Filter depth", J_SLFO, "LFO", Sm, 0, 22, 0, 127);
        b.add("sLfoPhase", "Sample LFO initial phase", "Initial phase", J_SLFO, "LFO", Sm, 0, 24, 0, 99, V::Phase99);

        choice(b.add("sPegRange", "Sample pitch envelope range", "Range", J_SPEG, "Range and response", Sm, 0, 15, 0, 3),
               {"2 octaves (0)", "2 octaves", "1 octave", "1/2 octave"});
        b.add("sPegRateScale", "Sample pitch envelope rate scaling", "Rate scaling", J_SPEG, "Range and response", Sm, 0, 16, -7, 7, V::Signed, E::Sm3);
        choice(b.add("sPegVel", "Sample pitch envelope velocity switch", "Velocity", J_SPEG, "Range and response", Sm, 0, 17, 0, 1), offOn);
        b.add("sPegL0", "Sample pitch envelope level 0", "Level 0", J_SPEG, "Envelope", Sm, 0, 10, -64, 63, V::Signed, E::Off64);
        for (int k = 1; k <= 3; ++k) {
            b.add("sPegR" + std::to_string(k), "Sample pitch envelope rate " + std::to_string(k), "Rate " + std::to_string(k), J_SPEG, "Envelope", Sm, 0, 5 + k, 0, 63);
            b.add("sPegL" + std::to_string(k), "Sample pitch envelope level " + std::to_string(k), "Level " + std::to_string(k), J_SPEG, "Envelope", Sm, 0, 10 + k, -64, 63, V::Signed, E::Off64);
        }
        b.add("sPegRR", "Sample pitch envelope release rate", "Release", J_SPEG, "Envelope", Sm, 0, 9, 0, 63);
        b.add("sPegRL", "Sample pitch envelope release level", "Release level", J_SPEG, "Envelope", Sm, 0, 14, -64, 63, V::Signed, E::Off64);

        const int SFB[2] = {26, 51};
        for (int f = 0; f < 2; ++f) {
            const std::string fi = "sf" + std::to_string(f + 1), fn = "Filter " + std::to_string(f + 1), env = fn + " envelope", key = fn + " key scaling";
            const std::string sn = "Sample filter " + std::to_string(f + 1);
            if (f == 0) choice(b.add(fi + "Type", sn + " type", "Type", J_SFILT, fn, Sm, 0, SFB[f] + 0, 0, 2), {"Off", "Low-pass", "High-pass"});
            else choice(b.add(fi + "Type", sn + " type", "Type", J_SFILT, fn, Sm, 0, SFB[f] + 0, 0, 1), {"Off", "Low-pass"});
            b.add(fi + "Cutoff", sn + " cutoff", "Cutoff", J_SFILT, fn, Sm, 0, SFB[f] + 1, 0, 127, V::CutoffHz);
            choice(b.add(fi + "Control", sn + " moved by", "Moved by", J_SFILT, fn, Sm, 0, SFB[f] + 2, 0, 2), controls);
            b.add(fi + "Level0", sn + " envelope level 0", "EG level 0", J_SFILT, env, Sm, 0, SFB[f] + 9, -64, 63, V::Signed, E::Off64);
            for (int k = 1; k <= 4; ++k) {
                b.add(fi + "Rate" + std::to_string(k), sn + " envelope rate " + std::to_string(k), "EG rate " + std::to_string(k), J_SFILT, env, Sm, 0, SFB[f] + 2 + k, 0, 63);
                b.add(fi + "Level" + std::to_string(k), sn + " envelope level " + std::to_string(k), "EG level " + std::to_string(k), J_SFILT, env, Sm, 0, SFB[f] + 9 + k, -64, 63, V::Signed, E::Off64);
            }
            for (int k = 1; k <= 2; ++k) {
                b.add(fi + "Rel" + std::to_string(k), sn + " envelope release rate " + std::to_string(k), "Release " + std::to_string(k), J_SFILT, env, Sm, 0, SFB[f] + 6 + k, 0, 63);
                b.add(fi + "RelLevel" + std::to_string(k), sn + " envelope release level " + std::to_string(k), "Release level " + std::to_string(k), J_SFILT, env, Sm, 0, SFB[f] + 13 + k, -64, 63, V::Signed, E::Off64);
            }
            b.add(fi + "RateScale", sn + " envelope rate scaling", "Rate scaling", J_SFILT, env, Sm, 0, SFB[f] + 16, -7, 7, V::Signed, E::Sm3);
            for (int k = 1; k <= 4; ++k) {
                b.add(fi + "Bp" + std::to_string(k), sn + " break point " + std::to_string(k), "Break point " + std::to_string(k), J_SFILT, key, Sm, 0, SFB[f] + 16 + k, 0, 127, V::Note);
                b.add(fi + "Off" + std::to_string(k), sn + " break point " + std::to_string(k) + " offset", "Offset " + std::to_string(k), J_SFILT, key, Sm, 0, SFB[f] + 20 + k, -128, 127, V::Signed, E::Off128);
            }
        }
        b.add("sResonance", "Sample filter resonance", "Resonance", J_SFILT, "Both filters", Sm, 0, 76, 0, 99);
        b.add("sFilterVel", "Sample filter velocity sensitivity", "Velocity", J_SFILT, "Both filters", Sm, 0, 77, -7, 7, V::Signed, E::Sm3);
        b.add("sFilterLfo", "Sample filter LFO cutoff sensitivity", "LFO sens", J_SFILT, "Both filters", Sm, 0, 78, -7, 7, V::Signed, E::Sm3);

        // ---- drum keys: 7 bytes per key from byte 66; the "element" index picks the key ----
        const auto Dk = S::DrumKey;
        choice(b.add("dSource", "Drum key wave source", "Source", J_DRUM, "Wave", Dk, 0, 1, 0, 1), {"Preset", "Card"});
        choice(b.add("dWave", "Drum key wave", "Wave", J_DRUM, "Wave", Dk, 0, 2, 0, 111), waveNames);
        b.add("dLevel", "Drum key level", "Level", J_DRUM, "Level and pitch", Dk, 0, 3, 0, 127);
        b.add("dShift", "Drum key note shift (pitch)", "Note shift", J_DRUM, "Level and pitch", Dk, 0, 5, -64, 63, V::Signed, E::Off64);
        b.add("dFine", "Drum key fine tuning", "Fine", J_DRUM, "Level and pitch", Dk, 0, 4, -64, 63, V::Signed, E::Off64);
        b.add("dPan", "Drum key static pan", "Pan", J_DRUM, "Position and output", Dk, 0, 6, -31, 31, V::Signed, E::Off31);
        choice(field(b.add("dOut1", "Drum key to output group 1", "Output 1", J_DRUM, "Position and output", Dk, 0, 0, 0, 1), 0, 1), offOn);
        choice(field(b.add("dOut2", "Drum key to output group 2", "Output 2", J_DRUM, "Position and output", Dk, 0, 0, 0, 1), 1, 1), offOn);
        choice(field(b.add("dAlt", "Drum key alternate (keys in the group stop each other, like open and closed hi-hat)", "Alternate", J_DRUM,
                           "Position and output", Dk, 0, 0, 0, 1), 6, 1), offOn);
    }

    // Display order: by job, then section (in order of first appearance), then the order the SY77 pages use.
    static const char* opOrder[] = {"In1", "In1Lvl", "In2", "In2Lvl", "Store", "AccIn", "AccKeep",
        "FreqMode", "Coarse", "Fine", "Detune", "Wave", "Sync", "Phase",
        "Hold", "L0", "Attack", "L1", "R2", "L2", "R3", "L3", "R4", "L4", "Release", "RL1", "RR2", "RL2", "Loop", "RateScale",
        "Level", "Corr", "Bp1", "Off1", "Bp2", "Off2", "Bp3", "Off3", "Bp4", "Off4",
        "Vel", "RateVel", "Ams", "Pms", "Peg"};
    static const char* elOrder[] = {"f1Type", "f1Cutoff", "f1Control", "f2Type", "f2Cutoff", "f2Control",
        "Level0", "Rate1", "Level1", "Rate2", "Level2", "Rate3", "Level3", "Rate4", "Level4", "Rel1", "RelLevel1", "Rel2", "RelLevel2", "RateScale",
        "Bp1", "Off1", "Bp2", "Off2", "Bp3", "Off3", "Bp4", "Off4",
        "pegL0", "pegR1", "pegL1", "pegR2", "pegL2", "pegR3", "pegL3", "pegRR", "pegRL"};
    const auto jobs = std::vector<std::string>{J_ELEMENT, J_CTRL, J_PORTA, J_FX, J_ALG, J_OSC, J_EG, J_OUT, J_SENS, J_LFO, J_PEG, J_FILT,
                                               J_SWAVE, J_SEG, J_SOUT, J_SSENS, J_SLFO, J_SPEG, J_SFILT, J_DRUM, J_MULTI, J_MFX};
    std::vector<std::string> sections;      // seeded so the filter page reads filter 1, then filter 2, then shared
    for (const char* sec : {"Filter 1", "Filter 1 envelope", "Filter 1 key scaling", "Filter 2", "Filter 2 envelope", "Filter 2 key scaling", "Both filters"})
        sections.push_back(std::string(J_FILT) + "/" + sec);
    auto rankOf = [&](const ParamDef& p, size_t index) {
        if (p.scope == S::Operator) {
            const std::string suffix = p.id.substr(3);
            for (size_t k = 0; k < std::size(opOrder); ++k) if (suffix == opOrder[k]) return int(k);
        } else {
            for (size_t k = 0; k < std::size(elOrder); ++k) {
                const std::string t = elOrder[k];
                if (p.id == t || (p.id.size() > 2 && p.id[0] == 'f' && (p.id[1] == '1' || p.id[1] == '2') && p.id.substr(2) == t)) return int(k);
            }
        }
        return 1000 + int(index);
    };
    struct Key { size_t job, section; int op, rank; };
    std::vector<std::pair<Key, size_t>> keys;
    for (size_t i = 0; i < b.v.size(); ++i) {
        const auto& p = b.v[i];
        auto sit = std::find(sections.begin(), sections.end(), p.job + "/" + p.section);
        if (sit == sections.end()) { sections.push_back(p.job + "/" + p.section); sit = sections.end() - 1; }
        keys.push_back({{size_t(std::find(jobs.begin(), jobs.end(), p.job) - jobs.begin()), size_t(sit - sections.begin()), 6 - p.op, rankOf(p, i)}, i});
    }
    std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& c) {
        if (a.first.job != c.first.job) return a.first.job < c.first.job;
        if (a.first.section != c.first.section) return a.first.section < c.first.section;
        return a.first.rank < c.first.rank;
    });
    std::vector<ParamDef> out;
    out.reserve(b.v.size());
    for (auto& k : keys) out.push_back(b.v[k.second]);
    return out;
}

int decodeEnc(int raw, ParamDef::Enc e) {
    switch (e) {
        case E::Off64: return raw - 64;
        case E::Off128: return raw - 128;
        case E::Sm3: return (raw & 8) ? -(raw & 7) : (raw & 7);
        case E::Sm4: return (raw & 16) ? -(raw & 15) : (raw & 15);
        case E::Rev63: return 63 - raw;
        case E::Off31: return raw - 31;
        default: return raw;
    }
}
int encodeEnc(int v, ParamDef::Enc e) {
    switch (e) {
        case E::Off64: return v + 64;
        case E::Off128: return v + 128;
        case E::Sm3: return v < 0 ? (8 | (-v & 7)) : (v & 7);
        case E::Sm4: return v < 0 ? (16 | (-v & 15)) : (v & 15);
        case E::Rev63: return 63 - v;
        case E::Off31: return v + 31;
        default: return v;
    }
}
long locate(const DiskImage& d, int vi, int ei, const ParamDef& p) {
    if (p.multi()) {                                           // vi = multi number 0-15
        constexpr long MULTI0 = 0x1000, MULTI_SZ = 170;
        if (vi < 0 || vi >= 16 || size_t(MULTI0 + MULTI_SZ * 16) > d.raw.size()) return -1;
        const long base = MULTI0 + MULTI_SZ * vi;
        return p.scope == S::MultiCommon ? base + p.offset : base + 58 + 7 * (p.op - 1) + p.offset;
    }
    if (vi < 0 || vi >= int(d.voices.size())) return -1;
    const Voice& v = d.voices[size_t(vi)];
    const long base = long(d.recordOffset(vi));     // a voice grown past its A-C slot lives in a full-size record
    if (!v.decoded) return -1;
    if (p.scope == S::Common) {
        // drum sets keep only the effects, the voice volume and its volume controller in the common area
        if (v.isDrumSet && !(p.offset >= 11 && p.offset <= 39) && p.offset != 63 && p.offset != 56 && p.offset != 57) return -1;
        return base + p.offset;
    }
    if (p.scope == S::DrumKey) return v.isDrumSet && ei >= 0 && ei < int(v.drumKeys.size()) ? base + 66 + 7 * ei + p.offset : -1;
    if (ei < 0 || ei >= int(v.elements.size())) return -1;
    const Element& e = v.elements[size_t(ei)];
    const bool fm = e.type == Element::Type::FM;
    switch (p.scope) {
        case S::Element:  return fm ? base + e.blockOffset + p.offset : -1;
        case S::Operator: return fm ? base + e.blockOffset + 39 * (6 - p.op) + p.offset : -1;
        case S::Sample:   return !fm ? base + e.blockOffset + p.offset : -1;
        case S::Switch:   return base + e.switchOffset + p.offset;
        default: return -1;
    }
}
int readField(const std::vector<uint8_t>& bytes, long at, const ParamDef& p) {
    const int mask = (1 << p.bits) - 1;
    return std::clamp(decodeEnc((bytes[size_t(at)] >> p.shift) & mask, p.enc), p.min, p.max);
}
}

const std::vector<ParamDef>& allParams() { static const std::vector<ParamDef> v = build(); return v; }
const std::vector<ParamDef>& coreParams() { return allParams(); }

int findParam(const std::string& id) {
    const auto& v = allParams();
    for (size_t i = 0; i < v.size(); ++i) if (id == v[i].id) return int(i);
    return -1;
}

std::vector<std::string> editJobs() {
    return {J_ELEMENT, J_CTRL, J_PORTA, J_FX, J_ALG, J_OSC, J_EG, J_OUT, J_SENS, J_LFO, J_PEG, J_FILT,
            J_SWAVE, J_SEG, J_SOUT, J_SSENS, J_SLFO, J_SPEG, J_SFILT, J_DRUM, J_MULTI, J_MFX};
}

long paramByteIndex(const DiskImage& d, int vi, int ei, const ParamDef& p) { return locate(d, vi, ei, p); }

bool getParam(const DiskImage& d, int vi, int ei, const ParamDef& p, int& value) {
    const long at = locate(d, vi, ei, p);
    if (at < 0 || size_t(at) >= d.raw.size()) return false;
    value = readField(d.raw, at, p);
    return true;
}

bool getOriginalParam(const DiskImage& d, int vi, int ei, const ParamDef& p, int& value) {
    const long at = locate(d, vi, ei, p);
    if (at < 0 || size_t(at) >= d.original.size()) return false;
    value = readField(d.original, at, p);
    return true;
}

bool setParam(DiskImage& d, int vi, int ei, const ParamDef& p, int value) {
    const long at = locate(d, vi, ei, p);
    if (at < 0 || size_t(at) >= d.raw.size()) return false;
    const int mask = (1 << p.bits) - 1;
    const int enc = encodeEnc(std::clamp(value, p.min, p.max), p.enc) & mask;
    const uint8_t old = d.raw[size_t(at)];
    const uint8_t b = uint8_t((old & ~(mask << p.shift)) | (enc << p.shift));   // other bits in the byte are kept
    if (old == b) return true;
    d.raw[size_t(at)] = b;
    if (p.multi()) d.reparseMultis(); else d.reparseVoice(vi);
    return true;
}

std::string noteName(int n) {
    static const char* pc[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(pc[((n % 12) + 12) % 12]) + std::to_string(n / 12 - 2);
}

std::string controllerName(int a) {
    if (a == VoiceControllers::aftertouch) return "Aftertouch";
    switch (a) {
        case 0: return "CC 0 (unused)";
        case 1: return "Mod wheel (CC 1)";
        case 2: return "Breath (CC 2)";
        case 4: return "Foot controller (CC 4)";
        case 7: return "Volume (CC 7)";
        case 10: return "Pan (CC 10)";
        case 11: return "Expression (CC 11)";
        case 13: return "Mod wheel 2 (CC 13)";
        case 64: return "Sustain (CC 64)";
        case 65: return "Foot switch (CC 65)";
        default: return "CC " + std::to_string(a);
    }
}

std::string formatParam(const ParamDef& p, int v) {
    char buf[64];
    switch (p.show) {
        case V::LfoHz: case V::SubLfoHz: {
            const double hz = p.show == V::LfoHz ? lfoHz(v) : subLfoHz(v);
            if (hz < 0.1) std::snprintf(buf, sizeof buf, "%.0f s per cycle", 1.0 / hz);
            else std::snprintf(buf, sizeof buf, hz < 1 ? "%.2f Hz" : "%.1f Hz", hz);
            return buf; }
        case V::DelaySec: { const double s = lfoDelaySeconds(v); if (s <= 0) return "none"; std::snprintf(buf, sizeof buf, "%.2f s", s); return buf; }
        case V::CutoffHz: { const double hz = filterCutoffHz(v); if (hz >= 1000) std::snprintf(buf, sizeof buf, "%.2f kHz", hz / 1000); else std::snprintf(buf, sizeof buf, "%d Hz", int(hz)); return buf; }
        case V::Coarse: if (v == 0) return "x0.5"; std::snprintf(buf, sizeof buf, "x%d", v); return buf;
        case V::FinePct: std::snprintf(buf, sizeof buf, "+%d%%", v); return buf;
        case V::Detune: std::snprintf(buf, sizeof buf, "%+d (%+.1f cents)", v, v * 1.171875); return buf;
        case V::Signed: std::snprintf(buf, sizeof buf, "%+d", v); return buf;
        case V::Choice: { const int i = v - p.min; return (i >= 0 && i < int(p.choices.size())) ? p.choices[size_t(i)] : std::to_string(v); }
        case V::Note: return noteName(v);
        case V::Phase127: std::snprintf(buf, sizeof buf, "%d deg", int(std::lround(v * 360.0 / 128.0))); return buf;
        case V::Phase99: std::snprintf(buf, sizeof buf, "%d deg", int(std::lround(v * 360.0 / 99.0))); return buf;
        case V::Hold: return v == 0 ? std::string("none") : std::to_string(v);
        case V::Controller: return controllerName(v);
        case V::MultiPan: return v == 0 ? std::string("Voice") : v == 32 ? std::string("Centre") : (v < 32 ? "L" + std::to_string(32 - v) : "R" + std::to_string(v - 32));
        case V::PanMemory: return panMemoryLabel(nullptr, v);
        case V::Percent: return std::to_string(v) + "%";
        case V::FxParam: return std::to_string(v);
        default: return std::to_string(v);
    }
}

int effectByteOffset(int unit) {
    static const int off[4] = {12, 19, 26, 32};
    return off[std::clamp(unit, 0, 3)];
}

std::string formatParam(const ParamDef& p, int v, const FormatContext& c) {
    if (p.show == V::FxParam && c.fxType >= 0) return fxParamText((p.fx & 3) >= 2, c.fxType, p.fxIndex, v);
    if (p.show == V::PanMemory && c.panLabels && v >= 0 && v < int(c.panLabels->size())) return (*c.panLabels)[size_t(v)];
    return formatParam(p, v, c.fixedFrequency);
}

std::string paramLabel(const ParamDef& p, const FormatContext& c) {
    if (p.show == V::FxParam && c.fxType >= 0) {
        const std::string n = fxParamName((p.fx & 3) >= 2, c.fxType, p.fxIndex);
        return n.empty() ? "(not used)" : n;
    }
    return p.label;
}

std::string paramName(const ParamDef& p, const FormatContext& c) {
    if (p.show == V::FxParam && c.fxType >= 0) {
        static const char* unit[4] = {"Modulation effect 1", "Modulation effect 2", "Reverb effect 1", "Reverb effect 2"};
        const std::string n = fxParamName((p.fx & 3) >= 2, c.fxType, p.fxIndex);
        return std::string(p.fx >= 4 ? "Multi " : "") + unit[p.fx & 3] + " " + (n.empty() ? "parameter " + std::to_string(p.fxIndex + 1) + " (not used by this type)" : n);
    }
    return p.name;
}

std::string formatParam(const ParamDef& p, int v, bool fixedFrequency) {
    if (!fixedFrequency || (p.show != V::Coarse && p.show != V::FinePct)) return formatParam(p, v);
    char buf[48];
    if (p.show == V::Coarse) {
        static const char* base[] = {"0 Hz (silent)", "1 Hz", "10 Hz", "100 Hz", "1 kHz"};
        return std::string(base[std::clamp(v, 0, 4)]) + " base";
    }
    std::snprintf(buf, sizeof buf, "x%.3f", std::pow(10.0, v / 100.0));   // fixed: base x 10^(fine/100)
    return buf;
}

} // namespace evk
