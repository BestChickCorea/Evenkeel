// SPDX-License-Identifier: AGPL-3.0-or-later
// evk_capture - records the original synth so Evenkeel can be measured against it. Not part of Evenkeel itself.
//
// It builds test voices with Evenkeel's own voice code, sends each to the synth's EDIT BUFFER over MIDI (nothing stored
// in the synth's memory is touched), plays notes, and records the synth's audio output. Sections:
//   song         the synth plays a song from its own disk drive; its MIDI output (and audio) is recorded
//   calibration  short test tones: envelope rates, levels, velocity, LFOs, filters, detune, volume, pan, effects
//   waves        every preset wave (and a wave card's, if fitted) at notes across the keyboard
//   voices       every voice of the disk files you name, played the same way Evenkeel can play them
// Everything lands in ~/Documents/Evenkeel capture/, one zip per section to upload. Run it again to resume: takes
// already on disk are skipped.
//
//   evk_capture                 interactive (asks for devices and options)
//   evk_capture --send-disk F   puts a disk file's voices, multis and song into the synth (its drive needn't work)
//   evk_capture --catch NAME    catches one bulk dump into dumps/NAME.syx
//   evk_capture --dry-run DIR   no hardware: renders every take with Evenkeel's engine instead (checks the plan);
//                               --disk F, --waves DIR, --card NAME:N, --preset-data DIR (the synth's own pans, tunings)
//                               (--disk FILE for voices, --card NAME:WAVES, --waves FOLDER for a sample folder)
//   evk_capture --list          lists audio and MIDI devices
//   options: --only SECTION[,SECTION]  --notes octave|half  (wave notes: every octave, or every 6 semitones, the default)

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include "../../core/FmEngine.h"
#include "../../core/Effects.h"
#include "../../core/SysEx.h"
#include "../../core/VoiceJobs.h"
#include "../../core/VoiceParams.h"
#include "../../core/EvenkeelBank.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <set>

using namespace juce;

namespace {

constexpr int kSlot = 48;          // test voices are built in D1 (room for four elements) and sent to the edit buffer
constexpr int kChannel = 1;        // MIDI channel the synth receives on

// ---------------------------------------------------------------- the plan
struct Ev { double ms; std::vector<uint8_t> bytes; };
struct Take
{
    String section, name, description;
    std::vector<uint8_t> sysex;        // the test voice (edit buffer dump); empty = no voice change
    std::vector<Ev> events;            // from the start of the take
    double lengthMs = 3000;
    bool mono = false;                 // save one channel (the waves: elements panned centre)
    int bits = 16;
    var settings;                      // what the test voice sets, for the manifest
    // for the dry run: the voice as Evenkeel decodes it
    std::shared_ptr<evk::DiskImage> disk;
    int voiceIndex = kSlot;
    StringArray problems;              // parameters that couldn't be set
};

std::vector<uint8_t> noteOn (int n, int v) { return { uint8_t (0x90 | (kChannel - 1)), uint8_t (n), uint8_t (v) }; }
std::vector<uint8_t> noteOff (int n) { return { uint8_t (0x80 | (kChannel - 1)), uint8_t (n), 64 }; }
std::vector<uint8_t> cc (int c, int v) { return { uint8_t (0xB0 | (kChannel - 1)), uint8_t (c), uint8_t (v) }; }

String yamahaNote (int n) { return String (evk::noteName (n)); }

// Builds test voices from Evenkeel's own bank (its D1 slot), with parameters set by their Evenkeel ids.
struct Builder
{
    std::shared_ptr<evk::DiskImage> d = std::make_shared<evk::DiskImage>();
    DynamicObject::Ptr set = new DynamicObject();
    StringArray problems;

