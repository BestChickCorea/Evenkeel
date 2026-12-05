// SPDX-License-Identifier: AGPL-3.0-or-later
#include <set>
#include "PluginProcessor.h"
#include "AiServer.h"
#include <thread>
#include "../core/MatrixPresets.h"
#include "../core/SysEx.h"
#include "../core/EvenkeelBank.h"
#include "../core/FmAlgorithms.h"
#include "../core/VoiceJobs.h"
#include <mutex>
#include <cstring>
#include "PluginEditor.h"

using APVTS = juce::AudioProcessorValueTreeState;

const juce::StringArray& EvenkeelProcessor::rateNames()
{
    static const juce::StringArray r { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" };
    return r;
}

const juce::StringArray& EvenkeelProcessor::noteNames()
{
    static const juce::StringArray n { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return n;
}

APVTS::ParameterLayout EvenkeelProcessor::createLayout (EvenkeelProcessor* owner)
{
    juce::StringArray scales, modes;
    for (int i = 0; i < evk::NoteFx::numScales(); ++i) scales.add (evk::NoteFx::scaleName (i));
    for (int i = 0; i < evk::NoteFx::numArpModes(); ++i) modes.add (evk::NoteFx::arpModeName (i));

    APVTS::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "scaleRoot", 1 }, "Scale root", noteNames(), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "scaleType", 1 }, "Scale", scales, 0));
    layout.add (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "arpOn", 1 }, "Arpeggiator", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "arpMode", 1 }, "Arp pattern", modes, 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "arpRate", 1 }, "Arp rate", rateNames(), 3));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "arpOctaves", 1 }, "Arp octaves",
                                                              juce::StringArray { "1 octave", "2 octaves", "3 octaves", "4 octaves" }, 0));
    layout.add (std::make_unique<juce::AudioParameterFloat>  (juce::ParameterID { "arpGate", 1 }, "Arp gate",
                                                              juce::NormalisableRange<float> (10.0f, 100.0f, 1.0f), 60.0f,
                                                              juce::AudioParameterFloatAttributes().withLabel ("%")));
    layout.add (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "arpLatch", 1 }, "Arp latch", false));
    layout.add (std::make_unique<juce::AudioParameterFloat>  (juce::ParameterID { "tempo", 1 }, "Tempo",
                                                              juce::NormalisableRange<float> (40.0f, 240.0f, 1.0f), 120.0f,
                                                              juce::AudioParameterFloatAttributes().withLabel ("BPM")));
    layout.add (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "fxOn", 1 }, "Effects on", true));
    // "Original only": everything Evenkeel adds to the sound is set aside (the mod matrix and step locks, the FX buses,
    // scale lock and arpeggiator), to hear a voice or song the way the original synth plays it. Nothing is lost.
    layout.add (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "originalOnly", 1 }, "Original only", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "midiMode", 1 }, "Incoming MIDI",
                                                              juce::StringArray { "Plays the selected voice", "Plays the multi (channel n = part n)" }, 0));
    // the Perform tab: four macros and the XY pad, sources for the mod matrix (an Evenkeel addition)
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup> ("perform", "Perform", " | ");
        for (int n = 1; n <= 4; ++n)
            g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "macro" + juce::String (n), 1 }, "Macro " + juce::String (n),
                juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f,
                juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v * 100)) + "%"; })));
        for (auto* axis : { "X", "Y" })
            g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { juce::String ("pad") + axis, 1 }, juce::String ("XY pad ") + axis,
                juce::NormalisableRange<float> (-1.0f, 1.0f), 0.0f,
                juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) {
                    const int p = juce::roundToInt (v * 100); return (p > 0 ? "+" : "") + juce::String (p) + "%"; })));
        layout.add (std::move (g));
    }
    // the FX buses: six send buses of three effect slots each (an Evenkeel addition). Only the returns, the slots' mixes and
    // their three main controls are automatable; the rest are saved and can be moved from the macros, pad, LFOs and lanes.
    {
        auto pct = juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v * 100)) + "%"; });
        auto quiet = juce::AudioParameterFloatAttributes().withAutomatable (false)
                         .withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v * 100)) + "%"; });
        juce::StringArray types, into;
        for (int t = 0; t < evk::FxNumTypes; ++t) types.add (evk::fxTypeName (t));
        into.add ("(nowhere)");
        for (int b = 1; b <= evk::kFxBuses; ++b) into.add ("FX " + juce::String (b));
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            const juce::String bn = "FX " + juce::String (b + 1);
            auto g = std::make_unique<juce::AudioProcessorParameterGroup> ("fx" + juce::String (b + 1), bn, " | ");
            g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxId (b, "ret"), 1 }, bn + " return",
                                                                      juce::NormalisableRange<float> (0.0f, 1.0f), b == 0 ? 0.6f : 0.5f, pct));
            g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { EvenkeelProcessor::fxId (b, "mute"), 1 }, bn + " mute", false,
                                                                     juce::AudioParameterBoolAttributes().withAutomatable (false)));
            g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { EvenkeelProcessor::fxId (b, "insert"), 1 }, bn + " insert", false,
                                                                     juce::AudioParameterBoolAttributes().withAutomatable (false)));
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { EvenkeelProcessor::fxId (b, "into"), 1 }, bn + " feeds", into, 0,
                                                                       juce::AudioParameterChoiceAttributes().withAutomatable (false)));
            g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxId (b, "intoAmt"), 1 }, bn + " feed amount",
                                                                      juce::NormalisableRange<float> (0.0f, 1.0f), 0.5f, quiet));
            for (int sl = 0; sl < evk::kFxSlots; ++sl)
            {
                const int defType = sl == 0 && b == 0 ? evk::FxSpace : sl == 0 && b == 1 ? evk::FxEcho : evk::FxNone;
                const juce::String sn = bn + " slot " + juce::String (sl + 1);
                g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { EvenkeelProcessor::fxSlotId (b, sl, "type"), 1 }, sn + " effect",
                                                                           types, defType, juce::AudioParameterChoiceAttributes().withAutomatable (false)));
                g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxSlotId (b, sl, "mix"), 1 }, sn + " mix",
                                                                          juce::NormalisableRange<float> (0.0f, 1.0f), evk::fxTypeDefaultMix (defType), pct));
                const auto& defs = evk::fxParams (defType);
                for (int i = 0; i < evk::kFxValues; ++i)
                {
                    const float def = i < (int) defs.size() ? evk::fxToNorm (defs[(size_t) i], defs[(size_t) i].def) : 0.0f;
                    const char* letter[] = { "A", "B", "C" };
                    const juce::String nm = i < 3 ? sn + " main control " + letter[i] : sn + " control " + juce::String (i + 1);
                    g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxValueId (b, sl, i), 1 }, nm,
                                                                              juce::NormalisableRange<float> (0.0f, 1.0f), def, i < 3 ? pct : quiet));
                }
            }
            g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxSendId (b, -1), 1 }, bn + " send: the keyboard",
                                                                      juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f, quiet));
            for (int c = 0; c < 16; ++c)
                g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { EvenkeelProcessor::fxSendId (b, c), 1 },
                                                                          bn + " send: part " + juce::String (c + 1), juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f, quiet));
            layout.add (std::move (g));
        }
    }
    // Euclidean lanes (an Evenkeel addition)
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup> ("euclid", "Euclidean lanes", " | ");
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "euRun", 1 }, "Clockwork plays",
                                                                   juce::StringArray { "Off", "With the sequencer", "Free running" }, 1));
        const int defNotes[8] = { 36, 38, 42, 46, 39, 45, 49, 37 };
        const int defPulses[8] = { 4, 2, 7, 3, 3, 5, 1, 2 };
        for (int n = 1; n <= kLanes; ++n)
        {
            const juce::String id = "eu" + juce::String (n), nm = "Lane " + juce::String (n) + " ";
            g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id + "on", 1 }, nm + "on", false));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "steps", 1 }, nm + "steps", 1, 32, 16));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "pulses", 1 }, nm + "hits", 0, 32, defPulses[n - 1]));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "rot", 1 }, nm + "rotation", 0, 31, 0));
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "div", 1 }, nm + "step length",
                                                                       juce::StringArray { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" }, 3));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "note", 1 }, nm + "note", 0, 127, defNotes[n - 1],
                juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) { return juce::String (evk::noteName (v)); })));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "vel", 1 }, nm + "velocity", 1, 127, 100));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "acc", 1 }, nm + "accent", 0, 64, 0));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "gate", 1 }, nm + "gate", 1, 100, 50,
                juce::AudioParameterIntAttributes().withLabel ("%")));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "ch", 1 }, nm + "channel", 1, 16, 10));
            // Clockwork's rhythm lanes: Euclidean or drawn, each with its own speed and swing
            juce::StringArray speeds;
            for (auto& r : evk::clockwork::ratios()) speeds.add (r.name);
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "mode", 1 }, nm + "mode", juce::StringArray { "Euclidean", "Drawn" }, 0));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "maskA", 1 }, nm + "drawn steps 1-16", 0, 65535, 0));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "maskB", 1 }, nm + "drawn steps 17-32", 0, 65535, 0));
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "speed", 1 }, nm + "speed", speeds, 0));
            g->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "swing", 1 }, nm + "swing", 0, 100, 0, juce::AudioParameterIntAttributes().withLabel ("%")));
            // following another lane's clock: its step length, speed and swing, at a rate against it
            juce::StringArray leaders { "Its own" };
            for (int k = 1; k <= kLanes; ++k) leaders.add ("Lane " + juce::String (k));
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "follow", 1 }, nm + "clock", leaders, 0));
            g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "rate", 1 }, nm + "rate against the lane it follows",
                                                                       juce::StringArray { "/4", "/3", "/2", "x1", "x2", "x3", "x4" }, 3));
        }
        layout.add (std::move (g));
    }
    // Clockwork's other sequencers (an Evenkeel addition): Polymeter, Turing machine, Grids
    {
        const juce::StringArray divs { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" };
        auto noteAttr = [] { return juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) { return juce::String (evk::noteName (v)); }); };
        auto gt = std::make_unique<juce::AudioProcessorParameterGroup> ("turing", "Turing machine", " | ");
        juce::StringArray scales;
        for (int k = 0; k < evk::NoteFx::numScales(); ++k) scales.add (k == 0 ? "Chromatic" : evk::NoteFx::scaleName (k));
        for (int n = 1; n <= evk::clockwork::kTuringLanes; ++n)
        {
            const juce::String id = "tm" + juce::String (n), nm = "Turing machine " + juce::String (n) + " ";
            gt->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id + "on", 1 }, nm + "on", false));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "len", 1 }, nm + "length", 2, 16, 8));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "lock", 1 }, nm + "lock", 0, 100, 90, juce::AudioParameterIntAttributes().withLabel ("%")));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "dens", 1 }, nm + "density", 0, 100, 60, juce::AudioParameterIntAttributes().withLabel ("%")));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "note", 1 }, nm + "lowest note", 0, 127, std::array<int, 4> { 60, 36, 72, 48 }[(size_t) n - 1], noteAttr()));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "oct", 1 }, nm + "octaves", 1, 3, 2));
            gt->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "scale", 1 }, nm + "scale", scales, 11));
            gt->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "div", 1 }, nm + "step length", divs, n == 1 ? 3 : 1));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "vel", 1 }, nm + "velocity", 1, 127, 100));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "gate", 1 }, nm + "gate", 1, 100, 50, juce::AudioParameterIntAttributes().withLabel ("%")));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "ch", 1 }, nm + "channel", 1, 16, n));
            gt->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "seed", 1 }, nm + "seed", 1, 999, n));
        }
        layout.add (std::move (gt));
        auto gg = std::make_unique<juce::AudioProcessorParameterGroup> ("grids", "Grids", " | ");
        const juce::StringArray from { "This knob", "Pad X", "Pad Y", "Macro 1", "Macro 2", "Macro 3", "Macro 4" };
        gg->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "grOn", 1 }, "Grids on", false));
        gg->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "grX", 1 }, "Grids X (straight to broken)", juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        gg->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "grY", 1 }, "Grids Y (sparse to busy)", juce::NormalisableRange<float> (0.0f, 1.0f), 0.5f));
        gg->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "grXfrom", 1 }, "Grids X from", from, 0));
        gg->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "grYfrom", 1 }, "Grids Y from", from, 0));
        gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "grChaos", 1 }, "Grids chaos", 0, 100, 0, juce::AudioParameterIntAttributes().withLabel ("%")));
        gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "grSeed", 1 }, "Grids seed", 1, 999, 1));
        gg->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "grDiv", 1 }, "Grids step length", divs, 3));
        gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "grCh", 1 }, "Grids channel", 1, 16, 10));
        gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "grAcc", 1 }, "Grids accent", 0, 64, 20));
        const char* part[3] = { "K", "S", "H" };
        const char* pname[3] = { "kick", "snare", "hats" };
        const int gNote[3] = { 36, 38, 42 }, gVel[3] = { 100, 100, 85 }, gDens[3] = { 60, 50, 60 };
        for (int k = 0; k < 3; ++k)
        {
            const juce::String id = juce::String ("gr") + part[k], nm = juce::String ("Grids ") + pname[k] + " ";
            gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "dens", 1 }, nm + "density", 0, 100, gDens[k], juce::AudioParameterIntAttributes().withLabel ("%")));
            gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "note", 1 }, nm + "note", 0, 127, gNote[k], noteAttr()));
            gg->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "vel", 1 }, nm + "velocity", 1, 127, gVel[k]));
        }
        layout.add (std::move (gg));
        // the second round: Bouncing ball, Phasing, Cellular, Markov melody, Metamorph
        {
            auto ID = [] (const juce::String& id) { return juce::ParameterID { id, 1 }; };
            auto pct = [] { return juce::AudioParameterIntAttributes().withLabel ("%"); };
            auto g2 = std::make_unique<juce::AudioProcessorParameterGroup> ("clock2", "Clockwork: more sequencers", " | ");
            const int bbNote[2] = { 38, 42 };
            for (int n = 1; n <= evk::clockwork::kBounceLanes; ++n)
            {
                const juce::String id = "bb" + juce::String (n), nm = "Bouncing ball " + juce::String (n) + " ";
                g2->addChild (std::make_unique<juce::AudioParameterBool> (ID (id + "on"), nm + "on", false));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "every"), nm + "drops every", juce::StringArray { "1 bar", "2 bars", "4 bars", "8 bars" }, n == 1 ? 0 : 1));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "first"), nm + "first gap", juce::StringArray { "1/2", "1/4", "1/8", "1/16" }, 1));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "bounce"), nm + "bounce", 30, 95, 70, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterBool> (ID (id + "rise"), nm + "rising", n == 2));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "fade"), nm + "fade", 0, 100, 50, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "note"), nm + "note", 0, 127, bbNote[n - 1], noteAttr()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "vel"), nm + "velocity", 1, 127, 110));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "gate"), nm + "gate", 1, 100, 60, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "ch"), nm + "channel", 1, 16, 10));
            }
            {
                juce::StringArray figs;
                for (auto& f : evk::clockwork::phasingFigures()) figs.add (f.name);
                g2->addChild (std::make_unique<juce::AudioParameterBool> (ID ("phOn"), "Phasing on", false));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID ("phFig"), "Phasing figure", figs, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phRoot"), "Phasing root note", 0, 127, 64, noteAttr()));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID ("phDiv"), "Phasing step length", divs, 3));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID ("phMode"), "Phasing way", juce::StringArray { "Gradually", "A step at a time" }, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phDrift"), "Phasing drift", 1, 100, 20));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phEvery"), "Phasing a step every", 1, 16, 4, juce::AudioParameterIntAttributes().withLabel ("bars")));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phVel1"), "Phasing voice 1 velocity", 1, 127, 96));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phVel2"), "Phasing voice 2 velocity", 1, 127, 88));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phCh1"), "Phasing voice 1 channel", 1, 16, 1));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phCh2"), "Phasing voice 2 channel", 1, 16, 1));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("phGate"), "Phasing gate", 1, 100, 70, pct()));
            }
            juce::StringArray scales;
            for (int k = 0; k < evk::NoteFx::numScales(); ++k) scales.add (k == 0 ? "Chromatic" : evk::NoteFx::scaleName (k));
            const int caRule[2] = { 90, 30 }, caNote[2] = { 42, 60 };
            for (int n = 1; n <= evk::clockwork::kCellLanes; ++n)
            {
                const juce::String id = "ca" + juce::String (n), nm = "Cellular " + juce::String (n) + " ";
                g2->addChild (std::make_unique<juce::AudioParameterBool> (ID (id + "on"), nm + "on", false));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "rule"), nm + "rule", 0, 255, caRule[n - 1]));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "start"), nm + "start", juce::StringArray { "One cell", "Random" }, n == 1 ? 0 : 1));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "seed"), nm + "seed", 1, 999, n));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "width"), nm + "cells", 4, 32, 16));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "restart"), nm + "start again after", 0, 64, n == 1 ? 8 : 0, juce::AudioParameterIntAttributes().withLabel ("generations")));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "div"), nm + "step length", divs, 3));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "play"), nm + "notes", juce::StringArray { "One note", "Climb the scale" }, n == 1 ? 0 : 1));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "note"), nm + "note", 0, 127, caNote[n - 1], noteAttr()));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "scale"), nm + "scale", scales, 11));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "vel"), nm + "velocity", 1, 127, 96));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "gate"), nm + "gate", 1, 100, 50, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "ch"), nm + "channel", 1, 16, n == 1 ? 10 : 1));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "kind"), nm + "kind", juce::StringArray { "A row (1D rule)", "Life (a grid)" }, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "rows"), nm + "rows (Life)", 3, 16, 8));
            }
            for (int n = 1; n <= evk::clockwork::kMarkovLanes; ++n)
            {
                const juce::String id = "mk" + juce::String (n), nm = "Markov melody " + juce::String (n) + " ";
                g2->addChild (std::make_unique<juce::AudioParameterBool> (ID (id + "on"), nm + "on", false));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "src"), nm + "learns from clip", 0, 4096, 0));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "div"), nm + "step length", divs, 1));
                g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID (id + "rhythm"), nm + "rhythm", juce::StringArray { "The clip's rhythm", "Every step" }, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "wild"), nm + "wildness", 0, 100, 50, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "seed"), nm + "seed", 1, 999, n));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "trans"), nm + "transpose", -24, 24, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "vel"), nm + "velocity (0: the clip's)", 0, 127, 0));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "gate"), nm + "gate", 1, 100, 60, pct()));
                g2->addChild (std::make_unique<juce::AudioParameterInt> (ID (id + "ch"), nm + "channel", 1, 16, 1));
            }
            g2->addChild (std::make_unique<juce::AudioParameterBool> (ID ("mmOn"), "Metamorph on", false));
            g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("mmA"), "Metamorph clip A", 0, 4096, 0));
            g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("mmB"), "Metamorph clip B", 0, 4096, 0));
            g2->addChild (std::make_unique<juce::AudioParameterChoice> (ID ("mmMode"), "Metamorph moves",
                juce::StringArray { "Over the bars and back", "Over the bars, then stays", "With pad X", "With pad Y", "With macro 1", "With macro 2", "With macro 3", "With macro 4" }, 0));
            g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("mmBars"), "Metamorph bars", 1, 64, 8));
            g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("mmSeed"), "Metamorph seed", 1, 999, 1));
            g2->addChild (std::make_unique<juce::AudioParameterInt> (ID ("mmCh"), "Metamorph channel", 1, 16, 1));
            layout.add (std::move (g2));
        }
        // which voice each lane plays: 0 its part's own, 1 the voice you're on, 2 + a part voice from any bank (set on its part)
        {
            auto gv = std::make_unique<juce::AudioProcessorParameterGroup> ("clockVoices", "Clockwork voices", " | ");
            for (int e = 0; e < evk::clockwork::NumEngines; ++e)
                for (int n = 0; n < clockLanes (e); ++n)
                    gv->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { laneVoiceId (e, n), 1 },
                        juce::String (evk::clockwork::engineName (e)) + " " + juce::String (n + 1) + " voice", 0, 2 + kLibraryVoiceBase + 4096, 0));
            layout.add (std::move (gv));
        }
        {
            // the master (an Evenkeel addition): a compressor and a brickwall limiter on everything, after the mix
            auto gm = std::make_unique<juce::AudioProcessorParameterGroup> ("master", "Master", " | ");
            auto db = [] (float lo, float hi) { return juce::NormalisableRange<float> (lo, hi, 0.1f); };
            auto skewed = [] (float lo, float hi, float centre) { juce::NormalisableRange<float> r (lo, hi); r.setSkewForCentre (centre); return r; };
            auto dbAttr = juce::AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction ([] (float v, int) { return juce::String (v, 1) + " dB"; });
            auto msAttr = juce::AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction ([] (float v, int) { return v < 10 ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms"; });
            gm->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "mcOn", 1 }, "Master compressor on", false));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcThresh", 1 }, "Master compressor threshold", db (-60, 0), -18.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcRatio", 1 }, "Master compressor ratio", skewed (1, 20, 4), 2.0f,
                juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return juce::String (v, v < 10 ? 1 : 0) + ":1"; })));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcAttack", 1 }, "Master compressor attack", skewed (0.1f, 100, 10), 20.0f, msAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcRelease", 1 }, "Master compressor release", skewed (10, 1000, 150), 200.0f, msAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcKnee", 1 }, "Master compressor knee", db (0, 12), 6.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcMakeup", 1 }, "Master compressor makeup", db (0, 24), 0.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mcMix", 1 }, "Master compressor mix", juce::NormalisableRange<float> (0, 100, 1), 100.0f,
                juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; })));
            gm->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "mlOn", 1 }, "Master limiter on", false));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mlDrive", 1 }, "Master limiter drive", db (0, 30), 0.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mlCeiling", 1 }, "Master limiter ceiling", db (-12, 0), -0.3f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mlRelease", 1 }, "Master limiter release", skewed (1, 500, 50), 50.0f, msAttr));
            gm->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "mlTp", 1 }, "Master limiter in true peak", true));
            gm->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mlTarget", 1 }, "Loudness target",
                juce::StringArray { "None", "-9 LUFS (loud club)", "-11 LUFS (club)", "-14 LUFS (streaming)", "-16 LUFS (Apple Music, podcasts)", "-23 LUFS (broadcast)" }, 3));
            // the EQ
            auto hzAttr = juce::AudioParameterFloatAttributes().withLabel ("Hz").withStringFromValueFunction ([] (float v, int) { return v >= 1000 ? juce::String (v / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; });
            auto qAttr = juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return "Q " + juce::String (v, 1); });
            gm->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "meqOn", 1 }, "Master EQ on", false));
            gm->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "meqCut", 1 }, "Master EQ low cut", juce::StringArray { "Off", "20 Hz", "30 Hz", "40 Hz", "60 Hz", "80 Hz" }, 0));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqLowF", 1 }, "Master EQ low shelf frequency", skewed (20, 500, 100), 100.0f, hzAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqLowG", 1 }, "Master EQ low shelf gain", db (-12, 12), 0.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB1F", 1 }, "Master EQ bell 1 frequency", skewed (40, 2000, 250), 250.0f, hzAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB1G", 1 }, "Master EQ bell 1 gain", db (-12, 12), 0.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB1Q", 1 }, "Master EQ bell 1 width (Q)", skewed (0.3f, 6, 1), 1.0f, qAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB2F", 1 }, "Master EQ bell 2 frequency", skewed (500, 16000, 3000), 3000.0f, hzAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB2G", 1 }, "Master EQ bell 2 gain", db (-12, 12), 0.0f, dbAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqB2Q", 1 }, "Master EQ bell 2 width (Q)", skewed (0.3f, 6, 1), 1.0f, qAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqHighF", 1 }, "Master EQ high shelf frequency", skewed (2000, 20000, 8000), 10000.0f, hzAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "meqHighG", 1 }, "Master EQ high shelf gain", db (-12, 12), 0.0f, dbAttr));
            // saturation and stereo
            auto pctAttr = juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; });
            gm->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "msatOn", 1 }, "Master saturation on", false));
            gm->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "msatType", 1 }, "Master saturation kind", juce::StringArray { "Tape", "Tube" }, 0));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "msatDrive", 1 }, "Master saturation drive", juce::NormalisableRange<float> (0, 100, 1), 30.0f, pctAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "msatMix", 1 }, "Master saturation mix", juce::NormalisableRange<float> (0, 100, 1), 100.0f, pctAttr));
            gm->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mstWidth", 1 }, "Master stereo width", juce::NormalisableRange<float> (0, 200, 1), 100.0f, pctAttr));
            gm->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mstBassMono", 1 }, "Master bass in mono below", juce::StringArray { "Off", "80 Hz", "120 Hz", "160 Hz", "200 Hz" }, 0));
            layout.add (std::move (gm));
        }
        {
            // each part's channel compressor (an Evenkeel addition), with its sidechain key
            auto gc = std::make_unique<juce::AudioProcessorParameterGroup> ("chcomp", "Channel compressors", " | ");
            auto dbAttr = juce::AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction ([] (float v, int) { return juce::String (v, 1) + " dB"; });
            auto msAttr = juce::AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction ([] (float v, int) { return v < 10 ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms"; });
            auto skewed = [] (float lo, float hi, float centre) { juce::NormalisableRange<float> r (lo, hi); r.setSkewForCentre (centre); return r; };
            juce::StringArray keyNames { "Itself" };
            for (int k = 1; k <= 16; ++k) keyNames.add ("Part " + juce::String (k));
            for (int c = 1; c <= 16; ++c)
            {
                const juce::String id = "pc" + juce::String (c), nm = "Part " + juce::String (c) + " compressor ";
                gc->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id + "On", 1 }, nm + "on", false));
                gc->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id + "Thresh", 1 }, nm + "threshold", juce::NormalisableRange<float> (-60, 0, 0.1f), -20.0f, dbAttr));
                gc->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id + "Ratio", 1 }, nm + "ratio", skewed (1, 20, 4), 4.0f,
                    juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return juce::String (v, v < 10 ? 1 : 0) + ":1"; })));
                gc->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id + "Attack", 1 }, nm + "attack", skewed (0.1f, 100, 10), 10.0f, msAttr));
                gc->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id + "Release", 1 }, nm + "release", skewed (10, 1000, 150), 150.0f, msAttr));
                gc->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id + "Makeup", 1 }, nm + "makeup", juce::NormalisableRange<float> (0, 24, 0.1f), 0.0f, dbAttr));
                gc->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "Key", 1 }, nm + "key (sidechain)", keyNames, 0));
                gc->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id + "KeyF", 1 }, nm + "key filter", juce::StringArray { "All", "Lows (kick)", "Highs" }, 0));
            }
            layout.add (std::move (gc));
        }
        // humanize, per sequencer
        auto gh = std::make_unique<juce::AudioProcessorParameterGroup> ("clockHuman", "Clockwork humanize", " | ");
        for (int e = 0; e < evk::clockwork::NumEngines; ++e)
        {
            const juce::String id = humanizeId (e, ""), nm = juce::String (evk::clockwork::engineName (e)) + " humanize ";
            gh->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "T", 1 }, nm + "timing", 0, 100, 0, juce::AudioParameterIntAttributes().withLabel ("%")));
            gh->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "V", 1 }, nm + "velocity", 0, 100, 0, juce::AudioParameterIntAttributes().withLabel ("%")));
            gh->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "L", 1 }, nm + "length", 0, 100, 0, juce::AudioParameterIntAttributes().withLabel ("%")));
            gh->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "F", 1 }, nm + "feel", -50, 50, 0));
            gh->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id + "S", 1 }, nm + "take", 1, 999, 1));
        }
        layout.add (std::move (gh));
    }
    // every voice setting, grouped by edit job (DAWs show the groups as folders)
    for (const auto& job : evk::editJobs())
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> ("job_" + juce::String (job).retainCharacters ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"),
                                                                           juce::String (job), " | ");
        for (const auto& d : evk::allParams())
        {
            if (d.job != job) continue;
            const juce::String id = paramId (d), name (d.name);
            if (d.show == evk::ParamDef::Show::Choice)
            {
                juce::StringArray items;
                for (const auto& c : d.choices) items.add (juce::String (c));
                group->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, name, items, 0));
            }
            else
            {
                const evk::ParamDef* def = &d;
                group->addChild (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id, 1 }, name, d.min, d.max, d.min,
                    juce::AudioParameterIntAttributes().withStringFromValueFunction ([def, owner] (int v, int)
                    {
                        return juce::String (owner != nullptr ? evk::formatParam (*def, v, owner->contextFor (*def)) : evk::formatParam (*def, v));
                    })));
            }
        }
        layout.add (std::move (group));
    }
    return layout;
}

EvenkeelProcessor::EvenkeelProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                         .withOutput ("Output 2", juce::AudioChannelSet::stereo(), false)),
      params (*this, nullptr, "params", createLayout (this))
{
    for (auto& t : fxTypes) t.store (-1);
    setPanLabels();
    {
        juce::PropertiesFile::Options o;              // ~/Library/Application Support/Evenkeel/Evenkeel.prefs
        o.applicationName = "Evenkeel";
        o.filenameSuffix = ".prefs";
        o.folderName = "Evenkeel";
        o.osxLibrarySubFolder = "Application Support";
        appPrefs = std::make_unique<juce::PropertiesFile> (o);
    }
    synth.setWaveBank (waveBank.get());
    rack.setWaveBank (waveBank.get());
    {
        auto b = std::make_shared<evk::DiskImage>();
        std::string e;
        if (evk::DiskImage::parse (evk::bank::make(), *b, e)) { standIn = b; rack.setStandIn (standIn.get()); }
    }
    for (const auto& f : presetDataFolder().findChildFiles (juce::File::findFiles, false, "*.syx"))   // real preset pans, tunings
    {
        juce::MemoryBlock mb;
        if (f.loadFileAsData (mb)) evk::loadPresetData (std::vector<uint8_t> ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize()));
    }
    if (evk::presetPanCount() + evk::presetTuningCount() > 0 && standIn != nullptr)   // the stand-in bank was decoded before them
    {
        auto b = std::make_shared<evk::DiskImage> (*standIn);
        for (int k = 0; k < (int) b->voices.size(); ++k) b->reparseVoice (k);
        standIn = b; rack.setStandIn (standIn.get());
    }
    loadBankEdits (BankEvenkeel);                   // your versions of Evenkeel's voices
    for (int pb = 1; pb <= 2; ++pb)                 // the synth's own factory presets, if a dump of them was given
        if (const auto f = presetBankFile (pb); f.existsAsFile()) { juce::String m; loadPresetDump (f, pb, m); }
    for (const auto& f : cardFolder().findChildFiles (juce::File::findFiles, false))   // the voice card still inserted
    {
        std::shared_ptr<evk::DiskImage> img;
        if (loadVoiceCard (f, img).isEmpty()) { voiceCard = img; cardName = f.getFileName(); loadBankEdits (BankCard); rack.setCard (voiceCard.get(), cardName.toStdString()); break; }
    }
    rescanLibrary();                                // My voices
    keyboardState.addListener (this);           // on-screen and computer keys: playing a key can pick a drum key
    {
        useRom = appPrefs->getValue ("waveSource", "rom") != "standins";
        if (const juce::File folder (appPrefs->getValue ("waveFolder")); folder.isDirectory()) waveFolder = folder;
        juce::String report;
        rebuildWaveBank (report);
        if (useRom && ! isRomInstalled()) buildRom();               // first start: make Evenkeel's wave ROM
        ensureInternalBank();                                      // and its own internal bank, unless you chose one
    }
    {
        static const char* f[10] = { "on", "steps", "pulses", "rot", "div", "note", "vel", "acc", "gate", "ch" };
        for (int n = 0; n < kLanes; ++n)
            for (int k = 0; k < 10; ++k)
                lanePar[(size_t) n][(size_t) k] = params.getRawParameterValue ("eu" + juce::String (n + 1) + f[k]);
        laneRun = params.getRawParameterValue ("euRun");
        for (int n = 0; n < kLanes; ++n)
        {
            const juce::String i = "eu" + juce::String (n + 1);
            laneMore[(size_t) n] = { params.getRawParameterValue (i + "mode"), params.getRawParameterValue (i + "maskA"), params.getRawParameterValue (i + "maskB"),
                                     params.getRawParameterValue (i + "speed"), params.getRawParameterValue (i + "swing") };
        }
        auto P = [this] (const juce::String& id) { auto* v = params.getRawParameterValue (id); jassert (v != nullptr); return v; };
        for (int n = 0; n < evk::clockwork::kTuringLanes; ++n)
        {
            const juce::String i = "tm" + juce::String (n + 1);
            clk.tm[(size_t) n] = { P (i + "on"), P (i + "len"), P (i + "lock"), P (i + "dens"), P (i + "note"), P (i + "oct"), P (i + "scale"),
                                   P (i + "div"), P (i + "vel"), P (i + "gate"), P (i + "ch"), P (i + "seed") };
        }
        clk.gr = { P ("grOn"), P ("grX"), P ("grY"), P ("grXfrom"), P ("grYfrom"), P ("grChaos"), P ("grSeed"), P ("grDiv"), P ("grCh"), P ("grAcc"),
                   { P ("grKdens"), P ("grSdens"), P ("grHdens") }, { P ("grKnote"), P ("grSnote"), P ("grHnote") }, { P ("grKvel"), P ("grSvel"), P ("grHvel") } };
        clockHits.reserve (2048);
        for (const auto& id : clockParamIds()) clk.more[id.toStdString()] = params.getRawParameterValue (id);
        for (int e = 0; e < evk::clockwork::NumEngines; ++e)
            for (int n = 0; n < clockLanes (e); ++n) laneVoiceP[(size_t) e][(size_t) n] = params.getRawParameterValue (laneVoiceId (e, n));
        for (int e = 0; e < evk::clockwork::NumEngines; ++e)
            clk.hu[(size_t) e] = { P (humanizeId (e, "T")), P (humanizeId (e, "V")), P (humanizeId (e, "L")), P (humanizeId (e, "F")), P (humanizeId (e, "S")) };
        for (int k = 0; k < 4; ++k) macroParam[k] = params.getRawParameterValue ("macro" + juce::String (k + 1));
        for (int bb = 0; bb < evk::kFxBuses; ++bb)
        {
            auto rp = [this] (const juce::String& id) { return static_cast<juce::RangedAudioParameter*> (params.getParameter (id)); };
            fxRetP[bb] = rp (fxId (bb, "ret")); fxMuteP[bb] = rp (fxId (bb, "mute")); fxInsertP[bb] = rp (fxId (bb, "insert"));
            fxIntoP[bb] = rp (fxId (bb, "into")); fxIntoAmtP[bb] = rp (fxId (bb, "intoAmt"));
            for (int sl = 0; sl < evk::kFxSlots; ++sl)
            {
                fxTypeP[bb][sl] = rp (fxSlotId (bb, sl, "type")); fxMixP[bb][sl] = rp (fxSlotId (bb, sl, "mix"));
                for (int i = 0; i < evk::kFxValues; ++i) fxValP[bb][sl][i] = rp (fxValueId (bb, sl, i));
            }
            for (int c = -1; c < 16; ++c) fxSendRaw[bb][c < 0 ? 16 : c] = params.getRawParameterValue (fxSendId (bb, c));
        }
        for (auto* prm : getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
                if (rp->paramID.startsWith ("fx") && rp->paramID != "fxOn") { fxAllParams.push_back (rp); rp->addListener (&fxWatcher); }
        // the FX section's own movers start like a voice's: quarter-note sine LFOs, lanes empty
        padXParam = params.getRawParameterValue ("padX");
        for (int c = 0; c < 16; ++c)
        {
            const juce::String id = "pc" + juce::String (c + 1);
            chP[(size_t) c] = { params.getRawParameterValue (id + "On"), params.getRawParameterValue (id + "Thresh"), params.getRawParameterValue (id + "Ratio"),
                                params.getRawParameterValue (id + "Attack"), params.getRawParameterValue (id + "Release"), params.getRawParameterValue (id + "Makeup"),
                                params.getRawParameterValue (id + "Key"), params.getRawParameterValue (id + "KeyF") };
        }
        {
            auto R = [this] (const char* id) { return params.getRawParameterValue (id); };
            mst2 = { R ("mlTp"), R ("meqOn"), R ("meqCut"), R ("meqLowF"), R ("meqLowG"), R ("meqB1F"), R ("meqB1G"), R ("meqB1Q"), R ("meqB2F"), R ("meqB2G"),
                     R ("meqB2Q"), R ("meqHighF"), R ("meqHighG"), R ("msatOn"), R ("msatType"), R ("msatDrive"), R ("msatMix"), R ("mstWidth"), R ("mstBassMono") };
        }
        mstP = { params.getRawParameterValue ("mcOn"), params.getRawParameterValue ("mcThresh"), params.getRawParameterValue ("mcRatio"),
                 params.getRawParameterValue ("mcAttack"), params.getRawParameterValue ("mcRelease"), params.getRawParameterValue ("mcKnee"),
                 params.getRawParameterValue ("mcMakeup"), params.getRawParameterValue ("mcMix"), params.getRawParameterValue ("mlOn"),
                 params.getRawParameterValue ("mlDrive"), params.getRawParameterValue ("mlCeiling"), params.getRawParameterValue ("mlRelease") };
        {
            auto put = [this] (const juce::String& id, std::atomic<float>& a) { a.store (-1.0f); liveMap[id] = &a; };
            for (int k = 0; k < 4; ++k) put ("macro" + juce::String (k + 1), liveMacro[k]);
            for (auto& d : liveDepth) d.store (-1.0f);
            put ("padX", livePad[0]); put ("padY", livePad[1]);
            for (int bb = 0; bb < 6; ++bb)
            {
                put (fxId (bb, "ret"), liveFxRet[bb]);
                for (int c = -1; c < 16; ++c) put (fxSendId (bb, c), liveFxSend[bb][c < 0 ? 16 : c]);
                for (int sl = 0; sl < 3; ++sl)
                {
                    put (fxSlotId (bb, sl, "mix"), liveFxMix[bb][sl]);
                    for (int i = 0; i < 20; ++i) put (fxValueId (bb, sl, i), liveFxVal[bb][sl][i]);
                }
            }
        }
        padYParam = params.getRawParameterValue ("padY");
        updateLaneMasks();
    }
    for (auto& m : opMeters) m.store (0.0f);
    for (auto& a : trackActivity) a.store (0.0f);
    partOverride.fill (-1);
    for (auto& c : ccMap) c.store (-1);
    const size_t n = evk::allParams().size();
    pendingValue = std::make_unique<std::atomic<int>[]> (n);
    pendingDirty = std::make_unique<std::atomic<bool>[]> (n);
    for (size_t i = 0; i < n; ++i) { pendingValue[i].store (0); pendingDirty[i].store (false); }
    for (const auto& d : evk::allParams()) params.addParameterListener (paramId (d), this);
    for (auto* prm : getParameters())                    // the controls the Perform panel's Learn can link to
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
            if (! rp->getParameterID().startsWith ("v_") && canTarget (rp->getParameterID().toStdString()))
                params.addParameterListener (rp->getParameterID(), this);
    startTimerHz (60);
    fxIn.reserve (512); fxOut.reserve (1024); ctl.reserve (256); partEvents.reserve (2048);
    carryNotes.reserve (1024); carryCtl.reserve (256); carryParts.reserve (2048);
}

bool EvenkeelProcessor::loadDisk (const juce::File& file, juce::String& error)
{
    auto img = std::make_shared<evk::DiskImage>();
    std::string err;
    if (! evk::DiskImage::load (file.getFullPathName().toStdString(), *img, err))
    {
        error = err;
        return false;
    }
    evk::Sequence fresh = evk::Sequence::fromDisk (img->song);
    fresh.name = img->title;
    evk::tracksToBlocks (fresh);                                    // one kind of thing: the disk's tracks and patterns as blocks
    auto timeline = evk::SongPlayer::build (fresh.withBlocks());   // built outside the lock
    recActive.store (false);
    recRoute.store (-1);
    stepRecording = false;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        synth.setVoice (nullptr);
        rack.allNotesOff();
        retired = disk;
        disk = img;
        voiceIndex = -1;
        multiIndex = 0;
        partOverride.fill (-1);
        player.setTimeline (timeline, false);
        if (! disk->multis.empty())
            rack.assignFromMulti (*disk, disk->multis[0]);
        refreshEffects();
    }
    setPanLabels();
    retired.reset();
    seq = std::move (fresh);
    songKey = -1;
    seqDirty = false;
    seqChanged = false;
    patternMode = -1;
    takeNotes.clear(); openTake.clear();
    ++seqSerial;
    diskFile = file;
    sessionFile = juce::File();
    clearHistory();
    if (! batchCopy) noteRecent (file);           // (a folder bounce's disks aren't yours to reopen)
    songPlaying.store (false);
    songPosition.store (0.0);
    for (auto& m : trackMute) m.store (false);
    for (auto& s : trackSolo) s.store (false);
    resetProjectSettings();

    if (! disk->song.empty())
        if (auto* p = params.getParameter ("tempo"))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) disk->song.tempoGuess));

    int first = 0;
    for (size_t i = 0; i < disk->voices.size(); ++i)
        if (disk->voices[i].decoded) { first = (int) i; break; }
    selectVoice (first);
    updateHostDisplay();
    return true;
}

// ---------------------------------------------------------------- the FX buses
juce::String EvenkeelProcessor::fxId (int bus, const char* what) { return "fx" + juce::String (bus + 1) + what; }
juce::String EvenkeelProcessor::fxSlotId (int bus, int slot, const char* what) { return "fx" + juce::String (bus + 1) + "s" + juce::String (slot + 1) + what; }
juce::String EvenkeelProcessor::fxValueId (int bus, int slot, int i) { return fxSlotId (bus, slot, "v") + juce::String (i); }
juce::String EvenkeelProcessor::fxSendId (int bus, int part) { return fxId (bus, "send") + (part < 0 ? juce::String ("Kbd") : juce::String (part + 1)); }

int EvenkeelProcessor::fxSlotType (int bus, int slot) const
{
    return juce::jlimit (0, evk::FxNumTypes - 1, juce::roundToInt (fxTypeP[bus][slot]->convertFrom0to1 (fxTypeP[bus][slot]->getValue())));
}
float EvenkeelProcessor::fxSlotValue (int bus, int slot, int i) const
{
    const auto& d = evk::fxParams (fxSlotType (bus, slot));
    return i < (int) d.size() ? evk::fxToValue (d[(size_t) i], fxValP[bus][slot][i]->getValue()) : 0.0f;
}
void EvenkeelProcessor::setFxSlotValue (int bus, int slot, int i, float value)
{
    const auto& d = evk::fxParams (fxSlotType (bus, slot));
    if (i < 0 || i >= (int) d.size()) return;
    auto* p = fxValP[bus][slot][i];
    p->beginChangeGesture(); p->setValueNotifyingHost (evk::fxToNorm (d[(size_t) i], value)); p->endChangeGesture();
}
void EvenkeelProcessor::setFxSlotType (int bus, int slot, int type)
{
    FxScope scope (*this, "FX " + juce::String (bus + 1) + " slot " + juce::String (slot + 1) + ": " + evk::fxTypeName (juce::jlimit (0, evk::FxNumTypes - 1, type)));
    type = juce::jlimit (0, evk::FxNumTypes - 1, type);
    auto set = [] (juce::RangedAudioParameter* p, float norm) { p->beginChangeGesture(); p->setValueNotifyingHost (norm); p->endChangeGesture(); };
    set (fxTypeP[bus][slot], fxTypeP[bus][slot]->convertTo0to1 ((float) type));
    const auto& d = evk::fxParams (type);
    for (int i = 0; i < evk::kFxValues; ++i) set (fxValP[bus][slot][i], i < (int) d.size() ? evk::fxToNorm (d[(size_t) i], d[(size_t) i].def) : 0.0f);
    set (fxMixP[bus][slot], evk::fxTypeDefaultMix (type, fxInsertP[bus]->getValue() > 0.5f));
}
void EvenkeelProcessor::applyFxPreset (int bus, int slot, int presetIndex)
{
    const auto& all = evk::fxPresets();
    if (presetIndex < 0 || presetIndex >= (int) all.size()) return;
    const auto& pr = all[(size_t) presetIndex];
    FxScope scope (*this, "FX " + juce::String (bus + 1) + " preset " + juce::String (pr.name));
    if (fxSlotType (bus, slot) != pr.type) setFxSlotType (bus, slot, pr.type);
    const auto& d = evk::fxParams (pr.type);
    for (int i = 0; i < (int) d.size(); ++i)
    {
        auto* p = fxValP[bus][slot][i];
        p->beginChangeGesture(); p->setValueNotifyingHost (evk::fxToNorm (d[(size_t) i], pr.v[(size_t) i])); p->endChangeGesture();
    }
    // the presets' mixes are for an insert; on a send the bus gives the effect alone (the dry is already in the mix)
    auto* m = fxMixP[bus][slot];
    const bool insert = fxInsertP[bus]->getValue() > 0.5f;
    m->beginChangeGesture(); m->setValueNotifyingHost (insert || ! evk::fxIsModulation (pr.type) ? pr.mix : 1.0f); m->endChangeGesture();
}
void EvenkeelProcessor::setFxInsert (int bus, bool on)
{
    auto set = [] (juce::RangedAudioParameter* p, float norm) { p->beginChangeGesture(); p->setValueNotifyingHost (norm); p->endChangeGesture(); };
    if ((fxInsertP[bus]->getValue() > 0.5f) == on) return;
    FxScope scope (*this, "FX " + juce::String (bus + 1) + (on ? " insert on" : " insert off"));
    set (fxInsertP[bus], on ? 1.0f : 0.0f);
    // slots still at the other way's starting mix move to this way's; the return to 100% for an insert (it is the part's level now)
    for (int s = 0; s < evk::kFxSlots; ++s)
    {
        const int t = fxSlotType (bus, s);
        if (t == evk::FxNone) continue;
        if (std::abs (fxMixP[bus][s]->getValue() - evk::fxTypeDefaultMix (t, ! on)) < 0.02f) set (fxMixP[bus][s], evk::fxTypeDefaultMix (t, on));
    }
    if (on) set (fxRetP[bus], 1.0f);
}
EvenkeelProcessor::FxSnap EvenkeelProcessor::takeFxSnap() const
{
    FxSnap s;
    s.v.reserve (fxAllParams.size());
    for (auto* rp : fxAllParams) s.v.push_back (rp->getValue());
    for (int k = 0; k < kFxRoutes; ++k)
    {
        s.src[(size_t) k] = fxRoutes[(size_t) k].source.load();
        s.tgt[(size_t) k] = fxRoutes[(size_t) k].target.load();
        s.amt[(size_t) k] = fxRoutes[(size_t) k].amount.load();
    }
    s.movers = getFxMovers();
    return s;
}
void EvenkeelProcessor::restoreFxSnap (const FxSnap& s)
{
    ++fxBatch;
    for (size_t i = 0; i < fxAllParams.size() && i < s.v.size(); ++i)
        if (fxAllParams[i]->getValue() != s.v[i]) fxAllParams[i]->setValueNotifyingHost (s.v[i]);
    for (int k = 0; k < kFxRoutes; ++k)
    {
        fxRoutes[(size_t) k].source.store (s.src[(size_t) k]);
        fxRoutes[(size_t) k].target.store (s.tgt[(size_t) k]);
        fxRoutes[(size_t) k].amount.store (s.amt[(size_t) k]);
    }
    setFxMovers (s.movers);
    --fxBatch;
}
void EvenkeelProcessor::pushFxStep (const FxSnap& before, const FxSnap& after, const juce::String& what)
{
    if (before == after) return;
    const auto now = juce::Time::getMillisecondCounter();
    auto& u = undoStack;
    if (! u.empty() && u.back().fxAfter != nullptr && u.back().what == what && now - u.back().time < 1000)
    {
        u.back().fxAfter = std::make_shared<const FxSnap> (after);          // a drag or a run of steps drawn: one step
        u.back().time = now;
    }
    else
    {
        EditStep st;
        st.voice = voiceIndex; st.element = editElement; st.time = now; st.what = what;
        st.fxBefore = std::make_shared<const FxSnap> (before);
        st.fxAfter = std::make_shared<const FxSnap> (after);
        u.push_back (std::move (st));
        if (u.size() > 400) u.erase (u.begin());
    }
    redoStack.clear();
    sendChangeMessage();
}
void EvenkeelProcessor::fxEdit (const juce::String& what, const std::function<void()>& change)
{
    FxScope scope (*this, what);
    change();
}
EvenkeelProcessor::FxScope::FxScope (EvenkeelProcessor& o, const juce::String& w) : p (o), what (w)
{
    if (p.fxBatch++ == 0) before = std::make_unique<FxSnap> (p.takeFxSnap());
}
EvenkeelProcessor::FxScope::~FxScope()
{
    if (--p.fxBatch == 0 && before != nullptr) p.pushFxStep (*before, p.takeFxSnap(), what);
}
void EvenkeelProcessor::FxGestureWatcher::parameterGestureChanged (int index, bool starting)
{
    // a knob, switch or menu on the FX tab or the Mixer: one step per gesture (the message thread only)
    if (p.fxBatch > 0 || ! juce::MessageManager::existsAndIsCurrentThread()) return;
    auto* prm = p.getParameters()[index];
    if (starting)
    {
        if (p.fxGestureBefore == nullptr) { p.fxGestureBefore = std::make_unique<FxSnap> (p.takeFxSnap()); p.fxGestureName = prm->getName (64); }
    }
    else if (p.fxGestureBefore != nullptr)
    {
        auto before = std::move (p.fxGestureBefore);
        p.pushFxStep (*before, p.takeFxSnap(), p.fxGestureName);
    }
}
bool EvenkeelProcessor::fxIsInsert (int bus) const { return fxInsertP[bus]->getValue() > 0.5f; }
int EvenkeelProcessor::fxInto (int bus) const
{
    return juce::roundToInt (fxIntoP[bus]->convertFrom0to1 (fxIntoP[bus]->getValue())) - 1;
}
bool EvenkeelProcessor::fxIntoAllowed (int from, int to) const
{
    if (to < 0) return true;
    if (to == from) return false;
    for (int b = to, hops = 0; b >= 0 && hops < evk::kFxBuses; b = fxInto (b), ++hops)   // follow on from the target: a loop comes back
        if (b == from) return false;
    return true;
}
const char* EvenkeelProcessor::fxSourceName (int k)
{
    static const char* n[kFxSources] = { "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Pad X", "Pad Y", "FX LFO 1", "FX LFO 2",
                                         "FX lane A", "FX lane B", "Mod wheel", "Aftertouch" };
    return n[juce::jlimit (0, kFxSources - 1, k)];
}
juce::String EvenkeelProcessor::fxTargetName (int target) const
{
    if (target <= 0) return "(nothing)";
    const int bus = (target - 1) / 100, what = (target - 1) % 100;
    const juce::String bn = "FX " + juce::String (bus + 1);
    if (what == 90) return bn + " return";
    if (what == 91) return bn + " every send";
    const int slot = what / 25, i = what % 25;
    const int type = fxSlotType (bus, juce::jlimit (0, 2, slot));
    const juce::String sn = bn + " " + evk::fxTypeName (type) + " (slot " + juce::String (slot + 1) + ")";
    if (i == 20) return sn + " mix";
    const auto& d = evk::fxParams (type);
    return i < (int) d.size() ? sn + " " + juce::String (d[(size_t) i].name) : sn + " control " + juce::String (i + 1);
}
evk::ModMatrix EvenkeelProcessor::getFxMovers() const
{
    const juce::SpinLock::ScopedLockType l (fxMoversLock);
    return fxMovers;
}
void EvenkeelProcessor::setFxMovers (const evk::ModMatrix& m)
{
    const juce::SpinLock::ScopedLockType l (fxMoversLock);
    fxMovers = m;
}

const std::vector<juce::RangedAudioParameter*>& EvenkeelProcessor::projectParams()
{
    // the settings that belong to a song rather than to the disk's voices (the FX section's are in fxAllParams; tempo apart)
    if (projParams.empty())
    {
        juce::StringArray ids { "scaleRoot", "scaleType", "arpOn", "arpMode", "arpRate", "arpOctaves", "arpGate", "arpLatch", "fxOn",
                                "originalOnly", "midiMode", "euRun", "macro1", "macro2", "macro3", "macro4", "padX", "padY",
                                "mcOn", "mcThresh", "mcRatio", "mcAttack", "mcRelease", "mcKnee", "mcMakeup", "mcMix", "mlOn", "mlDrive", "mlCeiling", "mlRelease",
                                "mlTp", "mlTarget", "meqOn", "meqCut", "meqLowF", "meqLowG", "meqB1F", "meqB1G", "meqB1Q", "meqB2F", "meqB2G", "meqB2Q", "meqHighF", "meqHighG",
                                "msatOn", "msatType", "msatDrive", "msatMix", "mstWidth", "mstBassMono" };
        for (int c = 1; c <= 16; ++c)
            for (auto* f : { "On", "Thresh", "Ratio", "Attack", "Release", "Makeup", "Key", "KeyF" }) ids.add ("pc" + juce::String (c) + f);
        for (int n = 1; n <= kLanes; ++n)
            for (auto* f : { "on", "steps", "pulses", "rot", "div", "note", "vel", "acc", "gate", "ch", "mode", "maskA", "maskB", "speed", "swing" })
                ids.add ("eu" + juce::String (n) + f);
        ids.addArray (clockParamIds());
        for (auto& id : ids) if (auto* rp = params.getParameter (id)) projParams.push_back (rp);
    }
    return projParams;
}

void EvenkeelProcessor::resetProjectSettings()
{
    ++fxBatch;                                           // not undo steps of their own
    struct Done { int& n; ~Done() { --n; } } done { fxBatch };
    auto reset = [this] (const juce::String& id)
    {
        if (auto* p = params.getParameter (id)) p->setValueNotifyingHost (p->getDefaultValue());
    };
    for (auto* rp : projectParams()) rp->setValueNotifyingHost (rp->getDefaultValue());
    reset ("tempo");
    for (auto& m : macroNames) m = {};
    padSpring.store (false);
    // the FX section as on a fresh start: every bus, slot and send at its default, no routes, the movers as new
    for (auto* rp : fxAllParams) if (rp->getValue() != rp->getDefaultValue()) rp->setValueNotifyingHost (rp->getDefaultValue());
    for (auto& r : fxRoutes) { r.source.store (-1); r.target.store (0); r.amount.store (0.5f); }
    setFxMovers (evk::ModMatrix {});
    songLoop.store (false);
    rec = RecSettings();
    stepDivision = 8; stepVelocity = 88; stepGatePercent = 90; stepCursor = 0;
    clickMode.store (1); clickDivision.store (4);
    uiBend.store (8192); uiMod1.store (0); uiMod2.store (0);
    panic();                                      // (audio thread) nothing left latched in the arpeggiator
}

juce::String EvenkeelProcessor::bankName (int bank)
{
    static const char* n[] = { "Internal", "Preset 1", "Preset 2", "Card", "Evenkeel", "My voices" };
    return bank >= 0 && bank < NumBanks ? n[bank] : "";
}

void EvenkeelProcessor::setBrowseBank (int bank)
{
    if (bank < 0 || bank >= NumBanks || bank == browseBank) return;
    browseBank = bank;
    if (bank == BankLibrary) rescanLibrary();          // files you added or moved
    if (bank == BankInternal && auditionBank != BankInternal && voiceIndex >= 0) selectVoice (voiceIndex);   // back to the voice being edited
    sendChangeMessage();
}

int EvenkeelProcessor::bankSize (int bank) const
{
    switch (bank)
    {
        case BankInternal: return disk != nullptr ? (int) disk->voices.size() : 0;
        case BankPreset1: case BankPreset2: return 64;
        case BankEvenkeel: return standIn != nullptr ? (int) standIn->voices.size() : 0;
        case BankCard: return voiceCard != nullptr ? juce::jmin (64, (int) voiceCard->voices.size()) : 0;
        case BankLibrary: return (int) library.size();
        default: return 0;
    }
}

const evk::Voice* EvenkeelProcessor::bankVoice (int bank, int k) const
{
    if (k < 0 || k >= bankSize (bank)) return nullptr;
    switch (bank)
    {
        case BankInternal: return &disk->voices[(size_t) k];
        case BankEvenkeel: return &standIn->voices[(size_t) k];
        case BankCard: return &voiceCard->voices[(size_t) k];
        case BankLibrary: return k == libLoaded && libImage != nullptr ? &libImage->voices[(size_t) libSlot] : &library[(size_t) k].voice;
        case BankPreset1: case BankPreset2:
        {
            const int pb = bank == BankPreset1 ? 1 : 2;
            if (const auto* img = presetBanks[(size_t) pb - 1].get(); img != nullptr && k < (int) img->voices.size()) return &img->voices[(size_t) k];
            if (standIn == nullptr) return nullptr;
            const int s = evk::PartRack::standInFor (*standIn, pb, k + 1);
            return s >= 0 ? &standIn->voices[(size_t) s] : nullptr;
        }
        default: return nullptr;
    }
}

bool EvenkeelProcessor::bankVoiceIsStandIn (int bank, int k) const
{
    return (bank == BankPreset1 || bank == BankPreset2) && presetBanks[(size_t) (bank == BankPreset1 ? 0 : 1)] == nullptr && bankVoice (bank, k) != nullptr;
}

juce::String EvenkeelProcessor::bankVoiceName (int bank, int k) const
{
    if (bank == BankPreset1 || bank == BankPreset2) return evk::bank::factoryPresetName (bank == BankPreset1 ? 1 : 2, k + 1);
    if (bank == BankLibrary) return k >= 0 && k < (int) library.size() ? library[(size_t) k].name : juce::String();
    if (const auto* v = bankVoice (bank, k)) return juce::String (v->name).trim();
    return {};
}

evk::DiskImage* EvenkeelProcessor::bankImage (int bank) const
{
    switch (bank)
    {
        case BankInternal: return disk.get();
        case BankPreset1: return presetBanks[0].get();
        case BankPreset2: return presetBanks[1].get();
        case BankCard: return voiceCard.get();
        case BankEvenkeel: return standIn.get();
        case BankLibrary: return libImage.get();
        default: return nullptr;
    }
}

bool EvenkeelProcessor::bankTarget (int bank, int k, int& imageBank, int& index) const
{
    imageBank = bank; index = k;
    if (bank == BankLibrary)
    {
        if (k != libLoaded || libImage == nullptr) return false;
        index = libSlot;
    }
    if ((bank == BankPreset1 || bank == BankPreset2) && bankImage (bank) == nullptr)      // no dump: the stand-in
    {
        if (standIn == nullptr) return false;
        imageBank = BankEvenkeel;
        index = evk::PartRack::standInFor (*standIn, bank == BankPreset1 ? 1 : 2, k + 1);
    }
    const auto* img = bankImage (imageBank);
    return img != nullptr && index >= 0 && index < (int) img->voices.size();
}

bool EvenkeelProcessor::bankVoiceEdited (int bank, int k) const
{
    int b, i;
    if (! bankTarget (bank, k, b, i)) return false;
    return bankImage (b)->voiceEdited (i);
}

void EvenkeelProcessor::selectEdit (int listBank, int listIndex, int imageBank, int index)
{
    auto* img = bankImage (imageBank);
    if (img == nullptr || index < 0 || index >= (int) img->voices.size()) return;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        auditionBank = listBank; auditionIndex = listIndex;
        editBank = imageBank; editIndex = index;
        if (imageBank == BankInternal) { voiceIndex = index; auditionBank = BankInternal; auditionIndex = -1; editIndex = -1; }
        const auto& v = img->voices[(size_t) index];
        synth.setVoice (&v);
        refreshEffects();
        editElement = 0;                       // element 1 (for drum sets: the first key that sounds)
        if (v.isDrumSet)
            for (size_t i = 0; i < v.drumKeys.size(); ++i)
                if (v.drumKeys[i].out1 || v.drumKeys[i].out2) { editElement = (int) i; break; }
    }
    syncParamsFromVoice();
    panic();
    sendChangeMessage();
}

void EvenkeelProcessor::auditionVoice (int bank, int k)
{
    if (bank == BankInternal) { selectVoice (k); return; }
    applyPendingEdits();
    if (bank == BankLibrary && k != libLoaded && ! loadLibraryVoice (k)) return;
    int b, i;
    if (! bankTarget (bank, k, b, i)) return;
    if (! bankImage (b)->voices[(size_t) i].decoded) return;          // an empty card slot
    selectEdit (bank, k, b, i);
}

void EvenkeelProcessor::revertBankVoice (int bank, int k)
{
    if (bank == BankInternal) { if (k != voiceIndex || editBank != BankInternal) selectVoice (k); revertVoice(); return; }
    int b, i;
    if (! bankTarget (bank, k, b, i)) return;
    if (editBank != b || editIndex != i) auditionVoice (bank, k);
    revertVoice();
}

juce::File EvenkeelProcessor::libraryFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Evenkeel").getChildFile ("My voices");
}

void EvenkeelProcessor::rescanLibrary()
{
    const juce::File loadedFile = libLoaded >= 0 && libLoaded < (int) library.size() ? library[(size_t) libLoaded].file : juce::File();
    std::vector<LibEntry> found;
    auto files = libraryFolder().findChildFiles (juce::File::findFiles, true, "*.syx");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getRelativePathFrom (libraryFolder()).compareNatural (b.getRelativePathFrom (libraryFolder())) < 0; });
    auto img = standIn != nullptr ? pristineCopy (*standIn) : nullptr;
    for (const auto& f : files)
    {
        if (img == nullptr || found.size() >= 4096) break;
        juce::MemoryBlock mb;
        if (! f.loadFileAsData (mb)) continue;
        const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
        std::vector<std::string> problems;
        const auto got = evk::parseVoiceDumps (data, img.get(), problems, 0);
        if (got.empty()) continue;
        std::vector<evk::ReceivedVoice> one { got.front() };
        if (evk::storeVoices (*img, one) != 1) continue;
        LibEntry e;
        e.file = f;
        e.name = f.getRelativePathFrom (libraryFolder()).upToLastOccurrenceOf (".", false, false).replace ("\\", " / ").replace ("/", " / ");
        e.voice = img->voices[(size_t) one.front().slot];
        found.push_back (std::move (e));
    }
    library = std::move (found);
    libLoaded = -1;
    for (int k = 0; k < (int) library.size(); ++k) if (library[(size_t) k].file == loadedFile) libLoaded = k;
    if (libLoaded < 0 && editBank == BankLibrary) { if (disk != nullptr && voiceIndex >= 0) selectVoice (voiceIndex); }
    if (auditionBank == BankLibrary) auditionIndex = libLoaded;
    for (int c = 0; c < 16; ++c)                          // parts on My voices: the same file, wherever it is in the list now
        if (partOverride[(size_t) c] >= kLibraryVoiceBase && partLibFile[(size_t) c] != juce::File())
        {
            int now = -1;
            for (int k = 0; k < (int) library.size(); ++k) if (library[(size_t) k].file == partLibFile[(size_t) c]) now = k;
            partOverride[(size_t) c] = now >= 0 ? kLibraryVoiceBase + now : -1;
        }
    sendChangeMessage();
}

juce::File EvenkeelProcessor::libraryFile (int k) const
{
    return k >= 0 && k < (int) library.size() ? library[(size_t) k].file : juce::File();
}

// one library voice into its own image, as the bank's own (its file); its edits are saved back into the file
bool EvenkeelProcessor::loadLibraryVoice (int k)
{
    if (k < 0 || k >= (int) library.size() || standIn == nullptr) return false;
    if (bankDirty[BankLibrary]) saveBankEdits (BankLibrary);
    juce::MemoryBlock mb;
    if (! library[(size_t) k].file.loadFileAsData (mb)) return false;
    const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
    auto img = pristineCopy (*standIn);
    std::vector<std::string> problems;
    const auto got = evk::parseVoiceDumps (data, img.get(), problems, 0);
    if (got.empty()) return false;
    std::vector<evk::ReceivedVoice> one { got.front() };
    if (evk::storeVoices (*img, one) != 1) return false;
    const int slot = one.front().slot;
    evk::ModMatrix m;
    const auto routes = library[(size_t) k].file.withFileExtension ("evkmod");
    if (slot < 64 && routes.existsAsFile() && evk::matrixFromText (routes.loadFileAsString().toStdString(), m))
    {
        img->matrices[(size_t) slot] = m;
        img->reparseVoice (slot);
    }
    settle (*img);
    // undo steps for the library voice that was here no longer fit
    for (auto* st : { &undoStack, &redoStack })
        st->erase (std::remove_if (st->begin(), st->end(), [] (const EditStep& e) { return e.bank == BankLibrary; }), st->end());
    auto old = libImage;                                     // alive until the synth has moved on
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        if (editBank == BankLibrary) { synth.setVoice (&img->voices[(size_t) slot]); }
        libImage = img;
        libLoaded = k; libSlot = slot;
    }
    return true;
}

// a voice as one dump in a file: an A-C voice as I01, one with four elements (a D voice, or one grown past its A-C
// slot) as I49, so the whole voice is kept; its mod matrix in a file beside it
bool EvenkeelProcessor::writeVoiceFile (const evk::DiskImage& img, int k, const juce::File& f, juce::String& why) const
{
    if (k < 0 || k >= (int) img.voices.size() || ! img.voices[(size_t) k].decoded) { why = "That slot is empty."; return false; }
    const bool big = img.layoutSlot (k) >= 48 || img.isWide (k);
    if (standIn == nullptr) { why = "No voice to save."; return false; }
    auto tmp = std::make_shared<evk::DiskImage> (*standIn);
    tmp->dropWide();
    const int to = big ? 48 : 0;
    const std::vector<uint8_t> src (img.raw.begin() + (long) img.recordOffset (k), img.raw.begin() + (long) (img.recordOffset (k) + img.recordSize (k)));
    std::string reason;
    if (! evk::copyVoiceRecord (src.data(), img.layoutSlot (k), tmp->raw.data() + tmp->recordOffset (to), to, reason)) { why = reason; return false; }
    std::vector<uint8_t> bytes;
    if (! evk::voiceToSysEx (*tmp, to, false, bytes, reason)) { why = reason; return false; }
    f.getParentDirectory().createDirectory();
    if (! f.replaceWithData (bytes.data(), bytes.size())) { why = "Couldn't write " + f.getFullPathName() + "."; return false; }
    const auto routes = f.withFileExtension ("evkmod");
    if (k < 64 && ! img.matrices[(size_t) k].isDefault()) routes.replaceWithText (evk::matrixToText (img.matrices[(size_t) k]));
    else routes.deleteFile();
    return true;
}

bool EvenkeelProcessor::saveToLibrary (const juce::File& f, juce::String& why)
{
    applyPendingEdits();
    const auto* img = vdisk();
    if (img == nullptr || vidx() < 0 || standIn == nullptr) { why = "No voice to save."; return false; }
    if (! writeVoiceFile (*img, vidx(), f, why)) return false;
    rescanLibrary();
    return true;
}

juce::File EvenkeelProcessor::skinsFolder() { return romFolder().getParentDirectory().getChildFile ("Skins"); }

juce::File EvenkeelProcessor::editsFolder() { return romFolder().getParentDirectory().getChildFile ("Your edits"); }

juce::File EvenkeelProcessor::editsFile (int bank) const
{
    switch (bank)
    {
        case BankPreset1: return editsFolder().getChildFile ("Preset 1.xml");
        case BankPreset2: return editsFolder().getChildFile ("Preset 2.xml");
        case BankEvenkeel: return editsFolder().getChildFile ("Evenkeel.xml");
        case BankCard: return cardName.isEmpty() ? juce::File() : editsFolder().getChildFile ("Card " + juce::File::createLegalFileName (cardName) + ".xml");
        default: return {};
    }
}

void EvenkeelProcessor::settle (evk::DiskImage& img)
{
    img.original = img.raw;
    img.originalMatrices = img.matrices;
}

std::shared_ptr<evk::DiskImage> EvenkeelProcessor::pristineCopy (const evk::DiskImage& from)
{
    auto img = std::make_shared<evk::DiskImage> (from);            // the bank as it came, without your edits
    img->raw = img->original;
    img->matrices = img->originalMatrices;
    for (int k = 0; k < (int) img->voices.size(); ++k) img->reparseVoice (k);
    return img;
}

void EvenkeelProcessor::rebindEditVoice()
{
    if (editBank == BankInternal) return;
    auto* D = vdisk();
    if (D == nullptr || vidx() < 0 || vidx() >= (int) D->voices.size())
    {
        editBank = BankInternal; editIndex = -1; auditionBank = BankInternal; auditionIndex = -1;
        if (disk != nullptr && voiceIndex >= 0) synth.setVoice (&disk->voices[(size_t) voiceIndex]);
        refreshEffects();
        return;
    }
    synth.setVoice (&D->voices[(size_t) vidx()]);
    refreshEffects();
}

void EvenkeelProcessor::editedBank (int bank)
{
    if (bank <= BankInternal || bank >= NumBanks) return;
    bankDirty[(size_t) bank] = true;
    bankDirtyAt = juce::Time::getMillisecondCounter();
}

// Your version of each edited voice: its whole record (and whether it grew past its SY77 slot) and its mod matrix.
void EvenkeelProcessor::saveBankEdits (int bank)
{
    bankDirty[(size_t) bank] = false;
    if (bank == BankLibrary)                                   // a library voice: its own file
    {
        juce::String why;
        if (libImage != nullptr && libLoaded >= 0 && libLoaded < (int) library.size())
            writeVoiceFile (*libImage, libSlot, library[(size_t) libLoaded].file, why);
        return;
    }
    const auto* img = bankImage (bank);
    const auto f = editsFile (bank);
    if (img == nullptr || f == juce::File()) return;
    juce::ValueTree t ("EvenkeelEdits");
    t.setProperty ("bank", bankName (bank), nullptr).setProperty ("version", 1, nullptr);
    if (bank == BankCard) t.setProperty ("card", cardName, nullptr);
    for (int k = 0; k < (int) img->voices.size(); ++k)
    {
        if (! img->voiceEdited (k)) continue;
        juce::ValueTree v ("Voice");
        v.setProperty ("slot", k, nullptr).setProperty ("name", juce::String (img->voices[(size_t) k].name).trim(), nullptr);
        const size_t o = img->recordOffset (k), n = img->recordSize (k);
        if (! std::equal (img->raw.begin() + (long) o, img->raw.begin() + (long) (o + n), img->original.begin() + (long) o))
        {
            juce::MemoryBlock mb (img->raw.data() + o, n);
            v.setProperty ("bytes", mb.toBase64Encoding(), nullptr).setProperty ("wide", img->isWide (k), nullptr);
        }
        if (k < 64 && ! (img->matrices[(size_t) k] == img->originalMatrices[(size_t) k]))
            v.setProperty ("routes", juce::String (evk::matrixToText (img->matrices[(size_t) k])), nullptr);
        t.appendChild (v, nullptr);
    }
    if (t.getNumChildren() == 0) { f.deleteFile(); return; }
    f.getParentDirectory().createDirectory();
    if (auto xml = t.createXml()) xml->writeTo (f);
}

void EvenkeelProcessor::loadBankEdits (int bank, evk::DiskImage* img)
{
    if (img == nullptr) img = bankImage (bank);
    const auto f = editsFile (bank);
    if (img == nullptr || ! f.existsAsFile()) return;
    const auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr) return;
    const auto t = juce::ValueTree::fromXml (*xml);
    for (const auto& v : t)
    {
        const int k = v.getProperty ("slot", -1);
        if (k < 0 || k >= (int) img->voices.size()) continue;
        if (v.hasProperty ("bytes"))
        {
            juce::MemoryBlock mb;
            if (! mb.fromBase64Encoding (v.getProperty ("bytes").toString())) continue;
            if ((bool) v.getProperty ("wide", false)) img->widenVoice (k);
            if (mb.getSize() != img->recordSize (k)) continue;
            std::memcpy (img->raw.data() + img->recordOffset (k), mb.getData(), mb.getSize());
        }
        evk::ModMatrix m;
        if (k < 64 && v.hasProperty ("routes") && evk::matrixFromText (v.getProperty ("routes").toString().toStdString(), m))
        {
            img->matrices[(size_t) k] = m;
            img->voices[(size_t) k].matrix = m;
        }
        img->reparseVoice (k);
    }
}

bool EvenkeelProcessor::copyAuditionTo (int slot, juce::String& why)
{
    // from another bank (the voice being auditioned), or from the internal voice being played into another internal slot
    applyPendingEdits();
    const bool internal = editBank == BankInternal;
    const int fromIndex = internal ? voiceIndex : auditionIndex;
    if (internal && fromIndex == slot) { why = "That's the slot it's already in."; return false; }
    const evk::DiskImage* img = vdisk();                       // the voice being edited (your version of a bank voice)
    const int k = vidx();
    const auto* v = img != nullptr && k >= 0 && k < (int) img->voices.size() ? &img->voices[(size_t) k] : nullptr;
    if (disk == nullptr || img == nullptr || v == nullptr || slot < 0 || slot >= (int) disk->voices.size()) { why = "Nothing to copy."; return false; }
    if (! v->decoded) { why = "That slot is empty."; return false; }
    const size_t from = img->recordOffset (k);
    const std::vector<uint8_t> src (img->raw.begin() + (long) from, img->raw.begin() + (long) (from + img->recordSize (k)));
    const int srcIndex = img->layoutSlot (k);
    std::string reason;
    const bool ok = rewriteVoice (slot, [&] (uint8_t* r, size_t, int kk) { return evk::copyVoiceRecord (src.data(), srcIndex, r, kk, reason); },
                                  "Copy " + bankName (auditionBank) + " " + juce::String (evk::slotName (fromIndex)) + " to internal " + juce::String (evk::slotName (slot)), BankInternal);
    why = reason;
    if (ok)
    {
        const auto m = k < 64 ? img->matrices[(size_t) k] : evk::ModMatrix {};    // its matrix goes with it
        if (! (disk->matrices[(size_t) slot] == m) && ! undoStack.empty())
        {
            auto& st = undoStack.back();
            st.hasMatrix = true; st.matrixBefore = disk->matrices[(size_t) slot]; st.matrixAfter = m;
            applyMatrix (BankInternal, slot, m);
        }
        browseBank = BankInternal;
        selectVoice (slot);
    }
    return ok;
}

void EvenkeelProcessor::selectVoice (int index)
{
    if (disk == nullptr || index < 0 || index >= (int) disk->voices.size())
        return;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        auditionBank = BankInternal; auditionIndex = -1;
        editBank = BankInternal; editIndex = -1;
        voiceIndex = index;
        synth.setVoice (&disk->voices[(size_t) index]);
        refreshEffects();
        editElement = 0;                       // element 1 (for drum sets: the first key that sounds)
        const auto& v = disk->voices[(size_t) index];
        if (v.isDrumSet)
            for (size_t i = 0; i < v.drumKeys.size(); ++i)
                if (v.drumKeys[i].out1 || v.drumKeys[i].out2) { editElement = (int) i; break; }
    }
    syncParamsFromVoice();
    panic();
    sendChangeMessage();
}

void EvenkeelProcessor::setMulti (int index)
{
    if (disk == nullptr || index < 0 || index >= (int) disk->multis.size()) return;
    for (int c = 0; c < 16; ++c) if (partOverride[(size_t) c] >= kLibraryVoiceBase) libraryVoiceForPart (partOverride[(size_t) c] - kLibraryVoiceBase);
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        multiIndex = index;
        rack.allNotesOff();
        rack.assignFromMulti (*disk, disk->multis[(size_t) index]);
        refreshEffects();
        for (int c = 0; c < 16; ++c)
            if (partOverride[(size_t) c] >= 0) assignPartVoice (c, partOverride[(size_t) c]);
    }
    syncParamsFromVoice();                   // the multi's part and effect settings
    sendChangeMessage();
}

void EvenkeelProcessor::setPartVoice (int part, int vIndex)
{
    if (disk == nullptr || part < 0 || part > 15 || partOverride[(size_t) part] == vIndex) return;
    EditStep st;
    st.voice = voiceIndex; st.element = editElement; st.time = 0;
    st.partVoicePart = part; st.partVoiceBefore = partOverride[(size_t) part]; st.partVoiceAfter = vIndex;
    st.what = "Part " + juce::String (part + 1) + " voice";
    undoStack.push_back (std::move (st));
    redoStack.clear();
    applyPartVoice (part, vIndex);
    warnIfSilent (part, vIndex);
}

void EvenkeelProcessor::warnIfSilent (int part, int vIndex)
{
    if (vIndex < 0 || disk == nullptr || part < 0 || part > 15 || multiIndex < 0 || multiIndex >= (int) disk->multis.size()) return;
    if (disk->multis[(size_t) multiIndex].parts[part].volume > 0) return;
    silentPart = part;
    ++silentPartSerial;
}

void EvenkeelProcessor::turnUpPart (int part)
{
    if (auto* p = params.getParameter ("v_m" + juce::String (part + 1) + "Vol"))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (100.0f));
        p->endChangeGesture();
    }
}

const evk::Voice* EvenkeelProcessor::libraryVoiceForPart (int k)
{
    if (k < 0 || k >= (int) library.size() || standIn == nullptr) return nullptr;
    const auto key = library[(size_t) k].file.getFullPathName();
    if (auto it = partLibs.find (key); it != partLibs.end() && it->second.img != nullptr) return &it->second.img->voices[(size_t) it->second.slot];
    juce::MemoryBlock mb;
    if (! library[(size_t) k].file.loadFileAsData (mb)) return nullptr;
    const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
    auto img = pristineCopy (*standIn);
    std::vector<std::string> problems;
    const auto got = evk::parseVoiceDumps (data, img.get(), problems, 0);
    if (got.empty()) return nullptr;
    std::vector<evk::ReceivedVoice> one { got.front() };
    if (evk::storeVoices (*img, one) != 1) return nullptr;
    const int slot = one.front().slot;
    evk::ModMatrix m;
    const auto routes = library[(size_t) k].file.withFileExtension ("evkmod");
    if (slot < 64 && routes.existsAsFile() && evk::matrixFromText (routes.loadFileAsString().toStdString(), m))
    {
        img->matrices[(size_t) slot] = m;
        img->reparseVoice (slot);
    }
    partLibs[key] = { img, slot };                       // (kept: the audio thread may still be playing it)
    return &img->voices[(size_t) slot];
}

void EvenkeelProcessor::assignPartVoice (int part, int code)
{
    if (code >= kLibraryVoiceBase && code < kLibraryVoiceBase + 4096)
    {
        const int k = code - kLibraryVoiceBase;
        const auto* v = libraryVoiceForPart (k);                     // (loaded before the lock is taken: see applyPartVoice)
        rack.assignExternal (part, v, v != nullptr ? code : -1, v != nullptr ? "My voices: " + library[(size_t) k].name.toStdString() : "no voice");
        partLibFile[(size_t) part] = v != nullptr ? library[(size_t) k].file : juce::File();
        return;
    }
    partLibFile[(size_t) part] = juce::File();
    rack.assignVoice (*disk, part, code);
}

void EvenkeelProcessor::applyPartVoice (int part, int vIndex)
{
    if (disk == nullptr || part < 0 || part > 15) return;
    // My voices are read from their files first (not under the lock)
    if (vIndex >= kLibraryVoiceBase) libraryVoiceForPart (vIndex - kLibraryVoiceBase);
    for (int c = 0; c < 16; ++c) if (partOverride[(size_t) c] >= kLibraryVoiceBase) libraryVoiceForPart (partOverride[(size_t) c] - kLibraryVoiceBase);
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        partOverride[(size_t) part] = vIndex;
        rack.allNotesOff (part);
        if (vIndex >= 0)
            assignPartVoice (part, vIndex);
        else
        {
            rack.assignFromMulti (*disk, disk->multis[(size_t) multiIndex]);
            for (int c = 0; c < 16; ++c)
                if (partOverride[(size_t) c] >= 0) assignPartVoice (c, partOverride[(size_t) c]);
        }
    }
    sendChangeMessage();
}

// ---------------------------------------------------------------- editing
void EvenkeelProcessor::setEditElement (int e)
{
    editElement = e;
    syncParamsFromVoice();
}

void EvenkeelProcessor::syncParamsFromVoice()
{
    if (vdisk() == nullptr || vidx() < 0) return;
    updateFixedModes();
    syncing.store (true);
    const auto& defs = evk::allParams();
    for (size_t i = 0; i < defs.size(); ++i)
    {
        int v = 0;
        const auto* img = imageFor (defs[i]);
        if (img == nullptr || recordFor (defs[i]) < 0 || ! evk::getParam (*img, recordFor (defs[i]), editElement, defs[i], v)) continue;
        if (auto* p = params.getParameter (paramId (defs[i])))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (defs[i].show == evk::ParamDef::Show::Choice ? v - defs[i].min : v)));
        pendingDirty[i].store (false);
    }
    syncing.store (false);
}

void EvenkeelProcessor::parameterChanged (const juce::String& id, float value)
{
    if (learnPiece != 0 && ! syncing.load() && juce::MessageManager::existsAndIsCurrentThread())
    {
        const int pid = learnPiece, out = learnOut;
        const std::string t = id.toStdString();
        juce::String said;
        if (canTarget (t) && t != "piece:" + std::to_string (pid))
        {
            learnPiece = 0;
            editRig ([&] (evk::rig::Rig& r) { r.links.push_back ({ pid, out, t, 0.0f, 1.0f }); }, "Learn");
            said = "linked to " + id;
        }
        else if (id.startsWith ("v_"))
        {
            learnPiece = 0;
            const int k = rigEdit.indexOf (pid);
            said = "A voice's own parameters are moved through its mod matrix: in Edit > Mod matrix, route \"Piece " + juce::String (k + 1)
                   + "\" to it.";
        }
        if (said.isNotEmpty() && onLearned)
        {
            auto cb = onLearned;
            juce::MessageManager::callAsync ([cb, said] { cb (said); });
        }
    }
    if (syncing.load() || ! id.startsWith ("v_")) return; // just mirroring the voice, not an edit (or not a voice's control)
    const int i = evk::findParam (id.substring (2).toStdString());
    if (i < 0) return;
    const auto& d = evk::allParams()[(size_t) i];
    const int v = d.show == evk::ParamDef::Show::Choice ? d.min + juce::roundToInt (value) : juce::roundToInt (value);
    pendingValue[(size_t) i].store (v);
    pendingDirty[(size_t) i].store (true);
    anyPending.store (true);
}

void EvenkeelProcessor::refreshClipData()
{
    if (seqSerial.load() == clipDataSerial && clipData.size() == seq.clips.size()) return;
    clipDataSerial = seqSerial.load();
    std::vector<std::shared_ptr<const evk::clockwork::ClipData>> fresh;
    for (const auto& c : seq.clips) fresh.push_back (std::make_shared<const evk::clockwork::ClipData> (evk::clockwork::ClipData::from (c.pattern)));
    auto old = std::move (clipData);                     // freed outside the lock
    const juce::SpinLock::ScopedLockType lock (synthLock);
    clipData = std::move (fresh);
}

void EvenkeelProcessor::timerCallback()
{
    if (glide.scenesId != 0)                              // a scene being glided to
    {
        const double f = juce::jlimit (0.0, 1.0, (juce::Time::getMillisecondCounterHiRes() - glide.start) / (1000.0 * std::max (0.001, glide.seconds)));
        const double e = f * f * (3 - 2 * f);
        for (size_t k = 0; k < glide.to.size() && k < glide.from.size(); ++k)
        {
            const auto& a = glide.from[k]; const auto& b = glide.to[k];
            setPieceValue (b.id, (float) (a.v + (b.v - a.v) * e), (float) (a.vy + (b.vy - a.vy) * e));
        }
        if (f >= 1.0) glide = {};
    }
    refreshClipData();
    hwTick();
    syncLaneVoices();
    if (const int pc = pendingProgram.exchange (-1); pc >= 0)
    {
        if (pc >= 1000) setMulti (pc - 1000);
        else selectVoice (pc);
    }
    applyPendingEdits();
    if (juce::Time::getMillisecondCounter() - bankDirtyAt > 1500)
        for (int b = 1; b < NumBanks; ++b) if (bankDirty[(size_t) b]) saveBankEdits (b);
    updateLaneMasks();
    if (romFinished.exchange (false))
    {
        if (romThread != nullptr && romThread->joinable()) romThread->join();
        romThread.reset();
        romProgress.store (-1);
        juce::String report;
        rebuildWaveBank (report);
        ++romSerial;
    }
    else if (useRom && romWaves == 0 && romThread == nullptr && ++romPoll % 60 == 0 && isRomInstalled())
    {
        juce::String report;                                           // another Evenkeel in this process built it
        rebuildWaveBank (report);
    }
    if (recActive.load()) { drainTake(); ++seqSerial; }
    drainStepKeys();
    // a punch-in ends by itself at the end of its last bar; a stopped transport ends any take
    if (recActive.load() && ! songPlaying.load() && ! songPlayRequest.load()) stopRecording();
}

void EvenkeelProcessor::applyPendingEdits()
{
    if (! anyPending.exchange (false) || vdisk() == nullptr || vidx() < 0) return;
    bool changed = false, multiChanged = false, bankChanged = false;
    const auto now = juce::Time::getMillisecondCounter();
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        const auto& defs = evk::allParams();
        for (size_t i = 0; i < defs.size(); ++i)
        {
            if (! pendingDirty[i].exchange (false)) continue;
            const int recIdx = recordFor (defs[i]);
            auto* img = imageFor (defs[i]);
            if (img == nullptr || recIdx < 0) continue;
            const long at = evk::paramByteIndex (*img, recIdx, editElement, defs[i]);
            if (at < 0) continue;
            const uint8_t before = img->raw[(size_t) at];
            evk::setParam (*img, recIdx, editElement, defs[i], pendingValue[i].load());
            if (defs[i].multi()) multiChanged = true;
            const uint8_t after = img->raw[(size_t) at];
            if (before == after) continue;
            changed = true;
            const int stepBank = defs[i].multi() ? (int) BankInternal : editBank;
            if (stepBank != BankInternal) bankChanged = true;
            // one gesture on one control = one undo step (changes less than a second apart are merged)
            const int stepVoice = defs[i].multi() ? -1 - multiIndex : vidx();       // multis: -1 - multi number
            if (! undoStack.empty() && undoStack.back().param == (int) i && undoStack.back().voice == stepVoice && undoStack.back().bank == stepBank
                && undoStack.back().element == editElement && now - undoStack.back().time < 1000 && undoStack.back().bytes.size() == 1
                && std::get<0> (undoStack.back().bytes[0]) == at)
            {
                std::get<2> (undoStack.back().bytes[0]) = after;
                undoStack.back().time = now;
            }
            else
            {
                EditStep st;
                st.voice = stepVoice; st.bank = stepBank; st.element = editElement; st.param = (int) i; st.time = now;
                st.bytes.push_back ({ at, before, after });
                st.what = juce::String (defs[i].name);
                undoStack.push_back (std::move (st));
                if (undoStack.size() > 500) undoStack.erase (undoStack.begin());
            }
            redoStack.clear();
        }
        if (multiChanged && disk != nullptr && multiIndex >= 0 && multiIndex < (int) disk->multis.size())
            rack.updateFromMulti (disk->multis[(size_t) multiIndex]);   // levels, tuning, pan, groups (voices stay)
        if (changed) { synth.voiceDataChanged(); rack.voiceDataChanged(); refreshEffects(); }
    }
    if (bankChanged) editedBank (editBank);
    if (changed) { updateFixedModes(); ++editSerial; }
}

juce::String EvenkeelProcessor::undo() { return applyStep (true); }

// ---------------------------------------------------------------- sequencer
void EvenkeelProcessor::updateLaneMasks()
{
    for (int n = 0; n < kLanes; ++n)
    {
        const auto l = laneSettings (n);
        const auto hits = evk::euclid (l.steps, l.pulses, l.rotation);
        uint64_t m = 0;
        for (size_t i = 0; i < hits.size() && i < 64; ++i) if (hits[i]) m |= uint64_t (1) << i;
        laneMask[(size_t) n].store (m);
    }
}

// Lanes on the audio thread: every step boundary in [start, start + block) that is a hit plays the lane's note.
void EvenkeelProcessor::runLanes (double start, double tps, int numSamples, bool toParts, bool running)
{
    (void) toParts;                                     // each lane says where it plays (its voice setting)
    const double end = start + tps * numSamples;
    auto emit = [&] (int offset, int note, int vel, int channel, bool parts)
    {
        offset = juce::jlimit (0, numSamples - 1, offset);
        if (parts) partEvents.push_back ({ offset, channel, vel > 0 ? evk::SeqEvent::NoteOn : evk::SeqEvent::NoteOff, note, vel });
        else fxOut.push_back ({ offset, note, vel, vel > 0 });
    };
    // pending note-offs (all of them at once when the sequencers stop or the clock jumped back)
    for (int i = 0; i < numLaneOffs;)
    {
        const auto& o = laneOffs[(size_t) i];
        if (! running || o.tick < end || o.tick > end + 8 * 384)
        {
            const int off = (! running || o.tick < start) ? 0 : (int) ((o.tick - start) / tps);
            emit (off, o.note, 0, o.channel, o.toParts);
            laneOffs[(size_t) i] = laneOffs[(size_t) --numLaneOffs];
        }
        else ++i;
    }
    if (! running) return;
    // every Clockwork sequencer's hits in this block, in time order
    const auto cs = clockSettings();
    clockHits.clear();
    evk::clockwork::hits (cs, start, end, clockHits);
    if (clockHits.empty()) return;
    std::sort (clockHits.begin(), clockHits.end(), [] (const evk::clockwork::Hit& a, const evk::clockwork::Hit& b) { return a.tick < b.tick; });
    for (const auto& h : clockHits)
    {
        const int offset = (int) ((h.tick - start) / tps);
        // a note still sounding from the last hit stops first
        for (int i = 0; i < numLaneOffs; ++i)
            if (laneOffs[(size_t) i].note == h.note && laneOffs[(size_t) i].channel == h.channel)
            {
                emit (offset, h.note, 0, h.channel, laneOffs[(size_t) i].toParts);
                laneOffs[(size_t) i] = laneOffs[(size_t) --numLaneOffs];
                break;
            }
        // every lane plays its part (on its channel): "the voice you're on" is put onto that part (syncLaneVoices), so
        // it sits in the mix at the part's level like the rest, not at the keyboard's full level over everything
        const bool parts = true;
        emit (offset, h.note, h.velocity, h.channel, parts);
        if (numLaneOffs < (int) laneOffs.size()) laneOffs[(size_t) numLaneOffs++] = { h.tick + h.gate, h.note, h.channel, parts };
        clockHitCount[(size_t) juce::jlimit (0, evk::clockwork::NumEngines - 1, h.engine)].fetch_add (1, std::memory_order_relaxed);
    }
}

evk::clockwork::Settings EvenkeelProcessor::clockSettings() const
{
    evk::clockwork::Settings cs;
    static const int divs[6] = { 4, 8, 12, 16, 24, 32 };
    auto I = [] (const std::atomic<float>* v) { return v != nullptr ? juce::roundToInt (v->load()) : 0; };
    auto D = [&] (const std::atomic<float>* v) { return divs[juce::jlimit (0, 5, I (v))]; };
    for (int n = 0; n < kLanes && n < evk::clockwork::kEuclidLanes; ++n)
    {
        const auto& P = lanePar[(size_t) n];
        auto& l = cs.eu[(size_t) n];
        l.on = I (P[0]) != 0;
        l.steps = juce::jlimit (1, 32, I (P[1]));
        const auto& M = laneMore[(size_t) n];
        l.mask = laneMask[(size_t) n].load();
        if (M.mode != nullptr && I (M.mode) == 1)                // drawn: the steps as you set them
            l.mask = (uint64_t) (uint32_t) juce::jlimit (0, 65535, I (M.maskA)) | ((uint64_t) (uint32_t) juce::jlimit (0, 65535, I (M.maskB)) << 16);
        if (M.speed != nullptr)
        {
            const auto& rr = evk::clockwork::ratios()[(size_t) juce::jlimit (0, (int) evk::clockwork::ratios().size() - 1, I (M.speed))];
            l.ratioNum = rr.num; l.ratioDen = rr.den;
            l.swing = I (M.swing);
        }
        l.division = D (P[4]);
        l.note = I (P[5]); l.velocity = I (P[6]); l.accent = I (P[7]); l.gatePercent = I (P[8]);
        l.channel = juce::jlimit (0, 15, I (P[9]) - 1);
    }
    for (int n = 0; n < evk::clockwork::kTuringLanes; ++n)
    {
        const auto& P = clk.tm[(size_t) n];
        auto& l = cs.turing[(size_t) n];
        if (P.on == nullptr) continue;
        l.on = I (P.on) != 0; l.length = I (P.len); l.lock = I (P.lock); l.density = I (P.dens); l.note = I (P.note); l.octaves = I (P.oct);
        l.scale = I (P.scale); l.division = D (P.div); l.velocity = I (P.vel); l.gatePercent = I (P.gate);
        l.channel = juce::jlimit (0, 15, I (P.ch) - 1); l.seed = I (P.seed);
    }
    const auto& G = clk.gr;
    if (G.on != nullptr)
    {
        auto& g = cs.grids;
        // X and Y: their own knobs, or the Perform tab's pad or a macro
        auto axis = [&] (const std::atomic<float>* own, const std::atomic<float>* from)
        {
            switch (I (from))
            {
                case 1: return padXParam != nullptr ? (padXParam->load() + 1.0f) * 0.5f : own->load();
                case 2: return padYParam != nullptr ? (padYParam->load() + 1.0f) * 0.5f : own->load();
                case 3: case 4: case 5: case 6: { const auto* m = macroParam[(size_t) (I (from) - 3)]; return m != nullptr ? m->load() : own->load(); }
                default: return own->load();
            }
        };
        g.on = I (G.on) != 0; g.x = juce::jlimit (0.0f, 1.0f, axis (G.x, G.xfrom)); g.y = juce::jlimit (0.0f, 1.0f, axis (G.y, G.yfrom));
        g.chaos = I (G.chaos); g.seed = I (G.seed); g.division = D (G.div); g.channel = juce::jlimit (0, 15, I (G.ch) - 1); g.accent = I (G.acc);
        for (size_t k = 0; k < 3; ++k) { g.density[k] = I (G.dens[k]); g.note[k] = I (G.note[k]); g.velocity[k] = I (G.vel[k]); }
    }
    // the second round (read by name from the pointers found once)
    auto V = [&] (const char* id) -> int { const auto it = clk.more.find (id); return it != clk.more.end() && it->second != nullptr ? juce::roundToInt (it->second->load()) : 0; };
    auto Vs = [&] (const juce::String& pre, const char* f) { return V ((pre + f).toRawUTF8()); };
    (void) Vs;
    {
        static const int firsts[4] = { 192, 96, 48, 24 };
        static const char* bbId[2][10] = { { "bb1on", "bb1every", "bb1first", "bb1bounce", "bb1rise", "bb1fade", "bb1note", "bb1vel", "bb1gate", "bb1ch" },
                                           { "bb2on", "bb2every", "bb2first", "bb2bounce", "bb2rise", "bb2fade", "bb2note", "bb2vel", "bb2gate", "bb2ch" } };
        for (int n = 0; n < evk::clockwork::kBounceLanes; ++n)
        {
            const auto* id = bbId[n];
            auto& l = cs.bounce[(size_t) n];
            l.on = V (id[0]) != 0; l.everyBars = 1 << juce::jlimit (0, 3, V (id[1])); l.first = firsts[juce::jlimit (0, 3, V (id[2]))];
            l.bounce = V (id[3]); l.rising = V (id[4]) != 0; l.fade = V (id[5]); l.note = V (id[6]); l.velocity = V (id[7]); l.gatePercent = V (id[8]);
            l.channel = juce::jlimit (0, 15, V (id[9]) - 1);
        }
        auto& p = cs.phasing;
        p.on = V ("phOn") != 0; p.figure = V ("phFig"); p.root = V ("phRoot"); p.division = divs[juce::jlimit (0, 5, V ("phDiv"))];
        p.stepwise = V ("phMode") == 1; p.drift = V ("phDrift"); p.everyBars = V ("phEvery"); p.velocity1 = V ("phVel1"); p.velocity2 = V ("phVel2");
        p.channel1 = juce::jlimit (0, 15, V ("phCh1") - 1); p.channel2 = juce::jlimit (0, 15, V ("phCh2") - 1); p.gatePercent = V ("phGate");
        static const char* caId[2][13] = { { "ca1on", "ca1rule", "ca1start", "ca1seed", "ca1width", "ca1restart", "ca1div", "ca1play", "ca1note", "ca1scale", "ca1vel", "ca1gate", "ca1ch" },
                                           { "ca2on", "ca2rule", "ca2start", "ca2seed", "ca2width", "ca2restart", "ca2div", "ca2play", "ca2note", "ca2scale", "ca2vel", "ca2gate", "ca2ch" } };
        for (int n = 0; n < evk::clockwork::kCellLanes; ++n)
        {
            const auto* id = caId[n];
            auto& l = cs.cell[(size_t) n];
            l.on = V (id[0]) != 0; l.rule = V (id[1]); l.randomStart = V (id[2]) == 1; l.seed = V (id[3]); l.width = V (id[4]); l.restart = V (id[5]);
            l.division = divs[juce::jlimit (0, 5, V (id[6]))]; l.scaleNotes = V (id[7]) == 1; l.note = V (id[8]); l.scale = V (id[9]);
            l.velocity = V (id[10]); l.gatePercent = V (id[11]); l.channel = juce::jlimit (0, 15, V (id[12]) - 1);
            l.life = V (("ca" + std::to_string (n + 1) + "kind").c_str()) == 1;
            l.rows = juce::jlimit (3, 16, V (("ca" + std::to_string (n + 1) + "rows").c_str()));
        }
        auto clip = [&] (int v) -> const evk::clockwork::ClipData* { return v >= 1 && v <= (int) clipData.size() ? clipData[(size_t) v - 1].get() : nullptr; };
        static const char* mkId[2][10] = { { "mk1on", "mk1src", "mk1div", "mk1rhythm", "mk1wild", "mk1seed", "mk1trans", "mk1vel", "mk1gate", "mk1ch" },
                                           { "mk2on", "mk2src", "mk2div", "mk2rhythm", "mk2wild", "mk2seed", "mk2trans", "mk2vel", "mk2gate", "mk2ch" } };
        for (int n = 0; n < evk::clockwork::kMarkovLanes; ++n)
        {
            const auto* id = mkId[n];
            auto& l = cs.markov[(size_t) n];
            l.on = V (id[0]) != 0; l.source = clip (V (id[1])); l.division = divs[juce::jlimit (0, 5, V (id[2]))]; l.ownRhythm = V (id[3]) == 0;
            l.wild = V (id[4]); l.seed = V (id[5]); l.transpose = V (id[6]); l.velocity = V (id[7]); l.gatePercent = V (id[8]);
            l.channel = juce::jlimit (0, 15, V (id[9]) - 1);
        }
        auto& m = cs.morph;
        m.on = V ("mmOn") != 0; m.a = clip (V ("mmA")); m.b = clip (V ("mmB"));
        const int mode = V ("mmMode");
        m.mode = mode <= 1 ? mode : 2;
        if (mode >= 2)
        {
            const float v = mode == 2 ? (padXParam != nullptr ? (padXParam->load() + 1.0f) * 0.5f : 0.0f)
                          : mode == 3 ? (padYParam != nullptr ? (padYParam->load() + 1.0f) * 0.5f : 0.0f)
                          : (macroParam[(size_t) juce::jlimit (0, 3, mode - 4)] != nullptr ? macroParam[(size_t) juce::jlimit (0, 3, mode - 4)]->load() : 0.0f);
            m.amount = juce::jlimit (0.0f, 1.0f, v);
        }
        m.bars = V ("mmBars"); m.seed = V ("mmSeed"); m.channel = juce::jlimit (0, 15, V ("mmCh") - 1);
    }
    {
        // rhythm lanes on another lane's clock: its step length, speed and swing, divided or multiplied
        const auto own = cs.eu;
        static const int mul[7] = { 1, 1, 1, 1, 2, 3, 4 }, dv[7] = { 4, 3, 2, 1, 1, 1, 1 };
        for (int n = 0; n < kLanes && n < evk::clockwork::kEuclidLanes; ++n)
        {
            const int f = V (("eu" + std::to_string (n + 1) + "follow").c_str());
            if (f < 1 || f > kLanes || f - 1 == n) continue;
            const auto& L = own[(size_t) f - 1];
            auto& l = cs.eu[(size_t) n];
            const int r = juce::jlimit (0, 6, V (("eu" + std::to_string (n + 1) + "rate").c_str()));
            l.division = L.division; l.ratioNum = L.ratioNum * mul[r]; l.ratioDen = L.ratioDen * dv[r]; l.swing = L.swing;
        }
    }
    for (size_t e = 0; e < cs.human.size(); ++e)
    {
        const auto& H = clk.hu[e];
        if (H.t == nullptr) continue;
        auto& h = cs.human[e];
        h.timing = (uint8_t) juce::jlimit (0, 100, I (H.t)); h.velocity = (uint8_t) juce::jlimit (0, 100, I (H.v)); h.length = (uint8_t) juce::jlimit (0, 100, I (H.l));
        h.feel = (int8_t) juce::jlimit (-50, 50, I (H.f)); h.seed = (uint16_t) juce::jlimit (1, 999, I (H.s));
    }
    return cs;
}

bool EvenkeelProcessor::clockEngineOn (int e) const
{
    const auto cs = clockSettings();
    switch (e)
    {
        case evk::clockwork::Euclidean: for (auto& l : cs.eu) if (l.on) return true; return false;
        case evk::clockwork::Turing:    for (auto& l : cs.turing) if (l.on) return true; return false;
        case evk::clockwork::Grids:     return cs.grids.on;
        case evk::clockwork::Bounce:    for (auto& l : cs.bounce) if (l.on) return true; return false;
        case evk::clockwork::Phasing:   return cs.phasing.on;
        case evk::clockwork::Cellular:  for (auto& l : cs.cell) if (l.on) return true; return false;
        case evk::clockwork::Markov:    for (auto& l : cs.markov) if (l.on && l.source != nullptr) return true; return false;
        case evk::clockwork::Metamorph: return cs.morph.on && cs.morph.a != nullptr && cs.morph.b != nullptr;
        default: return false;
    }
}

int EvenkeelProcessor::clockLanes (int e)
{
    static const int n[evk::clockwork::NumEngines] = { 8, 4, 1, 2, 2, 2, 2, 1 };
    return e >= 0 && e < evk::clockwork::NumEngines ? n[e] : 0;
}

juce::String EvenkeelProcessor::laneVoiceId (int e, int lane)
{
    static const char* key[8] = { "Eu", "Tm", "Gr", "Bb", "Ph", "Ca", "Mk", "Mm" };
    return juce::String ("vo") + key[juce::jlimit (0, 7, e)] + juce::String (lane + 1);
}

juce::String EvenkeelProcessor::laneChannelId (int e, int lane)
{
    const juce::String n (lane + 1);
    switch (e)
    {
        case 0: return "eu" + n + "ch";
        case 1: return "tm" + n + "ch";
        case 2: return "grCh";
        case 3: return "bb" + n + "ch";
        case 4: return "phCh" + n;
        case 5: return "ca" + n + "ch";
        case 6: return "mk" + n + "ch";
        default: return "mmCh";
    }
}

bool EvenkeelProcessor::laneOn (int e, int lane) const { return laneOnIn (clockSettings(), e, lane); }

bool EvenkeelProcessor::laneOnIn (const evk::clockwork::Settings& cs, int e, int lane)
{
    switch (e)
    {
        case 0: return cs.eu[(size_t) lane].on;
        case 1: return cs.turing[(size_t) lane].on;
        case 2: return cs.grids.on;
        case 3: return cs.bounce[(size_t) lane].on;
        case 4: return cs.phasing.on;
        case 5: return cs.cell[(size_t) lane].on;
        case 6: return cs.markov[(size_t) lane].on;
        default: return cs.morph.on;
    }
}

// The lanes that chose a voice put it on their parts (the part on each lane's channel), as choosing a part's voice
// would; "the voice you're on" puts that voice there (and follows when you choose another); a lane on its part's own
// leaves the part alone.
int EvenkeelProcessor::currentVoiceCode() const
{
    const int k = vidx();
    if (k < 0) return -1;
    switch (editBank)
    {
        case BankInternal: return k;
        case BankEvenkeel: return 1000 + k;
        case BankPreset1: return 1100 + k;
        case BankPreset2: return 1200 + k;
        case BankCard: return 1300 + k;
        case BankLibrary: return kLibraryVoiceBase + k;
        default: return -1;
    }
}

void EvenkeelProcessor::syncLaneVoices()
{
    if (disk == nullptr) return;
    const auto cs = clockSettings();
    std::array<int, 16> want;
    want.fill (-2);
    for (int e = 0; e < evk::clockwork::NumEngines; ++e)
        for (int n = 0; n < clockLanes (e); ++n)
        {
            const auto* vp = laneVoiceP[(size_t) e][(size_t) n];
            const int v = vp != nullptr ? juce::roundToInt (vp->load()) : 0;
            if (v < 1 || ! laneOnIn (cs, e, n)) continue;
            const auto* cp = params.getRawParameterValue (laneChannelId (e, n));
            const int ch = cp != nullptr ? juce::jlimit (0, 15, juce::roundToInt (cp->load()) - 1) : 0;
            const int code = v == 1 ? currentVoiceCode() : v - 2;
            if (code >= 0) want[(size_t) ch] = code;   // a part voice: this disk's 0-63, Evenkeel's own 1000+, P1 1100+, P2 1200+, card 1300+
        }
    for (int c = 0; c < 16; ++c)
        if (want[(size_t) c] >= 0 && partOverride[(size_t) c] != want[(size_t) c]) { applyPartVoice (c, want[(size_t) c]); warnIfSilent (c, want[(size_t) c]); }
}

bool EvenkeelProcessor::isClockTarget (const std::string& id)
{
    static const std::set<std::string> ids = []
    {
        std::set<std::string> a;
        for (const auto& s : clockParamIds()) if (! s.startsWith ("vo")) a.insert (s.toStdString());   // (not the lanes' voices)
        for (int n = 1; n <= kLanes; ++n)
            for (auto* f : { "on", "steps", "pulses", "rot", "div", "note", "vel", "acc", "gate", "mode", "speed", "swing" }) a.insert ("eu" + std::to_string (n) + f);
        return a;
    }();
    return ids.count (id) > 0;
}

const juce::StringArray& EvenkeelProcessor::clockParamIds()
{
    static const juce::StringArray ids = []
    {
        juce::StringArray a;
        for (int n = 1; n <= evk::clockwork::kTuringLanes; ++n)
            for (auto* f : { "on", "len", "lock", "dens", "note", "oct", "scale", "div", "vel", "gate", "ch", "seed" }) a.add ("tm" + juce::String (n) + f);
        for (auto* f : { "grOn", "grX", "grY", "grXfrom", "grYfrom", "grChaos", "grSeed", "grDiv", "grCh", "grAcc",
                         "grKdens", "grSdens", "grHdens", "grKnote", "grSnote", "grHnote", "grKvel", "grSvel", "grHvel" }) a.add (f);
        for (int e = 0; e < evk::clockwork::NumEngines; ++e) for (auto* f : { "T", "V", "L", "F", "S" }) a.add (humanizeId (e, f));
        for (int n = 1; n <= evk::clockwork::kBounceLanes; ++n)
            for (auto* f : { "on", "every", "first", "bounce", "rise", "fade", "note", "vel", "gate", "ch" }) a.add ("bb" + juce::String (n) + f);
        for (auto* f : { "phOn", "phFig", "phRoot", "phDiv", "phMode", "phDrift", "phEvery", "phVel1", "phVel2", "phCh1", "phCh2", "phGate" }) a.add (f);
        for (int n = 1; n <= evk::clockwork::kCellLanes; ++n)
            for (auto* f : { "on", "rule", "start", "seed", "width", "restart", "div", "play", "note", "scale", "vel", "gate", "ch", "kind", "rows" }) a.add ("ca" + juce::String (n) + f);
        for (int n = 1; n <= evk::clockwork::kMarkovLanes; ++n)
            for (auto* f : { "on", "src", "div", "rhythm", "wild", "seed", "trans", "vel", "gate", "ch" }) a.add ("mk" + juce::String (n) + f);
        for (auto* f : { "mmOn", "mmA", "mmB", "mmMode", "mmBars", "mmSeed", "mmCh" }) a.add (f);
        for (int n = 1; n <= kLanes; ++n) { a.add ("eu" + juce::String (n) + "follow"); a.add ("eu" + juce::String (n) + "rate"); }
        for (int e = 0; e < evk::clockwork::NumEngines; ++e) for (int n = 0; n < clockLanes (e); ++n) a.add (laneVoiceId (e, n));
        return a;
    }();
    return ids;
}

void EvenkeelProcessor::runClick (double start, double tps, int numSamples, bool running, float* l, float* r)
{
    const double beat = (double) evk::quantizeTicks (juce::jlimit (1, 48, clickDivision.load()));
    const double bar = (double) juce::jmax (1, barTicks.load());
    double next = running ? std::ceil (start / beat - 1e-9) * beat : 1e300;
    for (int i = 0; i < numSamples; ++i)
    {
        const double t = start + i * tps;
        if (running && t >= next)
        {
            clickEnv = 1.0;
            clickPhase = 0.0;
            bool barStart = std::fmod (next + 0.5, bar) < 1.0;                 // the bar's first beat is higher
            if (const int n = barStartsCount.load(); n > 0)
            {
                const auto& b = barStarts[(size_t) barStartsLive.load()];
                const auto it = std::lower_bound (b.begin(), b.begin() + n, (uint32_t) std::llround (next));
                barStart = it != b.begin() + n && std::abs ((double) *it - next) < 1.0;
            }
            clickFreq = barStart ? 2000.0 : 1000.0;
            next += beat;
        }
        if (clickEnv < 1.0e-4) continue;
        const float x = (float) (0.18 * clickEnv * std::sin (clickPhase));
        clickPhase += juce::MathConstants<double>::twoPi * clickFreq / sampleRate;
        clickEnv *= std::exp (-1.0 / (0.012 * sampleRate));
        l[i] += x; r[i] += x;
    }
}

// What a target names, for an automation lane or a link from the Perform panel (see Sequence.h and PerformRig.h)
bool EvenkeelProcessor::resolveTarget (const std::string& tg, ParamAuto& a)
{
    int x = 0, y = 0, z = 0;
    a.kind = -1; a.a = a.b = a.c = 0; a.raw = nullptr; a.par = nullptr;
    // (each pattern must match the whole id: "fx1s1v3" is a control, not "fx1s1" + something taken for its mix)
    auto whole = [&tg] (const char* fmt, int* p1, int* p2, int* p3, int count)
    {
        int used = -1, got = 0;
        if (count == 1) got = std::sscanf (tg.c_str(), (std::string (fmt) + "%n").c_str(), p1, &used);
        else if (count == 2) got = std::sscanf (tg.c_str(), (std::string (fmt) + "%n").c_str(), p1, p2, &used);
        else got = std::sscanf (tg.c_str(), (std::string (fmt) + "%n").c_str(), p1, p2, p3, &used);
        return got == count && used == (int) tg.size();
    };
    if (whole ("macro%d", &x, nullptr, nullptr, 1) && x >= 1 && x <= 4) { a.kind = 0; a.a = x - 1; }
    else if (tg == "padX") a.kind = 1;
    else if (tg == "padY") a.kind = 2;
    else if (whole ("fx%ds%dmix", &x, &y, nullptr, 2)) { a.kind = 4; a.a = x - 1; a.b = y - 1; }
    else if (whole ("fx%ds%dv%d", &x, &y, &z, 3)) { a.kind = 5; a.a = x - 1; a.b = y - 1; a.c = z; }
    else if (whole ("fx%dsendKbd", &x, nullptr, nullptr, 1)) { a.kind = 6; a.a = x - 1; a.b = 16; }
    else if (whole ("fx%dsend%d", &x, &y, nullptr, 2)) { a.kind = 6; a.a = x - 1; a.b = y - 1; }
    else if (whole ("fx%dret", &x, nullptr, nullptr, 1)) { a.kind = 3; a.a = x - 1; }
    else if (isClockTarget (tg) || tg == "tempo")         // a control moved by overriding its value as it plays
    {
        a.kind = 7;
        a.par = params.getParameter (juce::String (tg));
        a.raw = params.getRawParameterValue (juce::String (tg));
        return a.par != nullptr && a.raw != nullptr;
    }
    else if (tg.rfind ("piece:", 0) == 0)                 // a piece of the Perform panel: its value, Y, depth or rate
    {
        a.kind = 8;
        a.a = std::atoi (tg.c_str() + 6);
        const auto colon = tg.find (':', 6);
        const std::string f = colon == std::string::npos ? std::string() : tg.substr (colon + 1);
        a.b = f == "y" ? 1 : f == "depth" ? 2 : f == "rate" ? 3 : 0;
        return a.a > 0;
    }
    else if (std::sscanf (tg.c_str(), "cc:%d:%d", &x, &y) == 2 && x >= 0 && x < 16 && y >= 0 && y < 128) { a.kind = 9; a.a = x; a.b = y; return true; }
    else return false;
    return ! (a.a < 0 || a.a >= 6 || a.b < 0 || a.b > 16 || a.c < 0 || a.c >= evk::kFxValues || ((a.kind == 4 || a.kind == 5) && a.b > 2));
}

bool EvenkeelProcessor::canTarget (const std::string& t) { ParamAuto a; return resolveTarget (t, a); }

// ---------------------------------------------------------------- the Perform panel
void EvenkeelProcessor::publishRig()
{
    auto live = std::make_shared<RigLive>();
    live->rig = rigEdit;
    std::set<std::string> raw;
    for (const auto& l : rigEdit.links)
    {
        ParamAuto a;
        if (! resolveTarget (l.target, a)) a.kind = -1;
        if (a.kind == 7) raw.insert (l.target);
        live->targets.push_back (std::move (a));
        live->source.push_back (rigEdit.indexOf (l.piece));
    }
    for (size_t i = 0; i < rigEdit.pieces.size() && i < (size_t) evk::rig::kMaxPieces; ++i)
    {
        pieceV[i].store (rigEdit.pieces[i].value);
        pieceVY[i].store (rigEdit.pieces[i].valueY);
    }
    depthOv.fill (-1.0f);
    rateOv.fill (0.0f);
    lastCc.fill (-1);
    std::atomic_store (&rigLive, std::shared_ptr<const RigLive> (live));
    ++rigCount;
    for (const auto& id : rigRaw)                        // a control no link moves any more: back to its own value
        if (raw.count (id) == 0)
            if (auto* par = params.getParameter (juce::String (id)))
                if (auto* r = params.getRawParameterValue (juce::String (id))) r->store (par->convertFrom0to1 (par->getValue()));
    rigRaw = raw;
}

void EvenkeelProcessor::syncRigValues()
{
    for (size_t i = 0; i < rigEdit.pieces.size() && i < (size_t) evk::rig::kMaxPieces; ++i)
        if (evk::rig::isControl (rigEdit.pieces[i].kind)) { rigEdit.pieces[i].value = pieceV[i].load(); rigEdit.pieces[i].valueY = pieceVY[i].load(); }
}

void EvenkeelProcessor::editRig (const std::function<void (evk::rig::Rig&)>& f, const juce::String& what)
{
    syncRigValues();
    auto before = std::make_shared<const std::string> (evk::rig::toText (rigEdit));
    f (rigEdit);
    auto after = std::make_shared<const std::string> (evk::rig::toText (rigEdit));
    if (*after != *before)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (! undoStack.empty() && undoStack.back().rigBefore != nullptr && undoStack.back().what == "Panel: " + what && now - undoStack.back().time < 1000)
        {
            undoStack.back().rigAfter = after;
            undoStack.back().time = now;
        }
        else
        {
            EditStep st;
            st.voice = voiceIndex; st.element = editElement; st.time = now;
            st.what = "Panel: " + what;
            st.rigBefore = before; st.rigAfter = after;
            undoStack.push_back (std::move (st));
            while (undoStack.size() > 500) undoStack.erase (undoStack.begin());
        }
        redoStack.clear();
    }
    publishRig();
    sendChangeMessage();
}

void EvenkeelProcessor::setPieceValue (int id, float v, float vy)
{
    const int i = rigEdit.indexOf (id);
    if (i < 0 || i >= evk::rig::kMaxPieces) return;
    auto& p = rigEdit.pieces[(size_t) i];
    p.value = juce::jlimit (0.0f, 1.0f, v);
    pieceV[(size_t) i].store (p.value);
    if (vy >= 0) { p.valueY = juce::jlimit (0.0f, 1.0f, vy); pieceVY[(size_t) i].store (p.valueY); }
}

float EvenkeelProcessor::liveValue (const juce::String& id) const
{
    if (const auto it = liveMap.find (id); it != liveMap.end()) return it->second->load();
    auto* par = params.getParameter (id);
    if (par == nullptr) return -1.0f;
    // a control moved directly (Clockwork's, the tempo): by a lane while the song plays, or by a link of the panel
    const std::atomic<float>* raw = nullptr;
    if (isSongPlaying() && getPatternMode() < 1 && getClipMode() < 0)
        if (const auto lanes = std::atomic_load (&paramAuto); lanes != nullptr)
            for (const auto& l : *lanes) if (l.kind == 7 && l.par == par) { raw = l.raw; break; }
    if (raw == nullptr)
        if (const auto live = std::atomic_load (&rigLive); live != nullptr)
            for (size_t li = 0; li < live->targets.size() && li < live->source.size(); ++li)
                if (live->targets[li].kind == 7 && live->targets[li].par == par && live->source[li] >= 0) { raw = live->targets[li].raw; break; }
    return raw != nullptr ? par->convertTo0to1 (raw->load()) : -1.0f;
}

evk::rig::Piece EvenkeelProcessor::livePiece (int index) const
{
    if (index < 0 || index >= (int) rigEdit.pieces.size() || index >= evk::rig::kMaxPieces) return {};
    auto p = rigEdit.pieces[(size_t) index];
    if (const float d = liveDepth[(size_t) index].load(); d >= 0) p.depth = d;
    if (const float r = liveRate[(size_t) index].load(); r > 0) p.rate = r;
    return p;
}

float EvenkeelProcessor::pieceValue (int index, bool y) const
{
    if (index < 0 || index >= evk::rig::kMaxPieces) return 0;
    return y ? pieceVY[(size_t) index].load() : pieceV[(size_t) index].load();
}

void EvenkeelProcessor::storeScene (int scenesId, int slot)
{
    if (slot < 0 || slot >= evk::rig::kMaxScenes) return;
    editRig ([&] (evk::rig::Rig& r) { if (auto* p = r.find (scenesId)) { p->scene[(size_t) slot] = evk::rig::snapshot (r); p->lastScene = slot; } },
             "store scene " + juce::String (slot + 1));
}

void EvenkeelProcessor::recallScene (int scenesId, int slot)
{
    syncRigValues();
    const auto* p = rigEdit.find (scenesId);
    if (p == nullptr || slot < 0 || slot >= evk::rig::kMaxScenes || p->scene[(size_t) slot].empty()) return;
    glide = {};
    glide.scenesId = scenesId;
    glide.to = p->scene[(size_t) slot];
    for (const auto& x : glide.to)
        if (const auto* q = rigEdit.find (x.id)) glide.from.push_back ({ x.id, q->value, q->valueY });
        else glide.from.push_back (x);
    glide.start = juce::Time::getMillisecondCounterHiRes();
    glide.seconds = p->glideSeconds;
    rigEdit.find (scenesId)->lastScene = slot;
    if (glide.seconds <= 0.001) { for (const auto& x : glide.to) setPieceValue (x.id, x.v, x.vy); glide = {}; }
}

void EvenkeelProcessor::rebuildTimeline (bool keepPosition)
{
    if (patternMode >= 1000 && seq.patternAt (patternMode) == nullptr) patternMode = -1;   // its clip went
    evk::SongPlayer::Timeline t;
    const evk::Sequence laid = seq.needsLaying() ? seq.withBlocks() : evk::Sequence();
    const evk::Sequence& plays = seq.needsLaying() ? laid : seq;
    {
        // the lanes that move Evenkeel's own controls, for the audio thread
        auto lanes = std::make_shared<std::vector<ParamAuto>>();
        for (const auto& l : seq.automation)
        {
            if (l.points.empty() || l.isController()) continue;
            ParamAuto a; a.points = l.points;
            if (! resolveTarget (l.target, a) || a.kind == 9) continue;
            lanes->push_back (std::move (a));
        }
        std::atomic_store (&paramAuto, std::shared_ptr<const std::vector<ParamAuto>> (lanes));
    }
    if (patternMode >= 1000 && seq.patternAt (patternMode) != nullptr)
    {
        evk::Sequence one;                         // a clip on a loop: its notes on its part
        const auto& c = seq.clips[(size_t) patternMode - 1000];
        one.channel = seq.channel;
        one.clips = { c };
        one.blocks = { { 0, 1, juce::jmax (1, c.pattern.bars) } };
        one.beatsPerBar = c.pattern.beatsPerBar; one.beatUnit = c.pattern.beatUnit;
        t = evk::SongPlayer::build (one.withBlocks());
    }
    else if (patternMode >= 1 && patternMode <= 99)
    {
        evk::Sequence one;                         // pattern mode: just that pattern, looping
        one.patterns[(size_t) patternMode - 1] = (*seq.patternAt (patternMode));
        one.channel[15] = seq.channel[15];
        one.beatsPerBar = (*seq.patternAt (patternMode)).beatsPerBar;
        one.beatUnit = (*seq.patternAt (patternMode)).beatUnit;
        one.chain = { { evk::ChainStep::Play, patternMode } };
        t = evk::SongPlayer::build (one);
    }
    else t = evk::SongPlayer::build (plays);       // blocks play laid into their parts' tracks
    barTicks.store (patternMode >= 1 ? (int) evk::Sequence::ticksPerBar ((*seq.patternAt (patternMode)).beatsPerBar,
                                                                     (*seq.patternAt (patternMode)).beatUnit)
                                     : (int) seq.ticksPerBar());
    if (patternMode < 1 && ! seq.meterChanges.empty())
    {
        const int other = 1 - barStartsLive.load();
        auto& b = barStarts[(size_t) other];
        const int n = juce::jmin ((int) b.size(), seq.lengthBars() + 64);
        for (int i = 0; i < n; ++i) b[(size_t) i] = seq.barStart (i + 1);
        barStartsLive.store (other);
        barStartsCount.store (n);
    }
    else barStartsCount.store (0);
    for (int k = 0; k < 16; ++k) trackChannel[(size_t) k].store (plays.channel[(size_t) k] & 15);
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        player.setTimeline (t, keepPosition);
    }
}                                                  // the old timeline is freed here, outside the lock

void EvenkeelProcessor::editSequence (const std::function<void (evk::Sequence&)>& change, const juce::String& what, int mergeTag)
{
    const auto now = juce::Time::getMillisecondCounter();
    if (mergeTag != 0 && ! undoStack.empty() && undoStack.back().param == mergeTag && undoStack.back().seqBefore != nullptr
        && undoStack.back().fxBefore == nullptr && undoStack.back().what == what && now - undoStack.back().time < 1500)
    {
        change (seq);                                    // dragging one control: one undo step
        undoStack.back().seqAfter = std::make_shared<const evk::Sequence> (seq);
        undoStack.back().time = now;
        seqChanged = true;
        redoStack.clear();
        seqDirty = true;
        rebuildTimeline (true);
        ++seqSerial;
        ++editSerial;
        sendChangeMessage();
        return;
    }
    EditStep st;
    st.param = mergeTag != 0 ? mergeTag : -1; st.time = now;
    st.voice = voiceIndex; st.what = what;
    st.seqBefore = std::make_shared<const evk::Sequence> (seq);
    change (seq);
    st.seqAfter = std::make_shared<const evk::Sequence> (seq);
    seqChanged = true;
    undoStack.push_back (std::move (st));
    while (undoStack.size() > 500) undoStack.erase (undoStack.begin());
    redoStack.clear();
    seqDirty = true;
    rebuildTimeline (true);
    ++seqSerial;
    ++editSerial;
    sendChangeMessage();
}

juce::String EvenkeelProcessor::humanizeId (int engine, const char* what)
{
    static const char* key[8] = { "Eu", "Tm", "Gr", "Bb", "Ph", "Ca", "Mk", "Mm" };
    return juce::String ("hu") + key[juce::jlimit (0, 7, engine)] + what;
}

bool EvenkeelProcessor::applyHumanize (int patternId)
{
    const auto* p = seq.patternAt (patternId);
    if (p == nullptr || ! p->humanize.any() || p->events.empty()) return false;
    editSequence ([patternId] (evk::Sequence& s)
    {
        auto* q = s.patternAt (patternId);
        const auto even = evk::humanizeEvenness (q->events);
        const uint32_t bar = evk::Sequence::ticksPerBar (q->beatsPerBar, q->beatUnit);
        const uint32_t len = (uint32_t) q->bars * bar;
        for (size_t i = 0; i < q->events.size(); ++i)
        {
            auto& e = q->events[i];
            const uint32_t at = e.tick;
            evk::humanizeNote (e, q->humanize, at, bar, even[i], 0);
            if (len > 0 && e.tick >= len) e.tick = len - 1;
        }
        evk::sortEvents (q->events);
        const auto seed = q->humanize.seed;
        q->humanize = {};
        q->humanize.seed = seed;
    }, "Apply humanize");
    return true;
}

void EvenkeelProcessor::setPatternMode (int pattern)
{
    if (recActive.load()) stopRecording();
    const bool wasSong = patternMode < 1;
    if (wasSong) { songPosBeforePattern = songPosition.load(); songLoopBeforePattern = songLoop.load(); }
    patternMode = (pattern >= 1 && pattern <= 99) || (pattern >= 1000 && seq.patternAt (pattern) != nullptr) ? pattern : -1;
    if (patternMode > 0 && (*seq.patternAt (patternMode)).empty())
    {
        auto& p = (*seq.patternAt (patternMode));          // a new pattern: its length and time
        p.bars = juce::jlimit (1, 32, newPatternBars);
        p.beatsPerBar = seq.beatsPerBar; p.beatUnit = seq.beatUnit;
    }
    songStop();
    rebuildTimeline (false);
    if (patternMode > 0) songLoop.store (true);                       // a pattern or clip plays on a loop
    else if (! wasSong)                                               // back to the song: where it was, looping as it was
    {
        songLoop.store (songLoopBeforePattern);
        songSeek (juce::jmax (0.0, songPosBeforePattern));
    }
    ++seqSerial;
    sendChangeMessage();
}

juce::StringArray EvenkeelProcessor::newSong()
{
    juce::StringArray parts;
    if (disk == nullptr) return parts;
    if (recActive.load() || stepRecording) stopRecording();
    songStop();
    patternMode = -1;
    // a starter set: each role takes the first voice on the disk whose name suggests it
    struct Role { const char* name; std::vector<const char*> words; };
    const Role roles[16] = {
        { "Piano",   { "piano", "pno", "e.p", "ep ", "rhodes", "key", "clav" } },
        { "Bass",    { "bass", "bs" } },
        { "Strings", { "string", "str", "orch", "ensm", "viol", "cello" } },
        { "Pad",     { "pad", "choir", "angel", "heaven", "shimmer", "air", "vox", "voice", "ang" } },
        { "Brass",   { "brass", "horn", "trp", "trump", "sax", "brs" } },
        { "Lead",    { "lead", "saw", "square", "synth", "sq" } },
        { "Guitar",  { "gtr", "guitar", "pluck", "harp" } },
        { "Bells",   { "bell", "mallet", "vib", "marimba", "glock", "steel", "chime" } },
        { "", {} }, { "Drums", {} }, { "", {} }, { "", {} }, { "", {} }, { "", {} }, { "", {} }, { "", {} } };
    std::array<int, 16> pick; pick.fill (-1);
    std::array<bool, 16> byRole {};
    std::vector<bool> used (disk->voices.size(), false);
    auto usable = [&] (int k) { const auto& v = disk->voices[(size_t) k]; return ! used[(size_t) k] && ! juce::String (v.name).trim().isEmpty(); };
    for (int k = 0; k < (int) disk->voices.size(); ++k)        // drums: the first drum set
        if (disk->voices[(size_t) k].isDrumSet && usable (k)) { pick[9] = k; used[(size_t) k] = true; byRole[9] = true; break; }
    for (int c = 0; c < 16; ++c)
    {
        if (roles[c].words.empty() || pick[(size_t) c] >= 0) continue;
        // the role's words in order of preference ("gtr" before "harp", "pad" before "choir"), each over the whole disk
        for (auto* w : roles[c].words)
        {
            for (int k = 0; k < (int) disk->voices.size(); ++k)
            {
                if (! usable (k) || disk->voices[(size_t) k].isDrumSet) continue;
                const auto n = juce::String (disk->voices[(size_t) k].name).toLowerCase() + " ";
                if (n.contains (w)) { pick[(size_t) c] = k; used[(size_t) k] = true; byRole[(size_t) c] = true; break; }
            }
            if (pick[(size_t) c] >= 0) break;
        }
    }
    for (int c = 0; c < 16; ++c)                                // the rest: unused voices in disk order
        for (int k = 0; k < (int) disk->voices.size() && pick[(size_t) c] < 0; ++k)
            if (usable (k) && ! disk->voices[(size_t) k].isDrumSet) { pick[(size_t) c] = k; used[(size_t) k] = true; }
    // one undo step for all of it: the song, the FX section, the song's own settings, the parts' voices and the tempo
    EditStep st;
    st.voice = voiceIndex; st.element = editElement; st.what = "New song";
    st.seqBefore = std::make_shared<const evk::Sequence> (seq);
    st.fxBefore = std::make_shared<const FxSnap> (takeFxSnap());
    st.hasParts = true;
    st.partsBefore = partOverride;
    st.tempoBefore = params.getRawParameterValue ("tempo")->load();
    for (auto* rp : projectParams()) st.projBefore.push_back (rp->getValue());
    st.namesBefore = macroNames;

    seq = evk::Sequence(); seq.name = "New song";
    songKey = -1;
    seqChanged = true;
    resetProjectSettings();
    // a blank slate: the parts at full level, centred, untuned (a generated song or an old multi leaves its own), and
    // the Perform panel empty
    if (multiIndex >= 0 && multiIndex < (int) disk->multis.size())
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (int c = 1; c <= 16; ++c)
            for (const auto& [field, value] : { std::pair<const char*, int> { "Vol", 100 }, { "Pan", 32 }, { "Tune", 0 }, { "Shift", 0 } })
            {
                const int i = evk::findParam ("m" + std::to_string (c) + field);
                if (i < 0) continue;
                const auto& d = evk::allParams()[(size_t) i];
                const long at = evk::paramByteIndex (*disk, multiIndex, 0, d);
                if (at < 0) continue;
                const uint8_t before = disk->raw[(size_t) at];
                evk::setParam (*disk, multiIndex, 0, d, value);
                if (disk->raw[(size_t) at] != before) st.bytes.push_back ({ at, before, disk->raw[(size_t) at] });
            }
        rack.updateFromMulti (disk->multis[(size_t) multiIndex]);
    }
    if (! rigEdit.pieces.empty() || ! rigEdit.links.empty())
    {
        st.rigBefore = std::make_shared<const std::string> (evk::rig::toText (rigEdit));
        rigEdit = evk::rig::Rig();
        publishRig();
        st.rigAfter = std::make_shared<const std::string> (evk::rig::toText (rigEdit));
    }
    for (auto& m : trackMute) m.store (false);
    for (auto& s : trackSolo) s.store (false);
    for (int c = 0; c < 16; ++c)
    {
        applyPartVoice (c, pick[(size_t) c]);
        if (pick[(size_t) c] >= 0)
            parts.add ("Part " + juce::String (c + 1) + (byRole[(size_t) c] ? juce::String (" (") + roles[c].name + ")" : juce::String())
                       + ": " + juce::String (disk->voices[(size_t) pick[(size_t) c]].name).trim());
    }
    if (auto* t = params.getParameter ("tempo")) t->setValueNotifyingHost (t->convertTo0to1 (120.0f));

    st.seqAfter = std::make_shared<const evk::Sequence> (seq);
    st.fxAfter = std::make_shared<const FxSnap> (takeFxSnap());
    st.partsAfter = partOverride;
    st.tempoAfter = 120.0f;
    for (auto* rp : projectParams()) st.projAfter.push_back (rp->getValue());
    st.namesAfter = macroNames;
    undoStack.push_back (std::move (st));
    while (undoStack.size() > 500) undoStack.erase (undoStack.begin());
    redoStack.clear();
    rebuildTimeline (false);
    ++editSerial;
    seqDirty = false;
    sessionFile = juce::File();
    rec.track = 0;
    stepCursor = 0;
    ++seqSerial;
    sendChangeMessage();
    return parts;
}

juce::String EvenkeelProcessor::generateSong (const evk::GenSettings& asked)
{
    if (disk == nullptr) return {};
    std::array<bool, evk::GenNumRoles> keptNothing {};
    const evk::GenSettings gs = evk::keepOnlyWhatsThere (asked, seq, &keptNothing);   // Keep with nothing there: New
    if (recActive.load() || stepRecording) stopRecording();
    songStop();
    patternMode = -1;
    juce::Random rnd ((juce::int64) gs.seed * 7919 + 13);
    // the drum set: one of the disk's at random; a disk without one takes one of Evenkeel's own (then the preset
    // banks', the card's): every bank's kits can play on a part. Kept drums keep theirs, from whichever bank.
    auto codeVoice = [this] (int code) -> const evk::Voice* {
        if (code >= 0 && code < (int) disk->voices.size()) return &disk->voices[(size_t) code];
        if (code >= kLibraryVoiceBase) return bankVoice (BankLibrary, code - kLibraryVoiceBase);
        if (code >= 1300) return bankVoice (BankCard, code - 1300);
        if (code >= 1200) return bankVoice (BankPreset2, code - 1200);
        if (code >= 1100) return bankVoice (BankPreset1, code - 1100);
        if (code >= 1000) return bankVoice (BankEvenkeel, code - 1000);
        return nullptr;
    };
    std::vector<int> kits;
    for (int k = 0; k < (int) disk->voices.size(); ++k) if (disk->voices[(size_t) k].isDrumSet) kits.push_back (k);
    for (const auto& [bank, base] : { std::pair<int, int> { BankEvenkeel, 1000 }, { BankPreset1, 1100 }, { BankPreset2, 1200 }, { BankCard, 1300 } })
        if (kits.empty())
            for (int k = 0; k < bankSize (bank) && k < 100; ++k)
                if (const auto* v = bankVoice (bank, k); v != nullptr && v->isDrumSet) kits.push_back (base + k);
    const int drumPart = 9;
    int kitIndex = gs.keep[evk::GenDrums] ? (partOverride[drumPart] >= 0 ? partOverride[drumPart] : getPart (drumPart).voiceIndex)
                                          : (kits.empty() ? -1 : kits[(size_t) rnd.nextInt ((int) kits.size())]);
    const evk::Voice* kitVoice = codeVoice (kitIndex);
    if (kitVoice != nullptr && ! kitVoice->isDrumSet) kitVoice = nullptr;
    auto r = evk::generateSong (gs, seq, [kitVoice] (int gm) { return kitVoice == nullptr ? gm : evk::kitKeyFor (kitVoice, gm); });
    if (kitVoice == nullptr && ! gs.keep[evk::GenDrums])          // no drum set on this disk: no drums
    {
        for (auto& pt : r.seq.patterns) pt = {};
        r.seq.chain.clear();
        r.seq.tracks[9].clear();
        r.seq.blocks.erase (std::remove_if (r.seq.blocks.begin(), r.seq.blocks.end(), [&] (const evk::Block& b)
                            { return b.clip >= 0 && b.clip < (int) r.seq.clips.size() && (r.seq.clips[(size_t) b.clip].part == 9 || r.seq.clips[(size_t) b.clip].part == 10); }),
                            r.seq.blocks.end());
        r.used[evk::GenDrums] = r.used[evk::GenPerc] = false;
    }

    // a voice for each part: the role's words, best first, a random one of the voices that match the best word found
    std::array<int, 16> parts = partOverride;
    std::vector<bool> taken (disk->voices.size(), false);
    for (int ro = 0; ro < evk::GenNumRoles; ++ro)
        if (gs.keep[(size_t) ro]) { const int c = r.part[(size_t) ro]; const int v = parts[(size_t) c] >= 0 ? parts[(size_t) c] : getPart (c).voiceIndex; if (v >= 0 && v < (int) taken.size()) taken[(size_t) v] = true; }
    if (kitVoice != nullptr) { parts[drumPart] = kitIndex; if (kitIndex < (int) taken.size()) taken[(size_t) kitIndex] = true; }
    if (kitVoice != nullptr && r.used[evk::GenPerc] && ! gs.keep[evk::GenPerc]) parts[10] = kitIndex;    // percussion: the same kit on part 11
    juce::StringArray partLines;
    for (int ro = 1; ro < evk::GenNumRoles; ++ro)
    {
        if (! r.used[(size_t) ro] || ro == evk::GenPerc) continue;
        const int c = r.part[(size_t) ro];
        int pick = -1;
        if (gs.keep[(size_t) ro]) pick = parts[(size_t) c] >= 0 ? parts[(size_t) c] : getPart (c).voiceIndex;
        else
        {
            std::vector<int> found;
            for (const auto& w : r.voiceWords[(size_t) ro])
            {
                for (int k = 0; k < (int) disk->voices.size(); ++k)
                {
                    const auto& v = disk->voices[(size_t) k];
                    if (taken[(size_t) k] || v.isDrumSet || juce::String (v.name).trim().isEmpty()) continue;
                    if ((juce::String (v.name).toLowerCase() + " ").contains (juce::String (w))) found.push_back (k);
                }
                if (found.size() >= 2) break;                 // a few to choose from at the best words
            }
            if (found.empty())
                for (int k = 0; k < (int) disk->voices.size(); ++k)
                    if (! taken[(size_t) k] && ! disk->voices[(size_t) k].isDrumSet && juce::String (disk->voices[(size_t) k].name).trim().isNotEmpty())
                        found.push_back (k);
            if (! found.empty()) pick = found[(size_t) rnd.nextInt ((int) found.size())];
            if (pick >= 0) { taken[(size_t) pick] = true; parts[(size_t) c] = pick; }
        }
        const evk::Voice* pv = pick >= 1000 && standIn != nullptr && pick - 1000 < (int) standIn->voices.size() ? &standIn->voices[(size_t) pick - 1000]
                             : pick >= 0 && pick < (int) disk->voices.size() ? &disk->voices[(size_t) pick] : nullptr;
        if (pv != nullptr)
            partLines.add (juce::String (evk::genRoleName (ro)) + ": " + juce::String (pv->name).trim()
                           + " (part " + juce::String (c + 1) + ")" + (gs.keep[(size_t) ro] ? ", kept" : ""));
    }
    for (const auto& ex : r.extras)                             // parts only Clockwork plays
    {
        std::vector<int> found;
        for (const auto& w : ex.words)
        {
            for (int k = 0; k < (int) disk->voices.size(); ++k)
            {
                const auto& v = disk->voices[(size_t) k];
                if (taken[(size_t) k] || v.isDrumSet || juce::String (v.name).trim().isEmpty()) continue;
                if ((juce::String (v.name).toLowerCase() + " ").contains (juce::String (w))) found.push_back (k);
            }
            if (found.size() >= 2) break;
        }
        if (found.empty())
            for (int k = 0; k < (int) disk->voices.size(); ++k)
                if (! taken[(size_t) k] && ! disk->voices[(size_t) k].isDrumSet && juce::String (disk->voices[(size_t) k].name).trim().isNotEmpty()) found.push_back (k);
        if (found.empty()) continue;
        const int pick = found[(size_t) rnd.nextInt ((int) found.size())];
        taken[(size_t) pick] = true;
        parts[(size_t) ex.part] = pick;
        partLines.add (juce::String (ex.what) + ": " + juce::String (disk->voices[(size_t) pick].name).trim() + " (part " + juce::String (ex.part + 1) + ")");
    }
    if (kitVoice != nullptr && r.used[evk::GenPerc])
        partLines.add ("Percussion: " + juce::String (kitVoice->name).trim() + " (part 11)" + (gs.keep[evk::GenPerc] ? ", kept" : ""));
    if (kitVoice != nullptr && r.used[evk::GenDrums])
        partLines.insert (0, "Drums: " + juce::String (kitVoice->name).trim() + " (part 10)" + (gs.keep[evk::GenDrums] ? ", kept" : ""));

    // one undo step for all of it
    EditStep st;
    st.voice = voiceIndex; st.element = editElement;
    st.what = "Generate " + juce::String (evk::genGenres()[(size_t) juce::jlimit (0, (int) evk::genGenres().size() - 1, gs.genre)].name);
    st.seqBefore = std::make_shared<const evk::Sequence> (seq);
    st.fxBefore = std::make_shared<const FxSnap> (takeFxSnap());
    st.hasParts = true;
    st.partsBefore = partOverride;
    st.tempoBefore = params.getRawParameterValue ("tempo")->load();
    for (auto* rp : projectParams()) st.projBefore.push_back (rp->getValue());
    st.namesBefore = macroNames;

    ++fxBatch;
    {
        auto set = [] (juce::RangedAudioParameter* p, float norm) { p->beginChangeGesture(); p->setValueNotifyingHost (norm); p->endChangeGesture(); };
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            const auto& fb = r.fx[(size_t) b];
            set (fxInsertP[b], fb.insert ? 1.0f : 0.0f);
            for (int sl = 0; sl < evk::kFxSlots; ++sl)
            {
                const auto& gsl = fb.slot[(size_t) sl];
                int preset = -1;
                const auto& all = evk::fxPresets();
                for (int i = 0; i < (int) all.size() && ! gsl.preset.empty(); ++i)
                    if (all[(size_t) i].name == gsl.preset && all[(size_t) i].type == gsl.type) preset = i;
                if (preset >= 0) applyFxPreset (b, sl, preset); else setFxSlotType (b, sl, gsl.type);
                if (gsl.mix >= 0) set (fxMixP[b][sl], gsl.mix);
            }
            set (fxRetP[b], fb.ret);
            set (fxMuteP[b], 0.0f);
            set (fxIntoP[b], fxIntoP[b]->convertTo0to1 ((float) (fb.into + 1)));
            if (fb.into >= 0) set (fxIntoAmtP[b], fb.intoAmt);
            std::array<float, 17> sends {};
            for (int ro = 0; ro < evk::GenNumRoles; ++ro)
                if (r.used[(size_t) ro]) sends[(size_t) r.part[(size_t) ro]] = std::max (sends[(size_t) r.part[(size_t) ro]], fb.send[(size_t) ro]);
            sends[16] = b == 0 ? 0.2f : 0.0f;                          // the keyboard: a little room
            for (int c = -1; c < 16; ++c)
                if (auto* prm = params.getParameter (fxSendId (b, c))) set (static_cast<juce::RangedAudioParameter*> (prm), sends[(size_t) (c < 0 ? 16 : c)]);
        }
        for (auto& rt : fxRoutes) { rt.source.store (-1); rt.target.store (0); rt.amount.store (0.5f); }
        for (size_t k = 0; k < r.routes.size() && k < fxRoutes.size(); ++k)
        {
            fxRoutes[k].source.store (r.routes[k].source);
            fxRoutes[k].target.store (fxTarget (r.routes[k].bus, r.routes[k].what));
            fxRoutes[k].amount.store (r.routes[k].amount);
        }
        setFxMovers (r.movers);
    }
    --fxBatch;
    for (int c = 0; c < 16; ++c) if (parts[(size_t) c] != partOverride[(size_t) c]) applyPartVoice (c, parts[(size_t) c]);
    // each role's mod matrix (Movement, Expression) on the voice it plays: only a voice whose matrix is empty, so a matrix
    // someone made is never replaced; Undo takes the routes off again
    juce::StringArray matrixLines, matrixKept;
    {
        auto voiceOn = [&] (int c) { return parts[(size_t) c] >= 0 ? parts[(size_t) c] : getPart (c).voiceIndex; };
        bool changed = false;
        for (int ro = 1; ro < evk::GenNumRoles; ++ro)
        {
            if (! r.used[(size_t) ro] || gs.keep[(size_t) ro] || r.matrix[(size_t) ro].isDefault()) continue;
            const int v = voiceOn (r.part[(size_t) ro]);
            if (v < 0 || v >= 64 || v >= (int) disk->voices.size() || disk->voices[(size_t) v].isDrumSet) continue;
            const juce::String who = juce::String (evk::genRoleName (ro)) + " (" + juce::String (disk->voices[(size_t) v].name).trim() + ")";
            if (! disk->matrices[(size_t) v].isDefault()) { matrixKept.add (who); continue; }
            st.diskMatrices.push_back ({ v, disk->matrices[(size_t) v], r.matrix[(size_t) ro] });
            {
                const juce::SpinLock::ScopedLockType lock (synthLock);
                disk->matrices[(size_t) v] = r.matrix[(size_t) ro];
                disk->voices[(size_t) v].matrix = r.matrix[(size_t) ro];
            }
            matrixLines.add (who + ": " + juce::String (r.matrixWhy[(size_t) ro]));
            changed = true;
        }
        if (changed) { synth.voiceDataChanged(); rack.voiceDataChanged(); editedBank (BankInternal); }
        // the bends were written for a 12-semitone wheel: each part's to its voice's own range (none where it has none)
        for (auto& cl : r.seq.clips)
        {
            const int v = voiceOn (cl.part);
            const int range = v >= 0 && v < (int) disk->voices.size() ? disk->voices[(size_t) v].controllers.bendRange : 2;
            auto& ev = cl.pattern.events;
            if (range <= 0) { ev.erase (std::remove_if (ev.begin(), ev.end(), [] (const evk::TrackEvent& e) { return e.kind == evk::TrackEvent::Bend; }), ev.end()); continue; }
            for (auto& e : ev)
                if (e.kind == evk::TrackEvent::Bend)
                {
                    const double semis = ((e.b << 7 | e.a) - 8192) / 8192.0 * evk::GenResult::kGenBendRange;
                    const int nv = juce::jlimit (0, 16383, (int) std::lround (8192 + semis / range * 8192));
                    e.a = (uint8_t) (nv & 127); e.b = (uint8_t) (nv >> 7);
                }
        }
    }
    // The parts it plays on get a level, pan and tuning of their own: they kept the multi's, and a multi made for
    // another song often has those parts at volume 0 (or shifted an octave), so the drums or the bass were silent.
    if (multiIndex >= 0 && multiIndex < (int) disk->multis.size())
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        auto setM = [&] (int c, const char* field, int value)
        {
            const int i = evk::findParam ("m" + std::to_string (c + 1) + field);
            if (i < 0) return;
            const auto& d = evk::allParams()[(size_t) i];
            const long at = evk::paramByteIndex (*disk, multiIndex, 0, d);
            if (at < 0) return;
            const uint8_t before = disk->raw[(size_t) at];
            evk::setParam (*disk, multiIndex, 0, d, value);
            if (disk->raw[(size_t) at] != before) st.bytes.push_back ({ at, before, disk->raw[(size_t) at] });
        };
        for (int ro = 0; ro < evk::GenNumRoles; ++ro)
        {
            if (! r.used[(size_t) ro] || gs.keep[(size_t) ro]) continue;
            const int c = r.part[(size_t) ro];
            setM (c, "Vol", r.level[(size_t) ro]);
            setM (c, "Pan", r.pan[(size_t) ro]);
            setM (c, "Tune", 0);
            setM (c, "Shift", 0);
        }
        for (const auto& ex : r.extras) { setM (ex.part, "Vol", ex.level); setM (ex.part, "Pan", ex.pan); setM (ex.part, "Tune", 0); setM (ex.part, "Shift", 0); }
        rack.updateFromMulti (disk->multis[(size_t) multiIndex]);
    }
    if (auto* t = params.getParameter ("tempo")) t->setValueNotifyingHost (t->convertTo0to1 ((float) r.tempo));
    if (auto* o = params.getParameter ("originalOnly")) o->setValueNotifyingHost (0.0f);
    {
        // Clockwork: everything off and on the parts' own voices, then what the song uses
        auto setP = [this] (const juce::String& id, float v)
        {
            if (auto* p = params.getParameter (id)) { p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (v)); p->endChangeGesture(); }
        };
        for (int n = 1; n <= kLanes; ++n) { setP ("eu" + juce::String (n) + "on", 0); setP ("eu" + juce::String (n) + "follow", 0); setP ("eu" + juce::String (n) + "rate", 3); }
        for (const auto& id : clockParamIds())
            if (id.endsWith ("on") || id.endsWith ("On") || id.startsWith ("vo")) setP (id, 0);
        for (const auto& [id, v] : r.clock) setP (juce::String (id), v);
        // dynamics: each part's compressor (the kept roles' parts keep theirs), and the master's compressor and limiter
        std::array<bool, 16> kept {};
        for (int ro = 0; ro < evk::GenNumRoles; ++ro) if (gs.keep[(size_t) ro]) kept[(size_t) r.part[(size_t) ro]] = true;
        for (int c = 0; c < 16; ++c)
        {
            if (kept[(size_t) c]) continue;
            const auto& cp = r.comp[(size_t) c];
            const juce::String id = "pc" + juce::String (c + 1);
            setP (id + "On", cp.on ? 1.0f : 0.0f);
            if (! cp.on) continue;
            setP (id + "Thresh", cp.threshold); setP (id + "Ratio", cp.ratio); setP (id + "Attack", cp.attack);
            setP (id + "Release", cp.release); setP (id + "Makeup", cp.makeup);
            setP (id + "Key", (float) (cp.key + 1)); setP (id + "KeyF", (float) cp.keyFilter);
        }
        const auto& m = r.master;
        setP ("mcOn", m.comp ? 1.0f : 0.0f); setP ("mcThresh", m.threshold); setP ("mcRatio", m.ratio); setP ("mcAttack", m.attack);
        setP ("mcRelease", m.release); setP ("mcKnee", 6); setP ("mcMakeup", m.makeup); setP ("mcMix", 100);
        setP ("mlOn", m.limit ? 1.0f : 0.0f); setP ("mlDrive", m.drive); setP ("mlCeiling", m.ceiling); setP ("mlRelease", 50);
        setP ("mlTp", 1.0f);
        setP ("mlTarget", m.target >= -9.5f ? 1.0f : m.target >= -12.0f ? 2.0f : m.target >= -15.0f ? 3.0f : m.target >= -18.0f ? 4.0f : 5.0f);
        setP ("meqOn", 1.0f);
        setP ("meqCut", m.lowCut <= 0 ? 0.0f : m.lowCut <= 20 ? 1.0f : m.lowCut <= 30 ? 2.0f : m.lowCut <= 40 ? 3.0f : m.lowCut <= 60 ? 4.0f : 5.0f);
        setP ("meqLowG", 0); setP ("meqB1G", 0); setP ("meqB2G", 0);
        setP ("meqHighF", 10000); setP ("meqHighG", m.highShelf);
        setP ("msatOn", m.saturation >= 0 ? 1.0f : 0.0f);
        if (m.saturation >= 0) { setP ("msatType", (float) m.saturation); setP ("msatDrive", m.satDrive * 100.0f); setP ("msatMix", 100); }
        setP ("mstWidth", m.width * 100.0f);
        setP ("mstBassMono", m.bassMono <= 0 ? 0.0f : m.bassMono <= 80 ? 1.0f : m.bassMono <= 120 ? 2.0f : m.bassMono <= 160 ? 3.0f : 4.0f);
        updateLaneMasks();
    }
    for (auto& m : trackMute) m.store (false);
    for (auto& s : trackSolo) s.store (false);
    seq = r.seq;
    st.songKeyBefore = songKey;
    songKey = st.songKeyAfter = r.root + (r.minorKey ? 12 : 0);          // (the key it's in, for new lines: keyForLines)
    seqChanged = true;
    seqDirty = true;
    // loudness: a copy plays a few seconds of the busiest section, and the limiter's drive is set to bring it to the
    // style's target (-14 LUFS for most, -16 the gentle ones, -11 club and heavy music)
    juce::String loudLine;
    if (r.master.limit && autoLoudness)
    {
        int bar = 1, best = 1, bestScore = -1;
        for (const auto& [name, bars] : r.sections)
        {
            const juce::String n (name);
            const int score = (n.containsIgnoreCase ("drop") || n.containsIgnoreCase ("chorus") ? 100 : 0) + bars;
            if (score > bestScore) { bestScore = score; best = bar; }
            bar += bars;
        }
        if (auto* d = params.getParameter ("mlDrive")) d->setValueNotifyingHost (d->convertTo0to1 (0.0f));
        rebuildTimeline (false);
        juce::String why;
        if (auto copy = makeBounceCopy (why))
        {
            const float now = copy->measureLoudness ((double) seq.barStart (best), 4.0, 16000.0);
            if (now > -60.0f)
            {
                float drive = juce::jlimit (0.0f, 30.0f, r.master.target - now + 1.0f);   // (+1: the limiter shaves a little)
                if (auto* d = params.getParameter ("mlDrive")) d->setValueNotifyingHost (d->convertTo0to1 (drive));
                if (auto again = makeBounceCopy (why))            // and once more with it: the limiter takes some back
                {
                    const float got = again->measureLoudness ((double) seq.barStart (best), 4.0, 16000.0);
                    if (got > -60.0f) drive = juce::jlimit (0.0f, 30.0f, drive + (r.master.target - got));
                    if (auto* d = params.getParameter ("mlDrive")) d->setValueNotifyingHost (d->convertTo0to1 (drive));
                }
                loudLine = "Loudness: the " + juce::String (best > 1 ? "loudest section" : "song") + " measured " + juce::String (now, 1) + " LUFS, so the master limiter takes "
                         + juce::String (drive, 1) + " dB more, for about " + juce::String (r.master.target, 0) + " LUFS (" + juce::String (r.master.target > -12 ? "club level" : r.master.target < -15 ? "a gentle level" : "streaming level") + ")";
            }
            else if (auto* d = params.getParameter ("mlDrive")) d->setValueNotifyingHost (d->convertTo0to1 (r.master.drive));
        }
        else if (auto* d = params.getParameter ("mlDrive")) d->setValueNotifyingHost (d->convertTo0to1 (r.master.drive));
    }
    st.seqAfter = std::make_shared<const evk::Sequence> (seq);
    st.fxAfter = std::make_shared<const FxSnap> (takeFxSnap());
    st.partsAfter = partOverride;
    st.tempoAfter = (float) r.tempo;
    for (auto* rp : projectParams()) st.projAfter.push_back (rp->getValue());
    st.namesAfter = macroNames;
    undoStack.push_back (std::move (st));
    while (undoStack.size() > 500) undoStack.erase (undoStack.begin());
    redoStack.clear();
    syncParamsFromVoice();                                     // the multi's sliders show the new levels
    rebuildTimeline (false);
    songRewind();
    ++seqSerial;
    ++editSerial;
    sendChangeMessage();

    // what it made
    juce::String out = r.summary;
    out << "\nParts: " << partLines.joinIntoString ("; ");
    {
        juce::StringArray none;
        for (int ro = 0; ro < evk::GenNumRoles; ++ro) if (keptNothing[(size_t) ro]) none.add (juce::String (evk::genRoleName (ro)).toLowerCase());
        if (! none.isEmpty()) out << "\nKeep had nothing to keep for the " << none.joinIntoString (", ") << " (no notes in the song yet), so " << (none.size() > 1 ? "they were" : "it was") << " made new.";
    }
    juce::StringArray fxLines;
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        const auto& fb = r.fx[(size_t) b];
        if (fb.slot[0].type == evk::FxNone) continue;
        juce::String l = "FX " + juce::String (b + 1) + ": " + evk::fxTypeName (fb.slot[0].type);
        if (! fb.slot[0].preset.empty()) l << " \"" << fb.slot[0].preset << "\"";
        if (fb.insert) { for (int ro = 0; ro < evk::GenNumRoles; ++ro) if (fb.send[(size_t) ro] >= 1.0f) l << " as an insert on the " << juce::String (evk::genRoleName (ro)).toLowerCase(); }
        else if (fb.into >= 0) l << ", into FX " << (fb.into + 1);
        fxLines.add (l);
    }
    out << "\nFX: " << fxLines.joinIntoString ("; ");
    juce::StringArray moves;
    for (auto& rt : r.routes) moves.add (juce::String (rt.why).trim());
    if (! moves.isEmpty()) out << "\nPlay with it: " << moves.joinIntoString ("; ") << ".";
    for (const auto& f : r.features) out << "\n" << juce::String (f) << ".";
    if (! matrixLines.isEmpty()) out << "\nMod matrix (Edit tab; Undo takes it off): " << matrixLines.joinIntoString ("; ") << ".";
    if (! matrixKept.isEmpty()) out << "\nKept their own mod matrix: " << matrixKept.joinIntoString (", ") << ".";
    if (loudLine.isNotEmpty()) out << "\n" << loudLine << ".";
    return out;
}

bool EvenkeelProcessor::loadReference (const juce::File& f, juce::String& why)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    if (r == nullptr) { why = "Evenkeel can't read " + f.getFileName() + " (WAV, AIFF, FLAC and Ogg work)."; return false; }
    if (r->lengthInSamples < 1 || r->lengthInSamples > (juce::int64) (r->sampleRate * 60 * 20)) { why = "It's empty, or over 20 minutes long."; return false; }
    auto ref = std::make_shared<Reference>();
    ref->audio.setSize (2, (int) r->lengthInSamples);
    r->read (&ref->audio, 0, (int) r->lengthInSamples, 0, true, r->numChannels > 1);
    if (r->numChannels == 1) ref->audio.copyFrom (1, 0, ref->audio, 0, 0, ref->audio.getNumSamples());
    ref->rate = r->sampleRate;
    ref->name = f.getFileNameWithoutExtension();
    evk::MasterMeter m;                                     // its loudness, measured the same way as the song's
    m.prepare (r->sampleRate);
    for (int i = 0; i < ref->audio.getNumSamples(); i += 4096)
        m.process (ref->audio.getReadPointer (0, i), ref->audio.getReadPointer (1, i), juce::jmin (4096, ref->audio.getNumSamples() - i));
    ref->loudness = m.integrated.load();
    ref->truePeak = 20.0f * std::log10 (std::max (1e-6f, m.truePeakMax.load()));
    ref->range = m.range.load();
    std::atomic_store (&reference, std::shared_ptr<const Reference> (ref));
    sendChangeMessage();
    return true;
}

void EvenkeelProcessor::clearReference() { hearReference.store (false); std::atomic_store (&reference, std::shared_ptr<const Reference>()); sendChangeMessage(); }

float EvenkeelProcessor::measureLoudness (double fromTick, double seconds, double sr)
{
    constexpr int block = 512;
    prepareToPlay (sr, block);
    bouncing = true;
    songLoop.store (false);
    songSeekRequest.store (fromTick);
    songPlayRequest.store (true);
    juce::AudioBuffer<float> buf (juce::jmax (2, getTotalNumOutputChannels()), block);
    juce::MidiBuffer midi;
    const int blocks = (int) (seconds * sr / block), settle = (int) (0.5 * sr / block);
    double power = 0; int n = 0;
    for (int i = 0; i < blocks + settle; ++i)
    {
        midi.clear();
        processBlock (buf, midi);
        if (i >= settle && (i - settle) % 3 == 0)                // (momentary loudness, about every 100 ms at 16 kHz)
        {
            const float m = masterMeter.momentary.load();
            if (m > -69.0f) { power += std::pow (10.0, m / 10.0); ++n; }
        }
    }
    return n > 0 ? (float) (10.0 * std::log10 (power / n)) : -70.0f;
}

bool EvenkeelProcessor::exportMidi (const juce::File& file, juce::String& error)
{
    evk::Sequence out = seq.withBlocks();                         // a MIDI file has no blocks: they go into the tracks
    out.tempo = juce::roundToInt (params.getRawParameterValue ("tempo")->load());
    const auto bytes = evk::toMidiFile (out);
    if (! file.replaceWithData (bytes.data(), bytes.size())) { error = "Couldn't write " + file.getFullPathName(); return false; }
    return true;
}

void EvenkeelProcessor::pushRec (double tick, uint8_t kind, uint8_t a, uint8_t b)
{
    const auto w = recFifo.write (1);
    if (w.blockSize1 > 0) recBuf[(size_t) w.startIndex1] = { tick, kind, a, b };
}

int EvenkeelProcessor::recordChannel() const
{
    if (patternMode >= 1000 && seq.patternAt (patternMode) != nullptr) return seq.clips[(size_t) patternMode - 1000].part & 15;
    return patternMode >= 1 ? seq.channel[15] : seq.channel[(size_t) juce::jlimit (0, 14, rec.track)];
}

void EvenkeelProcessor::setClipMode (int clip) { setPatternMode (clip >= 0 ? 1000 + clip : -1); }

bool EvenkeelProcessor::startRecording()
{
    if (disk == nullptr || recActive.load()) return false;
    if (rec.mode == RecMode::Step)
    {
        stepRecording = true;
        recRoute.store (recordChannel());
        stepHeld = 0;
        int n = 0;
        while (keyFifo.getNumReady() > 0 && ++n < 2048) { const auto r = keyFifo.read (1); juce::ignoreUnused (r); }   // forget old keys
        ++seqSerial;
        sendChangeMessage();
        return true;
    }
    takeNotes.clear(); openTake.clear();
    recFifo.reset();
    lastRecTick = 0;
    recStartTick = songPosition.load();
    recRoute.store (recordChannel());
    const bool punch = rec.mode == RecMode::Punch && patternMode < 0;
    punchInTick.store (punch ? (double) seq.barStart (rec.punchFrom) : -1.0);
    punchOutTick.store (punch ? (double) seq.barStart (rec.punchTo + 1) : -1.0);
    if (rec.mode == RecMode::Punch && patternMode < 0)
        songSeekRequest.store ((double) seq.barStart (juce::jmax (1, rec.punchFrom - 1)));   // a bar of pre-roll
    recActive.store (true);
    songPlay();
    ++seqSerial;
    sendChangeMessage();
    return true;
}

void EvenkeelProcessor::drainTake()
{
    const int n = recFifo.getNumReady();
    if (n <= 0) return;
    const auto r = recFifo.read (n);
    auto take = [this] (int start, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const RecEvent& e = recBuf[(size_t) (start + i)];
            const uint32_t tick = (uint32_t) juce::jmax (0.0, e.tick);
            lastRecTick = juce::jmax (lastRecTick, e.tick);
            evk::TrackEvent x;
            x.tick = tick;
            if (e.kind == 0)
            {
                x.kind = evk::TrackEvent::Note; x.a = e.a; x.b = e.b;
                if (auto it = openTake.find (e.a); it != openTake.end())  // retriggered before its note-off
                {
                    it->second.gate = juce::jmax (1u, tick - it->second.tick);
                    takeNotes.push_back (it->second);
                    openTake.erase (it);
                }
                openTake[e.a] = x;
            }
            else if (e.kind == 1)
            {
                if (auto it = openTake.find (e.a); it != openTake.end())
                {
                    it->second.gate = juce::jmax (1u, tick > it->second.tick ? tick - it->second.tick : 1u);
                    takeNotes.push_back (it->second);
                    openTake.erase (it);
                }
            }
            else
            {
                x.kind = e.kind == 2 ? evk::TrackEvent::Control : e.kind == 3 ? evk::TrackEvent::Bend : evk::TrackEvent::Aftertouch;
                x.a = e.a; x.b = e.b;
                takeNotes.push_back (x);
            }
        }
    };
    take (r.startIndex1, r.blockSize1);
    take (r.startIndex2, r.blockSize2);
}

void EvenkeelProcessor::stopRecording()
{
    if (stepRecording)
    {
        stepRecording = false; recRoute.store (-1);
        const int tr = juce::jlimit (0, 14, rec.track);
        if (patternMode < 1 && ! seq.tracks[(size_t) tr].empty())     // the step-recorded notes become blocks
        {
            int n = 1;
            for (const auto& c : seq.clips) if (juce::String (c.pattern.name).startsWith ("Take ")) ++n;
            // folded into the last step's undo, so each step stays one undo step
            evk::tapeToBlocks (seq, tr, "Take " + std::to_string (n), 32);
            if (! undoStack.empty() && undoStack.back().seqBefore != nullptr) undoStack.back().seqAfter = std::make_shared<const evk::Sequence> (seq);
            seqDirty = true;
            rebuildTimeline (true);
        }
        ++seqSerial; sendChangeMessage(); return;
    }
    if (! recActive.exchange (false)) return;
    recRoute.store (-1);
    songStop();
    drainTake();
    const uint32_t end = (uint32_t) juce::jmax (lastRecTick, songPosition.load()) + 1;
    for (auto& [k, x] : openTake) { x.gate = juce::jmax (1u, end - x.tick); takeNotes.push_back (x); }   // keys still held
    openTake.clear();
    std::vector<evk::TrackEvent> take;
    take.swap (takeNotes);
    if (take.empty()) { ++seqSerial; sendChangeMessage(); return; }
    const uint32_t q = evk::quantizeTicks (rec.quantize);
    const RecSettings r = rec;
    const int pm = patternMode;
    const double start = recStartTick;
    editSequence ([&] (evk::Sequence& s)
    {
        if (pm >= 1)
        {
            auto& p = (*s.patternAt (pm));
            const uint32_t len = (uint32_t) p.bars * evk::Sequence::ticksPerBar (p.beatsPerBar, p.beatUnit);
            for (auto& e : take) e.tick %= juce::jmax (1u, len);       // the loop folds onto the pattern
            evk::mergeTake (p.events, take, 0, len, r.replace, q);
            for (auto& e : p.events) if (e.kind == evk::TrackEvent::Note) e.gate = juce::jmin (e.gate, len);
        }
        else
        {
            const uint32_t from = r.mode == RecMode::Punch ? s.barStart (r.punchFrom) : (uint32_t) start;
            const uint32_t to = r.mode == RecMode::Punch ? s.barStart (r.punchTo + 1) : end;
            const int tr = juce::jlimit (0, 14, r.track);
            if (r.replace)                                              // what the part's blocks had there goes
                evk::clearBlocks (s, s.channel[(size_t) tr] & 15, s.barAt (from), s.barAt (juce::jmax (from + 1, to) - 1) + (r.mode == RecMode::Punch ? 1 : 1));
            evk::mergeTake (s.tracks[(size_t) tr], take, from, to, r.replace, q);
            int n = 1;
            for (const auto& c : s.clips) if (juce::String (c.pattern.name).startsWith ("Take ")) ++n;
            evk::tapeToBlocks (s, tr, "Take " + std::to_string (n), 32);   // the take becomes blocks on its part
        }
    }, pm >= 1000 ? juce::String ("Record into the clip") : pm >= 1 ? "Record pattern " + juce::String (pm) : "Record track " + juce::String (r.track + 1));
}

void EvenkeelProcessor::drainStepKeys()
{
    const int n = keyFifo.getNumReady();
    if (n <= 0) return;
    const auto rd = keyFifo.read (n);
    std::vector<std::pair<int, int>> keys;
    for (int i = 0; i < rd.blockSize1; ++i) keys.push_back (keyBuf[(size_t) (rd.startIndex1 + i)]);
    for (int i = 0; i < rd.blockSize2; ++i) keys.push_back (keyBuf[(size_t) (rd.startIndex2 + i)]);
    if (! stepRecording || disk == nullptr) return;
    const uint32_t step = evk::quantizeTicks (stepDivision);
    const uint32_t gate = juce::jmax (1u, step * (uint32_t) stepGatePercent / 100u);
    for (const auto& kv : keys)
    {
        const int note = kv.first, vel = kv.second;
        if (vel > 0)
        {
            ++stepHeld;
            const uint32_t at = stepCursor;
            const int pm = patternMode, tr = rec.track;
            const int v = stepVelocity;
            editSequence ([=] (evk::Sequence& s)
            {
                evk::TrackEvent e;
                e.tick = at; e.a = (uint8_t) note; e.b = (uint8_t) v; e.gate = gate;
                auto& t = pm >= 1 ? (*s.patternAt (pm)).events : s.tracks[(size_t) juce::jlimit (0, 14, tr)];
                t.push_back (e);
                evk::sortEvents (t);
            }, "Step note " + juce::String (evk::noteName (note)));
        }
        else if (stepHeld > 0 && --stepHeld == 0)
        {
            stepCursor += step;                                        // all keys up: on to the next step
            if (patternMode >= 1)
            {
                const auto& p = (*seq.patternAt (patternMode));
                const uint32_t len = (uint32_t) p.bars * evk::Sequence::ticksPerBar (p.beatsPerBar, p.beatUnit);
                if (stepCursor >= len) stepCursor = 0;
            }
            ++seqSerial;
        }
    }
}

void EvenkeelProcessor::stepBack()
{
    const uint32_t step = evk::quantizeTicks (stepDivision);
    if (stepCursor == 0) return;
    stepCursor = stepCursor > step ? stepCursor - step : 0;
    const uint32_t from = stepCursor, to = stepCursor + step;
    const int pm = patternMode, tr = rec.track;
    editSequence ([=] (evk::Sequence& s)
    {
        auto& t = pm >= 1 ? (*s.patternAt (pm)).events : s.tracks[(size_t) juce::jlimit (0, 14, tr)];
        t.erase (std::remove_if (t.begin(), t.end(), [&] (const evk::TrackEvent& e) { return e.tick >= from && e.tick < to; }), t.end());
    }, "Step back");
}

evk::EuclidLane EvenkeelProcessor::laneSettings (int n) const
{
    evk::EuclidLane l;
    const auto& P = lanePar[(size_t) juce::jlimit (0, kLanes - 1, n)];
    auto v = [&] (int k) { return P[(size_t) k] != nullptr ? juce::roundToInt (P[(size_t) k]->load()) : 0; };
    static const int divs[6] = { 4, 8, 12, 16, 24, 32 };
    l.on = v (0) != 0;
    l.steps = juce::jlimit (1, 32, v (1));
    l.pulses = v (2);
    l.rotation = v (3);
    l.division = divs[juce::jlimit (0, 5, v (4))];
    l.note = v (5);
    l.velocity = v (6);
    l.accent = v (7);
    l.gatePercent = v (8);
    l.channel = juce::jlimit (0, 15, v (9) - 1);
    return l;
}

void EvenkeelProcessor::printLanes (int bars, int pattern, int track, int atBar) { printClockwork (evk::clockwork::Euclidean, bars, pattern, track, atBar); }

// What a sequencer (or every one that's on) plays over `bars` bars from the song's start, as ordinary notes
void EvenkeelProcessor::printClockwork (int engine, int bars, int pattern, int track, int atBar)
{
    auto cs = clockSettings();
    for (int n = 0; n < kLanes && n < evk::clockwork::kEuclidLanes; ++n)        // the lanes' hits as set now (not as the timer last saw them)
    {
        if (laneMore[(size_t) n].mode != nullptr && laneMore[(size_t) n].mode->load() > 0.5f) continue;   // drawn: as set
        const auto l = laneSettings (n);
        const auto h = evk::euclid (l.steps, l.pulses, l.rotation);
        uint64_t m = 0;
        for (size_t i = 0; i < h.size() && i < 64; ++i) if (h[i]) m |= uint64_t (1) << i;
        cs.eu[(size_t) n].mask = m;
    }
    if (engine != evk::clockwork::Euclidean && engine >= 0) for (auto& l : cs.eu) l.on = false;
    if (engine != evk::clockwork::Turing && engine >= 0) for (auto& l : cs.turing) l.on = false;
    if (engine != evk::clockwork::Grids && engine >= 0) cs.grids.on = false;
    if (engine != evk::clockwork::Bounce && engine >= 0) for (auto& l : cs.bounce) l.on = false;
    if (engine != evk::clockwork::Phasing && engine >= 0) cs.phasing.on = false;
    if (engine != evk::clockwork::Cellular && engine >= 0) for (auto& l : cs.cell) l.on = false;
    if (engine != evk::clockwork::Markov && engine >= 0) for (auto& l : cs.markov) l.on = false;
    if (engine != evk::clockwork::Metamorph && engine >= 0) cs.morph.on = false;
    bars = juce::jlimit (1, 32, bars);
    auto render = [&] (uint32_t ticksPerBar)
    {
        std::vector<evk::clockwork::Hit> h;
        evk::clockwork::hits (cs, 0.0, (double) ticksPerBar * bars, h);
        std::vector<evk::TrackEvent> ev;
        for (auto& x : h)
        {
            evk::TrackEvent e;
            e.tick = (uint32_t) std::llround (x.tick); e.kind = evk::TrackEvent::Note;
            e.a = (uint8_t) x.note; e.b = (uint8_t) x.velocity; e.gate = (uint32_t) juce::jmax (1.0, std::round (x.gate));
            ev.push_back (e);
        }
        evk::sortEvents (ev);
        return ev;
    };
    const auto name = engine >= 0 ? juce::String (evk::clockwork::engineName (engine)) : juce::String ("Clockwork");
    editSequence ([&] (evk::Sequence& s)
    {
        if (pattern >= 1 && pattern <= 99)
        {
            auto& p = s.patterns[(size_t) pattern - 1];
            p.bars = bars;
            p.beatsPerBar = s.beatsPerBar; p.beatUnit = s.beatUnit;
            p.events = render (evk::Sequence::ticksPerBar (p.beatsPerBar, p.beatUnit));
        }
        else if (track >= 1 && track <= 15)
        {
            auto ev = render (s.ticksPerBar());
            const uint32_t at = s.barStart (juce::jmax (1, atBar));
            for (auto& e : ev) e.tick += at;
            evk::mergeTake (s.tracks[(size_t) track - 1], ev, at, at + (uint32_t) bars * s.ticksPerBar(), true, 0);
            evk::tapeToBlocks (s, track - 1, name.toStdString(), 4);   // as blocks on the part, to move and edit
        }
        else if (track < 0)
        {
            // each lane's notes onto its own part (its channel's song track), as blocks
            std::vector<evk::clockwork::Hit> h;
            evk::clockwork::hits (cs, 0.0, (double) s.ticksPerBar() * bars, h);
            const uint32_t at = s.barStart (juce::jmax (1, atBar));
            std::array<std::vector<evk::TrackEvent>, 16> byPart;
            for (auto& x : h)
            {
                evk::TrackEvent e;
                e.tick = at + (uint32_t) std::llround (x.tick); e.kind = evk::TrackEvent::Note;
                e.a = (uint8_t) x.note; e.b = (uint8_t) x.velocity; e.gate = (uint32_t) juce::jmax (1.0, std::round (x.gate));
                byPart[(size_t) (x.channel & 15)].push_back (e);
            }
            for (int part = 0; part < 16; ++part)
            {
                auto& ev = byPart[(size_t) part];
                if (ev.empty()) continue;
                evk::sortEvents (ev);
                const int t = s.trackForPart (part);
                if (t < 0) continue;
                s.channel[(size_t) t] = part;
                evk::clearBlocks (s, part, juce::jmax (1, atBar), juce::jmax (1, atBar) + bars);   // what the part had there goes
                evk::mergeTake (s.tracks[(size_t) t], ev, at, at + (uint32_t) bars * s.ticksPerBar(), true, 0);
                evk::tapeToBlocks (s, t, name.toStdString(), 4);
            }
        }
    }, "Print " + name + (pattern >= 1 ? " to pattern " + juce::String (pattern) : track < 0 ? juce::String (" into the song") : " to track " + juce::String (track)));
}

// Rewrites one voice record through `job`, as one undo step; the voice is re-read and anything sounding stops (the
// voice's shape may have changed under it).
bool EvenkeelProcessor::rewriteVoice (int index, const std::function<bool (uint8_t*, size_t, int)>& job, const juce::String& what, int bank)
{
    applyPendingEdits();
    if (bank < 0) bank = editBank;
    evk::DiskImage* const D = bankImage (bank);
    if (D == nullptr || index < 0 || index >= (int) D->voices.size()) return false;
    const size_t at = D->recordOffset (index), size = D->recordSize (index);
    if (at + size > D->raw.size()) return false;
    std::vector<uint8_t> rec (D->raw.begin() + (long) at, D->raw.begin() + (long) (at + size));
    if (! job (rec.data(), size, D->layoutSlot (index))) return false;
    EditStep st;
    st.voice = index; st.bank = bank; st.element = 0; st.what = what;
    for (size_t k = 0; k < size; ++k)
        if (rec[k] != D->raw[at + k]) st.bytes.push_back ({ (long) (at + k), D->raw[at + k], rec[k] });
    // the disk's name directory follows the voice's name, where the file keeps one in step
    constexpr size_t dir = 0x10000;
    if (D->raw.size() >= dir + 640 && std::memcmp (D->raw.data() + dir + 10 * (size_t) index, D->raw.data() + at + 1, 10) == 0)
        for (size_t k = 0; k < 10; ++k)
            if (rec[1 + k] != D->raw[dir + 10 * (size_t) index + k])
                st.bytes.push_back ({ (long) (dir + 10 * (size_t) index + k), D->raw[dir + 10 * (size_t) index + k], rec[1 + k] });
    if (st.bytes.empty()) return true;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (auto& [pos, before, after] : st.bytes) D->raw[(size_t) pos] = after;
        D->reparseVoice (index);
        synth.allNotesOff();
        rack.allNotesOff();
        synth.voiceDataChanged();
        rack.voiceDataChanged();
        refreshEffects();
    }
    undoStack.push_back (std::move (st));
    redoStack.clear();
    editedBank (bank);
    if (bank == editBank && index == vidx())
    {
        const auto& v = D->voices[(size_t) index];
        if (! v.isDrumSet && editElement >= (int) v.elements.size()) editElement = 0;
        if (v.isDrumSet && editElement >= (int) v.drumKeys.size()) editElement = 0;
        syncParamsFromVoice();
    }
    ++editSerial;
    sendChangeMessage();
    return true;
}

bool EvenkeelProcessor::setVoiceMode (int mode, juce::String& why, bool beyondHardware)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0) return false;
    if (D->voices[(size_t) V].mode == mode) return true;
    if (beyondHardware && ! evk::voiceModeFits (mode, D->layoutSlot (V)))
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        synth.allNotesOff(); rack.allNotesOff();
        D->widenVoice (V);                       // room for four elements, past the SY77's A-C slot
    }
    std::string reason;
    const bool ok = rewriteVoice (V, [&] (uint8_t* r, size_t size, int k) { return evk::changeVoiceMode (r, size, k, mode, reason); },
                                  "Mode " + juce::String (evk::voiceModeName (mode)));
    if (ok)
    {
        editElement = 0;                       // element 1 (for a drum set: its first key)
        syncParamsFromVoice();
        sendChangeMessage();
    }
    why = reason;
    return ok;
}

bool EvenkeelProcessor::initElement (int element)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0) return false;
    return rewriteVoice (V, [&] (uint8_t* r, size_t size, int k) { return evk::initElement (r, size, k, element, false); },
                         "Initialize element " + juce::String (element + 1));
}

bool EvenkeelProcessor::copyElementFrom (int srcVoice, int srcElement, int dstElement, bool withSwitches, juce::String& why)
{
    if (disk == nullptr || vdisk() == nullptr || vidx() < 0 || srcVoice < 0 || srcVoice >= (int) disk->voices.size()) return false;
    const size_t from = disk->recordOffset (srcVoice), n = disk->recordSize (srcVoice);
    const std::vector<uint8_t> src (disk->raw.begin() + (long) from, disk->raw.begin() + (long) (from + n));
    const int srcLayout = disk->layoutSlot (srcVoice);
    std::string reason;
    const bool ok = rewriteVoice (vidx(), [&] (uint8_t* r, size_t size, int k) {
        return evk::copyElement (src.data(), n, srcLayout, srcElement, r, size, k, dstElement, withSwitches, reason); },
        "Copy element " + juce::String (srcElement + 1) + " of " + juce::String (evk::slotName (srcVoice)) + " to element " + juce::String (dstElement + 1));
    why = reason;
    if (ok) { editElement = dstElement; syncParamsFromVoice(); sendChangeMessage(); }
    return ok;
}

bool EvenkeelProcessor::copyVoiceTo (int slot, juce::String& why, bool beyondHardware)
{
    const evk::DiskImage* S = vdisk();
    const int V = vidx();
    if (disk == nullptr || S == nullptr || V < 0 || slot < 0 || slot >= (int) disk->voices.size() || (editBank == BankInternal && slot == voiceIndex)) return false;
    const size_t from = S->recordOffset (V);
    const std::vector<uint8_t> src (S->raw.begin() + (long) from, S->raw.begin() + (long) (from + S->recordSize (V)));
    const int srcIndex = S->layoutSlot (V);
    if (beyondHardware && ! evk::voiceModeFits (src[0], disk->layoutSlot (slot)))
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        synth.allNotesOff(); rack.allNotesOff();
        disk->widenVoice (slot);
    }
    std::string reason;
    const bool ok = rewriteVoice (slot, [&] (uint8_t* r, size_t, int k) { return evk::copyVoiceRecord (src.data(), srcIndex, r, k, reason); },
                                  "Copy voice to " + juce::String (evk::slotName (slot)), BankInternal);
    why = reason;
    if (ok)
    {
        // the voice's mod matrix goes with it (in the same undo step)
        const auto m = V < 64 ? S->matrices[(size_t) V] : evk::ModMatrix {};
        if (! (disk->matrices[(size_t) slot] == m) && ! undoStack.empty())
        {
            auto& st = undoStack.back();
            st.hasMatrix = true;
            st.matrixBefore = disk->matrices[(size_t) slot];
            st.matrixAfter = m;
            applyMatrix (BankInternal, slot, m);
        }
        selectVoice (slot);
    }
    return ok;
}

void EvenkeelProcessor::applyMatrix (int bank, int voice, const evk::ModMatrix& m)
{
    auto* D = bankImage (bank);
    if (D == nullptr || voice < 0 || voice >= 64) return;
    editedBank (bank);
    const juce::SpinLock::ScopedLockType lock (synthLock);
    D->matrices[(size_t) voice] = m;
    D->voices[(size_t) voice].matrix = m;
    synth.voiceDataChanged();
    rack.voiceDataChanged();
}

int EvenkeelProcessor::addRoute (int source, int dest)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0 || V >= 64 || D->voices[(size_t) V].isDrumSet) return -1;
    const auto m = voiceMatrix();
    for (int i = 0; i < evk::ModMatrix::kSlots; ++i)
        if (m.slot[(size_t) i].source == evk::ModSlot::None || m.slot[(size_t) i].dest == evk::ModSlot::Off)
        {
            evk::ModSlot r;
            r.source = source; r.dest = dest; r.amount = 50;
            setMatrixSlot (i, r);
            return i;
        }
    return -1;
}

juce::String EvenkeelProcessor::routesFrom (int source) const
{
    juce::StringArray to;
    const auto m = voiceMatrix();
    for (const auto& r : m.slot)
        if (r.active() && r.source == source)
            to.addIfNotAlreadyThere (evk::modDestName (r.dest));
    return to.joinIntoString (", ");
}

evk::ModMatrix EvenkeelProcessor::voiceMatrix() const
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    return D != nullptr && V >= 0 && V < 64 ? D->matrices[(size_t) V] : evk::ModMatrix {};
}

void EvenkeelProcessor::setMatrixSlot (int slot, const evk::ModSlot& route)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0 || V >= 64 || slot < 0 || slot >= evk::ModMatrix::kSlots) return;
    applyPendingEdits();
    const auto before = D->matrices[(size_t) V];
    auto after = before;
    after.slot[(size_t) slot] = route;
    if (after == before) return;
    const auto now = juce::Time::getMillisecondCounter();
    const int tag = -100 - slot;
    auto& u = undoStack;
    // dragging one route's amount: one step
    if (! u.empty() && u.back().hasMatrix && u.back().bytes.empty() && u.back().voice == V && u.back().bank == editBank && u.back().param == tag
        && now - u.back().time < 1000 && u.back().matrixAfter.slot[(size_t) slot].source == route.source
        && u.back().matrixAfter.slot[(size_t) slot].dest == route.dest)
    {
        u.back().matrixAfter = after;
        u.back().time = now;
    }
    else
    {
        EditStep st;
        st.voice = V; st.bank = editBank; st.element = editElement; st.param = tag; st.time = now;
        st.hasMatrix = true; st.matrixBefore = before; st.matrixAfter = after;
        st.what = "Mod matrix route " + juce::String (slot + 1);
        u.push_back (std::move (st));
    }
    redoStack.clear();
    applyMatrix (editBank, V, after);
    ++editSerial;
    sendChangeMessage();
}

void EvenkeelProcessor::setMatrix (const evk::ModMatrix& after, const juce::String& what, int mergeTag)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0 || V >= 64) return;
    applyPendingEdits();
    const auto before = D->matrices[(size_t) V];
    if (after == before) return;
    const auto now = juce::Time::getMillisecondCounter();
    auto& u = undoStack;
    if (! u.empty() && u.back().hasMatrix && u.back().bytes.empty() && u.back().voice == V && u.back().bank == editBank && u.back().param == mergeTag
        && now - u.back().time < 1500)
    {
        u.back().matrixAfter = after;
        u.back().time = now;
    }
    else
    {
        EditStep st;
        st.voice = V; st.bank = editBank; st.element = editElement; st.param = mergeTag; st.time = now;
        st.hasMatrix = true; st.matrixBefore = before; st.matrixAfter = after;
        st.what = what;
        u.push_back (std::move (st));
    }
    redoStack.clear();
    applyMatrix (editBank, V, after);
    ++editSerial;
    sendChangeMessage();
}

void EvenkeelProcessor::clearMatrix()
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0 || V >= 64 || D->matrices[(size_t) V].isDefault()) return;
    applyPendingEdits();
    EditStep st;
    st.voice = V; st.bank = editBank; st.element = editElement;
    st.hasMatrix = true; st.matrixBefore = D->matrices[(size_t) V]; st.matrixAfter = evk::ModMatrix {};
    st.what = "Clear the mod matrix";
    undoStack.push_back (std::move (st));
    redoStack.clear();
    applyMatrix (editBank, V, evk::ModMatrix {});
    ++editSerial;
    sendChangeMessage();
}

bool EvenkeelProcessor::setAlgorithm (int number)
{
    evk::DiskImage* const D = vdisk();
    const int V = vidx();
    applyPendingEdits();
    if (D == nullptr || V < 0 || ! evk::algorithmKnown (number)) return false;
    const auto& v = D->voices[(size_t) V];
    if (v.isDrumSet || editElement < 0 || editElement >= (int) v.elements.size()) return false;
    const auto& e = v.elements[(size_t) editElement];
    if (e.type != evk::Element::Type::FM) return false;
    const size_t at = D->recordOffset (V) + (size_t) e.blockOffset;
    if (at + 313 > D->raw.size()) return false;
    EditStep st;
    st.voice = V; st.bank = editBank; st.element = editElement; st.what = "Algorithm " + juce::String (number);
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        std::vector<uint8_t> before (D->raw.begin() + (long) at, D->raw.begin() + (long) (at + 313));
        evk::applyAlgorithm (D->raw.data() + at, number);
        for (size_t k = 0; k < 313; ++k)
            if (D->raw[at + k] != before[k]) st.bytes.push_back ({ (long) (at + k), before[k], D->raw[at + k] });
        if (st.bytes.empty()) return true;
        D->reparseVoice (V);
        synth.voiceDataChanged();
        rack.voiceDataChanged();
    }
    undoStack.push_back (std::move (st));
    redoStack.clear();
    editedBank (editBank);
    syncParamsFromVoice();
    ++editSerial;
    sendChangeMessage();
    return true;
}

bool EvenkeelProcessor::revertMulti()
{
    applyPendingEdits();
    if (disk == nullptr || multiIndex < 0 || multiIndex >= 16) return false;
    const size_t base = 0x1000 + 170 * (size_t) multiIndex;
    if (base + 170 > disk->raw.size()) return false;
    EditStep st;
    st.voice = -1 - multiIndex; st.what = "Revert multi";
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (size_t k = base; k < base + 170; ++k)
            if (disk->raw[k] != disk->original[k]) { st.bytes.push_back ({ (long) k, disk->raw[k], disk->original[k] }); disk->raw[k] = disk->original[k]; }
        if (st.bytes.empty()) return false;
        disk->reparseMultis();
        rack.updateFromMulti (disk->multis[(size_t) multiIndex]);
        refreshEffects();
    }
    undoStack.push_back (std::move (st));
    redoStack.clear();
    syncParamsFromVoice();
    ++editSerial;
    sendChangeMessage();
    return true;
}
juce::String EvenkeelProcessor::redo() { return applyStep (false); }

juce::String EvenkeelProcessor::applyStep (bool undoing)
{
    applyPendingEdits();
    auto& from = undoing ? undoStack : redoStack;
    auto& to = undoing ? redoStack : undoStack;
    if (from.empty() || (disk == nullptr && from.back().fxBefore == nullptr && from.back().rigBefore == nullptr)) return {};
    EditStep st = std::move (from.back());
    from.pop_back();
    if (st.fxBefore != nullptr && st.seqBefore == nullptr)           // an FX section edit
    {
        restoreFxSnap (undoing ? *st.fxBefore : *st.fxAfter);
        st.time = 0;
        const juce::String what = st.what;
        to.push_back (std::move (st));
        sendChangeMessage();
        return what;
    }
    if (st.rigBefore != nullptr)                                     // the Perform panel (with a new song: and the rest)
    {
        evk::rig::Rig r;
        if (evk::rig::fromText (undoing ? *st.rigBefore : *st.rigAfter, r)) { rigEdit = r; publishRig(); }
    }
    if (st.rigBefore != nullptr && st.seqBefore == nullptr && ! st.hasParts)   // a panel edit alone
    {
        st.time = 0;
        const juce::String what = st.what;
        to.push_back (std::move (st));
        ++editSerial;
        sendChangeMessage();
        return what;
    }
    if (st.partVoicePart >= 0)                                       // a part's voice
    {
        applyPartVoice (st.partVoicePart, undoing ? st.partVoiceBefore : st.partVoiceAfter);
        const juce::String what = st.what;
        to.push_back (std::move (st));
        return what;
    }
    if (st.seqBefore != nullptr)                                     // a sequencer edit
    {
        if (st.fxBefore != nullptr) restoreFxSnap (undoing ? *st.fxBefore : *st.fxAfter);     // a generated song: all of it
        if (st.hasParts && ! st.bytes.empty() && disk != nullptr)  // a generated song's part levels (the multi's)
        {
            const juce::SpinLock::ScopedLockType lock (synthLock);
            for (auto& [at, before, after] : st.bytes)
                if (at >= 0 && (size_t) at < disk->raw.size()) disk->raw[(size_t) at] = undoing ? before : after;
            disk->reparseMultis();
            if (multiIndex >= 0 && multiIndex < (int) disk->multis.size()) rack.updateFromMulti (disk->multis[(size_t) multiIndex]);
        }
        if (! st.diskMatrices.empty() && disk != nullptr)            // a generated song's mod matrix routes on its voices
        {
            const juce::SpinLock::ScopedLockType lock (synthLock);
            for (const auto& [v, before, after] : st.diskMatrices)
                if (v >= 0 && v < 64 && v < (int) disk->voices.size()) { disk->matrices[(size_t) v] = undoing ? before : after; disk->voices[(size_t) v].matrix = disk->matrices[(size_t) v]; }
            synth.voiceDataChanged();
            rack.voiceDataChanged();
            editedBank (BankInternal);
        }
        if (st.hasParts)
        {
            const auto& pv = undoing ? st.partsBefore : st.partsAfter;
            for (int c = 0; c < 16; ++c) if (partOverride[(size_t) c] != pv[(size_t) c]) applyPartVoice (c, pv[(size_t) c]);
            if (auto* t = params.getParameter ("tempo")) t->setValueNotifyingHost (t->convertTo0to1 (undoing ? st.tempoBefore : st.tempoAfter));
        }
        if (! st.projBefore.empty())                                 // New song: the song's own settings and macro names
        {
            const auto& pv = undoing ? st.projBefore : st.projAfter;
            const auto& pp = projectParams();
            for (size_t i = 0; i < pp.size() && i < pv.size(); ++i) if (pp[i]->getValue() != pv[i]) pp[i]->setValueNotifyingHost (pv[i]);
            macroNames = undoing ? st.namesBefore : st.namesAfter;
        }
        seq = undoing ? *st.seqBefore : *st.seqAfter;
        if (st.songKeyBefore != -2) songKey = undoing ? st.songKeyBefore : st.songKeyAfter;
        seqDirty = true;
        if (st.hasParts && ! st.bytes.empty()) syncParamsFromVoice();
        rebuildTimeline (true);
        ++seqSerial;
        const juce::String what = st.what;
        to.push_back (std::move (st));
        sendChangeMessage();
        return what;
    }
    auto* D = bankImage (st.bank);
    if (D == nullptr || st.voice >= (int) D->voices.size()) return {};           // that bank is gone (a card ejected)
    if (st.voice < 0)                                                           // a multi setting
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (auto& [at, before, after] : st.bytes)
            if (at >= 0 && (size_t) at < D->raw.size()) D->raw[(size_t) at] = undoing ? before : after;
        D->reparseMultis();
        if (multiIndex >= 0 && multiIndex < (int) D->multis.size()) rack.updateFromMulti (D->multis[(size_t) multiIndex]);
        refreshEffects();
    }
    else
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        const auto shapeOf = [&] { const auto& v = D->voices[(size_t) st.voice]; return v.mode * 100 + (int) v.elements.size(); };
        const int shapeBefore = shapeOf();
        for (auto& [at, before, after] : st.bytes)
            if (at >= 0 && (size_t) at < D->raw.size()) D->raw[(size_t) at] = undoing ? before : after;
        if (st.hasMatrix && st.voice < 64) { D->matrices[(size_t) st.voice] = undoing ? st.matrixBefore : st.matrixAfter; D->voices[(size_t) st.voice].matrix = D->matrices[(size_t) st.voice]; }
        D->reparseVoice (st.voice);
        if (shapeOf() != shapeBefore) { synth.allNotesOff(); rack.allNotesOff(); }
        synth.voiceDataChanged();
        rack.voiceDataChanged();
        refreshEffects();
    }
    editedBank (st.bank);
    // show where the change happened
    if (st.voice >= 0 && (st.bank != editBank || st.voice != vidx()))
    {
        if (st.bank == BankInternal) selectVoice (st.voice);
        else selectEdit (st.bank, st.voice, st.bank, st.voice);
    }
    if (st.element != editElement) setEditElement (st.element);
    else syncParamsFromVoice();
    st.time = 0;                                         // never merge into a step that came back from undo/redo
    const juce::String what = st.what;
    to.push_back (std::move (st));
    ++editSerial;
    sendChangeMessage();
    return what;
}

void EvenkeelProcessor::refreshEffects()
{
    evk::EffectSettings none;
    const auto* D = vdisk();
    voiceFx.set (D != nullptr && vidx() >= 0 && vidx() < (int) D->voices.size() ? D->voices[(size_t) vidx()].effects : none);
    multiFx.set (disk != nullptr && multiIndex >= 0 && multiIndex < (int) disk->multis.size() ? disk->multis[(size_t) multiIndex].effects : none);
}

void EvenkeelProcessor::setPanLabels()
{
    auto labels = std::make_shared<std::vector<std::string>>();
    for (int b = 0; b < 96; ++b) labels->push_back (evk::panMemoryLabel (disk.get(), b));
    std::atomic_store (&panLabels, std::shared_ptr<const std::vector<std::string>> (labels));
}

evk::FormatContext EvenkeelProcessor::contextFor (const evk::ParamDef& d) const
{
    evk::FormatContext c;
    c.fixedFrequency = (d.show == evk::ParamDef::Show::Coarse || d.show == evk::ParamDef::Show::FinePct) && isOpFixed (d.op);
    if (d.fx >= 0) c.fxType = fxTypes[(size_t) d.fx].load();
    static thread_local std::shared_ptr<const std::vector<std::string>> keep;    // keeps the labels alive while used
    keep = std::atomic_load (&panLabels);
    c.panLabels = keep.get();
    return c;
}

juce::String EvenkeelProcessor::labelFor (int i) const
{
    const auto& d = evk::allParams()[(size_t) i];
    return juce::String (evk::paramLabel (d, contextFor (d)));
}

juce::String EvenkeelProcessor::nameFor (int i) const
{
    const auto& d = evk::allParams()[(size_t) i];
    return juce::String (evk::paramName (d, contextFor (d)));
}

int EvenkeelProcessor::maxFor (int i) const
{
    const auto& d = evk::allParams()[(size_t) i];
    if (d.fx >= 0)
        if (const int t = fxTypes[(size_t) d.fx].load(); t >= 0)
            return juce::jmin (d.max, evk::fxParamMax (d.fx >= 2, t, d.fxIndex));
    return d.max;
}

void EvenkeelProcessor::updateFixedModes()
{
    for (int u = 0; u < 4; ++u)
    {
        const auto* D = vdisk();
        const int V = vidx();
        const bool ok = D != nullptr && V >= 0 && D->voices[(size_t) V].decoded;   // drum sets have effects too
        fxTypes[(size_t) u].store (ok ? (int) D->raw[D->recordOffset (V) + (size_t) evk::effectByteOffset (u)] : -1);
        const bool mok = disk != nullptr && multiIndex >= 0 && multiIndex < 16 && disk->raw.size() > 0x1000 + 170 * 16;
        fxTypes[(size_t) u + 4].store (mok ? (int) disk->raw[0x1000 + 170 * (size_t) multiIndex + (size_t) evk::effectByteOffset (u) + 9] : -1);
    }
    for (int op = 1; op <= 6; ++op)
    {
        int v = 0;
        const int i = evk::findParam ("op" + std::to_string (op) + "FreqMode");
        opFixedMode[(size_t) op].store (vdisk() != nullptr && vidx() >= 0 && i >= 0
                                        && evk::getParam (*vdisk(), vidx(), editElement, evk::allParams()[(size_t) i], v) && v == 1);
    }
}

bool EvenkeelProcessor::originalValue (int i, int& v) const
{
    const auto& d = evk::allParams()[(size_t) i];
    const auto* img = imageFor (d);
    return img != nullptr && recordFor (d) >= 0 && evk::getOriginalParam (*img, recordFor (d), editElement, d, v);
}

void EvenkeelProcessor::revertVoice()
{
    applyPendingEdits();
    auto* D = vdisk();
    const int V = vidx();
    if (D == nullptr || V < 0) return;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        // revert is undoable too: remember every byte it puts back
        EditStep st;
        st.voice = V; st.bank = editBank; st.element = editElement; st.what = editBank == BankInternal ? "Revert voice" : "Revert to original";
        const long base = (long) D->recordOffset (V), size = (long) D->recordSize (V);
        for (long k = base; k < base + size && (size_t) k < D->raw.size(); ++k)
            if (D->raw[(size_t) k] != D->original[(size_t) k])
                st.bytes.push_back ({ k, D->raw[(size_t) k], D->original[(size_t) k] });
        if (V < 64 && ! (D->matrices[(size_t) V] == D->originalMatrices[(size_t) V]))
        {
            st.hasMatrix = true; st.matrixBefore = D->matrices[(size_t) V]; st.matrixAfter = D->originalMatrices[(size_t) V];
        }
        D->revertVoice (V);
        if (! st.bytes.empty() || st.hasMatrix) { undoStack.push_back (std::move (st)); redoStack.clear(); }
        synth.voiceDataChanged();
        rack.voiceDataChanged();
        refreshEffects();
    }
    editedBank (editBank);
    syncParamsFromVoice();
    ++editSerial;
    sendChangeMessage();
}

bool EvenkeelProcessor::saveDisk (const juce::File& to, bool keepBackup, juce::String& error)
{
    if (disk == nullptr) { error = "No disk is loaded."; return false; }
    if (keepBackup && to.existsAsFile())
    {
        const auto backup = to.getSiblingFile (to.getFileName() + ".bak");
        if (! to.copyFileTo (backup)) { error = "Couldn't make the backup copy " + backup.getFileName() + ", so nothing was overwritten."; return false; }
    }
    std::string err;
    bool ok;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        ok = disk->save (to.getFullPathName().toStdString(), err);
    }
    if (! ok) { error = err; return false; }
    diskFile = to;
    noteRecent (to);
    ++editSerial;
    updateHostDisplay();
    return true;
}

int EvenkeelProcessor::ccForParam (int paramIndex) const
{
    for (int c = 0; c < 128; ++c) if (ccMap[(size_t) c].load() == paramIndex) return c;
    return -1;
}

void EvenkeelProcessor::forgetLearn (int paramIndex)
{
    for (auto& c : ccMap) if (c.load() == paramIndex) c.store (-1);
    ++learnSerial;
}

int EvenkeelProcessor::getNumPrograms()
{
    return disk != nullptr ? (int) disk->voices.size() : 1;
}

const juce::String EvenkeelProcessor::getProgramName (int index)
{
    if (disk != nullptr && index >= 0 && index < (int) disk->voices.size())
        return juce::String (index + 1).paddedLeft ('0', 2) + " " + juce::String (disk->voices[(size_t) index].name);
    return "No disk";
}

void EvenkeelProcessor::prepareToPlay (double sr, int samplesPerBlock)
{
    depthOv.fill (-1.0f);
    const juce::SpinLock::ScopedLockType lock (synthLock);
    sampleRate = sr;
    synth.setSampleRate (sr);
    synth.allNotesOff();
    rack.setSampleRate (sr);
    rack.allNotesOff();
    noteFx.setSampleRate (sr);
    fxOut.clear();
    noteFx.allNotesOff (fxOut);
    fxOut.clear();
    mono.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    tapL.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    tapR.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    busMem.assign ((size_t) juce::jmax (samplesPerBlock, 512) * 24, 0.0f);
    for (auto& b : fxBuses) b.prepare (sr, juce::jmax (samplesPerBlock, 512));
    voiceFx.prepare (sr, juce::jmax (samplesPerBlock, 512));
    multiFx.prepare (sr, juce::jmax (samplesPerBlock, 512));
    masterComp.prepare (sr); masterLim.prepare (sr); masterMeter.prepare (sr);
    masterEq.prepare (sr); masterSat.prepare (sr); masterStereo.prepare (sr);
    mstL.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f); mstR.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    refreshEffects();
    uiMidi.ensureSize (1024);
    keyboardState.reset();
}

// ---------------------------------------------------------------- saving to an audio file
std::unique_ptr<juce::AudioFormatWriter> EvenkeelProcessor::makeAudioWriter (const juce::File& f, double sr, juce::String& why, int bits)
{
    std::unique_ptr<juce::AudioFormat> format;
#if JUCE_USE_FLAC
    if (f.hasFileExtension ("flac")) format = std::make_unique<juce::FlacAudioFormat>();
#endif
    if (format == nullptr) format = std::make_unique<juce::WavAudioFormat>();
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    auto out = f.createOutputStream();
    if (out == nullptr) { why = "Can't write to " + f.getFullPathName() + "."; return nullptr; }
    std::unique_ptr<juce::OutputStream> os (out.release());
    std::unique_ptr<juce::AudioFormatWriter> w (format->createWriterFor (os.get(), sr, 2, bits == 16 ? 16 : 24, {}, 0));
    if (w == nullptr) { why = "Can't make a " + format->getFormatName() + " file at " + juce::String (sr, 0) + " Hz."; f.deleteFile(); return nullptr; }
    os.release();                                            // the writer owns the stream now
    return w;
}

bool EvenkeelProcessor::startFileRecording (const juce::File& f, juce::String& why)
{
    stopFileRecording();
    auto w = makeAudioWriter (f, sampleRate, why);
    if (w == nullptr) return false;
    writerThread.startThread();
    {
        const juce::SpinLock::ScopedLockType wl (writerLock);
        fileWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w.release(), writerThread, 1 << 17);
        fileRecorded.store (0);
        recFile = f;
    }
    fileRecording.store (true);
    return true;
}

void EvenkeelProcessor::stopFileRecording()
{
    fileRecording.store (false);
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> done;
    {
        const juce::SpinLock::ScopedLockType wl (writerLock);
        done = std::move (fileWriter);
    }
    done.reset();                                            // writes what's left and closes the file
}

std::unique_ptr<EvenkeelProcessor> EvenkeelProcessor::makeBounceCopy (juce::String& why)
{
    applyPendingEdits();
    for (int b = 1; b < NumBanks; ++b) if (bankDirty[(size_t) b]) saveBankEdits (b);   // the copy reads your edits from their files
    if (disk == nullptr) { why = "Open a disk or start a song first."; return nullptr; }
    if (player.length() == 0 && player.current().events.empty()) { why = "There's no song to bounce yet: record or generate one first."; return nullptr; }
    auto c = std::make_unique<EvenkeelProcessor>();
    c->stopTimer();                                          // it's played by the bounce alone
    c->applyState (makeState(), {});
    c->stopTimer();
    if (c->getDisk() == nullptr) { why = "The disk this song uses couldn't be opened again (" + diskFile.getFullPathName() + ")."; return nullptr; }
    c->bouncing = true;
    return c;
}

// The song (or the pattern or clip being played) once from its start, then its tail until it's quiet (at most 20 s).
juce::String EvenkeelProcessor::bounceTo (const juce::File& f, double sr, std::atomic<float>& progress, std::atomic<bool>& cancel, juce::int64 exactSamples)
{
    juce::String why;
    auto w = makeAudioWriter (f, sr, why, writeBits);
    if (w == nullptr) return why;
    constexpr int block = 512;
    // A copy's timer doesn't run, so the bounce does its sound jobs itself, before it starts and about 30 times a second
    // of audio, as the timer does live: each Clockwork lane's voice onto its part, the lanes' rhythms (without them every
    // Euclid lane was silent in a bounce), pending edits (automation of a voice's settings), the clips Markov and
    // Metamorph read.
    auto duties = [this] { syncLaneVoices(); applyPendingEdits(); updateLaneMasks(); refreshClipData(); };
    duties();
    prepareToPlay (sr, block);
    bouncing = true;
    songLoop.store (false);
    songSeekRequest.store (0.0);
    songPlayRequest.store (true);
    juce::AudioBuffer<float> buf (juce::jmax (2, getTotalNumOutputChannels()), block);
    juce::MidiBuffer midi;
    bool started = false;
    juce::int64 written = 0, afterEnd = 0, quiet = 0;
    const juce::int64 tailMax = (juce::int64) (20.0 * sr), quietEnough = (juce::int64) (1.5 * sr), lengthMax = (juce::int64) (3 * 3600.0 * sr);
    const juce::int64 dutyEvery = juce::jmax ((juce::int64) block, (juce::int64) (sr / 30.0));
    float heard = 0;                                     // the loudest sample written (all silence: say so, don't save it)
    juce::int64 nextDuty = dutyEvery;
    while (! cancel.load())
    {
        if (written >= nextDuty) { duties(); nextDuty += dutyEvery; }
        midi.clear();
        processBlock (buf, midi);
        if (writeBits == 16)                                         // 16 bits: TPDF dither (what's lost in the shortening becomes a faint, even hiss, not distortion)
            for (int i = 0; i < block; ++i)
            {
                auto rnd = [this] { ditherSeed = ditherSeed * 1664525u + 1013904223u; return (float) (ditherSeed >> 8) / 16777216.0f; };
                tapL[(size_t) i] += (rnd() - rnd()) / 32768.0f;
                tapR[(size_t) i] += (rnd() - rnd()) / 32768.0f;
            }
        const float* chans[2] = { tapL.data(), tapR.data() };
        for (int i = 0; i < block; ++i) heard = std::max ({ heard, std::abs (tapL[(size_t) i]), std::abs (tapR[(size_t) i]) });
        const int n = exactSamples > 0 ? (int) juce::jmin ((juce::int64) block, exactSamples - written) : block;
        if (n > 0 && ! w->writeFromFloatArrays (chans, 2, n)) { w.reset(); f.deleteFile(); return "Couldn't write the file (is the disk full?)."; }
        written += n;
        if (exactSamples > 0)
        {
            started = true;
            const double len = (double) player.length();
            if (player.isPlaying()) progress.store (len > 0 ? (float) juce::jlimit (0.0, 0.99, player.position() / len) : 0.0f);
            if (written >= exactSamples) break;
            continue;
        }
        const bool playing = player.isPlaying();
        if (playing)
        {
            started = true;
            const double len = (double) player.length();
            progress.store (len > 0 ? (float) juce::jlimit (0.0, 0.99, player.position() / len) : 0.0f);
        }
        else if (! started)
        {
            if (written > (juce::int64) (2 * sr)) { w.reset(); f.deleteFile(); return "The song didn't start: there's nothing to play."; }
        }
        else
        {
            float peak = 0;
            for (int i = 0; i < block; ++i) peak = std::max ({ peak, std::abs (tapL[(size_t) i]), std::abs (tapR[(size_t) i]) });
            quiet = peak < 3.0e-5f ? quiet + block : 0;                               // -90 dB
            afterEnd += block;
            if (quiet >= quietEnough || afterEnd >= tailMax) break;
        }
        if (written >= lengthMax) break;
    }
    w.reset();                                                                      // closes the file
    lastBounceSeconds = (double) written / sr;
    if (cancel.load()) { f.deleteFile(); return "Cancelled."; }
    if (heard < 1.0e-6f && writeBits != 16 && ! stem.on)              // (a stem of a quiet part can be silent)
    {
        f.deleteFile();
        return "The bounce came out silent, so it wasn't saved. Check that the parts that play have a volume (the Mixer; a disk's multi "
               "can have parts at 0), that the song or pattern has notes where it starts, and that the master volume is up. If it plays "
               "out loud but bounces silent, that's a fault in Evenkeel: please say what the song uses (tracks, Clockwork lanes, a pattern).";
    }
    progress.store (1.0f);
    return {};
}

juce::AudioBuffer<float> EvenkeelProcessor::renderNote (int part, int note, int velocity, double holdSeconds, double tailMax, double sr)
{
    constexpr int block = 512;
    if (sampleRate != sr || busMem.empty()) prepareToPlay (sr, block);
    bouncing = true;
    songStopRequest.store (true);
    stem.on = true; stem.parts = (uint16_t) (1u << (part & 15)); stem.dry = true; stem.buses = 0; stem.keyPart = -1;
    juce::AudioBuffer<float> buf (juce::jmax (2, getTotalNumOutputChannels()), block);
    juce::MidiBuffer midi;
    for (int i = 0; i < 8; ++i) { midi.clear(); processBlock (buf, midi); }      // settle (and anything left from the last note gone)
    const int hold = (int) (holdSeconds * sr), most = hold + (int) (tailMax * sr);
    juce::AudioBuffer<float> out (2, most);
    out.clear();
    int written = 0, quiet = 0;
    injectNext.push_back ({ 0, part & 15, evk::SeqEvent::NoteOn, note & 127, juce::jlimit (1, 127, velocity) });
    bool released = false;
    while (written < most)
    {
        if (! released && written + block > hold)
        {
            injectNext.push_back ({ juce::jlimit (0, block - 1, hold - written), part & 15, evk::SeqEvent::NoteOff, note & 127, 0 });
            released = true;
        }
        midi.clear();
        processBlock (buf, midi);
        const int n = juce::jmin (block, most - written);
        out.copyFrom (0, written, tapL.data(), n);
        out.copyFrom (1, written, tapR.data(), n);
        float peak = 0;
        for (int i = 0; i < n; ++i) peak = std::max ({ peak, std::abs (tapL[(size_t) i]), std::abs (tapR[(size_t) i]) });
        written += n;
        if (written > hold) { quiet = peak < 3.0e-5f ? quiet + n : 0; if (quiet >= (int) (0.25 * sr)) break; }
    }
    injectNext.push_back ({ 0, part & 15, evk::SeqEvent::AllOff, 0, 0 });
    out.setSize (2, juce::jmax (1, juce::jmin (written, written - quiet + (int) (0.05 * sr))), true);   // the quiet end trimmed
    return out;
}

// ---------------------------------------------------------------- a folder of disks to audio
static bool looksLikeVoiceFileName (const juce::File& f)
{
    const auto e = f.getFileExtension().substring (1);         // "T01", "J02", "S03" ...
    return e.length() == 3 && juce::CharacterFunctions::isLetter (e[0]) && juce::CharacterFunctions::isDigit (e[1]) && juce::CharacterFunctions::isDigit (e[2]);
}

EvenkeelProcessor::FolderScan EvenkeelProcessor::scanFolder (const juce::File& from, const juce::File& skip)
{
    FolderScan scan;
    auto files = from.findChildFiles (juce::File::findFiles, true, "*");
    std::sort (files.begin(), files.end(), [&] (const juce::File& a, const juce::File& b)
               { return a.getRelativePathFrom (from).compareNatural (b.getRelativePathFrom (from)) < 0; });
    for (const auto& f : files)
    {
        if (f.isHidden() || f.getFileName().startsWithChar ('.') || (skip != juce::File() && f.isAChildOf (skip))) continue;
        char head[10] {};
        bool sy1 = false;
        if (juce::FileInputStream in (f); in.openedOk())
            sy1 = in.read (head, 10) == 10 && std::memcmp (head, "SY1", 3) == 0;
        const juce::String rel = f.getRelativePathFrom (from);
        if (! sy1)
        {
            if (looksLikeVoiceFileName (f)) scan.notes.add (rel + ": not an SY77 disk file Evenkeel can read (no \"SY1\" header).");
            else ++scan.otherFiles;
            continue;
        }
        evk::DiskImage img;
        std::string err;
        if (! evk::DiskImage::load (f.getFullPathName().toStdString(), img, err)) { scan.notes.add (rel + ": not rendered. " + juce::String (err)); continue; }
        int notes = 0;
        for (const auto& t : img.song.tracks) notes += t.notes;
        if (notes == 0)
        {
            scan.notes.add (rel + ": no song to render" + (img.synthAll ? juce::String (" (a Synth All file: voices and multis only)")
                                                         : ! img.song.patterns.empty() ? juce::String (" (patterns only, no song tracks)")
                                                                                       : juce::String (" (voices and multis only)")) + ".");
            continue;
        }
        scan.songs.add (f);
    }
    return scan;
}

static void runOnMessageThread (const std::function<void()>& fn)
{
    struct Ctx { const std::function<void()>* fn; };
    Ctx c { &fn };
    juce::MessageManager::getInstance()->callFunctionOnMessageThread ([] (void* p) -> void* { (*static_cast<Ctx*> (p)->fn)(); return nullptr; }, &c);
}

juce::String EvenkeelProcessor::bounceFolder (const juce::File& from, const juce::File& to, bool flac, double sr,
                                              const std::function<void (int, int, const juce::String&, float)>& progress, std::atomic<bool>& cancel)
{
    const auto scan = scanFolder (from, to);
    juce::StringArray done, failed;
    int rendered = 0;
    std::unique_ptr<EvenkeelProcessor> p;
    juce::String waves;
    runOnMessageThread ([&] { p = std::make_unique<EvenkeelProcessor>(); p->stopTimer(); p->batchCopy = true; waves = p->waveStatus(); });
    double total = 0;
    for (int i = 0; i < scan.songs.size() && ! cancel.load(); ++i)
    {
        const auto f = scan.songs[i];
        const juce::String rel = f.getRelativePathFrom (from);
        progress (i, scan.songs.size(), rel, 0.0f);
        juce::String err;
        bool opened = false;
        runOnMessageThread ([&] { opened = p->loadDisk (f, err); p->stopTimer(); });
        if (! opened) { failed.add (rel + ": couldn't open it. " + err); continue; }
        juce::String title = juce::String (p->getDisk()->title).trim();
        while (title.contains ("  ")) title = title.replace ("  ", " ");
        if (title.length() > 40) title = title.substring (0, 40).trim();
        juce::StringArray silent;                         // tracks with notes whose part has no voice to play them
        for (const auto& t : p->getDisk()->song.tracks)
        {
            if (t.notes == 0 || t.number < 0 || t.number > 15) continue;
            const auto& part = p->getPart (t.number);
            if (part.status == evk::PartRack::Status::NotOnDisk || part.status == evk::PartRack::Status::Unassigned || part.voice == nullptr)
                silent.add ("track " + juce::String (t.number + 1) + " (" + juce::String (t.notes) + " notes) is silent: "
                            + (part.reason.empty() ? juce::String ("no voice") : juce::String (part.reason)));
        }
        juce::String name = f.getFileNameWithoutExtension() + " (" + f.getFileExtension().substring (1) + ")" + (title.isNotEmpty() ? " " + title : juce::String());
        const auto out = to.getChildFile (f.getParentDirectory().getRelativePathFrom (from)).getChildFile (juce::File::createLegalFileName (name) + (flac ? ".flac" : ".wav"));
        std::atomic<float> prog { 0 };
        std::atomic<bool> stop { false };
        std::atomic<bool> finished { false };
        std::thread watch ([&] { while (! finished.load()) { progress (i, scan.songs.size(), rel, prog.load()); if (cancel.load()) stop.store (true); juce::Thread::sleep (100); } });
        const auto why = p->bounceTo (out, sr, prog, stop);
        finished.store (true);
        watch.join();
        if (why == "Cancelled.") break;
        if (why.isNotEmpty()) { failed.add (rel + ": " + why); continue; }
        const int secs = juce::roundToInt (p->lastBounceSeconds);
        total += p->lastBounceSeconds;
        ++rendered;
        done.add (rel + "  ->  " + out.getRelativePathFrom (to) + "  (" + juce::String (secs / 60) + ":" + juce::String (secs % 60).paddedLeft ('0', 2) + ")");
        for (auto& l : silent) done.add ("      " + l);
    }
    runOnMessageThread ([&] { p.reset(); });
    juce::StringArray r;
    r.add ("Evenkeel " + juce::String (JucePlugin_VersionString) + ": the songs in " + from.getFullPathName());
    r.add (juce::Time::getCurrentTime().toString (true, true, false) + ". " + (flac ? "FLAC" : "WAV") + " 24-bit, " + juce::String (sr, 0) + " Hz. Waves: " + waves + ".");
    if (cancel.load()) r.add ("Stopped before the end (Cancel).");
    r.add ({});
    r.add ("Rendered (" + juce::String (rendered) + ", " + juce::String (juce::roundToInt (total / 60)) + " min in all):");
    for (auto& l : done) r.add ("  " + l);
    if (done.isEmpty()) r.add ("  none");
    if (! failed.isEmpty()) { r.add ({}); r.add ("Couldn't render (" + juce::String (failed.size()) + "):"); for (auto& l : failed) r.add ("  " + l); }
    if (! scan.notes.isEmpty()) { r.add ({}); r.add ("Not rendered (" + juce::String (scan.notes.size()) + "):"); for (auto& l : scan.notes) r.add ("  " + l); }
    if (scan.otherFiles > 0) { r.add ({}); r.add (juce::String (scan.otherFiles) + " other files (not SY77 disks) left alone."); }
    const auto text = r.joinIntoString ("\n") + "\n";
    to.createDirectory();
    to.getChildFile ("Evenkeel report.txt").replaceWithText (text);
    return text;
}

// ---------------------------------------------------------------- Send to the SY77
bool EvenkeelProcessor::setHardwareSettings (const HardwareSettings& n, juce::String& why)
{
    const bool reopen = n.on && (! hw.isOpen() || n.port != hwSet.port);
    if (hwLive.exchange (false)) juce::Thread::sleep (40);           // the audio thread is done with the queue
    if (! n.on || reopen) hw.close();
    hwSet = n;
    hwSet.channel = juce::jlimit (0, 15, n.channel);
    hwCh.store (hwSet.channel);
    hwParts.store (hwSet.parts);
    if (appPrefs != nullptr)
    {
        appPrefs->setValue ("hwOn", n.on); appPrefs->setValue ("hwPort", n.port); appPrefs->setValue ("hwChannel", hwSet.channel);
        appPrefs->setValue ("hwVoice", n.voice); appPrefs->setValue ("hwParts", n.parts);
        appPrefs->saveIfNeeded();
    }
    bool ok = true;
    if (reopen) ok = n.port.isNotEmpty() ? hw.open (n.port, why) : (why = "Choose the MIDI output the SY77 is on.", false);
    hwLive.store (n.on && hw.isOpen());
    if (hwLive.load() && hwSet.voice)                                // the voice you're on goes over now
    {
        hwVoicePending = true; hwChangedAt = 0;
        hwSeenBank = editBank; hwSeenIndex = vidx(); hwSeenSerial = editSerial.load();
    }
    return ok;
}

void EvenkeelProcessor::hwTick()
{
    if (! hwStarted)                                   // (bounce copies stop their timer first, so they never send)
    {
        hwStarted = true;
        // (0.28.2) the settings were kept under "sy77..." names before: carried over once, then removed
        if (appPrefs != nullptr && ! appPrefs->containsKey ("hwOn") && appPrefs->containsKey ("sy77On"))
        {
            for (const char* k : { "On", "Port", "Channel", "Voice", "Parts" })
            {
                const juce::String from = juce::String ("sy77") + k, to = juce::String ("hw") + k;
                if (appPrefs->containsKey (from)) appPrefs->setValue (to, appPrefs->getValue (from));
                appPrefs->removeValue (from);
            }
        }
        if (appPrefs != nullptr && appPrefs->getBoolValue ("hwOn", false))
        {
            HardwareSettings s;
            s.on = true; s.port = appPrefs->getValue ("hwPort"); s.channel = appPrefs->getIntValue ("hwChannel", 0);
            s.voice = appPrefs->getBoolValue ("hwVoice", true); s.parts = appPrefs->getBoolValue ("hwParts", true);
            juce::String why;
            setHardwareSettings (s, why);
        }
    }
    if (! hwLive.load() || ! hwSet.voice) return;
    const int b = editBank, k = vidx(), ser = editSerial.load();
    if (b != hwSeenBank || k != hwSeenIndex || ser != hwSeenSerial)
    {
        hwSeenBank = b; hwSeenIndex = k; hwSeenSerial = ser;
        hwVoicePending = true;
        hwChangedAt = juce::Time::getMillisecondCounter();
    }
    // after a quarter second without changes (a knob being turned sends once it rests), and not behind another dump
    if (hwVoicePending && juce::Time::getMillisecondCounter() - hwChangedAt > 250 && hw.sysexWaiting() == 0)
    {
        hwVoicePending = false;
        juce::String why;
        sendVoiceToHardware (why);
    }
}

bool EvenkeelProcessor::sendVoiceToHardware (juce::String& why)
{
    applyPendingEdits();
    const auto* img = vdisk();
    const int k = vidx();
    if (! hw.isOpen()) { why = "Send to the SY77 is off."; return false; }
    if (img == nullptr || k < 0) { why = "No voice to send."; return false; }
    if (! img->voices[(size_t) k].decoded) { why = "That slot is empty."; return false; }
    // a voice beyond the synth's 64 slots, or grown past its A-C slot: sent as the synth can hold it
    const int at = juce::jlimit (0, 63, k);
    std::vector<uint8_t> bytes;
    std::string reason;
    if (k < 64) { if (! evk::voiceToSysEx (*img, at, true, bytes, reason)) { why = reason; return false; } }
    else { why = "This voice is beyond the synth's 64 slots."; return false; }
    hw.sendSysEx (bytes);
    return true;
}

juce::String EvenkeelProcessor::sendMemoryToHardware (bool voices, bool multis, bool song)
{
    applyPendingEdits();
    if (! hw.isOpen()) return "Send to the SY77 is off: switch it on and choose its MIDI output first.";
    if (disk == nullptr) return "Open a disk first.";
    juce::StringArray said;
    int bytes = 0;
    if (voices)
    {
        int written = 0, skipped = 0;
        const auto data = evk::allVoicesSysEx (*disk, written, skipped);
        hw.sendSysEx (data); bytes += (int) data.size();
        said.add (juce::String (written) + " voices" + (skipped > 0 ? " (" + juce::String (skipped) + " empty slots left as they are)" : juce::String()));
    }
    if (multis)
    {
        int n = 0;
        for (int m = 0; m < 16 && m < (int) disk->multis.size(); ++m)
        {
            std::vector<uint8_t> data;
            if (evk::multiToSysEx (*disk, m, data)) { hw.sendSysEx (data); bytes += (int) data.size(); ++n; }
        }
        said.add (juce::String (n) + " multis");
    }
    if (song)
    {
        const auto data = evk::songMemorySysEx (*disk);
        if (data.empty()) said.add ("no song (this disk has none)");
        else { hw.sendSysEx (data); bytes += (int) data.size(); said.add ("the disk's song and patterns"); }
    }
    const int secs = juce::roundToInt (bytes / 3125.0 + 0.1 * (voices ? 64 : 0) + 0.1 * (multis ? 16 : 0));
    return "Sending " + said.joinIntoString (", ") + " to the SY77 (about " + juce::String (juce::jmax (1, secs)) + " s).";
}

bool EvenkeelProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    if (layouts.outputBuses.size() > 1)               // optional OUTPUT 2 (as on the SY77): off, or stereo
    {
        const auto& o2 = layouts.getChannelSet (false, 1);
        return o2.isDisabled() || o2 == juce::AudioChannelSet::stereo();
    }
    return true;
}

void EvenkeelProcessor::applyNoteFxSettings()
{
    static const double rateBeats[] = { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
    const bool original = params.getRawParameterValue ("originalOnly")->load() > 0.5f;
    noteFx.setScale ((int) params.getRawParameterValue ("scaleRoot")->load(), original ? 0 : (int) params.getRawParameterValue ("scaleType")->load());
    evk::ArpSettings arp;
    arp.enabled   = ! original && params.getRawParameterValue ("arpOn")->load() > 0.5f;
    arp.mode      = (int) params.getRawParameterValue ("arpMode")->load();
    arp.stepBeats = rateBeats[juce::jlimit (0, 5, (int) params.getRawParameterValue ("arpRate")->load())];
    arp.octaves   = 1 + (int) params.getRawParameterValue ("arpOctaves")->load();
    arp.gate      = params.getRawParameterValue ("arpGate")->load() / 100.0f;
    arp.latch     = params.getRawParameterValue ("arpLatch")->load() > 0.5f;
    noteFx.setArp (arp);
}

// Stable insertion sort: event lists are short and nearly sorted, and std::stable_sort may allocate.
template <typename T, typename Less>
static void sortEvents (std::vector<T>& v, Less less)
{
    for (size_t i = 1; i < v.size(); ++i)
    {
        T x = v[i];
        size_t j = i;
        while (j > 0 && less (x, v[j - 1])) { v[j] = v[j - 1]; --j; }
        v[j] = x;
    }
}

void EvenkeelProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    // on-screen and computer keyboard notes, kept apart from external MIDI
    uiMidi.clear();
    keyboardState.processNextMidiBuffer (uiMidi, 0, numSamples, true);

    if ((int) mono.size() < numSamples)
        mono.resize ((size_t) numSamples);
    std::fill (mono.begin(), mono.begin() + numSamples, 0.0f);

    applyNoteFxSettings();
    double bpm = params.getRawParameterValue ("tempo")->load();
    bool fromHost = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto hostBpm = pos->getBpm()) { bpm = *hostBpm; fromHost = true; }
    hostTempo.store (fromHost);
    const bool midiToMulti = params.getRawParameterValue ("midiMode")->load() > 0.5f;

    fxIn.clear(); fxOut.clear(); ctl.clear(); partEvents.clear();
    // events from a block that couldn't run (an edit held the engine) come first, at the start of this block
    for (auto& e : carryNotes) { e.offset = 0; fxOut.push_back (e); }
    for (auto& e : carryCtl) { e.offset = 0; ctl.push_back (e); }
    for (auto& e : carryParts) { e.offset = 0; partEvents.push_back (e); }
    carryNotes.clear(); carryCtl.clear(); carryParts.clear();
    if (panicPending.exchange (false))
    {
        noteFx.allNotesOff (fxOut);
        ctl.push_back ({ 0, 2 });
        for (int c = 0; c < 16; ++c) partEvents.push_back ({ 0, c, evk::SeqEvent::AllOff, 0, 0 });
    }

    auto toFx = [&] (const juce::MidiMessage& msg, int t)
    {
        if (msg.isNoteOn())                  { fxIn.push_back ({ t, msg.getNoteNumber(), msg.getVelocity(), true }); lastNoteOn.store (msg.getNoteNumber()); ++noteOnSerial; }
        else if (msg.isNoteOff())            fxIn.push_back ({ t, msg.getNoteNumber(), 0, false });
        else if (msg.isAllNotesOff() || msg.isAllSoundOff()) { noteFx.allNotesOff (fxOut); ctl.push_back ({ t, 2 }); }
        else if (msg.isController())         ctl.push_back ({ t, 3, msg.getControllerNumber(), msg.getControllerValue() });
        else if (msg.isPitchWheel())         ctl.push_back ({ t, 4, msg.getPitchWheelValue() });
        else if (msg.isChannelPressure())    ctl.push_back ({ t, 5, msg.getChannelPressureValue() });
        else if (msg.isAftertouch())         ctl.push_back ({ t, 5, msg.getAfterTouchValue() });
    };
    // on-screen wheels play the selected voice
    if (const int b = uiBend.load(); b != sentBend) { sentBend = b; ctl.push_back ({ 0, 4, b }); }
    if (const int m = uiMod1.load(); m != sentMod1) { sentMod1 = m; ctl.push_back ({ 0, 3, 1, m }); }
    if (const int m = uiMod2.load(); m != sentMod2) { sentMod2 = m; ctl.push_back ({ 0, 3, mod2Controller, m }); }
    for (const auto meta : uiMidi)
        toFx (meta.getMessage(), juce::jlimit (0, numSamples - 1, meta.samplePosition));

    // external MIDI: either the selected voice (through scale/arp) or the 16 parts by channel
    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        if (msg.isSysEx())
        {
            // while receiving voices: keep the whole message (F0 ... F7) for the message thread
            if (sysexListening.load())
            {
                const auto* raw = msg.getRawData();
                const int n = msg.getRawDataSize();
                if (sysexFifo.getFreeSpace() >= n)
                {
                    int s1, n1, s2, n2;
                    sysexFifo.prepareToWrite (n, s1, n1, s2, n2);
                    std::memcpy (sysexBuf.data() + s1, raw, (size_t) n1);
                    if (n2 > 0) std::memcpy (sysexBuf.data() + s2, raw + n1, (size_t) n2);
                    sysexFifo.finishedWrite (n1 + n2);
                }
                else sysexOverflow.store (true);
            }
            continue;
        }
        // program change, as the SY77 receives it in its factory "normal" mode (MIDI data format 2.2.2.3): playing one
        // voice, 0-63 choose voices 1-64; playing a multi, 64-79 choose multis 1-16; anything else is ignored
        if (msg.isProgramChange())
        {
            const int pc = msg.getProgramChangeNumber();
            if (! midiToMulti && pc < 64) pendingProgram.store (pc);
            else if (midiToMulti && pc >= 64 && pc < 80) pendingProgram.store (1000 + pc - 64);
            continue;
        }
        const int t = juce::jlimit (0, numSamples - 1, meta.samplePosition);
        if (msg.isController() && msg.getControllerNumber() < 120)
        {
            const int cc = msg.getControllerNumber();
            if (const int learn = learnParam.exchange (-1); learn >= 0)
            {
                for (auto& c : ccMap) if (c.load() == learn) c.store (-1);
                ccMap[(size_t) cc].store (learn);
                ++learnSerial;
            }
            if (const int pi = ccMap[(size_t) cc].load(); pi >= 0)
            {
                // a learned controller drives its control (and is not also routed to the voice)
                auto* p = pi >= kPerformLearn ? params.getParameter (performParamId (pi - kPerformLearn))
                        : pi < (int) evk::allParams().size() ? params.getParameter (paramId (evk::allParams()[(size_t) pi])) : nullptr;
                if (p != nullptr) p->setValueNotifyingHost (msg.getControllerValue() / 127.0f);
                continue;
            }
        }
        if (! midiToMulti) { toFx (msg, t); continue; }
        const int ch = juce::jlimit (0, 15, msg.getChannel() - 1);
        if (msg.isNoteOn())            partEvents.push_back ({ t, ch, evk::SeqEvent::NoteOn, msg.getNoteNumber(), msg.getVelocity() });
        else if (msg.isNoteOff())      partEvents.push_back ({ t, ch, evk::SeqEvent::NoteOff, msg.getNoteNumber(), 0 });
        else if (msg.isController())   partEvents.push_back ({ t, ch, evk::SeqEvent::Control, msg.getControllerNumber(), msg.getControllerValue() });
        else if (msg.isPitchWheel())   partEvents.push_back ({ t, ch, evk::SeqEvent::Bend, msg.getPitchWheelValue() & 127, msg.getPitchWheelValue() >> 7 });
        else if (msg.isChannelPressure()) partEvents.push_back ({ t, ch, evk::SeqEvent::Aftertouch, msg.getChannelPressureValue(), 0 });
    }
    // keep sorted: fxIn comes from two sorted sources
    sortEvents (fxIn, [] (const evk::NoteEvent& a, const evk::NoteEvent& b) { return a.offset < b.offset; });
    noteFx.process (fxIn, numSamples, bpm, fxOut);
    sortEvents (fxOut, [] (const evk::NoteEvent& a, const evk::NoteEvent& b) { return a.offset < b.offset; });
    sortEvents (ctl, [] (const CtlEvent& a, const CtlEvent& b) { return a.offset < b.offset; });

    const juce::SpinLock::ScopedTryLockType lock (synthLock);
    if (! lock.isLocked())
    {
        // An edit is being applied right now. Skip this block, but keep its notes and controllers for the next one,
        // so no note-off is lost (a lost note-off would leave a note hanging).
        buffer.clear();
        for (auto& e : fxOut) if (carryNotes.size() < carryNotes.capacity()) carryNotes.push_back (e);
        for (auto& e : ctl) if (carryCtl.size() < carryCtl.capacity()) carryCtl.push_back (e);
        for (auto& e : partEvents) if (carryParts.size() < carryParts.capacity()) carryParts.push_back (e);
        return;
    }

    // ---- song transport ----
    player.setLoop (songLoop.load());
    player.setOpenEnded (recActive.load());
    const double seek = songSeekRequest.exchange (-1.0);
    if (seek >= 0) player.seek (seek);
    if (songStopRequest.exchange (false)) player.stop();
    if (songPlayRequest.exchange (false)) player.play();
    const double tick0 = player.position();
    const double tps = bpm / 60.0 * evk::Sequence::ppq / sampleRate * player.tempoScale();   // clocks per sample
    const bool wasPlaying = player.isPlaying();

    // ---- recording: what's played goes to the take (and, while recording, sounds on the track's part) ----
    const int route = recRoute.load();
    if (route >= 0)
    {
        const bool capture = recActive.load() && wasPlaying;
        const double pin = punchInTick.load(), pout = punchOutTick.load();
        auto inside = [&] (double tk) { return pin < 0 || (tk >= pin && tk < pout); };
        for (const auto& e : fxOut)
        {
            const double tk = tick0 + e.offset * tps;
            if (capture && (inside (tk) || ! e.on)) pushRec (tk, e.on ? 0 : 1, (uint8_t) e.note, (uint8_t) e.velocity);
            partEvents.push_back ({ e.offset, route, e.on ? evk::SeqEvent::NoteOn : evk::SeqEvent::NoteOff, e.note, e.on ? e.velocity : 0 });
        }
        fxOut.clear();
        for (const auto& c : ctl)
        {
            const double tk = tick0 + c.offset * tps;
            if (c.kind == 3)      { if (capture && inside (tk)) pushRec (tk, 2, (uint8_t) c.a, (uint8_t) c.b); partEvents.push_back ({ c.offset, route, evk::SeqEvent::Control, c.a, c.b }); }
            else if (c.kind == 4) { if (capture && inside (tk)) pushRec (tk, 3, (uint8_t) (c.a & 127), (uint8_t) (c.a >> 7)); partEvents.push_back ({ c.offset, route, evk::SeqEvent::Bend, c.a & 127, c.a >> 7 }); }
            else if (c.kind == 5) { if (capture && inside (tk)) pushRec (tk, 4, (uint8_t) c.a, 0); partEvents.push_back ({ c.offset, route, evk::SeqEvent::Aftertouch, c.a, 0 }); }
            else if (c.kind == 2) partEvents.push_back ({ c.offset, route, evk::SeqEvent::AllOff, 0, 0 });
        }
        ctl.clear();
        if (capture && midiToMulti)                                  // external MIDI to the multi is recorded too
            for (const auto& e : partEvents)
            {
                const double tk = tick0 + e.offset * tps;
                if (e.channel == route) continue;                   // already taken above
                if (e.kind == evk::SeqEvent::NoteOn && inside (tk)) pushRec (tk, 0, (uint8_t) e.a, (uint8_t) e.b);
                else if (e.kind == evk::SeqEvent::NoteOff) pushRec (tk, 1, (uint8_t) e.a, 0);
            }
    }

    const size_t before = partEvents.size();
    player.process (numSamples, sampleRate, bpm, partEvents);
    if (const double pout = punchOutTick.load(); recActive.load() && pout > 0 && player.position() >= pout)
        player.stop();                                               // punch-out: the take ends with the last bar

    // ---- Euclidean lanes ----
    {
        const int run = juce::roundToInt (laneRun->load());          // 0 off, 1 with the sequencer, 2 free
        const bool running = run == 2 || (run == 1 && wasPlaying);
        double start;
        if (run == 1 && wasPlaying) start = tick0;
        else { if (! lanesWereRunning) laneOwnClock = 0; start = laneOwnClock; }
        runLanes (start, tps, numSamples, midiToMulti, running);
        if (running) laneOwnClock = start + tps * numSamples;
        lanesWereRunning = running;
        laneClock.store (running ? start : -1.0);
        if (! fxOut.empty()) sortEvents (fxOut, [] (const evk::NoteEvent& a, const evk::NoteEvent& b) { return a.offset < b.offset; });
        clickStart = running && ! wasPlaying ? start : tick0;
        clickRunning = [&]
        {
            const int m = clickMode.load();
            if (m == 0) return false;
            if (m == 1) return recActive.load() && wasPlaying;
            if (m == 2) return wasPlaying;
            return wasPlaying || running;
        }();
    }

    // mute / solo: drop note-ons of silenced tracks, cut their sound when they become silent
    bool anySolo = false;
    for (auto& s : trackSolo) anySolo = anySolo || s.load();
    std::array<bool, 16> audible {};          // by track (15 = the pattern track), whatever channel each plays
    for (int k = 0; k < 16; ++k)
    {
        audible[(size_t) k] = ! trackMute[(size_t) k].load() && (! anySolo || trackSolo[(size_t) k].load());
        if (lastAudible[(size_t) k] && ! audible[(size_t) k])
            partEvents.push_back ({ 0, trackChannel[(size_t) k].load() & 15, evk::SeqEvent::AllOff, 0, 0 });
        lastAudible[(size_t) k] = audible[(size_t) k];
    }
    for (size_t i = before; i < partEvents.size(); ++i)
    {
        const int k = partEvents[i].track >= 0 ? partEvents[i].track : (partEvents[i].channel & 15);
        if (partEvents[i].kind == evk::SeqEvent::NoteOn && ! audible[(size_t) (k & 15)])
            partEvents[i].kind = evk::SeqEvent::NoteOff;      // silenced track: the note never starts
    }
    if (! injectNext.empty()) { for (auto& e : injectNext) partEvents.push_back (e); injectNext.clear(); }
    sortEvents (partEvents, [] (const evk::SeqEvent& a, const evk::SeqEvent& b) { return a.offset < b.offset; });
    if (capture != nullptr)                                          // Export to DAW: what the parts play, as they play it
    {
        const bool on = player.isPlaying() || wasPlaying;
        if (on) captureClock = tick0;
        for (const auto& e : partEvents)
            if (e.kind != evk::SeqEvent::AllOff && e.kind != evk::SeqEvent::Tempo)
                capture->push_back ({ captureClock + e.offset * tps, (uint8_t) (e.channel & 15), (uint8_t) e.kind, (uint8_t) (e.a & 127), (uint8_t) (e.b & 127) });
        if (captureTempo != nullptr && on)
        {
            const double t = bpm * player.tempoScale();
            if (std::abs (t - captureLastTempo) > 0.01) { captureTempo->push_back ({ tick0, t }); captureLastTempo = t; }
        }
        captureClock += numSamples * tps;
    }
    if (hwLive.load())                                             // Send to the SY77: a block later than here, spaced as here
    {
        const double base = juce::Time::getMillisecondCounterHiRes() + 1000.0 * numSamples / sampleRate;
        auto at = [&] (int off) { return base + 1000.0 * off / sampleRate; };
        if (route < 0)                                               // the keyboard: the voice you're on, on its channel
        {
            const auto kc = (uint8_t) (hwCh.load() & 15);
            for (const auto& e : fxOut)
                hw.push (uint8_t ((e.on ? 0x90 : 0x80) | kc), (uint8_t) (e.note & 127), (uint8_t) (e.on ? juce::jlimit (1, 127, e.velocity) : 64), 3, at (e.offset));
            for (const auto& c : ctl)
            {
                if (c.kind == 3)      hw.push (uint8_t (0xB0 | kc), (uint8_t) (c.a & 127), (uint8_t) (c.b & 127), 3, at (c.offset));
                else if (c.kind == 4) hw.push (uint8_t (0xE0 | kc), (uint8_t) (c.a & 127), (uint8_t) ((c.a >> 7) & 127), 3, at (c.offset));
                else if (c.kind == 5) hw.push (uint8_t (0xD0 | kc), (uint8_t) (c.a & 127), 0, 2, at (c.offset));
                else if (c.kind == 2) hw.push (uint8_t (0xB0 | kc), 123, 0, 3, at (c.offset));
            }
        }
        if (hwParts.load())                                        // the song's parts (and a part you play into)
            for (const auto& e : partEvents)
            {
                const auto ch = (uint8_t) (e.channel & 15);
                switch (e.kind)
                {
                    case evk::SeqEvent::NoteOn:     hw.push (uint8_t (0x90 | ch), (uint8_t) (e.a & 127), (uint8_t) juce::jlimit (1, 127, e.b), 3, at (e.offset)); break;
                    case evk::SeqEvent::NoteOff:    hw.push (uint8_t (0x80 | ch), (uint8_t) (e.a & 127), 64, 3, at (e.offset)); break;
                    case evk::SeqEvent::Control:    hw.push (uint8_t (0xB0 | ch), (uint8_t) (e.a & 127), (uint8_t) (e.b & 127), 3, at (e.offset)); break;
                    case evk::SeqEvent::Bend:       hw.push (uint8_t (0xE0 | ch), (uint8_t) (e.a & 127), (uint8_t) (e.b & 127), 3, at (e.offset)); break;
                    case evk::SeqEvent::Aftertouch: hw.push (uint8_t (0xD0 | ch), (uint8_t) (e.a & 127), 0, 2, at (e.offset)); break;
                    case evk::SeqEvent::AllOff:     hw.push (uint8_t (0xB0 | ch), 123, 0, 3, at (e.offset)); break;
                    default: break;
                }
            }
    }
    songPlaying.store (player.isPlaying());
    songPosition.store (player.position());

    // ---- buses: [0-3] the live voice's output groups, [4-7] the parts' groups, [8-11] effect outputs,
    //      [12-23] the six FX buses (L, R each): their sends in, their outputs out ----
    const size_t cap = busMem.size() / 24;
    if ((size_t) numSamples > cap) busMem.assign ((size_t) numSamples * 24, 0.0f);   // host sent a bigger block than promised
    const size_t stride = busMem.size() / 24;
    float* ch[24];
    for (int k = 0; k < 24; ++k) ch[k] = busMem.data() + (size_t) k * stride;
    for (int k = 0; k < 8; ++k) std::fill (ch[k], ch[k] + numSamples, 0.0f);
    for (int k = 12; k < 24; ++k) std::fill (ch[k], ch[k] + numSamples, 0.0f);

    // ---- the FX buses: each slot's settings this block (its controls, moved by the routes) and the sends ----
    const double tempoBpm = std::max (20.0, bpm * (wasPlaying ? player.tempoScale() : 1.0));
    tempoNow.store (tempoBpm);
    // automation lanes on Evenkeel's own controls (the song playing, not a loop): -1 where nothing moves a control
    float aMacro[4] = { -1, -1, -1, -1 }, aPad[2] = { -1, -1 }, aRet[6] = { -1, -1, -1, -1, -1, -1 }, aMix[6][3], aVal[6][3][evk::kFxValues], aSend[6][17];
    std::fill (&aMix[0][0], &aMix[0][0] + 18, -1.0f);
    std::fill (&aVal[0][0][0], &aVal[0][0][0] + 6 * 3 * evk::kFxValues, -1.0f);
    std::fill (&aSend[0][0], &aSend[0][0] + 6 * 17, -1.0f);
    if (! (player.isPlaying() && patternMode < 1) && clockAutoApplied)   // stopped: Clockwork's controls back to their own values
    {
        clockAutoApplied = false;
        if (const auto lanes = std::atomic_load (&paramAuto); lanes != nullptr)
            for (const auto& l : *lanes) if (l.kind == 7) l.raw->store (l.par->convertFrom0to1 (l.par->getValue()));
    }
    if (player.isPlaying() && patternMode < 1)
        if (const auto lanes = std::atomic_load (&paramAuto); lanes != nullptr && ! lanes->empty())
        {
            const double pos = player.position();
            for (const auto& l : *lanes)
            {
                const auto& pts = l.points;
                float v = pts.front().value;
                if (pos >= pts.back().tick) v = pts.back().value;
                else if (pos > pts.front().tick)
                {
                    auto it = std::upper_bound (pts.begin(), pts.end(), pos, [] (double t, const evk::AutoPoint& p) { return t < (double) p.tick; });
                    const auto& b = *it; const auto& a = *(it - 1);
                    const double span = (double) b.tick - (double) a.tick;
                    v = span <= 0 ? b.value : (float) (a.value + (b.value - a.value) * ((pos - a.tick) / span));
                }
                switch (l.kind)
                {
                    case 0: aMacro[l.a] = v; break;
                    case 1: aPad[0] = v; break;
                    case 2: aPad[1] = v; break;
                    case 3: aRet[l.a] = v; break;
                    case 4: aMix[l.a][l.b] = v; break;
                    case 5: aVal[l.a][l.b][l.c] = v; break;
                    case 6: aSend[l.a][l.b] = v; break;
                    case 7: l.raw->store (l.par->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, v))); clockAutoApplied = true; break;   // (not saved: the control's own value stays)
                    case 8:                                                     // a piece of the Perform panel
                        if (const auto live = std::atomic_load (&rigLive); live != nullptr)
                            if (const int i = live->rig.indexOf (l.a); i >= 0)
                            {
                                if (l.b == 0) pieceV[(size_t) i].store (v); else if (l.b == 1) pieceVY[(size_t) i].store (v);
                                else if (l.b == 2) depthOv[(size_t) i] = v; else rateOv[(size_t) i] = 0.25f * std::pow (16.0f, v);
                            }
                        break;
                    default: break;
                }
            }
        }
    // ---- the Perform panel: movers move, then every link carries its piece's value to its target ----
    if (const auto live = std::atomic_load (&rigLive); live != nullptr && ! live->rig.pieces.empty())
    {
        const auto& R = live->rig;
        const int np = juce::jmin ((int) R.pieces.size(), evk::rig::kMaxPieces);
        const double secs = numSamples / std::max (1.0, sampleRate);
        double beat;
        if (player.isPlaying()) { beat = player.position() / evk::Sequence::ppq; rigFreeBeat = beat; }
        else { rigFreeBeat += secs * tempoBpm / 60.0; beat = rigFreeBeat; }
        rigBeatNow.store (beat);
        float val[evk::rig::kMaxPieces], valY[evk::rig::kMaxPieces];
        for (int i = 0; i < np; ++i)
        {
            const auto& pc = R.pieces[(size_t) i];
            if (evk::rig::isMover (pc.kind))
            {
                auto P = pc;
                if (depthOv[(size_t) i] >= 0) P.depth = depthOv[(size_t) i];
                if (rateOv[(size_t) i] > 0) P.rate = rateOv[(size_t) i];
                float v;
                if (pc.kind == evk::rig::Follower)
                {
                    const float lvl = juce::jlimit (0.0f, 1.0f, rack.levelNow[(size_t) juce::jlimit (0, 15, pc.part)] * 2.0f);
                    v = followNow[(size_t) i] = evk::rig::followerStep (followNow[(size_t) i], lvl, (float) secs, P);
                }
                else v = evk::rig::moverValue (P, beat);
                pieceV[(size_t) i].store (v);
                liveDepth[(size_t) i].store (depthOv[(size_t) i]); liveRate[(size_t) i].store (rateOv[(size_t) i]);
            }
            val[i] = pieceV[(size_t) i].load(); valY[i] = pieceVY[(size_t) i].load();
        }
        rack.levelNow.fill (0.0f);
        auto out = [&] (size_t li) { const int si = live->source[li]; if (si < 0) return -1.0f;
                                     const auto& L = R.links[li]; const float v = L.out == 1 ? valY[si] : val[si]; return L.lo + (L.hi - L.lo) * v; };
        for (int pass = 0; pass < 2; ++pass)                            // pieces moving pieces (twice, so a chain carries through)
            for (size_t li = 0; li < R.links.size() && li < live->targets.size(); ++li)
            {
                const auto& t = live->targets[li];
                if (t.kind != 8) continue;
                const float v = out (li);
                const int j = R.indexOf (t.a);
                if (v < 0 || j < 0) continue;
                if (t.b == 0) { val[j] = v; pieceV[(size_t) j].store (v); }
                else if (t.b == 1) { valY[j] = v; pieceVY[(size_t) j].store (v); }
                else if (t.b == 2) depthOv[(size_t) j] = v;
                else rateOv[(size_t) j] = 0.25f * std::pow (16.0f, v);
            }
        for (size_t li = 0; li < R.links.size() && li < live->targets.size(); ++li)
        {
            const auto& t = live->targets[li];
            const float v = out (li);
            if (v < 0) continue;
            switch (t.kind)
            {
                case 0: aMacro[t.a] = v; break;
                case 1: aPad[0] = v; break;
                case 2: aPad[1] = v; break;
                case 3: aRet[t.a] = v; break;
                case 4: aMix[t.a][t.b] = v; break;
                case 5: aVal[t.a][t.b][t.c] = v; break;
                case 6: aSend[t.a][t.b] = v; break;
                case 7: t.raw->store (t.par->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, v))); break;
                case 9:
                {
                    const int cc = juce::jlimit (0, 127, juce::roundToInt (v * 127.0f));
                    if (lastCc[li] != cc) { lastCc[li] = cc; rack.controller (t.a, t.b, cc); }
                    break;
                }
                default: break;
            }
        }
        for (int i = 0; i < evk::rig::kMaxPieces; ++i) piecePerf[(size_t) i] = i < np ? val[i] : 0.0f;
    }
    for (int k = 0; k < 4; ++k) { autoMacroNow[k] = aMacro[k]; liveMacro[k].store (aMacro[k]); }
    autoPadNow[0] = aPad[0]; autoPadNow[1] = aPad[1];
    livePad[0].store (aPad[0]); livePad[1].store (aPad[1]);
    std::array<std::array<float, 16>, evk::kFxBuses> fxSends {};
    std::array<float, evk::kFxBuses> fxKbd {}, fxRet {}, fxFeed {};
    std::array<float, 16> fxKeep;                    // how much of each part stays in the dry mix (insert buses take the rest)
    fxKeep.fill (1.0f);
    float kbdKeep = 1.0f;
    const bool originalOnly = params.getRawParameterValue ("originalOnly")->load() > 0.5f;
    synth.setMatrixBypass (originalOnly);
    rack.setMatrixBypass (originalOnly);
    std::array<int, evk::kFxBuses> fxTo {};
    {
        float src[kFxSources];
        for (int k = 0; k < 4; ++k) src[k] = aMacro[k] >= 0 ? aMacro[k] : macroParam[k]->load();
        src[4] = aPad[0] >= 0 ? aPad[0] * 2.0f - 1.0f : padXParam->load(); src[5] = aPad[1] >= 0 ? aPad[1] * 2.0f - 1.0f : padYParam->load();
        {
            const double beatNow = synth.clockBeat();
            const juce::SpinLock::ScopedTryLockType l (fxMoversLock);
            for (int k = 0; k < 4; ++k) src[6 + k] = l.isLocked() ? evk::FmSynth::moverValue (fxMovers, k, beatNow) : 0.0f;
        }
        src[10] = synth.clockSource (4); src[11] = synth.clockSource (5);
        // what the routes add, per bus: [slot][control 0-19, 20 = mix], the return, every send
        float add[evk::kFxBuses][evk::kFxSlots][21] {};
        float addRet[evk::kFxBuses] {}, addSends[evk::kFxBuses] {};
        for (auto& rt : fxRoutes)
        {
            const int so = rt.source.load(), tg = rt.target.load();
            if (so < 0 || so >= kFxSources || tg <= 0) continue;
            const int bus = (tg - 1) / 100, what = (tg - 1) % 100;
            if (bus < 0 || bus >= evk::kFxBuses) continue;
            const float v = src[so] * rt.amount.load();
            if (what == 90) addRet[bus] += v;
            else if (what == 91) addSends[bus] += v;
            else if (what / 25 < evk::kFxSlots && what % 25 <= 20) add[bus][what / 25][what % 25] += v;
        }
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            for (int sl = 0; sl < evk::kFxSlots; ++sl)
            {
                const int type = fxSlotType (b, sl);
                const auto& d = evk::fxParams (type);
                float vals[evk::kFxValues] {};
                for (int i = 0; i < evk::kFxValues; ++i)
                {
                    const float n = juce::jlimit (0.0f, 1.0f, (aVal[b][sl][i] >= 0 ? aVal[b][sl][i] : fxValP[b][sl][i]->getValue()) + add[b][sl][i]);
                    if (i < (int) d.size()) vals[i] = evk::fxToValue (d[(size_t) i], n);
                    liveFxVal[b][sl][i].store (aVal[b][sl][i] >= 0 || add[b][sl][i] != 0 ? n : -1.0f);
                }
                const float mix = juce::jlimit (0.0f, 1.0f, (aMix[b][sl] >= 0 ? aMix[b][sl] : fxMixP[b][sl]->getValue()) + add[b][sl][20]);
                liveFxMix[b][sl].store (aMix[b][sl] >= 0 || add[b][sl][20] != 0 ? mix : -1.0f);
                fxBuses[(size_t) b].setSlot (sl, type, vals, mix, tempoBpm);
            }
            const bool muted = fxMuteP[b]->getValue() > 0.5f;
            fxRet[(size_t) b] = muted ? 0.0f : juce::jlimit (0.0f, 1.0f, (aRet[b] >= 0 ? aRet[b] : fxRetP[b]->getValue()) + addRet[b]);
            if (stem.on && ((stem.buses >> b) & 1) == 0) fxRet[(size_t) b] = 0.0f;   // a stem without this return: only its output goes
                                                                                       // (an insert still takes its share of the dry sound)
            fxTo[(size_t) b] = fxInto (b);
            fxFeed[(size_t) b] = fxIntoAmtP[b]->getValue();
            fxKbd[(size_t) b] = juce::jlimit (0.0f, 1.0f, (aSend[b][16] >= 0 ? aSend[b][16] : fxSendRaw[b][16]->load()) + addSends[b]);
            for (int c = 0; c < 16; ++c)
                fxSends[(size_t) b][(size_t) c] = juce::jlimit (0.0f, 1.0f, (aSend[b][c] >= 0 ? aSend[b][c] : fxSendRaw[b][c]->load()) + addSends[b]);
            liveFxRet[b].store (aRet[b] >= 0 || addRet[b] != 0 ? juce::jlimit (0.0f, 1.0f, (aRet[b] >= 0 ? aRet[b] : fxRetP[b]->getValue()) + addRet[b]) : -1.0f);
            liveFxSend[b][16].store (aSend[b][16] >= 0 || addSends[b] != 0 ? fxKbd[(size_t) b] : -1.0f);
            for (int c = 0; c < 16; ++c) liveFxSend[b][c].store (aSend[b][c] >= 0 || addSends[b] != 0 ? fxSends[(size_t) b][(size_t) c] : -1.0f);
            if (originalOnly)                            // the buses set aside: nothing in, nothing back, the parts dry
            {
                fxKbd[(size_t) b] = 0; fxRet[(size_t) b] = 0; fxFeed[(size_t) b] = 0;
                for (auto& x : fxSends[(size_t) b]) x = 0;
            }
            else if (fxInsertP[b]->getValue() > 0.5f && ! muted)       // an insert bus: what's sent leaves the dry mix (muted: bypassed)
            {
                for (int c = 0; c < 16; ++c) fxKeep[(size_t) c] = std::max (0.0f, fxKeep[(size_t) c] - fxSends[(size_t) b][(size_t) c]);
                kbdKeep = std::max (0.0f, kbdKeep - fxKbd[(size_t) b]);
            }
            else if (fxInsertP[b]->getValue() > 0.5f)
            {
                fxKbd[(size_t) b] = 0;
                for (auto& x : fxSends[(size_t) b]) x = 0;
            }
        }
    }

    // ---- the mod matrix's performance sources and clock (Tempo LFOs and step lanes follow the song, else the DAW) ----
    {
        evk::FmSynth::Perform pf;
        for (int k = 0; k < 4; ++k) pf.macro[k] = autoMacroNow[k] >= 0 ? autoMacroNow[k] : macroParam[k]->load();
        pf.padX = autoPadNow[0] >= 0 ? autoPadNow[0] * 2.0f - 1.0f : padXParam->load();
        pf.padY = autoPadNow[1] >= 0 ? autoPadNow[1] * 2.0f - 1.0f : padYParam->load();
        for (int i = 0; i < evk::rig::kMaxPieces; ++i) pf.piece[i] = piecePerf[(size_t) i];
        synth.setPerform (pf);
        rack.setPerform (pf);
        double beatNow = -1;
        if (wasPlaying) beatNow = tick0 / evk::Sequence::ppq;
        else if (auto* ph = getPlayHead())
            if (auto hp = ph->getPosition(); hp && hp->getIsPlaying())
                if (auto q = hp->getPpqPosition()) beatNow = *q;
        const double clockBpm = bpm * (wasPlaying ? player.tempoScale() : 1.0);
        synth.setClock (clockBpm, beatNow);
        rack.setClock (clockBpm, beatNow);
        matrixClockBeat.store (synth.clockBeat());
    }

    // ---- live voice: render applying note and control events in time order ----
    size_t ni = 0, ci = 0;
    int pos = 0;
    auto renderVoice = [&] (int from, int len)
    {
        float* b[4] = { ch[0] + from, ch[1] + from, ch[2] + from, ch[3] + from };
        float* s[12];                                    // notes the matrix sends to the FX buses
        for (int k = 0; k < 12; ++k) s[k] = ch[12 + k] + from;
        synth.setSendOut (s);
        synth.render (b, len);
        synth.setSendOut (nullptr);
    };
    while (ni < fxOut.size() || ci < ctl.size())
    {
        const bool takeNote = ci >= ctl.size() || (ni < fxOut.size() && fxOut[ni].offset <= ctl[ci].offset);
        const int t = juce::jlimit (0, numSamples, takeNote ? fxOut[ni].offset : ctl[ci].offset);
        if (t > pos) { renderVoice (pos, t - pos); pos = t; }
        if (takeNote)
        {
            const auto& e = fxOut[ni++];
            if (e.on) synth.noteOn (e.note, e.velocity); else synth.noteOff (e.note);
        }
        else
        {
            const auto& c = ctl[ci++];
            switch (c.kind)
            {
                case 2: synth.allNotesOff(); break;
                case 3: synth.controller (c.a, c.b); break;      // includes sustain (64)
                case 4: synth.pitchBend (c.a); break;
                case 5: synth.channelPressure (c.a); break;
                default: break;
            }
        }
    }
    if (pos < numSamples) renderVoice (pos, numSamples - pos);
    if (stem.on)                                    // a stem has the parts only (nothing plays the keyboard's voice in a bounce)
        for (int k = 0; k < 4; ++k) std::fill (ch[k], ch[k] + numSamples, 0.0f);
    for (int b = 0; b < evk::kFxBuses; ++b)        // the keyboard's voice into the FX sends (before its own effects)
        if (const float g = fxKbd[(size_t) b]; g > 0)
            for (int i = 0; i < numSamples; ++i) { ch[12 + 2 * b][i] += (ch[0][i] + ch[2][i]) * g; ch[13 + 2 * b][i] += (ch[1][i] + ch[3][i]) * g; }
    if (kbdKeep < 1.0f)
        for (int k = 0; k < 4; ++k) juce::FloatVectorOperations::multiply (ch[k], kbdKeep, numSamples);

    // ---- the 16 parts (song and multi-channel MIDI) ----
    rack.setFxSends (ch + 12, fxSends, fxKeep);
    for (int c = 0; c < 16; ++c)                    // the channel compressors
    {
        const auto& q = chP[(size_t) c];
        evk::PartRack::ChannelComp cc;
        cc.on = ! originalOnly && q.on->load() > 0.5f;
        cc.s.threshold = q.thresh->load(); cc.s.ratio = q.ratio->load(); cc.s.attack = q.attack->load(); cc.s.release = q.release->load();
        cc.s.makeup = q.makeup->load(); cc.s.knee = 6; cc.s.keyFilter = juce::roundToInt (q.keyF->load());
        const int k = juce::roundToInt (q.key->load());
        cc.key = k >= 1 ? k - 1 : -1;
        rack.setChannelComp (c, cc);
    }
    for (int c = 0; c < 16; ++c) rack.stemGain[(size_t) c] = stem.on && ((stem.parts >> c) & 1) == 0 ? 0.0f : 1.0f;
    rack.stemDry = stem.on && ! stem.dry ? 0.0f : 1.0f;
    for (int c = 0; c < 16; ++c) rack.setKeyMask (c, stem.on && stem.keyPart == c ? &stem.keys : nullptr);   // drums by sound
    rack.render (partEvents, ch + 4, numSamples);
    rack.setFxSends (nullptr, fxSends, fxKeep);

    // ---- effects: the voice's own for live play, the multi's for the parts (as the SY77 does in each mode) ----
    // Out 1 and Out 2 are the SY77's two stereo outputs. Without a second output bus they're mixed, like OUTPUT 1/1+2.
    float* o1L = ch[8]; float* o1R = ch[9]; float* o2L = ch[10]; float* o2R = ch[11];
    const bool fxOn = params.getRawParameterValue ("fxOn")->load() > 0.5f;
    if (fxOn)
    {
        voiceFx.process (ch, o1L, o1R, o2L, o2R, numSamples);
        float* t[4] = { ch[0], ch[1], ch[2], ch[3] };            // reuse the voice buses for the multi's output
        multiFx.process (ch + 4, t[0], t[1], t[2], t[3], numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            o1L[i] += t[0][i]; o1R[i] += t[1][i]; o2L[i] += t[2][i]; o2R[i] += t[3][i];
        }
    }
    else
        for (int i = 0; i < numSamples; ++i)
        {
            o1L[i] = ch[0][i] + ch[4][i]; o1R[i] = ch[1][i] + ch[5][i];
            o2L[i] = ch[2][i] + ch[6][i]; o2R[i] = ch[3][i] + ch[7][i];
        }

    // ---- the FX buses, each after every bus that feeds it; their returns onto output 1 ----
    {
        std::array<bool, evk::kFxBuses> done {};
        for (int pass = 0; pass < evk::kFxBuses; ++pass)
            for (int b = 0; b < evk::kFxBuses; ++b)
            {
                if (done[(size_t) b]) continue;
                bool ready = true;                        // every bus feeding this one has run (a loop, if any, is broken here)
                for (int f = 0; f < evk::kFxBuses; ++f)
                    if (f != b && ! done[(size_t) f] && fxTo[(size_t) f] == b && pass < evk::kFxBuses - 1) ready = false;
                if (! ready) continue;
                done[(size_t) b] = true;
                float* L = ch[12 + 2 * b]; float* R = ch[13 + 2 * b];
                const float* keys16[16];
                for (int c = 0; c < 16; ++c) keys16[c] = rack.keySignal (c);
                fxBuses[(size_t) b].setKeys (keys16);              // (a compressor keyed on a part listens to it)
                fxBuses[(size_t) b].process (L, R, numSamples);
                fxBuses[(size_t) b].setKeys (nullptr);
                const int to = fxTo[(size_t) b];
                if (to >= 0 && to != b && ! done[(size_t) to] && fxFeed[(size_t) b] > 0)
                    for (int i = 0; i < numSamples; ++i) { ch[12 + 2 * to][i] += L[i] * fxFeed[(size_t) b]; ch[13 + 2 * to][i] += R[i] * fxFeed[(size_t) b]; }
                const float g = fxRet[(size_t) b];
                float pk = 0;
                for (int i = 0; i < numSamples; ++i)
                {
                    const float l = L[i] * g, r = R[i] * g;
                    o1L[i] += l; o1R[i] += r;
                    pk = std::max (pk, std::max (std::abs (l), std::abs (r)));
                }
                fxLevel[(size_t) b].store (std::max (pk, fxLevel[(size_t) b].load() * 0.9f));
            }
    }

    runClick (clickStart, tps, numSamples, clickRunning, o1L, o1R);

    // DC blocker (the SY77's outputs are AC-coupled; some operator waves carry a DC offset): one-pole high-pass ~5 Hz
    {
        const float k = 1.0f - (float) (juce::MathConstants<double>::twoPi * 5.0 / sampleRate);
        float* chans[4] = { o1L, o1R, o2L, o2R };
        for (int c = 0; c < 4; ++c)
        {
            float x1 = dcX[c], y1 = dcY[c];
            for (int i = 0; i < numSamples; ++i)
            {
                const float x = chans[c][i];
                y1 = x - x1 + k * y1;
                x1 = x;
                chans[c][i] = y1;
            }
            dcX[c] = x1; dcY[c] = y1;
        }
    }

    const float g = masterGain.load();
    auto limit = [g] (float x) { return std::tanh (x * 0.9f) * g; };    // gentle limiter
    auto* out2 = getBusCount (false) > 1 && getBus (false, 1)->isEnabled() ? getBus (false, 1) : nullptr;
    const int mainCh = getBus (false, 0) != nullptr ? getBus (false, 0)->getNumberOfChannels() : buffer.getNumChannels();
    const bool split = out2 != nullptr && out2->getNumberOfChannels() == 2;
    float* L = buffer.getWritePointer (0);
    float* R = mainCh > 1 ? buffer.getWritePointer (1) : nullptr;
    const bool tap = fileRecording.load() || bouncing;
    if (tap && (int) tapL.size() < numSamples) { tapL.resize ((size_t) numSamples); tapR.resize ((size_t) numSamples); }   // (a host's bigger block)
    // ---- the master: compressor, the volume, then the limiter (or, with it off, the gentle soft limit as always) ----
    if ((int) mstL.size() < numSamples) { mstL.resize ((size_t) numSamples); mstR.resize ((size_t) numSamples); }
    for (int i = 0; i < numSamples; ++i)
    {
        mstL[(size_t) i] = split ? o1L[i] : o1L[i] + o2L[i];
        mstR[(size_t) i] = split ? o1R[i] : o1R[i] + o2R[i];
    }
    const bool preMaster = stem.on && ! stem.master;             // a stem: before the master's EQ, compressor, saturation, width and limiter
    const bool compOn = mstP.compOn->load() > 0.5f && ! preMaster, limOn = mstP.limOn->load() > 0.5f && ! preMaster;
    if (mst2.eqOn->load() > 0.5f && ! preMaster)                     // the EQ first
    {
        static const float cuts[6] = { 0, 20, 30, 40, 60, 80 };
        evk::EqSettings es;
        es.lowCut = cuts[juce::jlimit (0, 5, juce::roundToInt (mst2.cut->load()))];
        es.lowFreq = mst2.lowF->load(); es.lowGain = mst2.lowG->load();
        es.bell1Freq = mst2.b1F->load(); es.bell1Gain = mst2.b1G->load(); es.bell1Q = mst2.b1Q->load();
        es.bell2Freq = mst2.b2F->load(); es.bell2Gain = mst2.b2G->load(); es.bell2Q = mst2.b2Q->load();
        es.highFreq = mst2.hiF->load(); es.highGain = mst2.hiG->load();
        masterEq.set (es);
        masterEq.process (mstL.data(), mstR.data(), numSamples);
    }
    else masterEq.reset();
    if (compOn)
    {
        evk::CompSettings cs;
        cs.threshold = mstP.thresh->load(); cs.ratio = mstP.ratio->load(); cs.attack = mstP.attack->load(); cs.release = mstP.release->load();
        cs.knee = mstP.knee->load(); cs.makeup = mstP.makeup->load(); cs.mix = mstP.mix->load() / 100.0f;
        masterComp.set (cs);
        masterComp.process (mstL.data(), mstR.data(), numSamples);
        masterCompGr.store (masterComp.reduction());
    }
    else { masterComp.reset(); masterCompGr.store (0.0f); }
    if (mst2.satOn->load() > 0.5f && ! preMaster)                    // saturation, then the width
    {
        evk::SatSettings ss;
        ss.type = juce::roundToInt (mst2.satType->load()); ss.drive = mst2.satDrive->load() / 100.0f; ss.mix = mst2.satMix->load() / 100.0f;
        masterSat.set (ss);
        masterSat.process (mstL.data(), mstR.data(), numSamples);
    }
    if (! preMaster)
    {
        static const float bm[5] = { 0, 80, 120, 160, 200 };
        evk::StereoSettings st;
        st.width = mst2.width->load() / 100.0f; st.bassMono = bm[juce::jlimit (0, 4, juce::roundToInt (mst2.bassMono->load()))];
        masterStereo.set (st);
        masterStereo.process (mstL.data(), mstR.data(), numSamples);
    }
    if (limOn)
    {
        for (int i = 0; i < numSamples; ++i) { mstL[(size_t) i] *= g; mstR[(size_t) i] *= g; }
        evk::LimiterSettings ls;
        ls.drive = mstP.drive->load(); ls.ceiling = mstP.ceiling->load(); ls.release = mstP.limRelease->load(); ls.truePeak = mst2.tp->load() > 0.5f;
        masterLim.set (ls);
        masterLim.process (mstL.data(), mstR.data(), numSamples);
        masterLimGr.store (masterLim.reduction());
    }
    else
    {
        if (masterLimGr.load() != 0.0f) { masterLim.reset(); masterLimGr.store (0.0f); }
        for (int i = 0; i < numSamples; ++i) { mstL[(size_t) i] = limit (mstL[(size_t) i]); mstR[(size_t) i] = limit (mstR[(size_t) i]); }
    }
    // the loudness measure starts again when the song plays from the top
    if (player.isPlaying() && ! loudnessWasPlaying && player.position() < evk::Sequence::ppq) masterMeter.resetLoudness = true;
    loudnessWasPlaying = player.isPlaying();
    masterMeter.process (mstL.data(), mstR.data(), numSamples);
    for (int i = 0; i < numSamples; ++i)
        if (tap)                                                     // the whole mix: what's recorded and bounced (before the listening switches)
        {
            if (! split) { tapL[(size_t) i] = mstL[(size_t) i]; tapR[(size_t) i] = mstR[(size_t) i]; }
            else { tapL[(size_t) i] = limit (o1L[i] + o2L[i]); tapR[(size_t) i] = limit (o1R[i] + o2R[i]); }
        }
    // listening: the reference instead (A/B, loudness matched), and mono
    if (hearReference.load() && ! bouncing)
        if (const auto ref = std::atomic_load (&reference); ref != nullptr && ref->audio.getNumSamples() > 0)
        {
            const double step = ref->rate / sampleRate;
            const int len = ref->audio.getNumSamples();
            if (wasPlaying) refPos = std::fmod (tick0 / evk::Sequence::ppq * 60.0 / juce::jmax (1.0, bpm) * ref->rate, (double) len);
            float gainDb = 0;
            if (matchReference.load())
            {
                const float mine = masterMeter.integrated.load() > -69.0f ? masterMeter.integrated.load() : masterMeter.shortTerm.load();
                if (mine > -69.0f) gainDb = juce::jlimit (-30.0f, 12.0f, mine - ref->loudness);
            }
            const float want = std::pow (10.0f, gainDb / 20.0f);
            const float* a = ref->audio.getReadPointer (0);
            const float* b = ref->audio.getReadPointer (ref->audio.getNumChannels() > 1 ? 1 : 0);
            for (int i = 0; i < numSamples; ++i)
            {
                refGain += (want - refGain) * 0.0005f;
                const int k = (int) refPos; const float f = (float) (refPos - k);
                const int k2 = k + 1 < len ? k + 1 : 0;
                mstL[(size_t) i] = (a[k] + (a[k2] - a[k]) * f) * refGain;
                mstR[(size_t) i] = (b[k] + (b[k2] - b[k]) * f) * refGain;
                refPos += step; if (refPos >= len) refPos -= len;
            }
        }
    if (monoListen.load())
        for (int i = 0; i < numSamples; ++i) { const float m = 0.5f * (mstL[(size_t) i] + mstR[(size_t) i]); mstL[(size_t) i] = mstR[(size_t) i] = m; }
    for (int i = 0; i < numSamples; ++i)
    {
        if (R) { L[i] = mstL[(size_t) i]; R[i] = mstR[(size_t) i]; }
        else L[i] = 0.5f * (mstL[(size_t) i] + mstR[(size_t) i]);
        mono[(size_t) i] = 0.5f * (L[i] + (R ? R[i] : L[i]));
    }
    if (fileRecording.load())
    {
        const juce::SpinLock::ScopedTryLockType wl (writerLock);
        if (wl.isLocked() && fileWriter != nullptr)
        {
            const float* chans[2] = { tapL.data(), tapR.data() };
            if (fileWriter->write (chans, numSamples)) fileRecorded += numSamples;
        }
    }
    if (split)
    {
        const int first = out2->getChannelIndexInProcessBlockBuffer (0);
        float* L2 = buffer.getWritePointer (first);
        float* R2 = buffer.getWritePointer (first + 1);
        for (int i = 0; i < numSamples; ++i) { L2[i] = limit (o2L[i]); R2[i] = limit (o2R[i]); }
    }

    // ---- meters for the editor ----
    auto m = synth.meterLevels();
    bool liveActive = false;
    for (float v : m) liveActive = liveActive || v > 0;
    if (! liveActive) m = rack.meterLevelsForVoice (voiceIndex);
    for (size_t i = 0; i < 6; ++i) opMeters[i].store (m[i]);
    for (int c = 0; c < 16; ++c) trackActivity[(size_t) c].store (rack.activity (c));
    int w = scopeWrite.load();
    for (int i = 0; i < numSamples; ++i) { scope[(size_t) w] = mono[(size_t) i]; w = (w + 1) % scopeSize; }
    scopeWrite.store (w);
}

juce::AudioProcessorEditor* EvenkeelProcessor::createEditor()
{
    return new EvenkeelEditor (*this);
}

juce::ValueTree EvenkeelProcessor::makeState()
{
    applyPendingEdits();
    juce::ValueTree state ("Evenkeel");
    state.setProperty ("version", JucePlugin_VersionString, nullptr);
    state.setProperty ("disk", diskFile.getFullPathName(), nullptr);
    state.setProperty ("voice", voiceIndex, nullptr);
    state.setProperty ("multi", multiIndex, nullptr);
    state.setProperty ("gain", masterGain.load(), nullptr);
    state.setProperty ("songKey", songKey, nullptr);
    state.setProperty ("songLoop", songLoop.load(), nullptr);
    state.setProperty ("padSpring", padSpring.load(), nullptr);
    for (int k = 0; k < 4; ++k)
        if (macroNames[(size_t) k].isNotEmpty()) state.setProperty ("macroName" + juce::String (k + 1), macroNames[(size_t) k], nullptr);
    state.setProperty ("macroNamesOwn", true, nullptr);       // every name here was typed in by hand
    {
        auto* self = const_cast<EvenkeelProcessor*> (this);  // the controls' positions as they are now
        self->syncRigValues();
        if (! rigEdit.pieces.empty()) state.setProperty ("performRig", juce::String (evk::rig::toText (rigEdit)), nullptr);
    }
    juce::String overrides, mutes, solos;
    for (int c = 0; c < 16; ++c)
    {
        overrides << partOverride[(size_t) c] << (c < 15 ? "," : "");
        mutes << (trackMute[(size_t) c].load() ? "1" : "0");
        solos << (trackSolo[(size_t) c].load() ? "1" : "0");
    }
    state.setProperty ("partVoices", overrides, nullptr);
    state.setProperty ("mutes", mutes, nullptr);
    state.setProperty ("solos", solos, nullptr);
    state.setProperty ("uiScale", uiScale, nullptr);
    state.setProperty ("highContrast", highContrast, nullptr);
    state.setProperty ("accentColour", accentColour, nullptr);
    state.setProperty ("skin", skinId, nullptr);
    state.setProperty ("reduceMotion", reduceMotion, nullptr);
    state.setProperty ("computerKeysPlay", computerKeysPlay, nullptr);
    state.setProperty ("slidersNotKnobs", slidersNotKnobs, nullptr);
    state.setProperty ("showFlowDiagram", showFlowDiagram, nullptr);
    state.setProperty ("showKeyboard", showKeyboard, nullptr);
    state.setProperty ("editElement", editElement, nullptr);
    juce::String learn;
    for (int c = 0; c < 128; ++c)
    {
        const int pi = ccMap[(size_t) c].load();
        if (pi >= kPerformLearn) learn << c << ":" << performParamId (pi - kPerformLearn) << ",";
        else if (pi >= 0 && pi < (int) evk::allParams().size()) learn << c << ":" << evk::allParams()[(size_t) pi].id.c_str() << ",";
    }
    state.setProperty ("midiLearn", learn, nullptr);
    juce::String routes;
    for (int k = 0; k < kFxRoutes; ++k)
        routes << fxRoutes[(size_t) k].source.load() << ":" << fxRoutes[(size_t) k].target.load() << ":" << fxRoutes[(size_t) k].amount.load() << (k < kFxRoutes - 1 ? "," : "");
    state.setProperty ("fxRoutes", routes, nullptr);
    state.setProperty ("fxMovers", juce::String (evk::matrixToText (getFxMovers())), nullptr);
    // unsaved voice edits travel with the project, so nothing is lost if the disk file isn't saved
    if (disk != nullptr)
    {
        juce::ValueTree edits ("Edits");
        for (int k = 0; k < (int) disk->voices.size(); ++k)
            if (disk->voiceEdited (k))
            {
                juce::MemoryBlock mb (disk->raw.data() + disk->recordOffset (k), disk->recordSize (k));
                edits.appendChild (juce::ValueTree ("Voice").setProperty ("slot", k, nullptr).setProperty ("bytes", mb.toBase64Encoding(), nullptr)
                                   .setProperty ("wide", disk->isWide (k), nullptr), nullptr);
            }
        for (int k = 0; k < 64 && k < (int) disk->voices.size(); ++k)   // mod matrices that differ from the disk's
            if (! (disk->matrices[(size_t) k] == disk->originalMatrices[(size_t) k]))
                edits.appendChild (juce::ValueTree ("Matrix").setProperty ("slot", k, nullptr)
                                   .setProperty ("routes", juce::String (evk::matrixToText (disk->matrices[(size_t) k])), nullptr), nullptr);
        for (int m = 0; m < 16; ++m)                             // edited multis (170 bytes each from 0x1000)
        {
            const size_t at = 0x1000 + 170 * (size_t) m;
            if (at + 170 > disk->raw.size() || std::equal (disk->raw.begin() + (long) at, disk->raw.begin() + (long) at + 170, disk->original.begin() + (long) at)) continue;
            juce::MemoryBlock mb (disk->raw.data() + at, 170);
            edits.appendChild (juce::ValueTree ("Multi").setProperty ("slot", m, nullptr).setProperty ("bytes", mb.toBase64Encoding(), nullptr), nullptr);
        }
        state.appendChild (edits, nullptr);
        if (seqChanged)
        {
            const auto b = evk::serialize (seq);
            state.setProperty ("sequence", juce::MemoryBlock (b.data(), b.size()).toBase64Encoding(), nullptr);
            state.setProperty ("songBlocks", 1, nullptr);             // saved by a version where songs are blocks
            state.setProperty ("sequenceUnsaved", seqDirty, nullptr);
        }
        state.setProperty ("patternMode", patternMode, nullptr);
    }
    state.appendChild (params.copyState(), nullptr);
    return state;
}

void EvenkeelProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = makeState().createXml())
        copyXmlToBinary (*xml, destData);
}


// Sessions from 0.26.5-0.26.9 had a Space and an Echo with their own parameters; they become FX 1 and FX 2.
void EvenkeelProcessor::migrateSpaceEcho (const juce::ValueTree& paramState)
{
    std::map<juce::String, float> old;
    for (int i = 0; i < paramState.getNumChildren(); ++i)
    {
        const auto c = paramState.getChild (i);
        const auto id = c.getProperty ("id").toString();
        if (id.startsWith ("space") || id.startsWith ("echo")) old[id] = (float) c.getProperty ("value");
    }
    if (old.empty()) return;
    auto setRaw = [this] (const juce::String& id, float value)
    {
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (params.getParameter (id))) p->setValueNotifyingHost (p->convertTo0to1 (value));
    };
    auto slot = [&] (int bus, int type, const std::vector<const char*>& ids)
    {
        setFxSlotType (bus, 0, type);
        const auto& d = evk::fxParams (type);
        for (size_t i = 0; i < ids.size() && i < d.size(); ++i)
            if (auto it = old.find (ids[i]); it != old.end())
                fxValP[bus][0][i]->setValueNotifyingHost (evk::fxToNorm (d[i], it->second));
        fxMixP[bus][0]->setValueNotifyingHost (1.0f);
    };
    slot (0, evk::FxSpace, { "spaceDecay", "spaceSize", "spaceHighCut", "spaceMode", "spacePredelay", "spaceDensity", "spaceModDepth",
                             "spaceModRate", "spaceLowCut", "spaceEchoTime", "spaceEchoFeedback", "spaceWidth", "spaceFreeze" });
    slot (1, evk::FxEcho, { "echoFeedback", "echoDiv", "echoHighCut", "echoMode", "echoSync", "echoTime", "echoSpread", "echoLowCut",
                            "echoDrive", "echoMod", "echoModRate", "echoDuck", "echoPitch", "echoPattern", "echoDiffusion", "echoWidth", "echoFreeze" });
    if (old.count ("spaceMix")) setRaw (fxId (0, "ret"), old["spaceMix"]);
    if (old.count ("echoMix")) setRaw (fxId (1, "ret"), old["echoMix"]);
    if (old.count ("echoToSpace") && old["echoToSpace"] > 0) { setRaw (fxId (1, "into"), 1.0f); setRaw (fxId (1, "intoAmt"), old["echoToSpace"]); }
    for (int c = -1; c < 16; ++c)
    {
        const juce::String n = c < 0 ? juce::String ("SendLive") : "Send" + juce::String (c + 1);
        if (auto it = old.find ("space" + n); it != old.end()) setRaw (fxSendId (0, c), it->second);
        if (auto it = old.find ("echo" + n); it != old.end()) setRaw (fxSendId (1, c), it->second);
    }
}

void EvenkeelProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    ++fxBatch;                                           // loading isn't an undoable FX edit
    struct Done { int& n; ~Done() { --n; } } done { fxBatch };
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr) return;
    const auto state = juce::ValueTree::fromXml (*xml);
    // The standalone app hands back its last state at launch. Evenkeel starts empty instead: display preferences
    // come back, and a session with unsaved edits is offered for recovery (DAW projects restore everything).
    const bool atLaunch = wrapperType == wrapperType_Standalone && ! startupStateSeen
                          && juce::Time::getMillisecondCounter() - createdAt < 5000;
    startupStateSeen = true;
    if (atLaunch)
    {
        uiScale = (float) state.getProperty ("uiScale", 1.0f);
        highContrast = (bool) state.getProperty ("highContrast", false);
        accentColour = (int) state.getProperty ("accentColour", 0);
    skinId = state.getProperty ("skin", "builtin:0").toString();
        skinId = state.getProperty ("skin", "builtin:0").toString();
        reduceMotion = (bool) state.getProperty ("reduceMotion", false);
        computerKeysPlay = (bool) state.getProperty ("computerKeysPlay", true);
        slidersNotKnobs = (bool) state.getProperty ("slidersNotKnobs", false);
        showFlowDiagram = (bool) state.getProperty ("showFlowDiagram", true);
        showKeyboard = (bool) state.getProperty ("showKeyboard", true);
        masterGain.store ((float) state.getProperty ("gain", 0.7f));
        const juce::File f (state.getProperty ("disk").toString());
        const int edited = state.getChildWithName ("Edits").getNumChildren();
        if (edited > 0 && f.existsAsFile())
        {
            recoveryState = state;
            recoveryText = juce::String (edited) + (edited == 1 ? " voice" : " voices") + " on " + f.getFileName()
                         + " had unsaved edits when Evenkeel last closed.";
        }
        sendChangeMessage();
        return;
    }
    applyState (state, {});
}

void EvenkeelProcessor::recoverLastSession()
{
    const auto st = recoveryState;
    recoveryState = {};
    recoveryText = {};
    if (st.isValid()) applyState (st, {});
}

bool EvenkeelProcessor::saveSession (const juce::File& file, juce::String& error)
{
    auto state = makeState();
    if (isInternalBankLoaded() && disk != nullptr)
    {
        // the bank can change later: the session keeps a copy of the voices it was made with, next to it
        const auto voices = file.getSiblingFile (file.getFileNameWithoutExtension() + " voices" + diskFile.getFileExtension());
        if (! voices.replaceWithData (disk->original.data(), disk->original.size()))
        { error = "Couldn't write " + voices.getFullPathName(); return false; }
        state.setProperty ("disk", voices.getFullPathName(), nullptr);
        state.setProperty ("diskName", voices.getFileName(), nullptr);
    }
    else if (diskFile.existsAsFile()) state.setProperty ("diskName", diskFile.getFileName(), nullptr);   // found again if moved together
    auto xml = state.createXml();
    if (xml == nullptr || ! xml->writeTo (file)) { error = "Couldn't write " + file.getFullPathName(); return false; }
    sessionFile = file;
    seqDirty = false;                        // the session holds the sequence now
    noteRecent (file);
    return true;
}

bool EvenkeelProcessor::openSession (const juce::File& file, juce::String& error)
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("Evenkeel")) { error = file.getFileName() + " isn't an Evenkeel session."; return false; }
    const auto state = juce::ValueTree::fromXml (*xml);
    applyState (state, file.getParentDirectory());
    if (disk == nullptr) { error = "The session's disk file wasn't found: " + state.getProperty ("disk").toString(); }
    sessionFile = file;
    noteRecent (file);
    return error.isEmpty();
}

void EvenkeelProcessor::closeDisk()
{
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        synth.setVoice (nullptr);
        player.setSong (nullptr);
        rack.clear();
        retired = disk;
        disk = nullptr;
        voiceIndex = -1;
        refreshEffects();
    }
    recActive.store (false);
    recRoute.store (-1);
    stepRecording = false;
    seq = evk::Sequence();
    songKey = -1;
    seqDirty = false;
    seqChanged = false;
    patternMode = -1;
    ++seqSerial;
    setPanLabels();
    for (auto& t : fxTypes) t.store (-1);
    retired.reset();
    diskFile = sessionFile = juce::File();
    songPlaying.store (false);
    clearHistory();
    ++editSerial;
    sendChangeMessage();
}

EvenkeelProcessor::~EvenkeelProcessor()
{
    aiServer.reset();                                    // (no more requests while it goes)
    stopFileRecording();
    writerThread.stopThread (2000);
    applyPendingEdits();
    for (int b = 1; b < NumBanks; ++b) if (bankDirty[(size_t) b]) saveBankEdits (b);     // your edits of the banks
    for (auto* rp : fxAllParams) rp->removeListener (&fxWatcher);
    keyboardState.removeListener (this);
    romStop.store (true);
    if (romThread != nullptr && romThread->joinable()) romThread->join();
}

// ---------------------------------------------------------------- the song's key (new lines are written in it)
int EvenkeelProcessor::keyForLines (juce::String& how) const
{
    if (songKey >= 0) { how = "the song's key"; return songKey; }
    // worked out from the notes: how long each pitch class sounds, drum sets left out
    std::array<double, 12> w {};
    const auto laid = seq.withBlocks();
    auto drums = [this] (int part)
    {
        const int v = partOverride[(size_t) (part & 15)];
        if (v >= 0 && v < 64 && disk != nullptr && v < (int) disk->voices.size()) return disk->voices[(size_t) v].isDrumSet;
        if (v < 0 && disk != nullptr && multiIndex >= 0 && multiIndex < (int) disk->multis.size())
        {
            const auto& mp = disk->multis[(size_t) multiIndex].parts[part & 15];
            if (mp.memory == evk::MultiPart::Internal && mp.voiceNumber >= 1 && mp.voiceNumber <= (int) disk->voices.size()) return disk->voices[(size_t) mp.voiceNumber - 1].isDrumSet;
        }
        return false;
    };
    for (int t = 0; t < evk::Sequence::kTracks; ++t)
    {
        if (drums (laid.channel[(size_t) t])) continue;
        for (const auto& e : laid.tracks[(size_t) t]) if (e.kind == evk::TrackEvent::Note) w[(size_t) (e.a % 12)] += std::max<uint32_t> (e.gate, 24);
    }
    const int k = evk::genEstimateKey (w);
    if (k < 0) { how = {}; return 0; }
    how = "worked out from the song's notes";
    return k;
}

// ---------------------------------------------------------------- the AI assistant
bool EvenkeelProcessor::aiAllowed() const { return appPrefs != nullptr && appPrefs->getBoolValue ("allowAi", false); }
int EvenkeelProcessor::aiPort() const { return aiServer != nullptr ? aiServer->port() : 0; }

bool EvenkeelProcessor::setAiAllowed (bool on, juce::String& why)
{
    if (appPrefs != nullptr) { appPrefs->setValue ("allowAi", on); appPrefs->saveIfNeeded(); }
    if (! on) { aiServer.reset(); return true; }
    if (aiServer == nullptr) aiServer = std::make_unique<AiServer> (*this);
    if (aiServer->start (why)) return true;
    aiServer.reset();
    return false;
}

void EvenkeelProcessor::startAiIfAllowed()
{
    juce::String why;
    if (aiAllowed() && aiServer == nullptr) setAiAllowed (true, why);
}

juce::File EvenkeelProcessor::romFolder()
{
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Evenkeel/Wave ROM");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Evenkeel/Wave ROM");
   #endif
}

bool EvenkeelProcessor::isRomInstalled() const { return evk::rom::isInstalled (romFolder().getFullPathName().toStdString()); }

// One build at a time in this process (several plugin instances share the folder).
static std::atomic<bool> romBuilding { false };

void EvenkeelProcessor::buildRom()
{
    if (romThread != nullptr || romBuilding.exchange (true)) return;
    romProgress.store (0);
    romStop.store (false);
    romFinished.store (false);
    const juce::File target = romFolder();
    for (auto& old : target.getParentDirectory().findChildFiles (juce::File::findDirectories, false, "Wave ROM (building *"))
        old.deleteRecursively();                                     // left over from a build that was interrupted
    romThread = std::make_unique<std::thread> ([this, target]
    {
        // build next to the final folder, then swap it in, so a half-built ROM is never used
        const juce::File temp = target.getSiblingFile ("Wave ROM (building " + juce::String (juce::Time::currentTimeMillis()) + ")");
        std::string report;
        evk::rom::writeRom (temp.getFullPathName().toStdString(), report, [this] (int n) { romProgress.store (n); return ! romStop.load(); });
        if (! romStop.load() && evk::rom::isInstalled (temp.getFullPathName().toStdString()))
        {
            target.deleteRecursively();
            temp.moveFileTo (target);
        }
        else temp.deleteRecursively();
        romBuilding.store (false);
        romFinished.store (true);
    });
}

void EvenkeelProcessor::setUseRom (bool on)
{
    useRom = on;
    if (appPrefs != nullptr) { appPrefs->setValue ("waveSource", on ? "rom" : "standins"); appPrefs->saveIfNeeded(); }
    juce::String report;
    rebuildWaveBank (report);
    if (on && ! isRomInstalled()) buildRom();
}

bool EvenkeelProcessor::rebuildWaveBank (juce::String& report)
{
    // Banks are shared by every Evenkeel in the process that uses the same sources (they're large).
    static std::mutex cacheLock;
    static std::map<std::string, std::weak_ptr<const evk::WaveBank>> cache;
    static std::map<std::string, std::pair<int, int>> counts;
    report = {};
    const bool rom = useRom && isRomInstalled();
    const std::string key = (rom ? "rom:" + std::string (evk::rom::kVersion) : std::string ("standins")) + "|" + waveFolder.getFullPathName().toStdString();
    std::shared_ptr<const evk::WaveBank> next;
    bool ok = true;
    {
        const std::lock_guard<std::mutex> l (cacheLock);
        if (auto it = cache.find (key); it != cache.end()) next = it->second.lock();
        if (next != nullptr) { romWaves = counts[key].first; folderWaves = counts[key].second; }
        else
        {
            romWaves = folderWaves = 0;
            if (! rom && waveFolder == juce::File()) next = evk::WaveBank::standard();
            else
            {
                auto bank = std::make_shared<evk::WaveBank> (*evk::WaveBank::standard());
                std::string r;
                if (rom) romWaves = bank->loadFolder (romFolder().getFullPathName().toStdString(), r);
                if (waveFolder != juce::File())
                {
                    std::string mine;
                    folderWaves = bank->loadFolder (waveFolder.getFullPathName().toStdString(), mine);
                    report = juce::String (mine);
                    if (folderWaves == 0)
                    {
                        report = "No usable WAV files in " + waveFolder.getFileName() + ". Name them by wave number, e.g. \"026 Strings C3.wav\".\n" + report;
                        ok = false;
                    }
                }
                next = bank;
            }
            cache[key] = next;
            counts[key] = { romWaves, folderWaves };
        }
    }
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);   // notes point into the old waves: stop them first
        synth.allNotesOff();
        rack.allNotesOff();
        synth.setWaveBank (next.get());
        rack.setWaveBank (next.get());
        std::swap (waveBank, next);
    }
    next.reset();                                                  // the old bank goes outside the lock
    ++editSerial;
    sendChangeMessage();
    return ok;
}

bool EvenkeelProcessor::setWaveFolder (const juce::File& folder, juce::String& report)
{
    const juce::File before = waveFolder;
    waveFolder = folder;
    if (! rebuildWaveBank (report)) { waveFolder = before; juce::String ignore; rebuildWaveBank (ignore); return false; }
    if (appPrefs != nullptr) { appPrefs->setValue ("waveFolder", folder.getFullPathName()); appPrefs->saveIfNeeded(); }
    return true;
}

juce::String EvenkeelProcessor::waveStatus() const
{
    juce::String s;
    if (romProgress.load() >= 0) s = "Building Evenkeel's wave ROM (" + juce::String (romProgress.load()) + " of " + juce::String (evk::rom::kWaves) + "); quick stand-ins until then";
    else if (romWaves > 0) s = "Evenkeel wave ROM " + juce::String (evk::rom::kVersion);
    else s = "Quick stand-in waves";
    if (folderWaves > 0) s << ", with " << folderWaves << " waves from your folder " << waveFolder.getFileName();
    return s;
}

void EvenkeelProcessor::startReceivingVoices()
{
    sysexFifo.reset();
    sysexOverflow.store (false);
    received.clear();
    sysexListening.store (true);
}

void EvenkeelProcessor::stopReceivingVoices() { sysexListening.store (false); }

const std::vector<uint8_t>& EvenkeelProcessor::receivedSysEx()
{
    const int n = sysexFifo.getNumReady();
    if (n > 0)
    {
        int s1, n1, s2, n2;
        sysexFifo.prepareToRead (n, s1, n1, s2, n2);
        received.insert (received.end(), sysexBuf.data() + s1, sysexBuf.data() + s1 + n1);
        if (n2 > 0) received.insert (received.end(), sysexBuf.data() + s2, sysexBuf.data() + s2 + n2);
        sysexFifo.finishedRead (n1 + n2);
    }
    return received;
}

bool EvenkeelProcessor::importVoicesToBank (const std::vector<uint8_t>& sysex, juce::String& report)
{
    // the voices go into the internal bank's memory, as a bulk dump goes into the SY77's: the slots it names change,
    // everything else stays. Without a bank yet, the open disk's memory is the starting point.
    auto bankFile = internalBankFile();
    evk::DiskImage base;
    std::string err;
    if (bankFile != juce::File())
    {
        if (! evk::DiskImage::load (bankFile.getFullPathName().toStdString(), base, err)) { report = err; return false; }
    }
    else if (auto made = makeBaseBank (base, err); ! made) { report = err; return false; }
    std::vector<std::string> problems;
    const auto voices = evk::parseVoiceDumps (sysex, &base, problems);
    std::vector<std::string> multiNames;
    report.clear();
    const int nMultis = evk::storeMultiDumps (base, sysex, &multiNames);
    if (voices.empty() && nMultis == 0)
    {
        report = problems.empty() ? juce::String ("No voice or multi dumps were found.") : juce::String ("No voices could be read: ") + problems[0];
        return false;
    }
    const int n = evk::storeVoices (base, voices);
    const auto folder = romFolder().getParentDirectory();
    folder.createDirectory();
    const auto to = bankFile != juce::File() ? bankFile : folder.getChildFile (juce::String ("Internal bank") + (base.synthAll ? ".J01" : ".T01"));
    if (! to.replaceWithData (base.raw.data(), base.raw.size())) { report = "Couldn't write the internal bank in " + folder.getFullPathName() + "."; return false; }
    lastImportChangedMultis = nMultis > 0;
    if (voices.empty())
    {
        report = juce::String (nMultis) + (nMultis == 1 ? " multi" : " multis") + " stored in the internal bank"
               + (nMultis > 0 ? " (first: " + juce::String (multiNames[0]).trim() + ")." : juce::String ("."));
        return true;
    }
    int lo = 64, hi = -1;
    for (auto& v : voices) { lo = juce::jmin (lo, v.slot); hi = juce::jmax (hi, v.slot); }
    if (nMultis > 0) report << juce::String (nMultis) << " multis and ";
    report << juce::String (n) + (n == 1 ? " voice" : " voices") + " stored in the internal bank"
           + (n == 1 ? " (I" + juce::String (lo + 1).paddedLeft ('0', 2) + ": " + juce::String (voices[0].name) + ")."
                     : " (I" + juce::String (lo + 1).paddedLeft ('0', 2) + " to I" + juce::String (hi + 1).paddedLeft ('0', 2) + ").");
    if (! problems.empty()) report << " " << (int) problems.size() << " not read: " << juce::String (problems[0]) << ".";
    return true;
}

bool EvenkeelProcessor::reloadBankVoices()
{
    if (! isInternalBankLoaded() || disk == nullptr || disk->anyEdited()) return false;
    evk::DiskImage fresh;
    std::string err;
    if (! evk::DiskImage::load (internalBankFile().getFullPathName().toStdString(), fresh, err) || fresh.raw.size() != disk->raw.size()) return false;
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (int k = 0; k < 64; ++k)
        {
            const size_t o = evk::DiskImage::voiceOffset (k), n = evk::DiskImage::voiceSize (k);
            std::copy (fresh.raw.begin() + (long) o, fresh.raw.begin() + (long) (o + n), disk->raw.begin() + (long) o);
            std::copy (fresh.raw.begin() + (long) o, fresh.raw.begin() + (long) (o + n), disk->original.begin() + (long) o);
            disk->reparseVoice (k);
        }
        if (lastImportChangedMultis && fresh.raw.size() >= 0x1000 + 170 * 16)
        {
            std::copy (fresh.raw.begin() + 0x1000, fresh.raw.begin() + 0x1000 + 170 * 16, disk->raw.begin() + 0x1000);
            std::copy (fresh.raw.begin() + 0x1000, fresh.raw.begin() + 0x1000 + 170 * 16, disk->original.begin() + 0x1000);
            disk->reparseMultis();
        }
        synth.voiceDataChanged();
        rack.voiceDataChanged();
        refreshEffects();
    }
    syncParamsFromVoice();
    ++editSerial;
    sendChangeMessage();
    return true;
}

bool EvenkeelProcessor::makeBaseBank (evk::DiskImage& out, std::string& err)
{
    if (disk == nullptr) { err = "Choose an internal bank first (File > Internal bank), or open a disk: received voices are stored into a bank's memory."; return false; }
    out = *disk;
    out.raw = out.original;                                 // the disk as saved (your unsaved edits stay with the disk)
    return evk::DiskImage::parse (out.raw, out, err);
}

juce::File EvenkeelProcessor::presetBankFile (int presetBank)
{
    return romFolder().getParentDirectory().getChildFile ("Preset P" + juce::String (presetBank) + ".syx");
}

// voices from a dump, laid into a copy of Evenkeel's bank (so every slot has a voice), and which factory bank they are
int EvenkeelProcessor::loadPresetDump (const juce::File& f, int wantBank, juce::String& message)
{
    juce::MemoryBlock mb;
    if (standIn == nullptr || ! f.loadFileAsData (mb)) { message = "Can't read " + f.getFileName() + "."; return 0; }
    const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
    auto img = pristineCopy (*standIn);
    std::vector<std::string> problems;
    const auto got = evk::parseVoiceDumps (data, img.get(), problems, -1);
    const int stored = evk::storeVoices (*img, got);
    settle (*img);                                           // the dump is the bank's own: your edits go on top
    const int pb = stored >= 56 ? evk::PartRack::whichPresetBank (*img) : 0;
    if (pb == 0 || (wantBank != 0 && pb != wantBank))
    {
        message = f.getFileName() + " has " + juce::String (stored) + " voices, but they aren't the factory preset voices "
                  "in their order (P1 starts GrandPiano, Arianne, Dyno E.Pno; P2 starts SaxSection). Dump the synth's "
                  "internal memory while it holds a preset bank (copy the bank into internal first).";
        return 0;
    }
    const int bank = pb == 1 ? BankPreset1 : BankPreset2;
    if (bankDirty[(size_t) bank]) saveBankEdits (bank);
    auto old = presetBanks[(size_t) pb - 1];                 // alive until the synth has moved on
    loadBankEdits (bank, img.get());
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        presetBanks[(size_t) pb - 1] = img;
        rack.setPresetBank (pb, img.get());
        rebindEditVoice();
    }
    message = "Preset bank P" + juce::String (pb) + ": the synth's own 64 factory voices now play wherever a multi uses them.";
    return pb;
}

juce::String EvenkeelProcessor::importPresetDump (const juce::File& f)
{
    juce::String m;
    const int pb = loadPresetDump (f, 0, m);
    if (pb == 0) return m;
    presetBankFile (pb).getParentDirectory().createDirectory();
    if (f != presetBankFile (pb)) f.copyFileTo (presetBankFile (pb));
    if (disk != nullptr && multiIndex >= 0) setMulti (multiIndex);      // parts on presets take them now
    return m;
}

juce::File EvenkeelProcessor::presetDataFolder() { return romFolder().getParentDirectory().getChildFile ("Preset data"); }
int EvenkeelProcessor::presetPanCount() const { return evk::presetPanCount(); }
int EvenkeelProcessor::presetTuningCount() const { return evk::presetTuningCount(); }

void EvenkeelProcessor::redecodeAllVoices()
{
    auto again = [] (const std::shared_ptr<evk::DiskImage>& d) -> std::shared_ptr<evk::DiskImage>
    {
        if (d == nullptr) return nullptr;
        auto n = std::make_shared<evk::DiskImage> (*d);
        for (int k = 0; k < (int) n->voices.size(); ++k) if (n->voices[(size_t) k].decoded) n->reparseVoice (k);   // (a card's empty slots stay empty)
        return n;
    };
    auto oldStandIn = standIn; auto oldPresets = presetBanks; auto oldCard = voiceCard;   // alive until the parts have moved on
    auto newStandIn = again (standIn), newCard = again (voiceCard);
    std::array<std::shared_ptr<evk::DiskImage>, 2> newPresets { again (presetBanks[0]), again (presetBanks[1]) };
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        standIn = newStandIn; if (standIn != nullptr) rack.setStandIn (standIn.get());
        for (int b = 1; b <= 2; ++b) { presetBanks[(size_t) b - 1] = newPresets[(size_t) b - 1]; rack.setPresetBank (b, presetBanks[(size_t) b - 1].get()); }
        voiceCard = newCard; if (voiceCard != nullptr) rack.setCard (voiceCard.get(), cardName.toStdString());
        if (disk != nullptr) for (int k = 0; k < (int) disk->voices.size(); ++k) disk->reparseVoice (k);
        rebindEditVoice();
        synth.voiceDataChanged();
        rack.voiceDataChanged();
    }
    if (disk != nullptr && multiIndex >= 0) setMulti (multiIndex);
    syncParamsFromVoice();
    ++editSerial;
    sendChangeMessage();
}

juce::String EvenkeelProcessor::importPresetDataFiles (const juce::Array<juce::File>& files)
{
    juce::StringArray said;
    int pans = 0, tunings = 0;
    for (const auto& f : files)
    {
        juce::MemoryBlock mb;
        if (! f.loadFileAsData (mb)) { said.add ("Can't read " + f.getFileName() + "."); continue; }
        const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
        const auto got = evk::loadPresetData (data);
        if (got.pans + got.tunings > 0)
        {
            presetDataFolder().createDirectory();
            const auto to = presetDataFolder().getChildFile (f.getFileName());
            if (f != to) f.copyFileTo (to);
            pans += got.pans; tunings += got.tunings;
        }
        bool hasVoices = false;
        for (size_t i = 0; i + 16 < data.size(); ++i)
            if (data[i] == 0xF0 && std::memcmp (data.data() + i + 6, "LM  8101VC", 10) == 0) { hasVoices = true; break; }
        if (hasVoices) said.add (importPresetDump (f));
        else if (got.pans + got.tunings == 0)
            said.add (f.getFileName() + ": no preset voices, pans or micro tunings recognised in it.");
    }
    if (pans + tunings > 0)
    {
        redecodeAllVoices();
        said.add ("The synth's own preset pans: " + juce::String (evk::presetPanCount()) + " of 64. Its own preset micro tunings: "
                  + juce::String (evk::presetTuningCount()) + " of 64 (the pure major, pure minor and mean tone keys not dumped "
                  "follow from a dumped one). Voices using them play them now.");
    }
    return said.joinIntoString ("\n\n");
}

void EvenkeelProcessor::forgetPresetDumps()
{
    for (int b : { (int) BankPreset1, (int) BankPreset2 }) if (bankDirty[(size_t) b]) saveBankEdits (b);
    if (editBank == BankPreset1 || editBank == BankPreset2) selectVoice (juce::jmax (0, voiceIndex));
    presetDataFolder().deleteRecursively();
    evk::clearPresetData();
    redecodeAllVoices();
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        for (int b = 1; b <= 2; ++b) { rack.setPresetBank (b, nullptr); presetBanks[(size_t) b - 1].reset(); }
    }
    for (int b = 1; b <= 2; ++b) presetBankFile (b).deleteFile();
    if (disk != nullptr && multiIndex >= 0) setMulti (multiIndex);
}

juce::File EvenkeelProcessor::cardFolder() { return romFolder().getParentDirectory().getChildFile ("Card slot"); }

juce::String EvenkeelProcessor::loadVoiceCard (const juce::File& f, std::shared_ptr<evk::DiskImage>& out)
{
    if (! f.existsAsFile()) return "Can't find " + f.getFullPathName() + ".";
    std::string err;
    if (f.hasFileExtension ("syx"))
    {
        juce::MemoryBlock mb;
        if (standIn == nullptr || ! f.loadFileAsData (mb)) return "Can't read " + f.getFileName() + ".";
        const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
        auto img = pristineCopy (*standIn);
        std::vector<std::string> problems;
        const auto got = evk::parseVoiceDumps (data, img.get(), problems, -1);
        const int stored = evk::storeVoices (*img, got);
        settle (*img);
        if (stored == 0) return f.getFileName() + " has no voices Evenkeel can read" + (problems.empty() ? juce::String (".") : ": " + juce::String (problems.front()));
        // slots the dump didn't fill are empty on a card, not Evenkeel's voices
        std::vector<bool> filled (64, false);
        for (auto& v : got) if (v.slot >= 0 && v.slot < 64) filled[(size_t) v.slot] = true;
        for (int k = 0; k < 64 && k < (int) img->voices.size(); ++k)
            if (! filled[(size_t) k]) { img->voices[(size_t) k].name.clear(); img->voices[(size_t) k].decoded = false; img->voices[(size_t) k].elements.clear(); }
        out = img;
        return {};
    }
    auto img = std::make_shared<evk::DiskImage>();
    if (! evk::DiskImage::load (f.getFullPathName().toStdString(), *img, err)) return f.getFileName() + ": " + juce::String (err);
    if (img->voices.empty()) return f.getFileName() + " has no voices.";
    out = img;
    return {};
}

juce::String EvenkeelProcessor::insertVoiceCard (const juce::File& f)
{
    std::shared_ptr<evk::DiskImage> img;
    if (const auto why = loadVoiceCard (f, img); why.isNotEmpty()) return why;
    if (bankDirty[BankCard]) saveBankEdits (BankCard);        // your edits of the card coming out
    // keep a copy in the card slot (so it stays inserted), and remember where it came from
    const auto slot = cardFolder();
    slot.deleteRecursively();
    slot.createDirectory();
    f.copyFileTo (slot.getChildFile (f.getFileName()));
    auto recent = recentVoiceCards();
    recent.removeString (f.getFullPathName());
    recent.insert (0, f.getFullPathName());
    while (recent.size() > 8) recent.remove (recent.size() - 1);
    cardFolder().getParentDirectory().getChildFile ("Recent cards.txt").replaceWithText (recent.joinIntoString ("\n"));
    auto old = voiceCard;
    {
        const auto keepName = cardName;
        cardName = f.getFileName();                          // (names its edits file)
        loadBankEdits (BankCard, img.get());
        cardName = keepName;
    }
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        voiceCard = img;
        cardName = f.getFileName();
        rack.setCard (voiceCard.get(), cardName.toStdString());
        rebindEditVoice();
    }
    if (disk != nullptr && multiIndex >= 0) setMulti (multiIndex);
    int n = 0;
    for (auto& v : img->voices) n += v.decoded ? 1 : 0;
    sendChangeMessage();
    return "Voice card " + cardName + " inserted: " + juce::String (n) + " voices. Parts on card voices play them, and the Card bank lists them.";
}

void EvenkeelProcessor::ejectVoiceCard()
{
    if (bankDirty[BankCard]) saveBankEdits (BankCard);
    if (editBank == BankCard) selectVoice (juce::jmax (0, voiceIndex));
    {
        const juce::SpinLock::ScopedLockType lock (synthLock);
        rack.setCard (nullptr, {});
        voiceCard.reset();
        cardName = {};
    }
    cardFolder().deleteRecursively();
    if (auditionBank == BankCard) { auditionBank = BankInternal; auditionIndex = -1; if (voiceIndex >= 0) selectVoice (voiceIndex); }
    if (disk != nullptr && multiIndex >= 0) setMulti (multiIndex);
    sendChangeMessage();
}

juce::StringArray EvenkeelProcessor::recentVoiceCards() const
{
    juce::StringArray a;
    a.addLines (cardFolder().getParentDirectory().getChildFile ("Recent cards.txt").loadFileAsString());
    a.removeEmptyStrings();
    return a;
}

int EvenkeelProcessor::waveCardWaves() const
{
    int n = 0;
    if (const auto b = waveBank)
        for (int i = 0; i < 64; ++i) n += b->hasCard (i) ? 1 : 0;
    return n;
}

juce::File EvenkeelProcessor::internalBankFile()
{
    const auto folder = romFolder().getParentDirectory();
    for (auto* ext : { ".T01", ".J01" })
        if (auto f = folder.getChildFile (juce::String ("Internal bank") + ext); f.existsAsFile()) return f;
    return {};
}

bool EvenkeelProcessor::setInternalBank (const juce::File& from, juce::String& error)
{
    juce::MemoryBlock mb;
    if (! from.loadFileAsData (mb)) { error = "Couldn't read " + from.getFileName() + "."; return false; }
    evk::DiskImage check;
    std::string err;
    if (! evk::DiskImage::parse (std::vector<uint8_t> ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize()), check, err))
    { error = err; return false; }
    const auto folder = romFolder().getParentDirectory();
    folder.createDirectory();
    const auto to = folder.getChildFile (juce::String ("Internal bank") + (check.synthAll ? ".J01" : ".T01"));
    const auto temp = to.getSiblingFile ("Internal bank (writing).tmp");
    if (! temp.replaceWithData (mb.getData(), mb.getSize())) { error = "Couldn't write the internal bank in " + folder.getFullPathName() + "."; return false; }
    for (auto* ext : { ".T01", ".J01" }) folder.getChildFile (juce::String ("Internal bank") + ext).deleteFile();
    if (! temp.moveFileTo (to)) { error = "Couldn't write the internal bank in " + folder.getFullPathName() + "."; return false; }
    return true;
}

static bool writeEvenkeelBank (juce::String& error)
{
    const auto data = evk::bank::make();
    const auto folder = EvenkeelProcessor::romFolder().getParentDirectory();
    folder.createDirectory();
    const auto temp = folder.getChildFile ("Internal bank (writing).tmp");
    if (! temp.replaceWithData (data.data(), data.size())) { error = "Couldn't write the internal bank in " + folder.getFullPathName() + "."; return false; }
    for (auto* ext : { ".T01", ".J01" }) folder.getChildFile (juce::String ("Internal bank") + ext).deleteFile();
    if (! temp.moveFileTo (folder.getChildFile ("Internal bank.J01"))) { error = "Couldn't write the internal bank in " + folder.getFullPathName() + "."; return false; }
    return true;
}

static juce::String bankTitle (const juce::File& f)
{
    juce::FileInputStream in (f);
    if (! in.openedOk()) return {};
    char t[40] = {};
    in.setPosition (0x20);
    in.read (t, 40);
    return juce::String (t, 40).trim();
}

void EvenkeelProcessor::ensureInternalBank()
{
    const auto f = internalBankFile();
    const juce::String ours = "EVENKEEL INTERNAL BANK ";
    juce::String err;
    if (f == juce::File()) { writeEvenkeelBank (err); return; }               // none yet: Evenkeel's own
    const auto t = bankTitle (f);
    if (t.startsWith (ours) && t != ours + evk::bank::kVersion) writeEvenkeelBank (err);   // ours, older: update it
}

bool EvenkeelProcessor::useEvenkeelBank (juce::String& error) { return writeEvenkeelBank (error); }

bool EvenkeelProcessor::isEvenkeelBank() const
{
    const auto f = internalBankFile();
    return f != juce::File() && bankTitle (f).startsWith ("EVENKEEL INTERNAL BANK ");
}

juce::String EvenkeelProcessor::internalBankName() const
{
    const auto f = internalBankFile();
    if (f == juce::File()) return {};
    evk::DiskImage d;
    std::string err;
    if (! evk::DiskImage::load (f.getFullPathName().toStdString(), d, err)) return {};
    return juce::String (d.title).trim().isEmpty() ? juce::String ("untitled") : juce::String (d.title).trim();
}

bool EvenkeelProcessor::loadInternalBank (juce::String& error)
{
    const auto f = internalBankFile();
    if (f == juce::File()) { error = "No internal bank is set yet."; return false; }
    if (! loadDisk (f, error)) return false;
    forgetRecent (f);                                   // it's always there: no need for it in Open recent
    return true;
}

juce::StringArray EvenkeelProcessor::recentFiles() const
{
    juce::StringArray out;
    if (appPrefs == nullptr) return out;
    appPrefs->reload();
    for (auto& path : juce::StringArray::fromLines (appPrefs->getValue ("recent")))
        if (path.isNotEmpty() && juce::File (path).existsAsFile()) out.add (path);
    return out;
}

void EvenkeelProcessor::noteRecent (const juce::File& f)
{
    if (appPrefs == nullptr) return;
    auto list = recentFiles();
    list.removeString (f.getFullPathName());
    list.insert (0, f.getFullPathName());
    while (list.size() > 8) list.remove (list.size() - 1);
    appPrefs->setValue ("recent", list.joinIntoString ("\n"));
    appPrefs->saveIfNeeded();
}

void EvenkeelProcessor::forgetRecent (const juce::File& f)
{
    if (appPrefs == nullptr) return;
    auto list = recentFiles();
    list.removeString (f.getFullPathName());
    appPrefs->setValue ("recent", list.joinIntoString ("\n"));
    appPrefs->saveIfNeeded();
}

void EvenkeelProcessor::applyState (const juce::ValueTree& state, const juce::File& sessionFolder)
{
    masterGain.store ((float) state.getProperty ("gain", 0.7f));
    uiScale = (float) state.getProperty ("uiScale", 1.0f);
    highContrast = (bool) state.getProperty ("highContrast", false);
    accentColour = (int) state.getProperty ("accentColour", 0);
    reduceMotion = (bool) state.getProperty ("reduceMotion", false);
    computerKeysPlay = (bool) state.getProperty ("computerKeysPlay", true);
    slidersNotKnobs = (bool) state.getProperty ("slidersNotKnobs", false);
    showFlowDiagram = (bool) state.getProperty ("showFlowDiagram", true);
    showKeyboard = (bool) state.getProperty ("showKeyboard", true);
    for (auto& c : ccMap) c.store (-1);
    for (auto& pair : juce::StringArray::fromTokens (state.getProperty ("midiLearn").toString(), ",", ""))
        if (pair.contains (":"))
        {
            const int cc = pair.upToFirstOccurrenceOf (":", false, false).getIntValue();
            const auto id = pair.fromFirstOccurrenceOf (":", false, false);
            int pi = evk::findParam (id.toStdString());
            for (int k = 0; k < 6; ++k) if (id == performParamId (k)) pi = kPerformLearn + k;
            if (cc >= 0 && cc < 128 && pi >= 0) ccMap[(size_t) cc].store (pi);
        }

    juce::File f (state.getProperty ("disk").toString());
    if (! f.existsAsFile() && sessionFolder != juce::File())            // moved together with the session file
        f = sessionFolder.getChildFile (state.getProperty ("diskName", f.getFileName()).toString());
    juce::String err;
    if (f.existsAsFile() && loadDisk (f, err))
    {
        setMulti ((int) state.getProperty ("multi", 0));
        const auto ov = juce::StringArray::fromTokens (state.getProperty ("partVoices").toString(), ",", "");
        for (int c = 0; c < juce::jmin (16, ov.size()); ++c)
            if (ov[c].getIntValue() >= 0) applyPartVoice (c, ov[c].getIntValue());
        const auto mutes = state.getProperty ("mutes").toString(), solos = state.getProperty ("solos").toString();
        for (int c = 0; c < 16; ++c)
        {
            trackMute[(size_t) c].store (mutes[c] == '1');
            trackSolo[(size_t) c].store (solos[c] == '1');
        }
        const auto edits = state.getChildWithName ("Edits");
        {
            const juce::SpinLock::ScopedLockType lock (synthLock);
            for (const auto& ev : edits)
            {
                const int k = ev.getProperty ("slot");
                juce::MemoryBlock mb;
                if (ev.hasType ("Matrix"))
                {
                    evk::ModMatrix m;
                    if (k >= 0 && k < 64 && k < (int) disk->voices.size() && evk::matrixFromText (ev.getProperty ("routes").toString().toStdString(), m))
                    {
                        disk->matrices[(size_t) k] = m;
                        disk->voices[(size_t) k].matrix = m;
                    }
                    continue;
                }
                if (ev.hasType ("Multi"))
                {
                    const size_t at = 0x1000 + 170 * (size_t) k;
                    if (k >= 0 && k < 16 && mb.fromBase64Encoding (ev.getProperty ("bytes").toString()) && mb.getSize() == 170 && at + 170 <= disk->raw.size())
                    {
                        std::memcpy (disk->raw.data() + at, mb.getData(), 170);
                        disk->reparseMultis();
                        if (k == multiIndex) rack.updateFromMulti (disk->multis[(size_t) k]);
                    }
                    continue;
                }
                if (k < 0 || k >= (int) disk->voices.size() || ! mb.fromBase64Encoding (ev.getProperty ("bytes").toString())) continue;
                if ((bool) ev.getProperty ("wide", false)) disk->widenVoice (k);          // a voice grown past its A-C slot
                if (mb.getSize() != disk->recordSize (k)) continue;
                std::memcpy (disk->raw.data() + disk->recordOffset (k), mb.getData(), mb.getSize());
                disk->reparseVoice (k);
            }
            synth.voiceDataChanged();
            rack.voiceDataChanged();
            refreshEffects();
        }
        selectVoice ((int) state.getProperty ("voice", 0));
        setEditElement ((int) state.getProperty ("editElement", editElement));
        // the sequence, when it was changed from the disk's song
        juce::MemoryBlock sq;
        evk::Sequence restored;
        if (sq.fromBase64Encoding (state.getProperty ("sequence").toString()) && sq.getSize() > 0
            && evk::deserialize (std::vector<uint8_t> ((const uint8_t*) sq.getData(), (const uint8_t*) sq.getData() + sq.getSize()), restored))
        {
            if (! (bool) state.getProperty ("songBlocks", false))
                evk::tracksToBlocks (restored);                         // a session from before blocks: its song as blocks
            seq = std::move (restored);
            songKey = (int) state.getProperty ("songKey", -1);
            seqChanged = true;
            seqDirty = (bool) state.getProperty ("sequenceUnsaved", false);
            rebuildTimeline (false);
            ++seqSerial;
        }
        if (const int pm = (int) state.getProperty ("patternMode", -1); pm >= 1) setPatternMode (pm);
    }
    songLoop.store ((bool) state.getProperty ("songLoop", false));   // (after the disk: opening one resets it)
    padSpring.store ((bool) state.getProperty ("padSpring", false));
    for (int k = 0; k < 4; ++k) macroNames[(size_t) k] = state.getProperty ("macroName" + juce::String (k + 1), "").toString();
    {
        evk::rig::Rig r;
        if (state.hasProperty ("performRig") && evk::rig::fromText (state.getProperty ("performRig").toString().toStdString(), r)) rigEdit = r;
        else rigEdit = {};
        publishRig();
    }
    if (! state.hasProperty ("macroNamesOwn"))
    {
        // sessions from 0.26.8 and before: ready-made matrices wrote their own names onto the shared macro knobs
        // ("Destroy", "Chaos" ...); those go, names typed in by hand stay
        for (auto& n : macroNames)
            for (const auto& pr : evk::matrixPresets())
                for (const auto& pn : pr.macroNames)
                    if (! pn.empty() && n == juce::String (pn)) n = {};
    }
    {
        const auto items = juce::StringArray::fromTokens (state.getProperty ("fxRoutes", "").toString(), ",", "");
        for (int k = 0; k < kFxRoutes; ++k)
        {
            const auto fl = juce::StringArray::fromTokens (k < items.size() ? items[k] : juce::String ("-1:0:0.5"), ":", "");
            fxRoutes[(size_t) k].source.store (fl.size() > 0 ? juce::jlimit (-1, kFxSources - 1, fl[0].getIntValue()) : -1);
            fxRoutes[(size_t) k].target.store (fl.size() > 1 ? juce::jmax (0, fl[1].getIntValue()) : 0);
            fxRoutes[(size_t) k].amount.store (fl.size() > 2 ? juce::jlimit (-1.0f, 1.0f, fl[2].getFloatValue()) : 0.5f);
        }
        evk::ModMatrix mv;
        if (! evk::matrixFromText (state.getProperty ("fxMovers", "").toString().toStdString(), mv)) mv = {};
        setFxMovers (mv);
    }
    // parameters last, so the disk's tempo doesn't overwrite the saved one
    const auto p = state.getChildWithName (params.state.getType());
    if (p.isValid())
    {
        syncing.store (true);                // restoring settings must not count as voice edits
        params.replaceState (p);
        syncing.store (false);
        migrateSpaceEcho (p);                // sessions from before the FX buses: Space -> FX 1, Echo -> FX 2
        for (size_t i = 0; i < evk::allParams().size(); ++i) pendingDirty[i].store (false);
    }
    syncParamsFromVoice();                   // voice controls always show the voice (its edits came back above)
    sendChangeMessage();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new EvenkeelProcessor();
}