    explicit Builder (int mode)
    {
        std::string err;
        if (! evk::DiskImage::parse (evk::bank::make(), *d, err)) problems.add ("bank: " + String (err));
        rewrite ([&] (uint8_t* r, size_t size) { std::string why; return evk::changeVoiceMode (r, size, kSlot, mode, why); });
        const int els = mode == 10 ? 0 : evk::voiceModeElements (mode);
        for (int e = 0; e < els; ++e) rewrite ([&] (uint8_t* r, size_t size) { return evk::initElement (r, size, kSlot, e, true); });
        set->setProperty ("mode", String (evk::voiceModeName (mode)));
        // a plain, dry starting point
        p ("fxMode", 0, 0);
        p ("vVolume", 0, 127);
        if (mode != 10) p ("vRandom", 0, 0);
        for (int e = 0; e < els; ++e)
        {
            p ("elementLevel", e, 127);
            p ("elPan", e, 32);          // P1 Center
            p ("elDetune", e, 0);
            p ("elShift", e, 0);
        }
        set = new DynamicObject();
        set->setProperty ("mode", String (evk::voiceModeName (mode)));
    }
    template <typename F> void rewrite (F job)
    {
        const size_t at = d->recordOffset (kSlot), size = d->recordSize (kSlot);
        if (! job (d->raw.data() + at, size)) problems.add ("voice job failed");
        d->reparseVoice (kSlot);
    }
    // sets a parameter; `el` = element (or drum key) index
    Builder& p (const String& id, int el, int value)
    {
        const int i = evk::findParam (id.toStdString());
        if (i < 0) { problems.add ("no parameter " + id); return *this; }
        if (! evk::setParam (*d, kSlot, el, evk::allParams()[(size_t) i], value)) problems.add ("can't set " + id + " on element " + String (el + 1));
        set->setProperty (id + (el > 0 ? "@" + String (el + 1) : String()),
                          String (value) + " = " + String (evk::formatParam (evk::allParams()[(size_t) i], value)));
        return *this;
    }
    Builder& op (int op, const String& what, int value, int el = 0) { return p ("op" + String (op) + what, el, value); }
    Builder& name (const String& n)
    {
        const size_t at = d->recordOffset (kSlot);
        for (int k = 0; k < 10; ++k) d->raw[at + 1 + (size_t) k] = (uint8_t) (k < n.length() ? n[k] : ' ');
        d->reparseVoice (kSlot);
        return *this;
    }
    Take take (const String& section, const String& takeName, const String& description)
    {
        Take t;
        t.section = section; t.name = takeName; t.description = description;
        std::string reason;
        if (! evk::voiceToSysEx (*d, kSlot, true, t.sysex, reason)) problems.add (takeName + ": " + String (reason));
        t.settings = var (set.get());
        t.disk = d;
        t.problems = problems;
        return t;
    }
};

// A plain FM voice: operator 1 a sine carrier at full level, the others silent; flat, instant envelope.
Builder fmBase (int mode = 3)
{
    Builder b (mode);
    for (int el = 0; el < evk::voiceModeElements (mode); ++el)
    {
        for (int o = 2; o <= 6; ++o) b.op (o, "Level", 0, el);
        b.op (1, "Level", 127, el).op (1, "Coarse", 1, el).op (1, "Fine", 0, el).op (1, "Detune", 0, el).op (1, "Wave", 0, el)
         .op (1, "Hold", 0, el).op (1, "L0", 0, el).op (1, "Attack", 63, el).op (1, "L1", 63, el).op (1, "R2", 63, el).op (1, "L2", 63, el)
         .op (1, "R3", 63, el).op (1, "L3", 63, el).op (1, "R4", 63, el).op (1, "L4", 63, el)
         .op (1, "Release", 50, el).op (1, "RL1", 0, el).op (1, "RR2", 63, el).op (1, "RL2", 0, el)
         .op (1, "RateScale", 0, el).op (1, "Vel", 0, el).op (1, "RateVel", 0, el).op (1, "Ams", 0, el).op (1, "Pms", 0, el).op (1, "Peg", 0, el)
         .op (1, "Corr", 0, el);
        for (int k = 1; k <= 4; ++k) b.op (1, "Off" + String (k), 0, el);
        b.p ("lfoPmd", el, 0).p ("lfoAmd", el, 0).p ("lfoFmd", el, 0).p ("subPmd", el, 0).p ("f1Type", el, 0).p ("f2Type", el, 0);
    }
    return b;
}

// A plain sample voice: wave `wave` (0-based), instant attack, full sustain, no filter, velocity-insensitive.
Builder wmBase (int wave, int source = 0, int mode = 5)
{
    Builder b (mode);
    for (int el = 0; el < evk::voiceModeElements (mode); ++el)
    {
        b.p ("sSource", el, source).p ("sWave", el, wave).p ("sFixed", el, 0).p ("sFine", el, 0)
         .p ("sEgMode", el, 0).p ("sR1", el, 63).p ("sR2", el, 63).p ("sL2", el, 63).p ("sR3", el, 63).p ("sL3", el, 63).p ("sR4", el, 0)
         .p ("sRR", el, 50).p ("sRateScale", el, 0).p ("sVel", el, 0).p ("sRateVel", el, 0).p ("sAms", el, 0).p ("sPms", el, 0)
         .p ("sLfoPmd", el, 0).p ("sLfoAmd", el, 0).p ("sLfoFmd", el, 0).p ("sPegRange", el, 0)
         .p ("sf1Type", el, 0).p ("sf2Type", el, 0).p ("sResonance", el, 0).p ("sFilterVel", el, 0);
        for (int k = 1; k <= 4; ++k) b.p ("sOff" + String (k), el, 0);
    }
    return b;
}

void notesInto (Take& t, std::initializer_list<std::tuple<double, double, int, int>> notes, double tail = 1500)
{
    double end = 0;
    for (auto [at, len, n, v] : notes)
    {
        t.events.push_back ({ at, noteOn (n, v) });
        t.events.push_back ({ at + len, noteOff (n) });
        end = jmax (end, at + len);
    }
    std::stable_sort (t.events.begin(), t.events.end(), [] (const Ev& a, const Ev& b) { return a.ms < b.ms; });
    t.lengthMs = end + tail;
}
void oneNote (Take& t, int n, int v, double holdMs, double tail = 1500) { notesInto (t, { { 200, holdMs, n, v } }, tail); }

// ---------------------------------------------------------------- calibration takes
void calibration2 (std::vector<Take>& out);
void calibration3 (std::vector<Take>& out);
void calibration4 (std::vector<Take>& out);
void calibration5 (std::vector<Take>& out);
void calibration6 (std::vector<Take>& out);
void calibration7 (std::vector<Take>& out);
void calibration8 (std::vector<Take>& out);

void calibration (std::vector<Take>& out)
{
    const String S = "calibration";
    const int rates[] = { 6, 12, 18, 24, 30, 36, 42, 48, 54, 60, 63 };
    auto holdFor = [] (int r) { return r < 18 ? 9000.0 : r < 30 ? 5000.0 : 2500.0; };
    for (int r : rates)
    {
        auto t = fmBase().op (1, "Attack", r).op (1, "L0", 0).take (S, "fm_attack_r" + String (r), "FM attack rate " + String (r) + ": operator 1 rises from 0 to full");
        oneNote (t, 69, 127, holdFor (r)); out.push_back (t);
    }
    for (int r : rates)
    {
        auto t = fmBase().op (1, "R2", r).op (1, "L2", 0).op (1, "L3", 0).op (1, "L4", 0).take (S, "fm_decay_r" + String (r), "FM rate 2 = " + String (r) + ": full level decays to 0");
        oneNote (t, 69, 127, holdFor (r)); out.push_back (t);
    }
    for (int r : rates)
    {
        auto t = fmBase().op (1, "Release", r).take (S, "fm_release_r" + String (r), "FM release rate " + String (r) + " after a 1 s note");
        oneNote (t, 69, 127, 1000, holdFor (r) + 500); out.push_back (t);
    }
    for (int l = 127; l >= 0; l -= 8)
    {
        auto t = fmBase().op (1, "Level", l).take (S, "fm_level_" + String (l), "FM operator 1 output level " + String (l));
        oneNote (t, 69, 127, 1000, 600); out.push_back (t);
    }
    for (int corr = 0; corr <= 7; ++corr)
    {
        auto t = fmBase().op (1, "Corr", corr).take (S, "fm_levelcorr_" + String (corr), "FM output level correction " + String (corr));
        oneNote (t, 69, 127, 800, 500); out.push_back (t);
    }
    const int vels[] = { 1, 16, 32, 48, 64, 80, 96, 112, 127 };
    for (int sens : { 7, 3, -7 })
    {
        // (voice volume 64, 12 dB down: the first capture clipped at full volume)
        auto t = fmBase().op (1, "Vel", sens).p ("vVolume", 0, 64).take (S, "fm_velocity_sens" + String (sens), "FM velocity sensitivity " + String (sens) + ": velocities 1,16,...,127, 0.8 s each, voice volume 64");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (69, v) }); t.events.push_back ({ at + 800, noteOff (69) }); at += 1300; }
        t.lengthMs = at + 500; out.push_back (t);
    }
    {
        auto t = fmBase().op (1, "Attack", 30).op (1, "RateVel", 1).take (S, "fm_ratevel", "FM rate velocity on (attack 30): velocities 1,16,...,127");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (69, v) }); t.events.push_back ({ at + 1500, noteOff (69) }); at += 2000; }
        t.lengthMs = at + 500; out.push_back (t);
    }
    for (int h : { 8, 16, 24, 32, 40, 48, 56, 63 })
    {
        auto t = fmBase().op (1, "Hold", h).take (S, "fm_hold_" + String (h), "FM envelope key-on delay " + String (h));
        oneNote (t, 69, 127, h < 24 ? 6000 : 3000, 500); out.push_back (t);
    }
    {
        auto t = fmBase().op (1, "R2", 30).op (1, "L2", 0).op (1, "L3", 0).op (1, "L4", 0).op (1, "RateScale", 7)
                     .take (S, "fm_ratescale7", "FM rate scaling 7, decay rate 30: notes C1, C2 ... C6 (36-96), 4 s each");
        double at = 200;
        for (int n = 36; n <= 96; n += 12) { t.events.push_back ({ at, noteOn (n, 127) }); t.events.push_back ({ at + 4000, noteOff (n) }); at += 4500; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    // main LFO: tremolo (amplitude depth) so its rate is easy to read
    for (int s = 0; s <= 99; s += 9)
    {
        auto t = fmBase().p ("lfoSpeed", 0, s).p ("lfoWave", 0, 0).p ("lfoAmd", 0, 127).p ("lfoDelay", 0, 0).op (1, "Ams", 7)
                     .take (S, "lfo_speed_" + String (s), "Main LFO speed " + String (s) + " (triangle, full tremolo)");
        oneNote (t, 69, 127, s < 20 ? 12000 : 5000, 300); out.push_back (t);
    }
    for (int w = 0; w <= 5; ++w)
    {
        auto t = fmBase().p ("lfoSpeed", 0, 40).p ("lfoWave", 0, w).p ("lfoAmd", 0, 127).op (1, "Ams", 7)
                     .take (S, "lfo_wave_" + String (w), "Main LFO wave " + String (w) + " at speed 40, full tremolo");
        oneNote (t, 69, 127, 5000, 300); out.push_back (t);
    }
    for (int dl : { 20, 40, 60, 80, 99 })
    {
        auto t = fmBase().p ("lfoSpeed", 0, 60).p ("lfoWave", 0, 0).p ("lfoAmd", 0, 127).p ("lfoDelay", 0, dl).op (1, "Ams", 7)
                     .take (S, "lfo_delay_" + String (dl), "Main LFO delay " + String (dl) + " (speed 60, full tremolo)");
        oneNote (t, 69, 127, 9000, 300); out.push_back (t);
    }
    for (int s = 0; s <= 127; s += 16)
    {
        auto t = fmBase().p ("subSpeed", 0, s).p ("subWave", 0, 0).p ("subPmd", 0, 127).p ("subMode", 0, 0).p ("subTime", 0, 0).op (1, "Pms", 7)
                     .take (S, "sublfo_speed_" + String (s), "Sub LFO speed " + String (s) + " (full pitch depth)");
        oneNote (t, 69, 127, s < 32 ? 15000 : 5000, 300); out.push_back (t);
    }
    for (int range = 0; range <= 3; ++range)
    {
        auto b = fmBase();
        for (auto id : { "pegL0", "pegL1", "pegL2", "pegL3", "pegRL" }) b.p (id, 0, 63);
        for (auto id : { "pegR1", "pegR2", "pegR3", "pegRR" }) b.p (id, 0, 63);
        auto t = b.p ("pegRange", 0, range).op (1, "Peg", 1).take (S, "peg_range_" + String (range), "Pitch envelope held at +63, range " + String (range));
        oneNote (t, 69, 127, 1500, 300); out.push_back (t);
    }
    for (int r : { 10, 20, 30, 40, 50, 60 })
    {
        auto b = fmBase();
        b.p ("pegL0", 0, 63).p ("pegR1", 0, r).p ("pegL1", 0, 0).p ("pegR2", 0, 63).p ("pegL2", 0, 0).p ("pegR3", 0, 63).p ("pegL3", 0, 0)
         .p ("pegRange", 0, 1).op (1, "Peg", 1);
        auto t = b.take (S, "peg_rate_" + String (r), "Pitch envelope from +63 to 0 at rate " + String (r) + " (range 1)");
        oneNote (t, 69, 127, r < 25 ? 6000 : 3000, 300); out.push_back (t);
    }
    // two identical sine elements, the second detuned
    for (int dt : { 1, 3, 7 })
    {
        auto t = fmBase (4).p ("elDetune", 1, dt).p ("vVolume", 0, 64).take (S, "detune_" + String (dt), "Two sine elements, element 2 detune " + String (dt) + " (count the beats), voice volume 64");
        oneNote (t, 69, 127, 6000, 300); out.push_back (t);
    }
    // filters, on a bright sample wave (AnlgSaw 1)
    {
        auto t = wmBase (56).take (S, "filter_off", "No filter on AnlgSaw 1, note A1: the reference for the filter takes");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    for (int c = 0; c <= 127; c += 8)
    {
        auto t = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, c).take (S, "filter_lpf_" + String (c), "Low-pass cutoff " + String (c) + " on AnlgSaw 1, note A1");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    for (int c = 0; c <= 127; c += 16)
    {
        auto t = wmBase (56).p ("sf1Type", 0, 2).p ("sf1Cutoff", 0, c).take (S, "filter_hpf_" + String (c), "High-pass cutoff " + String (c) + " on AnlgSaw 1, note A1");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    for (int q = 0; q <= 99; q += 11)
    {
        auto t = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sResonance", 0, q).take (S, "filter_res_" + String (q), "Resonance " + String (q) + ", low-pass cutoff 64");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    for (int lv : { -64, -32, 32, 63 })
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64);
        for (auto id : { "sf1Level0", "sf1Level1", "sf1Level2", "sf1Level3", "sf1Level4", "sf1RelLevel1", "sf1RelLevel2" }) b.p (id, 0, lv);
        for (auto id : { "sf1Rate1", "sf1Rate2", "sf1Rate3", "sf1Rate4", "sf1Rel1", "sf1Rel2" }) b.p (id, 0, 63);
        auto t = b.take (S, "filter_eg_" + String (lv), "Filter envelope held at " + String (lv) + ", cutoff 64");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    // the same with the filter under its envelope ("moved by" envelope): the takes above leave it at the test voice's
    // own setting, and neither the synth nor Evenkeel moved the cutoff (added in 0.27.8)
    for (int lv : { -64, -32, -16, 16, 32, 63 })
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Control", 0, 0);
        for (auto id : { "sf1Level0", "sf1Level1", "sf1Level2", "sf1Level3", "sf1Level4", "sf1RelLevel1", "sf1RelLevel2" }) b.p (id, 0, lv);
        for (auto id : { "sf1Rate1", "sf1Rate2", "sf1Rate3", "sf1Rate4", "sf1Rel1", "sf1Rel2" }) b.p (id, 0, 63);
        auto t = b.take (S, "filter_egc_" + String (lv), "Filter envelope (moved by envelope) held at " + String (lv) + ", cutoff 64");
        oneNote (t, 45, 127, 1500, 300); out.push_back (t);
    }
    // sample element envelope and tuning
    for (int r : rates)
    {
        auto t = wmBase (64).p ("sR1", 0, r).take (S, "awm_attack_r" + String (r), "Sample attack rate " + String (r) + " (wave Tri)");
        oneNote (t, 69, 127, holdFor (r)); out.push_back (t);
    }
    for (int r : rates)
    {
        auto t = wmBase (64).p ("sRR", 0, r).take (S, "awm_release_r" + String (r), "Sample release rate " + String (r) + " after a 1 s note (wave Tri)");
        oneNote (t, 69, 127, 1000, holdFor (r) + 500); out.push_back (t);
    }
    for (int sens : { 7, 3 })
    {
        auto t = wmBase (64).p ("sVel", 0, sens).take (S, "awm_velocity_sens" + String (sens), "Sample velocity sensitivity " + String (sens) + ": velocities 1,16,...,127");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (69, v) }); t.events.push_back ({ at + 800, noteOff (69) }); at += 1300; }
        t.lengthMs = at + 500; out.push_back (t);
    }
    for (int f : { -64, -32, 16, 32, 63 })
    {
        auto t = wmBase (64).p ("sFine", 0, f).take (S, "awm_fine_" + String (f), "Sample fine tuning " + String (f) + " (wave Tri, A3)");
        oneNote (t, 69, 127, 2000, 300); out.push_back (t);
    }
    {
        auto t = wmBase (64).take (S, "awm_fine_0", "Sample fine tuning 0 (wave Tri, A3): the reference pitch");
        oneNote (t, 69, 127, 2000, 300); out.push_back (t);
    }
    // volume: the voice's own volume, then MIDI volume (CC 7)
    for (int v = 127; v >= 0; v -= 16)
    {
        auto t = fmBase().p ("vVolume", 0, v).take (S, "voice_volume_" + String (v), "Voice volume " + String (v));
        oneNote (t, 69, 127, 1000, 400); out.push_back (t);
    }
    {
        auto t = fmBase().take (S, "midi_volume", "MIDI volume (CC 7) 127, 112, ... 0, then back to 127: one note at each");
        double at = 200;
        for (int v = 127; v >= 0; v -= 15)
        {
            t.events.push_back ({ at, cc (7, v) });
            t.events.push_back ({ at + 50, noteOn (69, 127) }); t.events.push_back ({ at + 850, noteOff (69) });
            at += 1300;
        }
        t.events.push_back ({ at, cc (7, 127) });
        t.lengthMs = at + 300; out.push_back (t);
    }
    // portamento (mono voice), random pitch
    for (int pt : { 16, 48, 80, 112, 127 })
    {
        auto t = fmBase (0).p ("vPortaMode", 0, 0).p ("vPortaTime", 0, pt).take (S, "portamento_" + String (pt), "Portamento time " + String (pt) + ": A2 then A4, legato");
        t.events = { { 200, noteOn (57, 127) }, { 1200, noteOn (81, 127) }, { 1250, noteOff (57) }, { 5200, noteOff (81) } };
        t.lengthMs = 5600; out.push_back (t);
    }
    {
        auto t = fmBase().p ("vRandom", 0, 7).take (S, "random_pitch_7", "Random pitch 7: eight A3 notes");
        double at = 200;
        for (int k = 0; k < 8; ++k) { t.events.push_back ({ at, noteOn (69, 127) }); t.events.push_back ({ at + 600, noteOff (69) }); at += 800; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    // dynamic pan: a few preset pan memories, and the drum set's velocity response
    for (int pan : { 33, 45, 47, 64, 66 })
    {
        auto t = fmBase().p ("elPan", 0, pan).take (S, "pan_" + String (pan), "Element pan memory " + String (pan) + " (" + String (evk::panMemoryLabel (nullptr, pan)) + "), 6 s note");
        oneNote (t, 69, 127, 6000, 1500); out.push_back (t);
    }
    {
        Builder b (10);
        auto t = b.take (S, "drum_velocity", "Drum set (Evenkeel kit), key C1: velocities 1,16,...,127");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (36, v) }); t.events.push_back ({ at + 200, noteOff (36) }); at += 1000; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    // effects: every reverb-type and modulation-type effect with middle settings, fully wet, on a short click and a held note
    for (int type = 1; type <= 40; ++type)
    {
        auto b = fmBase().op (1, "Release", 63).p ("vVolume", 0, 64).p ("fxMode", 0, 1).p ("rev1Type", 0, type).p ("rev1Bal", 0, 100).p ("rev1Lvl", 0, 100)
                     .p ("rev1P1", 0, 64).p ("rev1P2", 0, 64).p ("rev1P3", 0, 64).p ("mod1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
        auto t = b.take (S, "fx_rev_" + String (type).paddedLeft ('0', 2), "Effect " + String (evk::fxTypeName (true, type)) + " (type " + String (type)
                         + "), parameters 64, wet: a 30 ms click, then a 1 s note, voice volume 64");
        notesInto (t, { { 200, 30, 69, 127 }, { 5200, 1000, 69, 127 } }, 5000);
        out.push_back (t);
    }
    // reverb time inside its range (the takes above set 64, past the reverb types' largest time, 41): Hall, Room and
    // Plate at four times, for the time law (added in 0.27.8)
    for (int type = 1; type <= 3; ++type)
        for (int rt : { 10, 20, 30, 41 })
        {
            auto b = fmBase().op (1, "Release", 63).p ("vVolume", 0, 64).p ("fxMode", 0, 1).p ("rev1Type", 0, type).p ("rev1Bal", 0, 100).p ("rev1Lvl", 0, 100)
                         .p ("rev1P1", 0, rt).p ("rev1P2", 0, 14).p ("rev1P3", 0, 1).p ("mod1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
            auto t = b.take (S, "fx_revtime_" + String (type) + "_" + String (rt), "Effect " + String (evk::fxTypeName (true, type))
                             + ", reverb time " + String (rt) + ", LPF thru, wet: a 30 ms click");
            notesInto (t, { { 200, 30, 69, 127 } }, 9000);
            out.push_back (t);
        }
    for (int type = 1; type <= 4; ++type)
    {
        auto b = fmBase().p ("vVolume", 0, 64).p ("fxMode", 0, 1).p ("mod1Type", 0, type).p ("mod1Bal", 0, 100).p ("mod1Lvl", 0, 100)
                     .p ("mod1P1", 0, 64).p ("mod1P2", 0, 64).p ("mod1P3", 0, 64).p ("mod1P4", 0, 64).p ("rev1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
        auto t = b.take (S, "fx_mod_" + String (type), "Modulation effect " + String (evk::fxTypeName (false, type)) + ", parameters 64, wet: a 5 s note, voice volume 64");
        oneNote (t, 69, 127, 5000, 1500); out.push_back (t);
    }
    calibration2 (out);
    calibration3 (out);
    calibration4 (out);
    calibration5 (out);
    calibration6 (out);
    calibration7 (out);
    calibration8 (out);
}

// The effects session (0.27.17, "fx2_"): every effect at settings inside their ranges, the element on output group 1
// only (so no dry sound reaches the output through the other chain), about 10 minutes. The reverb-section types get a
// 30 ms noise burst (broadband, for the tail's colour, early reflections and width), the distortion types a sine at
// five levels, the modulation types a held sine at three depths and two speeds.
void calibration3 (std::vector<Take>& out)
{
    const String S = "calibration";
    auto setting = [] (int type, int i, bool second) -> int
    {
        const String n = String (evk::fxParamName (true, type, i)).toLowerCase();
        const int mx = evk::fxParamMax (true, type, i);
        if (n.isEmpty()) return 0;
        if (n.contains ("reverb time")) return second ? 30 : 15;
        if (n.contains ("room size")) return second ? 20 : 8;
        if (n == "lpf") return second ? 8 : mx;
        if (n == "hpf") return second ? 4 : 0;
        if (n.contains ("initial delay")) return second ? 30 : 8;
        if (n.contains ("feedback") && ! n.contains ("delay")) return second ? 60 : 30;
        if (n.contains ("delay")) return second ? 90 : 40;
        if (n.contains ("distortion") || n.contains ("balance")) return second ? 90 : 40;
        if (n.contains ("low") || n.contains ("mid") || n.contains ("high (")) return second ? 10 : 6;
        if (n.contains ("brilliance")) return second ? 12 : 6;
        if (n.contains ("direction")) return second ? 1 : 0;
        if (n.contains ("high control")) return second ? 9 : 5;
        return mx / 2;
    };
    for (int type = 1; type <= 40; ++type)
        for (int second = 0; second <= 1; ++second)
        {
            auto b = wmBase (89).p ("sRR", 0, 63).p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("vVolume", 0, 80)
                         .p ("fxMode", 0, 1).p ("rev1Type", 0, type).p ("rev1Bal", 0, 100).p ("rev1Lvl", 0, 100)
                         .p ("mod1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
            String desc;
            for (int i = 0; i < 3; ++i)
            {
                if (evk::fxParamName (true, type, i).empty()) continue;
                const int v = setting (type, i, second == 1);
                b.p ("rev1P" + String (i + 1), 0, v);
                desc << ", " << evk::fxParamName (true, type, i) << " " << evk::fxParamText (true, type, i, v);
            }
            auto t = b.take (S, "fx2_rev_" + String (type).paddedLeft ('0', 2) + (second ? "_b" : "_a"),
                             "Effect " + String (evk::fxTypeName (true, type)) + desc + ", wet only: a 30 ms noise burst");
            notesInto (t, { { 200, 30, 69, 127 } }, 5000);
            out.push_back (t);
        }
    // distortion: a sine at five levels (voice volume), distortion 40 and 90
    for (int type : { 31, 32, 33, 34, 37 })
        for (int amount : { 40, 90 })
        {
            const int di = type == 31 ? 1 : type == 34 || type == 37 ? 0 : 2;     // which parameter is the distortion
            auto b = fmBase().p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("fxMode", 0, 1).p ("rev1Type", 0, type).p ("rev1Bal", 0, 100)
                         .p ("rev1Lvl", 0, 100).p ("mod1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
            for (int i = 0; i < 3; ++i) if (! evk::fxParamName (true, type, i).empty()) b.p ("rev1P" + String (i + 1), 0, i == di ? amount : setting (type, i, false));
            if (type == 37) b.p ("rev1P2", 0, amount);
            if (type == 31) b.p ("rev1P3", 0, 0);           // all distortion, no reverb
            auto t = b.take (S, "fx2_dist_" + String (type) + "_" + String (amount), "Effect " + String (evk::fxTypeName (true, type))
                             + ", distortion " + String (amount) + ", wet only: A3 at voice volume 127, 90, 64, 45, 32 (sent as volume changes)");
            double at = 200;
            for (int vol : { 127, 90, 64, 45, 32 })
            {
                t.events.push_back ({ at - 50, cc (7, vol) });
                t.events.push_back ({ at, noteOn (69, 127) }); t.events.push_back ({ at + 900, noteOff (69) }); at += 1300;
            }
            t.events.push_back ({ at, cc (7, 127) });
            t.lengthMs = at + 300; out.push_back (t);
        }
    // modulation effects: a held sine, depth 25 / 50 / 100 at speed 10, and 50 at speed 40
    for (int type = 1; type <= 4; ++type)
        for (auto [speed, depth] : std::vector<std::pair<int, int>> { { 10, 25 }, { 10, 50 }, { 10, 100 }, { 40, 50 } })
        {
            if (type == 4 && depth == 25) continue;
            auto b = fmBase().p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("vVolume", 0, 80).p ("fxMode", 0, 1).p ("mod1Type", 0, type)
                         .p ("mod1Bal", 0, 100).p ("mod1Lvl", 0, 100).p ("mod1P1", 0, speed).p ("mod1P2", 0, depth)
                         .p ("rev1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
            if (type == 1) b.p ("mod1P3", 0, 0);            // chorus: no amplitude modulation
            if (type == 2) b.p ("mod1P3", 0, 30).p ("mod1P4", 0, 0);   // flanger: 6.2 ms, no feedback
            if (type == 4) b.p ("mod1P3", 0, 8);            // tremolo: right channel half a cycle on (GUESS of the scale)
            auto t = b.take (S, "fx2_mod_" + String (type) + "_s" + String (speed) + "_d" + String (depth),
                             "Modulation effect " + String (evk::fxTypeName (false, type)) + ", speed " + String (speed) + ", depth " + String (depth) + ", wet only: a 4 s note");
            oneNote (t, 69, 127, 4000, 800); out.push_back (t);
        }
}

// The routing and width session (0.27.21, "fx3_", about 4 minutes): how the effect modes route the two output groups
// (which paths reach the outputs, and at what level), and how chorus and ensemble spread a full-range sound across
// the stereo field. Test effects that leave clear marks: a strong fast tremolo on Mod 2 (or Mod 1), a single 160 ms
// echo on Rev 1, so each path shows in the recording.
void calibration4 (std::vector<Take>& out)
{
    const String S = "calibration";
    // a plain saw element (full of harmonics) at A2, on output group 1, 2 or both
    auto saw = [] (int groups) -> Builder
    {
        auto b = wmBase (56).p ("elPan", 0, 32).p ("vVolume", 0, 80);
        b.p ("elOut1", 0, (groups & 1) ? 1 : 0).p ("elOut2", 0, (groups & 2) ? 1 : 0);
        return b;
    };
    auto clearFx = [] (Builder& b)
    {
        for (auto u : { "mod1", "mod2", "rev1", "rev2" }) b.p (String (u) + "Type", 0, 0).p (String (u) + "Bal", 0, 100).p (String (u) + "Lvl", 0, 100);
        b.p ("fxMix1", 0, 0).p ("fxMix2", 0, 0);
    };
    auto marks = [] (Builder& b, bool tremoloOnMod2)
    {
        const String m = tremoloOnMod2 ? "mod2" : "mod1";
        b.p (m + "Type", 0, 4).p (m + "P1", 0, 30).p (m + "P2", 0, 100).p (m + "P3", 0, 8);     // tremolo 6.2 Hz, full depth
        b.p ("rev1Type", 0, 9).p ("rev1P1", 0, 40).p ("rev1P2", 0, 40).p ("rev1P3", 0, 0);     // one echo, 160 ms
    };
    auto shortNote = [] (Take& t) { notesInto (t, { { 200, 400, 45, 127 } }, 1200); };
    const char* gname[4] = { "", "group1", "group2", "both" };
    // the level of each group with the effects off (does group 2 reach the main outputs, and do the two add up?)
    for (int g = 1; g <= 3; ++g)
    {
        auto b = saw (g); clearFx (b); b.p ("fxMode", 0, 0);
        auto t = b.take (S, "fx3_off_" + String (gname[g]), String ("Effect mode off, a saw on ") + gname[g] + ": 0.4 s at A2");
        shortNote (t); out.push_back (t);
    }
    // each mode, each group: tremolo on Mod 2 and an echo on Rev 1 mark the paths
    for (int mode = 1; mode <= 3; ++mode)
        for (int g = 1; g <= 3; ++g)
        {
            auto b = saw (g); clearFx (b); b.p ("fxMode", 0, mode); marks (b, true);
            auto t = b.take (S, "fx3_m" + String (mode) + "_" + gname[g], "Effect mode " + String (mode) + ", a saw on " + gname[g]
                             + ": tremolo on Mod 2, a 160 ms echo on Rev 1, stereo mix off: 0.4 s at A2");
            shortNote (t); out.push_back (t);
        }
    // mode 2 with the tremolo on Mod 1 instead (which way does group 1 go?), and with the stereo mixes on
    for (int g = 1; g <= 3; ++g)
    {
        auto b = saw (g); clearFx (b); b.p ("fxMode", 0, 2); marks (b, false);
        auto t = b.take (S, "fx3_m2t1_" + String (gname[g]), String ("Effect mode 2, a saw on ") + gname[g] + ": tremolo on Mod 1, echo on Rev 1: 0.4 s at A2");
        shortNote (t); out.push_back (t);
    }
    for (int mode = 1; mode <= 2; ++mode)
    {
        auto b = saw (3); clearFx (b); b.p ("fxMode", 0, mode); marks (b, true); b.p ("fxMix1", 0, 1).p ("fxMix2", 0, 1);
        auto t = b.take (S, "fx3_m" + String (mode) + "_both_mix", "Effect mode " + String (mode) + ", a saw on both groups, stereo mix 1 and 2 on: 0.4 s at A2");
        shortNote (t); out.push_back (t);
    }
    // chorus and ensemble on the saw (wet only, group 1, mode 1): how wide, how much the sides differ
    for (int type : { 1, 3 })
        for (auto [speed, depth] : std::vector<std::pair<int, int>> { { 10, 50 }, { 10, 100 }, { 40, 50 }, { 40, 100 } })
        {
            auto b = saw (1); clearFx (b); b.p ("fxMode", 0, 1).p ("mod1Type", 0, type).p ("mod1P1", 0, speed).p ("mod1P2", 0, depth);
            if (type == 1) b.p ("mod1P3", 0, 0);
            auto t = b.take (S, "fx3_width_" + String (type) + "_s" + String (speed) + "_d" + String (depth),
                             String (evk::fxTypeName (false, type)) + ", speed " + String (speed) + ", depth " + String (depth) + ", wet only, a saw at A2: 3 s");
            oneNote (t, 45, 127, 3000, 600); out.push_back (t);
        }
    // the same with the element panned hard left: does the effect spread it to the right?
    for (int type : { 1, 3 })
    {
        auto b = saw (1); clearFx (b); b.p ("elPan", 0, 39).p ("fxMode", 0, 1).p ("mod1Type", 0, type).p ("mod1P1", 0, 10).p ("mod1P2", 0, 50);
        if (type == 1) b.p ("mod1P3", 0, 0);
        auto t = b.take (S, "fx3_left_" + String (type), String (evk::fxTypeName (false, type)) + ", speed 10, depth 50, the element hard left (P8): 3 s");
        oneNote (t, 45, 127, 3000, 600); out.push_back (t);
    }
}

// The tremolo session (0.27.23, "fx4_", about 2 minutes). The earlier takes disagree: a sine at 2 and 8 Hz showed a
// shallow tremolo, a saw at 6 Hz a deep one. These hold everything else fixed and change one thing at a time: speed
// (10, 20, 30, 40, 60) on the same saw, the sound (a sine) at speed 30, depth 50 at speed 30, and the phase setting.
void calibration5 (std::vector<Take>& out)
{
    const String S = "calibration";
    auto trem = [] (bool sine, int speed, int depth, int phase) -> Builder
    {
        Builder b = sine ? fmBase() : wmBase (56);
        b.p ("vVolume", 0, 80).p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("fxMode", 0, 1).p ("fxMix1", 0, 0).p ("fxMix2", 0, 0);
        for (auto u : { "mod2", "rev1", "rev2" }) b.p (String (u) + "Type", 0, 0);
        b.p ("mod1Type", 0, 4).p ("mod1Bal", 0, 100).p ("mod1Lvl", 0, 100).p ("mod1P1", 0, speed).p ("mod1P2", 0, depth).p ("mod1P3", 0, phase);
        return b;
    };
    for (int speed : { 10, 20, 30, 40, 60 })
    {
        auto t = trem (false, speed, 100, 8).take (S, "fx4_saw_s" + String (speed), "Tremolo speed " + String (speed) + ", depth 100, a saw at A2: 3 s");
        oneNote (t, 45, 127, 3000, 500); out.push_back (t);
    }
    {
        auto t = trem (false, 30, 50, 8).take (S, "fx4_saw_s30_d50", "Tremolo speed 30, depth 50, a saw at A2: 3 s");
        oneNote (t, 45, 127, 3000, 500); out.push_back (t);
    }
    for (int speed : { 10, 30 })
    {
        auto t = trem (true, speed, 100, 8).take (S, "fx4_sine_s" + String (speed), "Tremolo speed " + String (speed) + ", depth 100, a sine at A3: 3 s");
        oneNote (t, 69, 127, 3000, 500); out.push_back (t);
    }
    for (int phase : { 0, 16 })
    {
        auto t = trem (false, 30, 100, phase).take (S, "fx4_phase_" + String (phase), "Tremolo speed 30, depth 100, phase setting " + String (phase) + ", a saw at A2: 3 s");
        oneNote (t, 45, 127, 3000, 500); out.push_back (t);
    }
    {   // the sound alone, for the level the tremolo is measured against
        Builder b = wmBase (56);
        b.p ("vVolume", 0, 80).p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("fxMode", 0, 0);
        auto t = b.take (S, "fx4_saw_dry", "No effect, the same saw at A2: 3 s");
        oneNote (t, 45, 127, 3000, 500); out.push_back (t);
        Builder c = fmBase();
        c.p ("vVolume", 0, 80).p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("fxMode", 0, 0);
        auto u = c.take (S, "fx4_sine_dry", "No effect, the same sine at A3: 3 s");
        oneNote (u, 69, 127, 3000, 500); out.push_back (u);
    }
}

// The 0.27.29 session ("drum3_" and "shift_", about 5 minutes; with the outlier voices' element solos, about 9).
// drum3_: on the preset drum sets the looping drum waves die away from the strike, while the Strings wave on a drum
//   key (cal2_drum_release) plays 3 s. Is it the wave, or the key let go? Each wave alone on drum key C1, let go after
//   0.15, 1 and 3 s; and the one-shot Vox Attack at shift 0 and -12 (it ended sooner on the synth than the wave lasts).
// shift_: does key scaling (level, rate, filter) follow the note an element plays after its note shift, or the key?
//   0.27.28 made all of it follow the shifted note; brightness came much closer, level was mixed.
void calibration7 (std::vector<Take>& out)
{
    const String S = "calibration";
    struct W { int wave; const char* name; int shift; };
    for (const W w : { W { 108, "cowbell", 0 }, W { 109, "tambrn", 0 }, W { 104, "hhopen", 0 }, W { 105, "crash", 0 }, W { 106, "ride", 0 },
                       W { 99, "sdroll", 0 }, W { 101, "tom1", 0 }, W { 25, "strings", 0 }, W { 55, "ohattack", 0 }, W { 55, "ohattack_dn12", -12 } })
    {
        Builder b (10);
        b.p ("dSource", 0, 0).p ("dWave", 0, w.wave).p ("dLevel", 0, 127).p ("dShift", 0, w.shift).p ("dAlt", 0, 0);
        auto t = b.take (S, "drum3_" + String (w.name), "Drum key C1 alone, wave " + String (w.wave + 1) + ", shift " + String (w.shift)
                         + ": let go after 0.15, 1 and 3 s, 4 s apart");
        double at = 200;
        for (double hold : { 150.0, 1000.0, 3000.0 }) { t.events.push_back ({ at, noteOn (36, 110) }); t.events.push_back ({ at + hold, noteOff (36) }); at += hold + 4000; }
        t.lengthMs = at; out.push_back (t);
    }
    auto scale = [] (Take& t, int lo)
    {
        double at = 200;
        for (int n = lo; n <= 96; n += 3) { t.events.push_back ({ at, noteOn (n, 127) }); t.events.push_back ({ at + 450, noteOff (n) }); at += 650; }
        t.lengthMs = at + 300;
    };
    for (int sh : { 0, 12 })   // FM operator level scaling: 0 at C1 falling to -64 at C6
    {
        auto b = fmBase().op (1, "Bp1", 36).op (1, "Off1", 0).op (1, "Bp2", 96).op (1, "Off2", -64).op (1, "Bp3", 110).op (1, "Off3", -64)
                         .op (1, "Bp4", 127).op (1, "Off4", -64).p ("elShift", 0, sh);
        auto t = b.take (S, "shift_fmlvl_" + String (sh), "FM level scaling 0 at C1 to -64 at C6, element shift +" + String (sh) + ", notes C1-C6 every 3");
        scale (t, 36); out.push_back (t);
    }
    for (int sh : { 0, 12 })   // sample level scaling, the same shape
    {
        auto b = wmBase (56).p ("sBp1", 0, 36).p ("sOff1", 0, 0).p ("sBp2", 0, 96).p ("sOff2", 0, -64).p ("sBp3", 0, 110).p ("sOff3", 0, -64)
                             .p ("sBp4", 0, 127).p ("sOff4", 0, -64).p ("elShift", 0, sh);
        auto t = b.take (S, "shift_awmlvl_" + String (sh), "Sample level scaling 0 at C1 to -64 at C6, AnlgSaw, element shift +" + String (sh) + ", notes C1-C6 every 3");
        scale (t, 36); out.push_back (t);
    }
    for (int sh : { 0, 12, -12 })   // filter cutoff scaling (as cal2_ks_filter)
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Bp1", 0, 36).p ("sf1Off1", 0, 0).p ("sf1Bp2", 0, 96).p ("sf1Off2", 0, 48)
                             .p ("sf1Bp3", 0, 110).p ("sf1Off3", 0, 48).p ("sf1Bp4", 0, 127).p ("sf1Off4", 0, 48).p ("elShift", 0, sh);
        auto t = b.take (S, "shift_flt_" + String (sh < 0 ? "dn" : sh > 0 ? "up" : "") + String (std::abs (sh)),
                         "Filter cutoff 64, offset 0 at C1 to +48 at C6, AnlgSaw, element shift " + String (sh) + ", notes C2-C6 every 3");
        scale (t, 48); out.push_back (t);
    }
    // filter envelope speed (never measured; 0.27.30 found the synth's filters closing about 3-4 times faster than
    // Evenkeel's on brass, basses and clavis): the cutoff jumps open and falls back at rate 15, 25 or 35, then a release
    for (int r : { 15, 25, 35 })
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 30).p ("sf1Control", 0, 0)
                             .p ("sf1Level0", 0, 63).p ("sf1Rate1", 0, 63).p ("sf1Level1", 0, 63).p ("sf1Rate2", 0, r).p ("sf1Level2", 0, 0)
                             .p ("sf1Rate3", 0, 63).p ("sf1Level3", 0, 0).p ("sf1Rate4", 0, 63).p ("sf1Level4", 0, 0)
                             .p ("sf1Rel1", 0, r).p ("sf1RelLevel1", 0, -40).p ("sf1Rel2", 0, 63).p ("sf1RelLevel2", 0, -40);
        auto t = b.take (S, "fegrate_" + String (r), "Filter envelope: cutoff 30, opens to +63 at once, falls to 0 at rate " + String (r)
                         + ", released at the same rate towards -40; AnlgSaw at A2, held 3 s");
        oneNote (t, 45, 127, 3000, 2000); out.push_back (t);
    }
    // FM brightness ("warmth", 0.27.30): how far one operator's level brightens another (the modulation index scale),
    // operator feedback, and a high-ratio modulator (the synth's own top end and aliasing). All flat envelopes, A3.
    auto pair = [] (int modLevel, int inLevel, int ratio) -> Builder
    {
        Builder b = fmBase();
        b.op (2, "Level", modLevel).op (2, "Coarse", ratio).op (2, "Fine", 0).op (2, "Detune", 0).op (2, "Wave", 0)
         .op (2, "Hold", 0).op (2, "L0", 0).op (2, "Attack", 63).op (2, "L1", 63).op (2, "R2", 63).op (2, "L2", 63)
         .op (2, "R3", 63).op (2, "L3", 63).op (2, "R4", 63).op (2, "L4", 63).op (2, "Release", 50).op (2, "RateScale", 0).op (2, "Vel", 0)
         .op (2, "RateVel", 0).op (2, "Ams", 0).op (2, "Pms", 0).op (2, "Peg", 0).op (2, "Corr", 0)
         .op (2, "In1", 0).op (2, "In2", 0).op (2, "Store", 0).op (2, "AccIn", 0).op (2, "AccKeep", 1)
         .op (1, "In1", 1).op (1, "In1Lvl", inLevel).op (1, "In2", 0).op (1, "Store", 0).op (1, "AccIn", 1).op (1, "AccKeep", 1);
        for (int k = 1; k <= 4; ++k) b.op (2, "Off" + String (k), 0);
        return b;
    };
    for (int lv : { 127, 111, 95, 79 })
    {
        auto t = pair (lv, 7, 1).take (S, "fmwarm_idx_" + String (lv), "FM pair: operator 2 (x1, level " + String (lv) + ") into operator 1, input level 7, A3: 2 s");
        oneNote (t, 69, 127, 2000, 400); out.push_back (t);
    }
    for (int in : { 5, 3 })
    {
        auto t = pair (127, in, 1).take (S, "fmwarm_in_" + String (in), "FM pair: operator 2 (x1, level 127) into operator 1, input level " + String (in) + ", A3: 2 s");
        oneNote (t, 69, 127, 2000, 400); out.push_back (t);
    }
    for (int lv : { 111, 95 })
    {
        auto t = pair (lv, 7, 14).take (S, "fmwarm_r14_" + String (lv), "FM pair: operator 2 (x14, level " + String (lv) + ") into operator 1, input level 7, A3: 2 s");
        oneNote (t, 69, 127, 2000, 400); out.push_back (t);
    }
    for (int fb : { 7, 5, 3 })     // operator 1 feeding back into itself
    {
        auto b = fmBase().op (1, "In1", 6).op (1, "In1Lvl", fb).op (1, "In2", 0).op (1, "Store", 1).op (1, "AccIn", 1).op (1, "AccKeep", 1);
        auto t = b.take (S, "fmwarm_fb_" + String (fb), "Operator 1 with feedback (its own output, path 1) at input level " + String (fb) + ", A3: 2 s");
        oneNote (t, 69, 127, 2000, 400); out.push_back (t);
    }
    // sample element decay speed (only attack and release were measured; decay borrowed the release law): a full level
    // falling to 0 at rates 12-36, held 6 s (0.27.32: Folk 2 Gtr held long fades sooner here than on the synth)
    for (int r : { 12, 18, 24, 30, 36 })
    {
        auto t = wmBase (64).p ("sR2", 0, r).p ("sL2", 0, 0).p ("sR3", 0, 63).p ("sL3", 0, 0)
                             .take (S, "awmdecay_r" + String (r), "Sample decay rate " + String (r) + ": full level falls to 0, held 6 s (wave Tri, A3)");
        oneNote (t, 69, 127, 6000, 500); out.push_back (t);
    }
    for (int sh : { 0, 12 })   // envelope rate scaling: a decaying sine, rate scaling +7 (rate 17: about 1 s to -20 dB at C2)
    {
        auto b = fmBase().op (1, "R2", 17).op (1, "L2", 0).op (1, "R3", 17).op (1, "L3", 0).op (1, "RateScale", 7).p ("elShift", 0, sh);
        auto t = b.take (S, "shift_rate_" + String (sh), "FM sine decaying (rate 17), rate scaling +7, element shift +" + String (sh) + ": C2, C4, C6");
        notesInto (t, { { 200, 2500, 48, 127 }, { 3200, 2500, 72, 127 }, { 6200, 2500, 96, 127 } }, 500);
        out.push_back (t);
    }
}

// The last sound-matching session (0.27.33, "fin_", about 6 minutes; with awmdecay_ and hold, and the voices' vel takes,
// about 12): what is still a guess after everything measured so far.
void calibration8 (std::vector<Take>& out)
{
    const String S = "calibration";
    // effect balance and level: never measured away from 100 (the voices use everything between); stereo mix: how
    // loud the dry group comes back. Rev.Hall 1.8 s on a 30 ms burst and a 1 s note.
    auto hall = [] (int bal, int lvl, int mix) -> Builder
    {
        return wmBase (89).p ("sRR", 0, 63).p ("elOut1", 0, 1).p ("elOut2", 0, 0).p ("vVolume", 0, 80)
                           .p ("fxMode", 0, 1).p ("fxMix1", 0, mix).p ("fxMix2", 0, 0)
                           .p ("rev1Type", 0, 1).p ("rev1Bal", 0, bal).p ("rev1Lvl", 0, lvl).p ("rev1P1", 0, 15).p ("rev1P2", 0, 0).p ("rev1P3", 0, 8)
                           .p ("mod1Type", 0, 0).p ("rev2Type", 0, 0).p ("mod2Type", 0, 0);
    };
    struct BL { int bal, lvl, mix; };
    for (const BL x : { BL { 0, 100, 0 }, BL { 25, 100, 0 }, BL { 50, 100, 0 }, BL { 75, 100, 0 }, BL { 100, 100, 0 }, BL { 100, 50, 0 },
                        BL { 50, 100, 1 }, BL { 100, 100, 1 } })
    {
        auto t = hall (x.bal, x.lvl, x.mix).take (S, "fin_rev_b" + String (x.bal) + "_l" + String (x.lvl) + (x.mix ? "_mix" : ""),
                                                   "Rev.Hall 1.8 s, balance " + String (x.bal) + ", level " + String (x.lvl) + ", stereo mix "
                                                   + (x.mix ? "on" : "off") + ": a 30 ms burst, then a 1 s note");
        notesInto (t, { { 200, 30, 69, 127 }, { 3200, 1000, 69, 127 } }, 3500);
        out.push_back (t);
    }
    // filter envelope from cutoff 64 at moderate levels (+32 falling to 0 at rates 15 and 25): fegrate_ only tried +63
    for (int r : { 15, 25 })
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Control", 0, 0)
                             .p ("sf1Level0", 0, 32).p ("sf1Rate1", 0, 63).p ("sf1Level1", 0, 32).p ("sf1Rate2", 0, r).p ("sf1Level2", 0, 0)
                             .p ("sf1Rate3", 0, 63).p ("sf1Level3", 0, 0).p ("sf1Rate4", 0, 63).p ("sf1Level4", 0, 0);
        auto t = b.take (S, "fin_feg64_r" + String (r), "Filter envelope: cutoff 64, opens to +32 at once, falls to 0 at rate " + String (r) + "; AnlgSaw at A2, 3 s");
        oneNote (t, 45, 127, 3000, 500); out.push_back (t);
    }
    // "envelope + velocity" control: how velocity scales the envelope (a GUESS so far). Envelope held at +24, cutoff 48,
    // velocity sensitivity +7: velocities 1, 32, 64, 96, 127
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 48).p ("sf1Control", 0, 2).p ("sFilterVel", 0, 7)
                             .p ("sf1Level0", 0, 24).p ("sf1Rate1", 0, 63).p ("sf1Level1", 0, 24).p ("sf1Rate2", 0, 63).p ("sf1Level2", 0, 24)
                             .p ("sf1Rate3", 0, 63).p ("sf1Level3", 0, 24).p ("sf1Rate4", 0, 63).p ("sf1Level4", 0, 24);
        auto t = b.take (S, "fin_fegvel", "Filter 'envelope + velocity': envelope held at +24, cutoff 48, sensitivity +7; AnlgSaw A2 at velocities 1, 32, 64, 96, 127");
        double at = 200;
        for (int v : { 1, 32, 64, 96, 127 }) { t.events.push_back ({ at, noteOn (45, v) }); t.events.push_back ({ at + 800, noteOff (45) }); at += 1200; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    // every preset wave on a drum key at shift 0 (Strings and Vox Attack sounded higher there than at C3): two drum sets,
    // waves 1-61 and 62-112 on keys C1 upwards, each key struck 0.25 s, 0.45 s apart
    for (int half = 0; half < 2; ++half)
    {
        Builder b (10);
        const int first = half * 61, count = half == 0 ? 61 : 51;
        for (int k = 0; k < count; ++k)
            b.p ("dSource", k, 0).p ("dWave", k, first + k).p ("dLevel", k, 127).p ("dShift", k, 0).p ("dAlt", k, 0);
        auto t = b.take (S, "fin_drumpitch_" + String (half + 1), "Drum keys C1 up playing preset waves " + String (first + 1) + "-" + String (first + count)
                         + " at shift 0, each struck 0.25 s");
        double at = 200;
        for (int k = 0; k < count; ++k) { t.events.push_back ({ at, noteOn (36 + k, 110) }); t.events.push_back ({ at + 250, noteOff (36 + k) }); at += 450; }
        t.lengthMs = at + 1500; out.push_back (t);
    }
}

// The layering session (0.27.25, "layer_", about 1 minute): do identical or nearly identical elements add up in step
// (6 dB louder for two) or not, and how do slightly detuned copies start? Sync Bass (two identical sample elements and
// two detuned 1 step either way) comes out much louder here than on the synth. Effects off, everything centred.
void calibration6 (std::vector<Take>& out)
{
    const String S = "calibration";
    auto prep = [] (Builder& b, int els)
    {
        b.p ("vVolume", 0, 80).p ("fxMode", 0, 0);
        for (int e = 0; e < els; ++e) b.p ("elPan", e, 32).p ("elOut1", e, 1).p ("elOut2", e, 0).p ("elDetune", e, 0).p ("elementLevel", e, 127);
    };
    auto add = [&] (Builder b, const String& name, const String& desc, int note)
    {
        auto t = b.take (S, name, desc + ": 3 s");
        oneNote (t, note, 127, 3000, 500); out.push_back (t);
    };
    { Builder b = wmBase (26, 0, 5); prep (b, 1); add (b, "layer_awm_1", "One sample element, AnlgBass, at C3", 60); }
    { Builder b = wmBase (26, 0, 6); prep (b, 2); add (b, "layer_awm_2same", "Two identical sample elements, AnlgBass, at C3", 60); }
    { Builder b = wmBase (26, 0, 6); prep (b, 2); b.p ("elDetune", 0, 1).p ("elDetune", 1, -1); add (b, "layer_awm_2det", "Two sample elements, AnlgBass, detune +1 and -1, at C3", 60); }
    { Builder b = wmBase (26, 0, 7); prep (b, 4); b.p ("elDetune", 2, 1).p ("elDetune", 3, -1);
      add (b, "layer_awm_4", "Four sample elements, AnlgBass, two identical and two detuned +1/-1 (as Sync Bass), at C3", 60); }
    { Builder b = wmBase (56, 0, 5); prep (b, 1); add (b, "layer_saw_1", "One sample element, AnlgSaw 1, at C3", 60); }
    { Builder b = wmBase (56, 0, 6); prep (b, 2); add (b, "layer_saw_2same", "Two identical sample elements, AnlgSaw 1, at C3", 60); }
    { Builder b = fmBase (3); prep (b, 1); add (b, "layer_fm_1", "One FM element (a sine), at A3", 69); }
    { Builder b = fmBase (4); prep (b, 2); add (b, "layer_fm_2same", "Two identical FM elements (sines), at A3", 69); }
    { Builder b = fmBase (4); prep (b, 2); b.p ("elDetune", 0, 1).p ("elDetune", 1, -1); add (b, "layer_fm_2det", "Two FM elements (sines), detune +1 and -1, at A3", 69); }
}

// The second calibration (0.27.13, "cal2_"): what Evenkeel still guesses that a test voice can show. Recorded with
// collect2.sh (or ./capture.sh --only calibration --takes cal2_), about 4 minutes.
void calibration2 (std::vector<Take>& out)
{
    const String S = "calibration";
    const int vels[] = { 1, 32, 64, 96, 127 };
    // rate velocity at full sensitivity, both directions (0.27.8 showed none at sensitivity 0)
    for (int sens : { 7, -7 })
    {
        auto t = fmBase().op (1, "Attack", 30).op (1, "RateVel", 1).op (1, "Vel", sens).p ("vVolume", 0, 64)
                     .take (S, "cal2_ratevel_" + String (sens), "FM rate velocity on, velocity sensitivity " + String (sens) + " (attack 30): velocities 1,32,64,96,127");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (69, v) }); t.events.push_back ({ at + 1500, noteOff (69) }); at += 2000; }
        t.lengthMs = at + 500; out.push_back (t);
    }
    // filter velocity sensitivity: how far velocity moves the cutoff, under "envelope" and "envelope + velocity"
    for (int ctl : { 0, 2 })
        for (int v : { 1, 64, 127 })
        {
            auto t = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Control", 0, ctl).p ("sFilterVel", 0, 7)
                         .take (S, "cal2_fvel_c" + String (ctl) + "_v" + String (v), "Filter velocity sensitivity 7, moved by " + String (ctl == 0 ? "envelope" : "envelope + velocity") + ", cutoff 64, velocity " + String (v));
            oneNote (t, 45, v, 1500, 300); out.push_back (t);
        }
    // the filter moved by the LFO at full depth: a slow square wave, so the cutoff sits at each end for a while
    {
        auto t = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Control", 0, 1).p ("sLfoWave", 0, 3).p ("sLfoSpeed", 0, 10)
                     .p ("sLfoFmd", 0, 127).p ("sFilterLfo", 0, 7)
                     .take (S, "cal2_filter_lfo", "Filter moved by the LFO, full depth, slow square wave, cutoff 64: a 6 s note");
        oneNote (t, 45, 127, 6000, 300); out.push_back (t);
    }
    // the sample elements' pitch envelope range (Evenkeel guesses 2, 1, 1/2 octaves, and stored 0 as 2)
    for (int range = 0; range <= 3; ++range)
    {
        auto b = wmBase (56).p ("sPegRange", 0, range);
        for (auto id : { "sPegL0", "sPegL1", "sPegL2", "sPegL3", "sPegRL" }) b.p (id, 0, 63);
        for (auto id : { "sPegR1", "sPegR2", "sPegR3", "sPegRR" }) b.p (id, 0, 63);
        auto t = b.take (S, "cal2_awm_pegrange_" + String (range), "Sample pitch envelope held at +63, range " + String (range));
        oneNote (t, 69, 127, 1500, 300); out.push_back (t);
    }
    // pitch envelope velocity switch: does velocity scale the range?
    for (int v : { 32, 127 })
    {
        auto b = fmBase();
        for (auto id : { "pegL0", "pegL1", "pegL2", "pegL3", "pegRL" }) b.p (id, 0, 63);
        for (auto id : { "pegR1", "pegR2", "pegR3", "pegRR" }) b.p (id, 0, 63);
        auto t = b.p ("pegRange", 0, 1).p ("pegVel", 0, 1).op (1, "Peg", 1)
                     .take (S, "cal2_pegvel_v" + String (v), "Pitch envelope held at +63, range 1, velocity switch on, velocity " + String (v));
        oneNote (t, 69, v, 1500, 300); out.push_back (t);
    }
    // pan by note number and by velocity (preset pans 56 "Note wide" and 60 "Vel wide"; elPan counts the 32 internal pans first, so P-n is 31 + n)
    {
        auto t = fmBase().p ("elPan", 0, 31 + 56).take (S, "cal2_pan_note", "Element pan memory 56 (Note wide): notes 36, 48, 60, 72, 84, 96");
        double at = 200;
        for (int n : { 36, 48, 60, 72, 84, 96 }) { t.events.push_back ({ at, noteOn (n, 127) }); t.events.push_back ({ at + 800, noteOff (n) }); at += 1200; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    {
        auto t = fmBase().p ("elPan", 0, 31 + 60).take (S, "cal2_pan_vel", "Element pan memory 60 (Vel wide): A3 at velocities 1,32,64,96,127");
        double at = 200;
        for (int v : vels) { t.events.push_back ({ at, noteOn (69, v) }); t.events.push_back ({ at + 800, noteOff (69) }); at += 1200; }
        t.lengthMs = at + 300; out.push_back (t);
    }
    // the sub LFO's delay and decay times (Evenkeel guesses 0-5 s, squared)
    for (int mode : { 0, 1 })
        for (int time : { 30, 60, 99 })
        {
            auto t = fmBase().p ("subSpeed", 0, 64).p ("subWave", 0, 0).p ("subPmd", 0, 127).p ("subMode", 0, mode).p ("subTime", 0, time).op (1, "Pms", 7)
                         .take (S, "cal2_sub_" + String (mode == 0 ? "delay_" : "decay_") + String (time), "Sub LFO " + String (mode == 0 ? "delay" : "decay") + " time " + String (time) + ", full pitch depth: a 7 s note");
            oneNote (t, 69, 127, 7000, 300); out.push_back (t);
        }
    // voice volume (Evenkeel guesses the square law of MIDI volume)
    for (int vol : { 127, 100, 80, 64, 48, 32, 16 })
    {
        auto t = fmBase().p ("vVolume", 0, vol).take (S, "cal2_vvol_" + String (vol), "Voice volume " + String (vol));
        oneNote (t, 69, 127, 1000, 300); out.push_back (t);
    }
    // key scaling between breakpoints: one plain element, breakpoints at C1 and C6, a note every 3 semitones C1-C6.
    // Evenkeel draws a straight line between breakpoints (GUESS); these show the synth's own shape and offset scale.
    auto scaleNotes = [] (Take& t)
    {
        double at = 200;
        for (int n = 36; n <= 96; n += 3) { t.events.push_back ({ at, noteOn (n, 127) }); t.events.push_back ({ at + 450, noteOff (n) }); at += 650; }
        t.lengthMs = at + 300;
    };
    for (int dir : { -1, 1 })      // level falling (0 -> -64) and rising (-64 -> 0) across the keyboard
    {
        const int a = dir < 0 ? 0 : -64, z = dir < 0 ? -64 : 0;
        auto b = fmBase().op (1, "Bp1", 36).op (1, "Off1", a).op (1, "Bp2", 96).op (1, "Off2", z).op (1, "Bp3", 110).op (1, "Off3", z)
                         .op (1, "Bp4", 127).op (1, "Off4", z);
        auto t = b.take (S, String ("cal2_ks_fm_") + (dir < 0 ? "down" : "up"), "FM operator level scaling: offset " + String (a) + " at C1 to "
                         + String (z) + " at C6, notes C1-C6 every 3 semitones");
        scaleNotes (t); out.push_back (t);
    }
    {
        auto b = wmBase (56).p ("sBp1", 0, 36).p ("sOff1", 0, 0).p ("sBp2", 0, 96).p ("sOff2", 0, -64).p ("sBp3", 0, 110).p ("sOff3", 0, -64)
                             .p ("sBp4", 0, 127).p ("sOff4", 0, -64);
        auto t = b.take (S, "cal2_ks_awm", "Sample element level scaling: offset 0 at C1 to -64 at C6, notes C1-C6 every 3 semitones");
        scaleNotes (t); out.push_back (t);
    }
    {
        auto b = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 64).p ("sf1Bp1", 0, 36).p ("sf1Off1", 0, 0).p ("sf1Bp2", 0, 96).p ("sf1Off2", 0, 48)
                             .p ("sf1Bp3", 0, 110).p ("sf1Off3", 0, 48).p ("sf1Bp4", 0, 127).p ("sf1Off4", 0, 48);
        auto t = b.take (S, "cal2_ks_filter", "Filter cutoff scaling: cutoff 64, offset 0 at C1 to +48 at C6, notes C1-C6 every 3 semitones");
        scaleNotes (t); out.push_back (t);
    }
    // drum keys with a looping wave (Strings) let go after 0.3, 1 and 3 s: does the synth cut, fade or keep playing?
    {
        Builder b (10);
        b.p ("dSource", 0, 0).p ("dWave", 0, 25).p ("dLevel", 0, 127).p ("dShift", 0, 0).p ("dAlt", 0, 0);
        auto t = b.take (S, "cal2_drum_release", "Drum key C1 playing the Strings wave (looping), let go after 0.3, 1 and 3 s, 4 s apart");
        double at = 200;
        for (double hold : { 300.0, 1000.0, 3000.0 }) { t.events.push_back ({ at, noteOn (36, 127) }); t.events.push_back ({ at + hold, noteOff (36) }); at += hold + 4000; }
        t.lengthMs = at; out.push_back (t);
    }
    {   // the same two keys in one alternate group: does the second hit cut the first, and how fast?
        Builder b (10);
        b.p ("dSource", 0, 0).p ("dWave", 0, 25).p ("dLevel", 0, 127).p ("dShift", 0, 0).p ("dAlt", 0, 1);
        b.p ("dSource", 1, 0).p ("dWave", 1, 25).p ("dLevel", 1, 127).p ("dShift", 1, 7).p ("dAlt", 1, 1);
        auto t = b.take (S, "cal2_drum_alt", "Drum keys C1 and C#1, both Strings in one alternate group: C1 held, C#1 struck 1 s later");
        t.events.push_back ({ 200, noteOn (36, 127) }); t.events.push_back ({ 1200, noteOn (37, 127) });
        t.events.push_back ({ 1400, noteOff (37) }); t.events.push_back ({ 3200, noteOff (36) });
        t.lengthMs = 7000; out.push_back (t);
    }
    // the brightness controller: mod wheel (CC 1) to cutoff at full depth, wheel at 0, 64, 127
    for (int w : { 0, 64, 127 })
    {
        auto t = wmBase (56).p ("sf1Type", 0, 1).p ("sf1Cutoff", 0, 40).p ("vCutoffSrc", 0, 1).p ("vCutoffAmt", 0, 127)
                     .take (S, "cal2_ctrl_cutoff_" + String (w), "Mod wheel to cutoff, full depth, cutoff 40, wheel " + String (w));
        t.events.push_back ({ 50, cc (1, w) });
        t.events.push_back ({ 200, noteOn (45, 127) }); t.events.push_back ({ 1700, noteOff (45) });
        t.events.push_back ({ 1900, cc (1, 0) });
        t.lengthMs = 2200; out.push_back (t);
    }
}

// ---------------------------------------------------------------- waves
void waves (std::vector<Take>& out, bool everyOctave, bool presets, const String& cardName, int cardWaves)
{
    std::vector<int> notes;
    for (int n = everyOctave ? 36 : 30; n <= 96; n += everyOctave ? 12 : 6) notes.push_back (n);
    auto add = [&] (int source, int count, const String& prefix)
    {
        const String section = source == 0 ? String ("waves") : "waves card " + File::createLegalFileName (cardName);
        for (int w = 0; w < count; ++w)
        {
            const String name = source == 0 ? String (evk::presetWaveName (w + 1)) : cardName + " wave " + String (w + 1);
            auto b = wmBase (w, source);
            for (int n : notes)
            {
                auto t = b.take (section, prefix + String (w + 1).paddedLeft ('0', 3) + " " + File::createLegalFileName (name) + " " + yamahaNote (n),
                                                   name + " (" + (source == 0 ? "preset" : "card") + " wave " + String (w + 1) + ") at " + yamahaNote (n) + ", velocity 127");
                t.settings.getDynamicObject()->setProperty ("note", n);
                t.mono = true;
                oneNote (t, n, 127, 2500, 1200);
                if (n != notes.front()) t.sysex.clear();     // same voice for the wave's other notes
                out.push_back (t);
            }
        }
    };
    if (presets) add (0, 112, "P");
    if (cardWaves > 0) add (1, cardWaves, "C");
}

// ---------------------------------------------------------------- a disk's voices
// Voices from a disk file, or from a SysEx file of voice bulk dumps (sent from the synth, or exported by Evenkeel):
// those are put into a copy of Evenkeel's bank and only the voices the dump held are played.
void diskVoices (std::vector<Take>& out, const File& f)
{
    auto disk = std::make_shared<evk::DiskImage>();
    std::string err;
    std::vector<bool> play (64, true);
    if (f.hasFileExtension ("syx;mid"))
    {
        MemoryBlock mb;
        f.loadFileAsData (mb);
        const std::vector<uint8_t> data ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
        if (! evk::DiskImage::parse (evk::bank::make(), *disk, err)) { std::cout << "  " << err << "\n"; return; }
        std::vector<std::string> problems;
        const auto got = evk::parseVoiceDumps (data, disk.get(), problems, 63);
        if (got.empty()) { std::cout << "  " << f.getFileName() << " holds no voices" << (problems.empty() ? String() : ": " + String (problems[0])) << "\n"; return; }
        evk::storeVoices (*disk, got);
        play.assign (64, false);
        for (const auto& v : got) play[(size_t) (v.slot < 0 ? 63 : v.slot)] = true;
        std::cout << "  " << f.getFileName() << ": " << (int) got.size() << " voices\n";
    }
    else if (! evk::DiskImage::load (f.getFullPathName().toStdString(), *disk, err)) { std::cout << "  can't read " << f.getFileName() << ": " << err << "\n"; return; }
    const String section = "voices " + File::createLegalFileName (f.getFileNameWithoutExtension());
    for (int k = 0; k < (int) disk->voices.size(); ++k)
    {
        if (! play[(size_t) k]) continue;
        const auto& v = disk->voices[(size_t) k];
        if (! v.decoded || String (v.name).trim().isEmpty()) continue;
        Take t;
        t.section = section;
        t.name = String (k + 1).paddedLeft ('0', 2) + " " + File::createLegalFileName (String (v.name).trim());
        t.description = "Voice " + String (evk::slotName (k)) + " \"" + String (v.name).trim() + "\" (" + String (v.modeName) + ") from " + f.getFileName();
        std::string reason;
        if (! evk::voiceToSysEx (*disk, k, true, t.sysex, reason)) { std::cout << "  skipping " << t.name << ": " << reason << "\n"; continue; }
        DynamicObject::Ptr o = new DynamicObject();
        o->setProperty ("disk", f.getFileName()); o->setProperty ("voice", k + 1); o->setProperty ("name", String (v.name));
        // what the voice takes from the synth's own memory rather than its own data: internal pan memories (I1-I32) and
        // internal micro tunings. Without loading the disk on the synth, those are whatever the synth holds.
        {
            StringArray uses;
            auto get = [&] (const char* id, int el, int& value) { const int i = evk::findParam (id); return i >= 0 && evk::getParam (*disk, k, el, evk::allParams()[(size_t) i], value); };
            int micro = 0;
            bool microOn = false;
            for (int e = 0; e < (int) v.elements.size(); ++e)
            {
                int pan = 32, on = 0;
                if (get ("elPan", e, pan) && pan < 32) uses.addIfNotAlreadyThere ("internal pan memory I" + String (pan + 1));
                if (get ("elMicro", e, on) && on) microOn = true;
            }
            if (microOn && get ("vMicro", 0, micro) && micro < 2) uses.add ("internal micro tuning " + String (micro + 1));
            o->setProperty ("usesSynthMemory", uses.joinIntoString (", "));
        }
        t.settings = var (o.get());
        t.disk = disk; t.voiceIndex = k;
        if (v.isDrumSet)
        {
            double at = 200;
            for (int n = 36; n <= 96; ++n) { t.events.push_back ({ at, noteOn (n, 110) }); t.events.push_back ({ at + 150, noteOff (n) }); at += 350; }
            t.lengthMs = at + 1500;
        }
        else
            notesInto (t, { { 200, 1500, 48, 100 }, { 2700, 1500, 60, 100 }, { 5200, 1500, 72, 100 }, { 7700, 1500, 84, 100 },
                            { 10200, 1500, 60, 40 }, { 12700, 2500, 60, 100 }, { 12700, 2500, 64, 100 }, { 12700, 2500, 67, 100 } }, 2500);
        out.push_back (t);
        // a few voices held long ("hold"): one note held 6 s, then 3 s to let it ring out (0.27.32)
        static const StringArray holdNames { "Folk 2 Gtr", "Folk 1 Gtr", "GrandPiano", "Gut Guitar", "SingleCoil", "JazzGuitar", "Dyno E.Pno", "Harp" };
        if (! v.isDrumSet && holdNames.contains (String (v.name).trim()))
        {
            Take u = t;
            u.name = "hold " + t.name;
            u.description = t.description + ", C3 held 6 s";
            u.events.clear();
            notesInto (u, { { 200, 6000, 60, 100 } }, 3000);
            out.push_back (u);
        }
        // velocity ("vel"): middle C at velocities 20, 50, 80, 110 and 127 (the voices only had 40 and 100; 0.27.33)
        static const StringArray velNames { "GrandPiano", "Dyno E.Pno", "Anna Brass", "Star Brass", "TightClavi", "Folk 2 Gtr", "Mini Bass", "Pick Bass" };
        if (! v.isDrumSet && velNames.contains (String (v.name).trim()))
        {
            Take u = t;
            u.name = "vel " + t.name;
            u.description = t.description + ", C3 at velocities 20, 50, 80, 110, 127";
            u.events.clear();
            notesInto (u, { { 200, 1200, 60, 20 }, { 2200, 1200, 60, 50 }, { 4200, 1200, 60, 80 }, { 6200, 1200, 60, 110 }, { 8200, 1200, 60, 127 } }, 2000);
            out.push_back (u);
        }
        // the outliers, each element alone ("solo"): the other elements' levels set to 0, a short run of notes
        static const StringArray soloNames { "Celesta", "Pipe Organ", "SingleCoil", "Syren Song", "Keytar", "Ravi Clavi",
                                             "FingerBass", "Bop Organ", "Wet Clavi", "DigiSwpBrs" };
        if (! v.isDrumSet && v.elements.size() > 1 && soloNames.contains (String (v.name).trim()))
            for (int e = 0; e < (int) v.elements.size(); ++e)
            {
                if (v.elements[(size_t) e].sw.level == 0) continue;     // a silent element: nothing to hear alone
                auto solo = std::make_shared<evk::DiskImage> (*disk);
                const int li = evk::findParam ("elementLevel");
                bool ok = li >= 0;
                for (int o = 0; o < (int) v.elements.size() && ok; ++o)
                    if (o != e) ok = evk::setParam (*solo, k, o, evk::allParams()[(size_t) li], 0);
                if (! ok) { std::cout << "  can't solo " << t.name << " element " << (e + 1) << "\n"; continue; }
                solo->reparseVoice (k);
                Take u;
                u.section = section;
                u.name = "solo " + t.name + " el" + String (e + 1);
                u.description = t.description + ", element " + String (e + 1) + " alone (" + String (v.elements[(size_t) e].type == evk::Element::Type::FM ? "FM" : "sample") + ")";
                if (! evk::voiceToSysEx (*solo, k, true, u.sysex, reason)) { std::cout << "  skipping " << u.name << ": " << reason << "\n"; continue; }
                u.settings = t.settings;
                u.disk = solo; u.voiceIndex = k;
                notesInto (u, { { 200, 1500, 48, 100 }, { 2700, 1500, 60, 100 }, { 5200, 1500, 72, 100 }, { 7700, 1500, 60, 40 } }, 2000);
                out.push_back (u);
            }
    }
}

// ---------------------------------------------------------------- recording
struct Recorder : public AudioIODeviceCallback, public MidiInputCallback
{
    MidiOutput* midiOut = nullptr;
    double sampleRate = 48000;
    int channels = 2, firstInput = 0;

    // the take running now (set by the main thread, read by the audio thread)
    std::atomic<bool> running { false };
    std::vector<std::pair<int64, std::vector<uint8_t>>> events;    // (sample, message)
    std::vector<int64> sentAt;
    size_t nextEvent = 0;
    AudioBuffer<float> buffer;
    int64 length = 0, pos = 0;
    WaitableEvent finished;
    float peak = 0;
    std::atomic<float> livePeak { 0 };

    // MIDI from the synth (the song section)
    CriticalSection midiLock;
    std::vector<std::pair<double, std::vector<uint8_t>>> midiIn;
    std::atomic<bool> listening { false };
    double midiT0 = 0;

    void audioDeviceAboutToStart (AudioIODevice* d) override { sampleRate = d->getCurrentSampleRate(); }
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                           const AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c) if (out[c] != nullptr) FloatVectorOperations::clear (out[c], n);
        for (int c = 0; c < channels; ++c)          // the live level, for --monitor
        {
            const int src = jmin (firstInput + c, numIn - 1);
            if (src >= 0 && in[src] != nullptr)
            {
                const float p = jmax (FloatVectorOperations::findMaximum (in[src], n), -FloatVectorOperations::findMinimum (in[src], n));
                if (p > livePeak.load()) livePeak = p;
            }
        }
        if (! running.load()) return;
        while (nextEvent < events.size() && events[nextEvent].first < pos + n)
        {
            const auto& m = events[nextEvent].second;
            if (midiOut != nullptr) midiOut->sendMessageNow (MidiMessage (m.data(), (int) m.size()));
            sentAt[nextEvent] = pos;
            ++nextEvent;
        }
        const int count = (int) jmin<int64> (n, length - pos);
        for (int c = 0; c < channels; ++c)
        {
            const int src = jmin (firstInput + c, numIn - 1);
            if (src >= 0 && in[src] != nullptr && count > 0)
            {
                buffer.copyFrom (c, (int) pos, in[src], count);
                peak = jmax (peak, FloatVectorOperations::findMaximum (in[src], count), -FloatVectorOperations::findMinimum (in[src], count));
            }
        }
        pos += jmax (0, count);
        if (pos >= length) { running = false; finished.signal(); }
    }
    void handleIncomingMidiMessage (MidiInput*, const MidiMessage& m) override
    {
        if (! listening.load() || (m.getRawDataSize() == 1 && m.getRawData()[0] == 0xFE)) return;
        const ScopedLock sl (midiLock);
        midiIn.push_back ({ Time::getMillisecondCounterHiRes() - midiT0, std::vector<uint8_t> (m.getRawData(), m.getRawData() + m.getRawDataSize()) });
    }

    // runs one take: sends `t`'s events at their times and records `t.lengthMs` of audio
    bool run (const Take& t)
    {
        events.clear();
        for (const auto& e : t.events) events.push_back ({ (int64) std::llround (e.ms * 0.001 * sampleRate), e.bytes });
        sentAt.assign (events.size(), -1);
        nextEvent = 0; pos = 0; peak = 0;
        length = (int64) std::llround (t.lengthMs * 0.001 * sampleRate);
        buffer.setSize (channels, (int) length);
        buffer.clear();
        finished.reset();
        running = true;
        return finished.wait ((int) t.lengthMs + 10000);
    }
};

void sendSysEx (MidiOutput* out, const std::vector<uint8_t>& sx)
{
    if (out == nullptr || sx.size() < 3) return;
    out->sendMessageNow (MidiMessage::createSysExMessage (sx.data() + 1, (int) sx.size() - 2));
    // the cable carries 3125 bytes a second; then give the synth time to take the voice in
    Thread::sleep ((int) (sx.size() * 1000 / 3125) + 400);
}

void allOff (MidiOutput* out)
{
    if (out == nullptr) return;
    out->sendMessageNow (MidiMessage::allNotesOff (kChannel));
    out->sendMessageNow (MidiMessage::controllerEvent (kChannel, 121, 0));
    out->sendMessageNow (MidiMessage::controllerEvent (kChannel, 7, 127));
    out->sendMessageNow (MidiMessage::pitchWheel (kChannel, 8192));
}

bool writeAudio (const File& f, const AudioBuffer<float>& b, double sr, bool mono, int bits)
{
    f.getParentDirectory().createDirectory();
    AudioBuffer<float> outBuf (mono ? 1 : b.getNumChannels(), b.getNumSamples());
    if (mono)
    {
        outBuf.copyFrom (0, 0, b, 0, 0, b.getNumSamples());
        if (b.getNumChannels() > 1) { outBuf.addFrom (0, 0, b, 1, 0, b.getNumSamples()); outBuf.applyGain (0.5f); }
    }
    else outBuf.makeCopyOf (b);
    f.deleteFile();
    FlacAudioFormat flac;
    std::unique_ptr<OutputStream> os (new FileOutputStream (f));
    std::unique_ptr<AudioFormatWriter> w (flac.createWriterFor (os.get(), sr, (unsigned) outBuf.getNumChannels(), bits, {}, 0));
    if (w == nullptr) return false;
    os.release();
    return w->writeFromAudioSampleBuffer (outBuf, 0, outBuf.getNumSamples());
}

String hex (const std::vector<uint8_t>& b) { return String::toHexString (b.data(), (int) b.size(), 1).toUpperCase(); }

var takeManifest (const Take& t, const String& file, const std::vector<int64>& sentAt, double sr)
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("file", file);
    o->setProperty ("section", t.section);
    o->setProperty ("name", t.name);
    o->setProperty ("description", t.description);
    o->setProperty ("settings", t.settings);
    o->setProperty ("lengthMs", t.lengthMs);
    o->setProperty ("sampleRate", sr);
    o->setProperty ("voiceSent", ! t.sysex.empty());
    Array<var> evs;
    for (size_t i = 0; i < t.events.size(); ++i)
    {
        DynamicObject::Ptr e = new DynamicObject();
        e->setProperty ("ms", t.events[i].ms);
        e->setProperty ("midi", hex (t.events[i].bytes));
        if (i < sentAt.size()) e->setProperty ("sentAtSample", (int64) sentAt[i]);
        evs.add (var (e.get()));
    }
    o->setProperty ("events", evs);
    return var (o.get());
}

// Says whether a dump arrived whole. Each Yamaha bulk message says its own length (F0 43 0n ID <count MSB, LSB> ...
// checksum F7) and ends with a checksum; only those are judged. A message that doesn't add up is named by its header
// ("LM  8101VC" a voice ...), so a damaged voice can be told from an odd system message.
static void checkDump (const std::vector<uint8_t>& data)
{
    StringArray damaged;
    int judged = 0, damagedVoices = 0;
    for (size_t i = 0; i < data.size(); ++i)
    {
        if (data[i] != 0xF0) continue;
        size_t e = i + 1;
        while (e < data.size() && data[e] != 0xF7) ++e;
        const size_t len = e < data.size() ? e - i + 1 : e - i;
        const bool bulk = len > 8 && data[i + 1] == 0x43 && (data[i + 2] & 0xF0) == 0x00;
        if (bulk)
        {
            ++judged;
            const size_t said = (size_t) ((data[i + 4] << 7) | data[i + 5]) + 8;
            int sum = 0;
            for (size_t b = i + 6; b + 1 < i + len; ++b) sum += data[b];   // the data and the checksum: 0 mod 128
            bool lengthOk = said == len, sumOk = (sum & 0x7F) == 0;
            if (! lengthOk)
            {
                // the song (LM  KSEQ) comes as one message of several blocks, each with its own count and
                // checksum: fine when every block adds up and they end at F7
                size_t q = i + 4;
                bool blocksOk = true;
                int blocks = 0;
                while (blocksOk && q + 2 < i + len - 1)
                {
                    const size_t cnt = (size_t) ((data[q] << 7) | data[q + 1]);
                    if (q + 2 + cnt >= i + len) { blocksOk = false; break; }
                    int bs = 0;
                    for (size_t b = q + 2; b <= q + 2 + cnt; ++b) bs += data[b];
                    blocksOk = (bs & 0x7F) == 0;
                    q += 2 + cnt + 1;
                    ++blocks;
                }
                if (blocksOk && blocks > 1 && q == i + len - 1) lengthOk = sumOk = true;
            }
            if (! lengthOk || ! sumOk)
            {
                String header;
                for (size_t b = i + 6; b < i + 16 && b < i + len; ++b) header << (data[b] >= 32 && data[b] < 127 ? (char) data[b] : '.');
                damagedVoices += header == "LM  8101VC";
                damaged.add ("\"" + header + "\" (" + String ((int) len) + " bytes, it says " + String ((int) said)
                             + (sumOk ? "" : ", checksum wrong") + ")");
            }
        }
        i = e;
    }
    if (! damaged.isEmpty())
    {
        std::cout << "! " << damaged.size() << " of " << judged << " bulk messages don't add up: " << damaged.joinIntoString ("; ") << "\n";
        std::cout << (damagedVoices > 0 ? "  Some are voices: the MIDI connection is losing data. Try another cable or port, then dump again.\n"
                                        : "  None of them is a voice, so the voices are fine. (The file keeps everything as it arrived.)\n");
    }
}

// ---------------------------------------------------------------- dry run: Evenkeel renders each take
static String gDryWaveFolder;      // --waves FOLDER (dry run): a sample folder on top of the wave ROM, as in the app

AudioBuffer<float> renderWithEvenkeel (const Take& t, double sr)
{
    static auto bank = [] {
        std::shared_ptr<const evk::WaveBank> b = evk::WaveBank::standard();
        if (gDryWaveFolder.isNotEmpty())
        {
            auto own = std::make_shared<evk::WaveBank> (*b);
            std::string report;
            own->loadFolder (gDryWaveFolder.toStdString(), report);
            std::cout << "Wave folder: " << report << "\n";
            b = own;
        }
        return b;
    }();
    const evk::Voice& v = t.disk->voices[(size_t) t.voiceIndex];
    evk::FmSynth s; s.setSampleRate (sr); s.setWaveBank (bank.get()); s.setVoice (&v);
    evk::EffectRack fx; fx.prepare (sr, 256); fx.set (v.effects);
    const int total = (int) std::llround (t.lengthMs * 0.001 * sr);
    AudioBuffer<float> out (2, total);
    out.clear();
    std::vector<float> g (4 * 256), o (4 * 256);
    size_t next = 0;
    for (int p = 0; p < total; p += 256)
    {
        const int n = jmin (256, total - p);
        while (next < t.events.size() && t.events[next].ms * 0.001 * sr < p + n)
        {
            const auto& m = t.events[next].bytes;
            const int st = m[0] & 0xF0;
            if (st == 0x90 && m[2] > 0) s.noteOn (m[1], m[2]);
            else if (st == 0x80 || st == 0x90) s.noteOff (m[1]);
            else if (st == 0xB0) s.controller (m[1], m[2]);
            ++next;
        }
        std::fill (g.begin(), g.end(), 0.f);
        float* bus[4] = { g.data(), g.data() + 256, g.data() + 512, g.data() + 768 };
        s.render (bus, n);
        fx.process (bus, o.data(), o.data() + 256, o.data() + 512, o.data() + 768, n);
        for (int i = 0; i < n; ++i)
        {
            out.setSample (0, p + i, o[(size_t) i] + o[(size_t) (512 + i)]);
            out.setSample (1, p + i, o[(size_t) (256 + i)] + o[(size_t) (768 + i)]);
        }
    }
    return out;
}

// ---------------------------------------------------------------- console helpers
String ask (const String& prompt)
{
    std::cout << prompt << std::flush;
    std::string line;
    if (! std::getline (std::cin, line)) return {};
    return String (line).trim();
}
int pick (const String& what, const StringArray& items, int preferred = 0)
{
    if (items.isEmpty()) return -1;
    std::cout << "\n" << what << ":\n";
    for (int i = 0; i < items.size(); ++i) std::cout << "  " << (i + 1) << ". " << items[i] << "\n";
    for (;;)
    {
        const auto a = ask ("Number [" + String (preferred + 1) + "]: ");
        if (a.isEmpty()) return preferred;
        const int n = a.getIntValue();
        if (n >= 1 && n <= items.size()) return n - 1;
    }
}
String minutes (double ms) { const int m = (int) std::ceil (ms / 60000.0); return String (m) + (m == 1 ? " minute" : " minutes"); }
double planMs (const std::vector<Take>& takes)
{
    double ms = 0;
    for (const auto& t : takes) ms += t.lengthMs + (t.sysex.empty() ? 150 : (double) t.sysex.size() * 1000 / 3125 + 450);
    return ms;
}

// One zip per section, split into parts of at most about 90 MB so each uploads easily.
void zipSection (const File& root, const String& section)
{
    const File dir = root.getChildFile (section);
    if (! dir.isDirectory()) return;
    for (auto& old : root.findChildFiles (File::findFiles, false, section + "*.zip")) old.deleteFile();
    auto files = dir.findChildFiles (File::findFiles, true);
    files.sort();
    std::vector<Array<File>> parts (1);
    int64 size = 0;
    for (const auto& f : files)
    {
        if (size > 0 && size + f.getSize() > 90ll * 1024 * 1024) { parts.emplace_back(); size = 0; }
        parts.back().add (f);
        size += f.getSize();
    }
    const File manifest = dir.getChildFile ("manifest.json");
    for (size_t i = 0; i < parts.size(); ++i)
    {
        ZipFile::Builder z;
        for (const auto& f : parts[i]) z.addFile (f, f.hasFileExtension ("flac") ? 0 : 6, f.getRelativePathFrom (root));
        if (manifest.existsAsFile() && ! parts[i].contains (manifest)) z.addFile (manifest, 6, manifest.getRelativePathFrom (root));
        const File zip = root.getChildFile (parts.size() == 1 ? section + ".zip" : section + " part " + String ((int) i + 1) + " of " + String ((int) parts.size()) + ".zip");
        FileOutputStream os (zip);
        if (os.openedOk()) z.writeToStream (os, nullptr);
    }
}

} // namespace

// ================================================================================================================
int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI juceInit;   // CoreAudio and CoreMIDI need JUCE's message machinery
    StringArray args;
    for (int i = 1; i < argc; ++i) args.add (argv[i]);
    const bool dry = args.contains ("--dry-run");
    const bool everyOctave = args.indexOf ("--notes") >= 0 && args[args.indexOf ("--notes") + 1] == "octave";
    StringArray only;
    if (args.indexOf ("--only") >= 0) only.addTokens (args[args.indexOf ("--only") + 1], ",", "");

    std::cout << "\nevk_capture - records the original synth so Evenkeel can be measured against it\n"
                 "-----------------------------------------------------------------------------\n";

    AudioDeviceManager adm;
    if (args.contains ("--list"))
    {
        for (auto* type : adm.getAvailableDeviceTypes())
        {
            type->scanForDevices();
            std::cout << type->getTypeName() << " inputs: " << type->getDeviceNames (true).joinIntoString (", ") << "\n";
        }
        std::cout << "MIDI outputs: "; for (auto& d : MidiOutput::getAvailableDevices()) std::cout << d.name << "; ";
        std::cout << "\nMIDI inputs: "; for (auto& d : MidiInput::getAvailableDevices()) std::cout << d.name << "; ";
        std::cout << "\n";
        return 0;
    }

    // ---- --send FILE.syx: sends a SysEx file to the synth (to put a backup dump back), then stops ----
    // ---- --catch NAME: catch one bulk dump from the synth into dumps/NAME.syx (no audio needed) ----
    if (args.indexOf ("--catch") >= 0)
    {
        const String name = args[args.indexOf ("--catch") + 1].unquoted().trim();
        const File root = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Evenkeel capture");
        const File dumps = root.getChildFile ("dumps");
        dumps.createDirectory();
        auto ins = MidiInput::getAvailableDevices();
        StringArray inNamesM; for (auto& d : ins) inNamesM.add (d.name);
        const int mi = pick ("MIDI input (from the synth's MIDI OUT)", inNamesM);
        if (mi < 0) { std::cout << "No MIDI input found. Plug in the MIDI interface and try again.\n"; return 1; }
        struct Catcher : MidiInputCallback
        {
            CriticalSection lock;
            std::vector<uint8_t> data;
            int messages = 0;
            void handleIncomingMidiMessage (MidiInput*, const MidiMessage& m) override
            {
                if (! m.isSysEx()) return;
                const ScopedLock sl (lock);
                const auto* r = m.getRawData();
                data.insert (data.end(), r, r + m.getRawDataSize());
                ++messages;
            }
        } catcher;
        auto in = MidiInput::openDevice (ins[mi].identifier, &catcher);
        if (in == nullptr) { std::cout << "Couldn't open " << inNamesM[mi] << "\n"; return 1; }
        in->start();
        std::cout << "\nListening. Start the bulk dump on the synth now.\n";
        for (;;)
        {
            ask ("Press Return when the synth says it's finished (\"Complete !\"): ");
            int got;
            { const ScopedLock sl (catcher.lock); got = catcher.messages; }
            if (got == 0) { std::cout << "Nothing has arrived yet. Check the cable from the synth's MIDI OUT, and that the dump started.\n"
                                      << "(Press Return again to keep waiting, or Ctrl-C to stop.)\n"; continue; }
            Thread::sleep (1500);                        // anything still on its way
            { const ScopedLock sl (catcher.lock); if (catcher.messages == got) break; }
            std::cout << "More is still arriving.\n";
        }
        in->stop();
        std::vector<uint8_t> data;
        int messages;
        { const ScopedLock sl (catcher.lock); data = catcher.data; messages = catcher.messages; }
        const File f = dumps.getChildFile (File::createLegalFileName (name.isEmpty() ? "dump" : name) + ".syx");
        f.replaceWithData (data.data(), data.size());
        std::cout << "Got " << messages << " SysEx messages (" << File::descriptionOfSizeInBytes ((int64) data.size()) << ").\n";
        checkDump (data);
        std::vector<std::string> problems;
        const auto voices = evk::parseVoiceDumps (data, nullptr, problems, 63);
        std::map<String, int> kinds;
        for (size_t i = 0; i + 16 < data.size(); ++i)
            if (data[i] == 0xF0 && data[i + 1] == 0x43)
            {
                String h;
                for (size_t b = i + 6; b < i + 16; ++b) h << (data[b] >= 32 && data[b] < 127 ? (char) data[b] : '.');
                ++kinds[h.trim()];
            }
        StringArray what;
        for (auto& [h, n] : kinds)
            what.add (String (n) + " x " + (h.endsWith ("VC") ? "voice" : h.endsWith ("MU") ? "multi" : h.endsWith ("SEQ") ? "song memory"
                                           : h.endsWith ("SY") ? "system setup" : h.endsWith ("PN") ? "pan" : h.endsWith ("MT") ? "micro tuning" : h)
                     + (h.endsWith ("VC") || h.endsWith ("MU") || h.endsWith ("SEQ") || h.endsWith ("SY") || h.endsWith ("PN") || h.endsWith ("MT") ? "" : " (" + h + ")"));
        std::cout << "Saved " << f.getFullPathName() << "\n  " << (int) voices.size() << " voices readable; in it: " << what.joinIntoString (", ") << "\n";
        zipSection (root, "dumps");
        return 0;
    }

    // ---- --send-disk FILE: put an SY77 disk file's voices, multis and song memory into the synth (as loading the disk
    //      on the synth would; for a synth whose drive doesn't work) ----
    if (args.indexOf ("--send-disk") >= 0)
    {
        const File f = File::getCurrentWorkingDirectory().getChildFile (args[args.indexOf ("--send-disk") + 1].unquoted().replace ("\\ ", " ").trim());
        evk::DiskImage disk;
        std::string err;
        if (! evk::DiskImage::load (f.getFullPathName().toStdString(), disk, err)) { std::cout << "Can't open " << f.getFullPathName() << ": " << err << "\n"; return 1; }
        int written = 0, skipped = 0;
        const auto voices = evk::allVoicesSysEx (disk, written, skipped);
        std::vector<std::vector<uint8_t>> msgs;
        for (size_t i = 0; i < voices.size(); ++i)
        {
            if (voices[i] != 0xF0) continue;
            size_t e = i; while (e < voices.size() && voices[e] != 0xF7) ++e;
            msgs.emplace_back (voices.begin() + (long) i, voices.begin() + (long) e + 1);
            i = e;
        }
        int multis = 0;
        for (int m = 0; m < 16; ++m) { std::vector<uint8_t> mu; if (evk::multiToSysEx (disk, m, mu)) { msgs.push_back (mu); ++multis; } }
        const auto song = evk::songMemorySysEx (disk);
        if (! song.empty()) msgs.push_back (song);
        std::cout << "\n" << f.getFileName() << ": " << written << " voices" << (skipped > 0 ? " (" + String (skipped) + " empty or unsendable)" : String())
                  << ", " << multis << " multis" << (song.empty() ? ", no song memory (not a song disk)" : ", the song memory (" + File::descriptionOfSizeInBytes ((int64) song.size()) + ")")
                  << ".\nThis replaces the synth's internal voices, multis and songs.\n";
        auto outs = MidiOutput::getAvailableDevices();
        StringArray outNames; for (auto& d : outs) outNames.add (d.name);
        const int mo = pick ("MIDI output (to the synth's MIDI IN)", outNames);
        if (mo < 0) { std::cout << "No MIDI output found.\n"; return 1; }
        auto out = MidiOutput::openDevice (outs[mo].identifier);
        if (out == nullptr) return 1;
        // keep a copy of exactly what was sent, beside the dumps
        const File dumps = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Evenkeel capture").getChildFile ("dumps");
        dumps.createDirectory();
        std::vector<uint8_t> all;
        for (auto& m : msgs) all.insert (all.end(), m.begin(), m.end());
        dumps.getChildFile (f.getFileNameWithoutExtension() + " as sent.syx").replaceWithData (all.data(), all.size());
        int n = 0;
        for (auto& m : msgs)
        {
            ++n;
            if (n % 8 == 0 || &m == &msgs.back()) std::cout << "  sending " << n << " of " << msgs.size() << (&m == &msgs.back() && ! song.empty() ? " (the song memory: about " + String ((int) (song.size() / 3125) + 1) + " s)" : String()) << "\n";
            sendSysEx (out.get(), m);
        }
        Thread::sleep (1000);
        std::cout << "Sent. The synth's display should have shown no error (\"MIDI checksum err\" or \"Bulk protected\" would mean it didn't take it).\n";
        return 0;
    }

    if (args.indexOf ("--send") >= 0 && args.indexOf ("--send-disk") < 0)
    {
        const File f = File::getCurrentWorkingDirectory().getChildFile (args[args.indexOf ("--send") + 1].unquoted());
        MemoryBlock mb;
        if (! f.loadFileAsData (mb) || mb.getSize() == 0) { std::cout << "Can't read " << f.getFullPathName() << "\n"; return 1; }
        auto outs = MidiOutput::getAvailableDevices();
        StringArray outNames; for (auto& d : outs) outNames.add (d.name);
        const int mo = pick ("MIDI output (to the synth's MIDI IN)", outNames);
        if (mo < 0) return 1;
        auto out = MidiOutput::openDevice (outs[mo].identifier);
        if (out == nullptr) return 1;
        const auto* b = (const uint8_t*) mb.getData();
        int sent = 0;
        for (size_t i = 0; i < mb.getSize(); ++i)
        {
            if (b[i] != 0xF0) continue;
            size_t e = i + 1;
            while (e < mb.getSize() && b[e] != 0xF7) ++e;
            if (e >= mb.getSize()) break;
            sendSysEx (out.get(), std::vector<uint8_t> (b + i, b + e + 1));
            ++sent;
            i = e;
        }
        std::cout << "Sent " << sent << " SysEx messages from " << f.getFileName() << ".\n";
        return 0;
    }

    File root = dry ? File::getCurrentWorkingDirectory().getChildFile (args[args.indexOf ("--dry-run") + 1].isNotEmpty() && ! args[args.indexOf ("--dry-run") + 1].startsWith ("--")
                                                                           ? args[args.indexOf ("--dry-run") + 1] : "dry-run")
                    : File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Evenkeel capture");
    root.createDirectory();
    auto wanted = [&] (const String& s) { return only.isEmpty() || only.contains (s); };

    // ---- options ----
    bool doSong = wanted ("song") && ! dry, doDump = false;
    String cardName;
    int cardWaves = 0;
    Array<File> disks;
    const bool monitor = args.contains ("--monitor");
    if (monitor) { only.clear(); only.add ("none"); doSong = false; }
    if (dry)
    {
        for (int i = 0; i < args.size(); ++i)
        {
            if (args[i] == "--disk" && i + 1 < args.size()) disks.add (File::getCurrentWorkingDirectory().getChildFile (args[i + 1]));
            if (args[i] == "--waves" && i + 1 < args.size()) gDryWaveFolder = File::getCurrentWorkingDirectory().getChildFile (args[i + 1]).getFullPathName();
            if (args[i] == "--card" && i + 1 < args.size()) { cardName = args[i + 1].upToFirstOccurrenceOf (":", false, false); cardWaves = -args[i + 1].fromFirstOccurrenceOf (":", false, false).getIntValue(); }
            if (args[i] == "--preset-data" && i + 1 < args.size())      // dumps of the synth's own preset pans / micro tunings
            {
                const File pd = File::getCurrentWorkingDirectory().getChildFile (args[i + 1]);
                for (const auto& f : pd.isDirectory() ? pd.findChildFiles (File::findFiles, false, "*.syx") : Array<File> { pd })
                {
                    MemoryBlock mb;
                    if (f.loadFileAsData (mb)) evk::loadPresetData (std::vector<uint8_t> ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize()));
                }
                std::cout << "Preset data: " << evk::presetPanCount() << " pans, " << evk::presetTuningCount() << " micro tunings\n";
            }
        }
    }
    else if (! monitor)
    {
        std::cout << "\nBefore you start (see CAPTURE.md for the details):\n"
                     "  * The synth's MIDI IN and OUT are connected to this Mac, and its stereo OUTPUT goes into an audio interface.\n"
                     "  * On the synth: Voice play mode, receive channel 1 (or omni), SysEx / bulk receive on, device number 1 or all.\n"
                     "  * Turn the synth's master volume to where the interface doesn't clip; this tool checks the level.\n";
        if (wanted ("waves") && ask ("\nIs a waveform card plugged into the synth? [y/N]: ").startsWithIgnoreCase ("y"))
        {
            cardName = ask ("Its name [Drums 1]: ");
            if (cardName.isEmpty()) cardName = "Drums 1";
            const auto count = ask ("How many waves does it hold (see its label or manual) [12]: ");
            cardWaves = count.isEmpty() ? 12 : jlimit (1, 112, count.getIntValue());
            if (! ask ("Record the 112 preset waves too (skip if you have already)? [Y/n]: ").startsWithIgnoreCase ("n")) cardWaves = -cardWaves;
        }
        if (wanted ("voices"))
        {
            std::cout << "\nTo compare whole voices, drag one or more disk files (.T01 ...) or voice dumps (.syx) into this window, then press Return.\n"
                         "(The tool sends each voice itself: the synth's disk drive isn't needed. Return alone skips this.)\n";
            const auto line = ask ("Disk files: ");
            StringArray parts;
            parts.addTokens (line, " ", "\"'");
            String acc;
            for (auto part : parts)        // a dragged path with spaces arrives as "a\ b": join the pieces back up
            {
                acc += (acc.isEmpty() ? "" : " ") + part.replace ("\\", "");
                if (File (acc).existsAsFile()) { disks.add (File (acc)); acc.clear(); }
            }
        }
        if (doSong) doSong = ask ("\nDoes the synth still have a song in its memory to record (you'd press Play on the synth)? [y/N]: ").startsWithIgnoreCase ("y");
        doDump = ask ("\nCatch bulk dumps from the synth (for example a voice card's voices; see CAPTURE.md)? [y/N]: ").startsWithIgnoreCase ("y");
    }

    // ---- the plan ----
    std::vector<Take> takes;
    if (wanted ("calibration")) { calibration (takes); for (auto& t : takes) t.bits = 24; }
    if (wanted ("waves")) waves (takes, everyOctave, cardWaves <= 0, cardName, std::abs (cardWaves));
    if (wanted ("voices")) for (auto& f : disks) diskVoices (takes, f);
    // --takes PREFIX,PREFIX: only the takes whose names start with one of them (a short follow-up run)
    if (args.indexOf ("--takes") >= 0)
    {
        StringArray pre; pre.addTokens (args[args.indexOf ("--takes") + 1], ",", "");
        pre.trim(); pre.removeEmptyStrings();
        takes.erase (std::remove_if (takes.begin(), takes.end(), [&] (const Take& t)
                     { for (auto& p : pre) if (t.name.startsWith (p)) return false; return true; }), takes.end());
        std::cout << takes.size() << " takes chosen by --takes\n";
    }
    {
        StringArray problems;
        for (auto& t : takes) if (t.sysex.empty() && ! t.section.startsWith ("waves")) problems.add (t.name + ": no voice");
        for (auto& t : takes) for (auto& p : t.problems) problems.addIfNotAlreadyThere (t.name + ": " + p);
        // every test voice must come back from its own SysEx byte for byte
        for (auto& t : takes)
        {
            if (t.sysex.empty()) continue;
            evk::ReceivedVoice rv; std::string why;
            if (! evk::sysExToVoice (t.sysex.data(), t.sysex.size(), nullptr, rv, why)) problems.add (t.name + ": " + String (why));
        }
        if (! problems.isEmpty()) { std::cout << "\nThe plan has problems:\n  " << problems.joinIntoString ("\n  ") << "\n"; if (! dry) return 1; }
    }
    std::map<String, int> perSection;
    for (auto& t : takes) ++perSection[t.section];
    std::cout << "\nPlan: " << (int) takes.size() << " takes, about " << minutes (planMs (takes)) << ":\n";
    for (auto& [s, n] : perSection) std::cout << "  " << s << ": " << n << "\n";
    if (doSong) std::cout << "  song: as long as the song runs\n";

    // ---- devices ----
    Recorder rec;
    std::unique_ptr<MidiOutput> midiOut;
    std::unique_ptr<MidiInput> midiIn;
    if (! dry)
    {
        StringArray audioNames, typeOf;
        for (auto* type : adm.getAvailableDeviceTypes())
        {
            type->scanForDevices();
            for (auto& n : type->getDeviceNames (true)) { audioNames.add (n); typeOf.add (type->getTypeName()); }
        }
        int preferred = 0;
        for (int i = 0; i < audioNames.size(); ++i) if (! audioNames[i].containsIgnoreCase ("microphone") && ! audioNames[i].containsIgnoreCase ("built")) { preferred = i; break; }
        const int a = pick ("Audio input (the interface the synth's output goes into)", audioNames, preferred);
        if (a < 0) { std::cout << "No audio input found.\n"; return 1; }
        adm.initialise (2, 0, nullptr, false);
        adm.setCurrentAudioDeviceType (typeOf[a], true);
        auto setup = adm.getAudioDeviceSetup();
        setup.inputDeviceName = audioNames[a];
        setup.outputDeviceName = {};
        setup.useDefaultInputChannels = true;
        setup.sampleRate = 48000;
        setup.bufferSize = 256;
        String err = adm.setAudioDeviceSetup (setup, true);
        if (err.isNotEmpty()) { setup.sampleRate = 44100; err = adm.setAudioDeviceSetup (setup, true); }
        if (err.isNotEmpty() || adm.getCurrentAudioDevice() == nullptr) { std::cout << "Couldn't open the audio input: " << err << "\n"; return 1; }
        auto* dev = adm.getCurrentAudioDevice();
        const auto inNames = dev->getInputChannelNames();
        StringArray pairs;
        for (int c = 0; c + 1 < inNames.size(); c += 2) pairs.add (inNames[c] + " + " + inNames[c + 1]);
        for (int c = 0; c < inNames.size(); ++c) pairs.add (inNames[c] + " only (mono)");
        const int pc = pick ("Inputs the synth's LEFT and RIGHT outputs are plugged into", pairs, 0);
        const int pairCount = inNames.size() / 2;
        rec.channels = pc < pairCount ? 2 : 1;
        rec.firstInput = pc < pairCount ? pc * 2 : pc - pairCount;
        setup = adm.getAudioDeviceSetup();
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.inputChannels.setRange (0, inNames.size(), true);
        adm.setAudioDeviceSetup (setup, true);

        auto outs = MidiOutput::getAvailableDevices();
        StringArray outNames; for (auto& d : outs) outNames.add (d.name);
        const int mo = pick ("MIDI output (to the synth's MIDI IN)", outNames);
        if (mo < 0) { std::cout << "No MIDI output found. Plug in the MIDI cable and try again.\n"; return 1; }
        midiOut = MidiOutput::openDevice (outs[mo].identifier);
        if (midiOut == nullptr) { std::cout << "Couldn't open " << outNames[mo] << "\n"; return 1; }
        rec.midiOut = midiOut.get();
        if (doSong || doDump)
        {
            auto ins = MidiInput::getAvailableDevices();
            StringArray inNamesM; for (auto& d : ins) inNamesM.add (d.name);
            const int mi = pick ("MIDI input (from the synth's MIDI OUT)", inNamesM);
            if (mi >= 0) midiIn = MidiInput::openDevice (ins[mi].identifier, &rec);
            if (midiIn == nullptr) { std::cout << "No MIDI input: skipping the song and the dumps.\n"; doSong = doDump = false; }
        }
        adm.addAudioCallback (&rec);
        Thread::sleep (300);
        std::cout << "\nRecording at " << rec.sampleRate << " Hz from " << (rec.channels == 2 ? "two inputs" : "one input") << ".\n";
    }

    // ---- --monitor: a live input meter and test notes, to find out what isn't connected ----
    if (monitor && ! dry)
    {
        auto meter = [&] (const String& what, double seconds, std::function<void (int)> tick) -> float
        {
            std::cout << "\n" << what << "\n";
            float most = 0;
            const int steps = (int) (seconds * 5);
            for (int i = 0; i < steps; ++i)
            {
                if (tick) tick (i);
                rec.livePeak = 0;
                Thread::sleep (200);
                const float p = rec.livePeak.load();
                most = jmax (most, p);
                const float db = Decibels::gainToDecibels (p, -90.0f);
                const int bars = jlimit (0, 45, (int) ((db + 90.0f) / 2.0f));
                std::cout << "\r  " << String (db, 0).paddedLeft (' ', 4) << " dB |" << String::repeatedString ("#", bars) << String::repeatedString (" ", 45 - bars) << "|" << std::flush;
            }
            std::cout << "\n";
            return most;
        };
        auto notesOn = [&] (int channelMask) {
            return [&, channelMask] (int i) {
                if (i % 5 == 0) for (int ch = 1; ch <= 16; ++ch) if (channelMask & (1 << (ch - 1))) midiOut->sendMessageNow (MidiMessage::noteOn (ch, 57, (uint8) 120));
                if (i % 5 == 3) for (int ch = 1; ch <= 16; ++ch) if (channelMask & (1 << (ch - 1))) midiOut->sendMessageNow (MidiMessage::noteOff (ch, 57));
            };
        };
        allOff (midiOut.get());
        const auto dB = [] (float x) { return Decibels::gainToDecibels (x, -90.0f); };
        const float quiet = meter ("1. Background: don't touch the synth for 4 seconds.", 4, nullptr);
        const float keys = meter ("2. Now PLAY some keys on the synth, loudly, for 8 seconds. The bar should jump.", 8, nullptr);
        const float ch1 = meter ("3. Hands off: the tool plays A2 on MIDI channel 1 every second (the synth's current voice).", 8, notesOn (1));
        const float all = meter ("4. Same, on all 16 MIDI channels.", 8, notesOn (0xFFFF));
        auto quietVoice = fmBase().op (1, "Level", 0).take ("check", "silent", "");
        sendSysEx (midiOut.get(), quietVoice.sysex);
        const float sx = meter ("5. The tool sent a SILENT test voice by SysEx and plays notes on channel 1: if the synth took it, the bar stays low.", 8, notesOn (1));
        auto loudVoice = wmBase (56).take ("check", "loud", "");
        sendSysEx (midiOut.get(), loudVoice.sysex);
        const float sxLoud = meter ("6. Now a LOUD test voice (a saw wave) by SysEx, notes on channel 1: the bar should jump.", 8, notesOn (1));
        allOff (midiOut.get());
        const float gap = 10.0f;
        const auto heard = [&] (float x) { return dB (x) > dB (quiet) + gap; };
        std::cout << "\nResults: background " << String (dB (quiet), 0) << " dB, your playing " << String (dB (keys), 0) << " dB, channel 1 notes "
                  << String (dB (ch1), 0) << " dB, all channels " << String (dB (all), 0) << " dB, silent SysEx voice " << String (dB (sx), 0)
                  << " dB, loud SysEx voice " << String (dB (sxLoud), 0) << " dB.\n";
        if (! heard (keys))
            std::cout << "=> The synth's sound isn't reaching the interface. Check: the cables from the synth's OUTPUT L/R into the interface's inputs,\n"
                         "   the interface's input gain, the synth's master volume, and that the input is set to line (not mic or instrument).\n";
        else if (! heard (ch1) && ! heard (all))
            std::cout << "=> Sound reaches the interface, but notes from the Mac don't reach the synth: check the plug in the synth's MIDI IN, and\n"
                         "   that the synth is in Voice play mode.\n";
        else if (! heard (ch1))
            std::cout << "=> The synth plays notes on another channel. Set its receive channel to 1 (or omni) in UTILITY > MIDI Utility > 01 Channel Set.\n";
        else
        {
            std::cout << "=> Sound and notes work.\n";
            if (! heard (all)) std::cout << "   But many notes at once played nothing: the MIDI cable drops messages in a burst (a sign of a weak USB-MIDI cable).\n";
            if (heard (sx) && heard (sxLoud))
                std::cout << "=> The synth ignores the SysEx test voices (the silent one sounded). Check SysEx / bulk receive, protect, and device number 1 or all.\n";
            else if (! heard (sxLoud))
                std::cout << "=> After SysEx, nothing plays at all: the SysEx isn't getting through intact. If dumps from the synth also arrive cut short,\n"
                             "   it's the MIDI cable; a proper MIDI interface fixes it.\n";
            else
                std::cout << "=> SysEx works too: the silent test voice was silent and the loud one sounded. Everything is ready: run ./capture.sh.\n";
        }
        adm.removeAudioCallback (&rec);
        return 0;
    }

    DynamicObject::Ptr manifest = new DynamicObject();
    manifest->setProperty ("tool", "evk_capture 1");
    manifest->setProperty ("started", Time::getCurrentTime().toISO8601 (true));
    manifest->setProperty ("dryRun", dry);
    manifest->setProperty ("sampleRate", rec.sampleRate);
    Array<var> takeList;
    // a run adds to what's there: takes recorded before keep their manifest entries (with their timing), from any section
    std::map<String, var> earlier;
    if (! dry)
        if (auto old = JSON::parse (root.getChildFile ("manifest.json")); old.isObject())
            if (auto* arr = old["takes"].getArray())
                for (auto& e : *arr) earlier[e["file"].toString()] = e;

    // ---- the song (first: it needs the synth in Song mode) ----
    if (doSong)
    {
        for (;;)
        {
            std::cout << "\nSONG: press SONG on the synth (song play mode) with the song in its memory. Its sequencer sends every track's\n"
                         "notes out of MIDI OUT as it plays, on the track's output channel (Song setup job 2). (Or load a disk on it.)\n";
            const auto label = ask ("Type a name for it (the disk's, if you know it; otherwise anything) and press Return, then press PLAY on the synth\n"
                                    "(Return alone: skip): ");
            if (label.isEmpty()) break;
            {
                const ScopedLock sl (rec.midiLock);
                rec.midiIn.clear();
            }
            rec.midiT0 = Time::getMillisecondCounterHiRes();
            rec.listening = true;
            midiIn->start();
            // record audio in 10-minute chunks until the synth stops
            std::cout << "Recording... (it stops when the synth stops, or 15 s after the last note)\n";
            Take t; t.section = "song"; t.name = File::createLegalFileName (label); t.lengthMs = 600000;
            rec.events.clear();
            rec.sentAt.clear(); rec.nextEvent = 0; rec.pos = 0;
            rec.length = (int64) (600.0 * rec.sampleRate);
            rec.buffer.setSize (rec.channels, (int) rec.length); rec.buffer.clear();
            rec.finished.reset(); rec.running = true;
            double lastNote = -1; bool started = false, stopped = false;
            while (rec.running)
            {
                Thread::sleep (250);
                const ScopedLock sl (rec.midiLock);
                for (auto& [ms, b] : rec.midiIn)
                {
                    if ((b[0] & 0xF0) == 0x90 && b.size() > 2 && b[2] > 0) lastNote = jmax (lastNote, ms);
                    if (b[0] == 0xFA || b[0] == 0xFB) started = true;
                    if (b[0] == 0xFC && started) stopped = true;
                }
                const double now = Time::getMillisecondCounterHiRes() - rec.midiT0;
                if ((stopped || (lastNote > 0 && now - lastNote > 15000)) && now > 2000) { rec.length = rec.pos; break; }
            }
            Thread::sleep (300);
            rec.running = false;
            rec.listening = false;
            midiIn->stop();
            const int got = (int) rec.pos;
            AudioBuffer<float> audio (rec.channels, jmax (1, got));
            for (int c = 0; c < rec.channels; ++c) audio.copyFrom (c, 0, rec.buffer, c, 0, jmax (1, got));
            const File dir = root.getChildFile ("song");
            writeAudio (dir.getChildFile (t.name + ".flac"), audio, rec.sampleRate, false, 16);
            String log;
            log << "# evk_capture song MIDI: ms since the start, tab, bytes in hex (active sensing left out)\n# " << label << "\n";
            {
                const ScopedLock sl (rec.midiLock);
                int notes = 0;
                for (auto& [ms, b] : rec.midiIn) { log << String (ms, 2) << "\t" << hex (b) << "\n"; notes += (b[0] & 0xF0) == 0x90 && b.size() > 2 && b[2] > 0; }
                std::cout << "Got " << notes << " notes, " << String (got / rec.sampleRate, 1) << " s of audio.\n";
                if (notes == 0) std::cout << "No notes arrived: check the synth sends its sequencer over MIDI, and the cable's plugs.\n";
            }
            dir.getChildFile (t.name + " midi.txt").replaceWithText (log);
            if (ask ("Another song? [y/N]: ").startsWithIgnoreCase ("y")) continue;
            break;
        }
        zipSection (root, "song");
        ask ("\nNow put the synth back in VOICE play mode (any voice), then press Return: ");
    }

    // ---- bulk dumps from the synth ----
    if (doDump)
    {
        const File dumps = root.getChildFile ("dumps");
        dumps.createDirectory();
        for (int k = 1;; ++k)
        {
            std::cout << "\nDUMP: start a bulk dump on the synth now (its bulk dump job, in Utility mode). This window shows what arrives.\n";
            { const ScopedLock sl (rec.midiLock); rec.midiIn.clear(); }
            rec.midiT0 = Time::getMillisecondCounterHiRes();
            rec.listening = true;
            midiIn->start();
            ask ("Press Return when the synth has finished sending: ");
            midiIn->stop();
            rec.listening = false;
            std::vector<uint8_t> data;
            int messages = 0;
            {
                const ScopedLock sl (rec.midiLock);
                for (auto& [ms, b] : rec.midiIn) if (! b.empty() && b[0] == 0xF0) { data.insert (data.end(), b.begin(), b.end()); ++messages; }
            }
            if (data.empty()) std::cout << "Nothing arrived. Check the cable from the synth's MIDI OUT, and that the dump started.\n";
            else
            {
                const auto label = ask ("Got " + String (messages) + " SysEx messages (" + File::descriptionOfSizeInBytes ((int64) data.size())
                                        + "). Name this dump (e.g. Drums 1 card voices) [dump " + String (k) + "]: ");
                const File f = dumps.getChildFile (File::createLegalFileName (label.isEmpty() ? "dump " + String (k) : label) + ".syx");
                f.replaceWithData (data.data(), data.size());
                checkDump (data);
                std::vector<std::string> problems;
                const auto voices = evk::parseVoiceDumps (data, nullptr, problems, 63);
                std::cout << "Saved " << f.getFileName() << ": " << (int) voices.size() << " voices in it"
                          << (problems.empty() ? String() : ", " + String ((int) problems.size()) + " messages not readable as voices") << ".\n";
                if (! voices.empty() && wanted ("voices") && ask ("Record how these voices sound too (about 20 s each)? [Y/n]: ").startsWithIgnoreCase ("n") == false)
                    diskVoices (takes, f);
            }
            if (! ask ("Another dump? [y/N]: ").startsWithIgnoreCase ("y")) break;
        }
        zipSection (root, "dumps");
        std::cout << "(If you copied card voices into the synth's internal memory for this, ./capture.sh --send \"<your backup dump>.syx\"\n"
                     " puts your own voices back once the capture is done.)\n";
        ask ("\nPut the synth in VOICE play mode (any voice), then press Return: ");
    }

    double runLoudDb = 0;
    // ---- check the connection: a silent voice must stay silent and a loud one must sound ----
    if (! dry && ! takes.empty())
    {
        for (;;)
        {
            allOff (midiOut.get());
            auto quiet = fmBase().op (1, "Level", 0).take ("check", "silent", "");
            oneNote (quiet, 69, 127, 800, 300);
            auto loud = wmBase (56).take ("check", "loud", "");     // AnlgSaw 1, full level
            oneNote (loud, 57, 127, 1200, 300);
            sendSysEx (midiOut.get(), quiet.sysex);
            rec.run (quiet);
            const float quietPeak = rec.peak;
            sendSysEx (midiOut.get(), loud.sysex);
            rec.run (loud);
            const float loudPeak = rec.peak;
            runLoudDb = Decibels::gainToDecibels (loudPeak, -120.0f);
            {
                // how long from sending the note to hearing it (MIDI out, the synth, the audio input)
                int64 onset = -1;
                for (int i = 0; i < rec.buffer.getNumSamples() && onset < 0; ++i)
                    if (std::abs (rec.buffer.getSample (0, i)) > loudPeak * 0.1f) onset = i;
                if (onset >= 0 && ! rec.sentAt.empty() && rec.sentAt[0] >= 0)
                    manifest->setProperty ("latencyMs", (double) (onset - rec.sentAt[0]) * 1000.0 / rec.sampleRate);
            }
            const auto dB = [] (float x) { return String (Decibels::gainToDecibels (x, -120.0f), 1) + " dB"; };
            std::cout << "\nCheck: silent test voice peaks at " << dB (quietPeak) << ", loud test voice at " << dB (loudPeak) << ".\n";
            String problem;
            if (loudPeak < Decibels::decibelsToGain (-50.0f)) problem = "Nothing arrived from the synth. Check its audio output into the interface, the input choice, and that MIDI reaches its MIDI IN.";
            else if (quietPeak > loudPeak * 0.3f) problem = "The synth didn't take the test voice (the silent one sounded). Turn on its SysEx / bulk receive, set its device number to 1 or all, and use Voice play mode.";
            else if (loudPeak > Decibels::decibelsToGain (-1.0f)) problem = "Too loud: it may clip. Turn down the synth's volume or the interface's input gain.";
            else if (loudPeak < Decibels::decibelsToGain (-24.0f)) problem = "Quite quiet. Turn up the synth's volume or the interface's input gain (aim for about -12 dB).";
            if (problem.isEmpty()) { std::cout << "Good: the synth takes the test voices and the level is fine.\n"; break; }
            std::cout << problem << "\n";
            const auto a = ask ("Fix it and press Return to check again (or type 'go' to carry on anyway, 'q' to quit): ");
            if (a == "q") return 1;
            if (a == "go") break;
        }
        manifest->setProperty ("note", "Run on the hardware");
    }

    // ---- the takes ----
    const double totalMs = planMs (takes);
    double doneMs = 0;
    const double t0 = Time::getMillisecondCounterHiRes();
    int skipped = 0, n = 0;
    Array<File> silent;
    for (auto& t : takes)
    {
        ++n;
        const String rel = t.section + "/" + t.name + ".flac";
        const File f = root.getChildFile (rel);
        if (f.existsAsFile() && ! dry)
        {
            ++skipped; doneMs += t.lengthMs;
            takeList.add (earlier.count (rel) > 0 ? earlier[rel] : takeManifest (t, rel, {}, rec.sampleRate));
            continue;
        }
        if (dry)
        {
            auto audio = renderWithEvenkeel (t, 48000);
            writeAudio (f, audio, 48000, t.mono, t.bits);
            takeList.add (takeManifest (t, rel, {}, 48000));
        }
        else
        {
            if (! t.sysex.empty()) { allOff (midiOut.get()); sendSysEx (midiOut.get(), t.sysex); }
            if (! rec.run (t)) std::cout << "  (the audio device stopped answering during " << t.name << ")\n";
            writeAudio (f, rec.buffer, rec.sampleRate, t.mono, t.bits);
            {
                auto entry = takeManifest (t, rel, rec.sentAt, rec.sampleRate);
                if (auto* o = entry.getDynamicObject()) o->setProperty ("checkLoudDb", runLoudDb);   // this run's input level (the loud check)
                takeList.add (entry);
            }
            if (rec.peak > 0.99f) std::cout << "  ! " << t.name << " may have clipped\n";
            // nothing from the synth for several takes in a row: stop rather than record silence for hours
            if (rec.peak < 0.001f && ! t.events.empty() && ! t.name.contains ("level_0")) silent.add (f); else silent.clear();
            if (silent.size() >= 5)
            {
                for (auto& sf : silent) sf.deleteFile();
                std::cout << "\nThe last 5 takes were silent: nothing is arriving from the synth. Stopped (those takes were deleted).\n"
                             "Run  ./capture.sh --monitor  to find out what isn't connected, then ./capture.sh again to carry on.\n";
                allOff (midiOut.get());
                adm.removeAudioCallback (&rec);
                return 1;
            }
        }
        doneMs += t.lengthMs;
        const double elapsed = Time::getMillisecondCounterHiRes() - t0;
        if (n % 10 == 0 || n == (int) takes.size())
            std::cout << "  " << n << " of " << (int) takes.size() << " (" << t.section << ")"
                      << (dry ? String() : ", about " + minutes (jmax (0.0, (totalMs - doneMs) * (elapsed / jmax (1.0, doneMs)))) + " to go") << "\n";
    }
    if (skipped > 0) std::cout << skipped << " takes were already on disk and were kept.\n";
    allOff (midiOut.get());
    if (! dry) adm.removeAudioCallback (&rec);

    {
        std::set<String> now;
        for (auto& e : takeList) now.insert (e["file"].toString());
        for (auto& [file, e] : earlier)
            if (now.count (file) == 0 && root.getChildFile (file).existsAsFile()) takeList.add (e);
    }
    manifest->setProperty ("takes", takeList);
    root.getChildFile ("manifest.json").replaceWithText (JSON::toString (var (manifest.get())));
    StringArray sections;
    for (auto& t : takes) sections.addIfNotAlreadyThere (t.section);
    for (auto& s : sections)
    {
        root.getChildFile ("manifest.json").copyFileTo (root.getChildFile (s).getChildFile ("manifest.json"));
        zipSection (root, s);
    }
    std::cout << "\nDone. Upload these from " << root.getFullPathName() << ":\n";
    for (auto& f : root.findChildFiles (File::findFiles, false, "*.zip"))
        std::cout << "  " << f.getFileName() << "  (" << File::descriptionOfSizeInBytes (f.getSize()) << ")\n";
    if (! dry) root.revealToUser();
    return 0;
}
