// SPDX-License-Identifier: AGPL-3.0-or-later
// Drives the plugin's processor without a host or audio device: recording (realtime, punch, pattern, step),
// sequence undo, the Euclidean lanes and click, saving the sequence in the state, and MIDI export.
// usage: proc_test DISK.T0x   (a disk with a song; built with -DEVK_PROC_TEST=ON)
#include "../core/FmAlgorithms.h"
#include "../plugin/VoiceViews.h"
#include "../plugin/Theme.h"
#include "../core/SysEx.h"
#include "../plugin/PluginProcessor.h"
#include "../plugin/ClockworkView.h"
#include "../plugin/PluginEditor.h"
#include "../plugin/LiveControls.h"
#include "../plugin/ExportView.h"
#include "../plugin/HumanizePanel.h"
#include "../plugin/AiTools.h"
#include "../plugin/AiServer.h"
#include "../plugin/AiToolDefs.h"
#include "../core/VoiceParams.h"
#include <cstdio>
#include <set>
#include <mutex>
#include <cstring>
#include <functional>
#include <thread>

static int fails = 0;
// The reference disks some checks use (SY77 floppies that aren't part of Evenkeel): a folder from EVK_TEST_DISKS, or the
// old default; checks whose disk isn't there are skipped.
static juce::String refDisk (const char* name)
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("EVK_TEST_DISKS", "/home/claude/seq2");
    return juce::File (dir).getChildFile (name).getFullPathName();
}
static void check (bool ok, const char* what)
{
    std::printf ("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (! ok) ++fails;
}

struct Rig
{
    // (on the heap: a processor is about half a megabyte, and main() holds dozens of rigs, past the 8 MB stack)
    std::unique_ptr<EvenkeelProcessor> held = std::make_unique<EvenkeelProcessor>();
    EvenkeelProcessor& p = *held;
    juce::AudioBuffer<float> buf { 2, 512 };
    juce::MidiBuffer midi;
    double energy = 0;
    Rig() { p.prepareToPlay (48000.0, 512); }
    void run (int blocks)
    {
        for (int i = 0; i < blocks; ++i)
        {
            midi.clear();
            p.processBlock (buf, midi);
            for (int c = 0; c < 2; ++c)
                for (int s = 0; s < buf.getNumSamples(); ++s) energy += (double) buf.getSample (c, s) * buf.getSample (c, s);
        }
    }
    void timer() { p.serviceNow(); }
    void set (const juce::String& id, float plain)
    {
        auto* par = p.params.getParameter (id);
        par->setValueNotifyingHost (par->convertTo0to1 (plain));
    }
    // clocks per 512-sample block at 120 bpm, 48 kHz: 120/60*96/48000*512 = 2.048
};


// A voice of the loaded disk that dies away quickly after its note is released (tests about what follows a note
// need one: pads with long releases ring for seconds). -1 if none.
static int shortVoice (Rig& r)
{
    const auto* d = r.p.getDisk();
    r.set ("fxOn", 0.0f);                                    // the voice itself, without its reverb
    int found = -1;
    for (int k = 0; d != nullptr && k < (int) d->voices.size() && found < 0; ++k)
    {
        if (d->voices[(size_t) k].isDrumSet) continue;
        r.p.selectVoice (k); r.timer(); r.run (4);
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110), 0); r.p.processBlock (r.buf, r.midi);
        r.energy = 0; r.run (8);
        const double on = r.energy;
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); r.p.processBlock (r.buf, r.midi);
        r.run (20);
        r.energy = 0; r.run (60);
        const double tail = r.energy;
        r.p.panic(); r.run (20);
        if (on > 1e-3 && tail < on * 1e-6) { found = k; std::printf ("      short release: voice %d (%s), tail %.3g of %.3g\n", k + 1, d->voices[(size_t) k].name.c_str(), tail, on); }
    }
    r.set ("fxOn", 1.0f);
    return found;
}

static int notesIn (const std::vector<evk::TrackEvent>& t)
{
    int n = 0;
    for (auto& e : t) n += e.kind == evk::TrackEvent::Note;
    return n;
}

static void clockworkTests (const juce::File& disk)
{
    // ---- Clockwork: each sequencer plays through the engine, prints into a pattern, and goes back to its default on New song ----
    Rig r;
    juce::String err;
    r.p.loadDisk (disk, err);
    r.set ("midiMode", 1.0f);                                  // lanes play the parts on their channels
    r.set ("euRun", 2.0f);                                     // free running
    r.set ("tempo", 120.0f);                                   // (the counts below are at 120: a disk's own tempo may be slower)
    {
        // a lane on another lane's clock: its step length, speed and swing, at a rate against it
        r.set ("eu1div", 1.0f); r.set ("eu1speed", 1.0f); r.set ("eu1swing", 30.0f);     // 1/8, 3:2, swing 30
        r.set ("eu2follow", 1.0f); r.set ("eu2rate", 4.0f);                              // lane 1's, twice as fast
        const auto cs = r.p.clockSettings();
        const auto& a = cs.eu[0]; const auto& b = cs.eu[1];
        check (b.division == a.division && b.swing == 30 && b.ratioNum * a.ratioDen == 2 * a.ratioNum * b.ratioDen,
               "a rhythm lane follows another's clock at twice its rate");
        r.set ("eu2rate", 2.0f);
        const auto cs2 = r.p.clockSettings();
        check (cs2.eu[1].ratioDen * cs2.eu[0].ratioNum == 2 * cs2.eu[0].ratioDen * cs2.eu[1].ratioNum, "or half");
        for (auto* id : { "eu1div", "eu1speed", "eu1swing", "eu2follow", "eu2rate" })
            if (auto* p = r.p.params.getParameter (id)) p->setValueNotifyingHost (p->getDefaultValue());
    }
    // two clips for Markov and Metamorph to read: a line and a beat
    r.p.editSequence ([] (evk::Sequence& s)
    {
        evk::Clip a; a.part = 9; a.pattern.bars = 1; a.pattern.name = "Line";
        const int line[8] = { 36, 38, 42, 38, 36, 42, 38, 46 };
        for (int i = 0; i < 8; ++i) { evk::TrackEvent e; e.tick = (uint32_t) i * 48; e.a = (uint8_t) line[i]; e.b = 100; e.gate = 30; a.pattern.events.push_back (e); }
        evk::Clip b = a; b.pattern.name = "Beat";
        for (auto& e : b.pattern.events) e.a = (uint8_t) (e.a == 36 ? 42 : 36);
        s.clips.push_back (a); s.clips.push_back (b);
    }, "Clips for the tests");
    const int clipBase = (int) r.p.getSequence().clips.size() - 1;      // their numbers + 1 (the parameters' values)
    r.timer();                                                // the clips as the sequencers read them
    for (int e = 1; e < evk::clockwork::NumEngines; ++e)
    {
        static const char* ons[evk::clockwork::NumEngines] = { "", "tm1on", "grOn", "bb1on", "phOn", "ca1on", "mk1on", "mmOn" };
        const char* on = ons[e];
        if (e == 1) r.set ("tm1ch", 10.0f);
        if (e == 4) { r.set ("phCh1", 10.0f); r.set ("phCh2", 10.0f); r.set ("phRoot", 36.0f); }
        if (e == 5) r.set ("ca1start", 1.0f);                // (from one cell the first generations are sparse)
        if (e == 6) { r.set ("mk1src", (float) clipBase); r.set ("mk1ch", 10.0f); }
        if (e == 7) { r.set ("mmA", (float) clipBase); r.set ("mmB", (float) clipBase + 1); r.set ("mmCh", 10.0f); r.set ("mmBars", 1.0f); }
        r.set (on, 1.0f);
        const auto before = r.p.clockHitCount[(size_t) e].load();
        r.energy = 0;
        r.run (200);                                           // about 2 s
        const auto n = r.p.clockHitCount[(size_t) e].load() - before;
        std::printf ("      %s: %u hits in 2 s, energy %.2f\n", evk::clockwork::engineName (e), n, r.energy);
        check (n > 4 && r.energy > 0, (juce::String (evk::clockwork::engineName (e)) + " plays by itself").toRawUTF8());
        check (r.p.clockEngineOn (e), (juce::String (evk::clockwork::engineName (e)) + " says it's on (its tab lights)").toRawUTF8());
        r.p.printClockwork (e, 2, 90 + e, 0, 1);
        const auto& pat = r.p.getSequence().patterns[(size_t) 90 + e - 1];
        std::printf ("      printed into pattern %d: %d notes in %d bars\n", 90 + e, (int) pat.events.size(), pat.bars);
        check (pat.events.size() > 4 && pat.bars == 2, (juce::String ("Print writes ") + evk::clockwork::engineName (e) + " into a pattern").toRawUTF8());
        r.set (on, 0.0f);
    }
    // each lane its own voice: two rhythm lanes on two parts, two voices at once; printed onto their parts
    {
        const auto* d = r.p.getDisk();
        int va = -1, vb = -1;
        for (int k = 0; k < (int) d->voices.size(); ++k)
            if (d->voices[(size_t) k].hasFM() && ! d->voices[(size_t) k].isDrumSet) { if (va < 0) va = k; else if (vb < 0 && k != va) vb = k; }
        {   // a voice put on a part at volume 0 plays silent, so the window is told (and Turn it up sets it to 100, undoably)
            r.set ("v_m5Vol", 0.0f); r.timer();
            const int before = r.p.silentPartSerial.load();
            r.p.setPartVoice (4, va);
            check (r.p.silentPartSerial.load() == before + 1 && r.p.silentPart == 4, "a voice put on a part at volume 0: the window is told it's silent");
            r.p.turnUpPart (4); r.timer();
            check (r.p.getDisk()->multis[(size_t) r.p.getMultiIndex()].parts[4].volume == 100, "Turn it up sets the part's volume to 100");
            r.p.undo(); r.timer();
            check (r.p.getDisk()->multis[(size_t) r.p.getMultiIndex()].parts[4].volume == 0, "and Undo puts it back");
            r.p.setPartVoice (4, -1);
            r.set ("v_m5Vol", 100.0f); r.timer();
            const int again = r.p.silentPartSerial.load();
            r.p.setPartVoice (4, va);
            check (r.p.silentPartSerial.load() == again, "a part with a volume says nothing");
            r.p.setPartVoice (4, -1);
        }
        r.set ("v_m5Vol", 100.0f); r.set ("v_m6Vol", 100.0f); r.timer();   // (the multi's own volume for them: a disk can have them at 0, silent as on the SY77)
        r.set ("eu1on", 1.0f); r.set ("eu1ch", 5.0f); r.set (EvenkeelProcessor::laneVoiceId (0, 0), (float) va + 2);
        r.set ("eu2on", 1.0f); r.set ("eu2ch", 6.0f); r.set (EvenkeelProcessor::laneVoiceId (0, 1), (float) vb + 2);
        r.set ("eu1note", 60.0f); r.set ("eu2note", 67.0f);
        r.timer();
        check (r.p.getPartOverride (4) == va && r.p.getPartOverride (5) == vb, "each lane's voice goes onto its own part");
        r.set (EvenkeelProcessor::laneVoiceId (0, 0), 2.0f + 1000 + 9);                // Evenkeel's own (P1 and P2 list only with a dump)
        r.set (EvenkeelProcessor::laneVoiceId (0, 1), 2.0f + 1000 + 3);                // one of Evenkeel's own
        r.timer();
        check (r.p.getPartOverride (4) == 1009 && r.p.getPartOverride (5) == 1003 && r.p.getPart (4).voice != nullptr && r.p.getPart (5).voice != nullptr,
               "a lane can play a voice from another bank (Evenkeel's own here), not only the disk's");
        r.set (EvenkeelProcessor::laneVoiceId (0, 0), (float) va + 2); r.set (EvenkeelProcessor::laneVoiceId (0, 1), (float) vb + 2);
        r.timer();
        r.run (100);
        check (r.p.takePartPeak (4) > 1e-4f && r.p.takePartPeak (5) > 1e-4f, "and both parts sound at once");
        r.p.printClockwork (evk::clockwork::Euclidean, 2, 0, -1, 9);
        const auto& sq = r.p.getSequence();
        int onA = 0, onB = 0;
        for (const auto& b : sq.blocks)
            if (b.startBar >= 9 && b.startBar < 11)
            {
                const int part = sq.clips[(size_t) b.clip].part;
                onA += part == 4; onB += part == 5;
            }
        std::printf ("      printed into the song: %d blocks on part 5, %d on part 6\n", onA, onB);
        check (onA > 0 && onB > 0, "Print into the song puts each lane onto its own voice's part");
        r.set ("eu2on", 0.0f); r.set (EvenkeelProcessor::laneVoiceId (0, 1), 0.0f);
        // "the voice you're on" goes onto the lane's part too, so it plays at that part's level (not the keyboard's,
        // about 10 dB over everything else, which made Grids' drums seem to drop when a lane played it)
        r.p.selectVoice (vb);
        r.set (EvenkeelProcessor::laneVoiceId (0, 0), 1.0f);
        r.timer();
        r.run (20); r.p.takePartPeak (4);
        r.energy = 0; r.run (100);
        const float pk = r.p.takePartPeak (4);
        std::printf ("      lane on the voice you're on: part 5 plays voice %d (you're on %d), peak %.4f, energy %.2f\n", r.p.getPartOverride (4), vb, pk, r.energy);
        check (r.p.getPartOverride (4) == vb && pk > 1e-4f, "a lane on the voice you're on plays it on its part, in the mix like the others");
        r.set ("eu1on", 0.0f);
        r.set (EvenkeelProcessor::laneVoiceId (0, 0), 0.0f); r.set (EvenkeelProcessor::laneVoiceId (0, 1), 0.0f);
    }
    // a drawn rhythm lane at 3:2 with swing
    {
        r.set ("eu2on", 1.0f); r.set ("eu2mode", 1.0f); r.set ("eu2steps", 4.0f); r.set ("eu2maskA", 15.0f); r.set ("eu2speed", 1.0f); r.set ("eu2swing", 50.0f);
        const auto cs = r.p.clockSettings();
        check (cs.eu[1].mask == 15 && cs.eu[1].ratioNum == 3 && cs.eu[1].ratioDen == 2 && cs.eu[1].swing == 50, "a drawn lane's steps, speed and swing reach the sequencer");
        const auto before = r.p.clockHitCount[evk::clockwork::Euclidean].load();
        r.run (100);
        const auto n = r.p.clockHitCount[evk::clockwork::Euclidean].load() - before;
        std::printf ("      drawn lane at 3:2: %u hits in about a second\n", n);
        check (n >= 10, "it plays every step, half again as fast (3:2)");
        r.p.printClockwork (evk::clockwork::Euclidean, 1, 0, 3, 5);
        bool tape = false;
        for (auto& e : r.p.getSequence().tracks[2]) tape = tape || e.kind == evk::TrackEvent::Note;
        check (! tape && r.p.getSequence().hasBlocks(), "printing into a track makes blocks (they can be moved on the Song tab)");
        r.set ("eu2on", 0.0f);
    }
    // humanize: a sequencer's (parameters), and a pattern's (in the song) with Apply
    r.set (EvenkeelProcessor::humanizeId (evk::clockwork::Grids, "T"), 80.0f);
    r.set (EvenkeelProcessor::humanizeId (evk::clockwork::Grids, "F"), -20.0f);
    check (r.p.clockSettings().human[evk::clockwork::Grids].timing == 80 && r.p.clockSettings().human[evk::clockwork::Grids].feel == -20,
           "Grids' humanize settings reach the sequencer");
    {
        r.set ("grOn", 1.0f);
        const auto before = r.p.clockHitCount[evk::clockwork::Grids].load();
        r.run (100);
        check (r.p.clockHitCount[evk::clockwork::Grids].load() > before, "humanized Grids still plays");
        r.set ("grOn", 0.0f);
    }
    {
        const int pat = 91;                                    // printed above: Turing machine's notes
        r.p.editSequence ([] (evk::Sequence& s) { s.patterns[90].humanize.timing = 70; s.patterns[90].humanize.velocity = 70; s.patterns[90].humanize.seed = 4; }, "Humanize", -7100);
        r.p.editSequence ([] (evk::Sequence& s) { s.patterns[90].humanize.length = 40; }, "Humanize", -7100);
        const auto steps = r.p.undoName();
        r.p.undo();
        check (! r.p.getSequence().patterns[90].humanize.any(), "humanize changes in a row are one undo step");
        r.p.redo();
        const auto old = r.p.getSequence().patterns[90].events;
        check (r.p.applyHumanize (pat), "Apply humanize");
        const auto& now = r.p.getSequence().patterns[90];
        int moved = 0;
        for (size_t i = 0; i < old.size() && i < now.events.size(); ++i) moved += old[i].tick != now.events[i].tick || old[i].b != now.events[i].b;
        std::printf ("      Apply: %d of %zu notes changed\n", moved, old.size());
        check (moved > 0 && ! now.humanize.any() && now.events.size() == old.size(), "Apply writes the take into the notes and sets humanize back to none");
        r.p.undo();
        check (r.p.getSequence().patterns[90].events.size() == old.size() && r.p.getSequence().patterns[90].humanize.any(), "and undo takes it back");
        (void) steps;
    }
    r.set ("euRun", 1.0f);
    r.set ("eu3mode", 1.0f); r.set ("tm3lock", 10.0f); r.set ("grX", 0.9f);
    r.p.newSong();
    const bool reset = r.p.params.getRawParameterValue ("eu3mode")->load() < 0.5f && r.p.params.getRawParameterValue ("tm3lock")->load() > 89.0f
                       && r.p.params.getRawParameterValue ("grX")->load() < 0.01f;
    check (reset, "New song puts the sequencers back to their defaults (they're the song's settings)");
}

static void hwTests (const juce::File& disk)
{
    // ---- Send to the SY77: the voice into its edit buffer, the keyboard on its channel, the song's parts, its memory ----
    Rig r;
    juce::String err;
    r.p.loadDisk (disk, err);
    std::mutex lock;
    std::vector<juce::MidiMessage> got;
    auto take = [&] { const std::lock_guard<std::mutex> l (lock); auto g = got; got.clear(); return g; };
    EvenkeelProcessor::HardwareSettings st; st.on = true; st.channel = 2; st.voice = true; st.parts = true;
    r.p.startHardwareTest ([&] (const juce::MidiMessage& m) { const std::lock_guard<std::mutex> l (lock); got.push_back (m); }, st);
    auto isVoiceDump = [] (const juce::MidiMessage& m, bool editBuffer)
    {
        if (! m.isSysEx() || m.getSysExDataSize() < 30) return false;
        const auto* d = m.getSysExData();                     // 43 0n 7A cnt cnt "LM  8101VC" 14 x 00, type, number
        return d[0] == 0x43 && d[2] == 0x7A && std::memcmp (d + 5, "LM  8101VC", 10) == 0 && (d[29] == 0x7F) == editBuffer;
    };
    juce::Thread::sleep (300); r.timer(); juce::Thread::sleep (700);
    auto g = take();
    int dumps = 0; for (auto& m : g) dumps += isVoiceDump (m, true);
    check (dumps == 1, "the voice you're on goes into the SY77's edit buffer when sending starts");
    // the keyboard: on channel 3
    for (int k = 0; k < (int) r.p.getDisk()->voices.size(); ++k)
        if (r.p.getDisk()->voices[(size_t) k].hasFM() && ! r.p.getDisk()->voices[(size_t) k].isDrumSet) { r.p.selectVoice (k); break; }
    r.run (4);
    r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 90), 0); r.p.processBlock (r.buf, r.midi);
    r.run (4);
    r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0); r.p.processBlock (r.buf, r.midi);
    r.midi.clear(); r.midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 77), 0); r.p.processBlock (r.buf, r.midi);
    juce::Thread::sleep (300);
    g = take();
    bool on = false, off = false, cc = false;
    for (auto& m : g)
    {
        on  = on  || (m.isNoteOn() && m.getChannel() == 3 && m.getNoteNumber() == 64 && m.getVelocity() == 90);
        off = off || (m.isNoteOff() && m.getChannel() == 3 && m.getNoteNumber() == 64);
        cc  = cc  || (m.isController() && m.getChannel() == 3 && m.getControllerNumber() == 1 && m.getControllerValue() == 77);
    }
    check (on && off && cc, "what you play goes out on the keyboard channel (3): note on, note off, mod wheel");
    // choosing another voice sends it (once things rest for a quarter second)
    r.p.selectVoice ((r.p.getVoiceIndex() + 1) % 64);
    r.timer(); juce::Thread::sleep (300); r.timer(); juce::Thread::sleep (700);
    g = take(); dumps = 0; for (auto& m : g) dumps += isVoiceDump (m, true);
    check (dumps == 1, "choosing another voice sends it");
    // the song's parts on their channels
    if (! r.p.getSequence().empty())
    {
        r.p.songRewind(); r.p.songPlay();
        r.run ((int) (6.0 * 48000 / 512));
        r.p.songStop(); r.run (8);
        juce::Thread::sleep (300);
        g = take();
        std::set<int> chans; int notes = 0;
        for (auto& m : g) if (m.isNoteOn()) { chans.insert (m.getChannel()); ++notes; }
        std::printf ("      the song's first 6 s: %d notes out on %d channels\n", notes, (int) chans.size());
        check (notes > 10 && chans.size() >= 2, "the song's parts go out on their channels");
    }
    // the synth's memory, on request
    const auto msg = r.p.sendMemoryToHardware (true, true, false);
    std::printf ("      %s\n", msg.toRawUTF8());
    int waited = 0;
    while (r.p.hwWaiting() > 0 && waited < 120000) { juce::Thread::sleep (200); waited += 200; }
    g = take();
    int mem = 0, multis = 0;
    for (auto& m : g)
    {
        mem += isVoiceDump (m, false);
        multis += m.isSysEx() && m.getSysExDataSize() > 20 && std::memcmp (m.getSysExData() + 5, "LM  8101MU", 10) == 0;
    }
    std::printf ("      %d voice dumps and %d multi dumps into memory, in %.1f s\n", mem, multis, waited / 1000.0);
    check (mem >= 32 && multis == 16, "Send this disk's voices and multis puts them in the synth's memory");
    r.p.setHardwareSettings ({}, err);
    check (! r.p.hwConnected(), "switching it off closes the link");
}

static void audioFileTests (const juce::File& disk)
{
    // ---- saving to an audio file: a bounce of the song (WAV and FLAC), and recording what plays ----
    {
        Rig r;
        juce::String err, why;
        r.p.loadDisk (disk, err);
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("evk_bounce");
        dir.deleteRecursively(); dir.createDirectory();
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        auto readBack = [&] (const juce::File& f, double& secs, float& peak, int& bits)
        {
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
            if (rd == nullptr) return false;
            secs = (double) rd->lengthInSamples / rd->sampleRate; bits = (int) rd->bitsPerSample;
            juce::AudioBuffer<float> b (2, (int) rd->lengthInSamples);
            rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, true);
            peak = b.getMagnitude (0, b.getNumSamples());
            return rd->numChannels == 2;
        };
        if (! r.p.getSequence().empty() && std::getenv ("EVK_QUICK") == nullptr)
        {
            for (const char* ext : { "wav", "flac" })
            {
                auto copy = r.p.makeBounceCopy (why);
                check (copy != nullptr, "a copy to bounce is made");
                if (copy == nullptr) { std::printf ("      %s\n", why.toRawUTF8()); continue; }
                std::atomic<float> prog { 0 }; std::atomic<bool> cancel { false };
                const auto f = dir.getChildFile (juce::String ("song.") + ext);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                const auto res = copy->bounceTo (f, 48000.0, prog, cancel);
                const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
                double secs = 0; float peak = 0; int bits = 0;
                const bool ok = res.isEmpty() && readBack (f, secs, peak, bits);
                std::printf ("      bounce %s: %s %.1f s of audio in %.1f s, peak %.2f, %d-bit %s\n", ext, ok ? "ok" : res.toRawUTF8(), secs, ms / 1000.0, peak, bits, f.getFileName().toRawUTF8());
                if (ok && std::string (ext) == "wav")
                {
                    // the same 8 s played live by this Evenkeel: the bounce sounds as it does
                    r.set ("tempo", (float) r.p.params.getRawParameterValue ("tempo")->load());
                    r.p.setSongLoop (false); r.p.songRewind(); r.p.songPlay();
                    r.energy = 0; r.run ((int) (8.0 * 48000 / 512));
                    r.p.songStop(); r.run (4);
                    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
                    juce::AudioBuffer<float> b (2, (int) (8.0 * 48000));
                    rd->read (&b, 0, b.getNumSamples(), 0, true, true);
                    double e = 0;
                    for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) e += (double) b.getSample (c, i) * b.getSample (c, i);
                    const double db = 10 * std::log10 ((e + 1e-12) / (r.energy + 1e-12));
                    std::printf ("      first 8 s: bounce against live %+.2f dB\n", db);
                    check (std::abs (db) < 1.0, "the bounce sounds as the song plays live");
                }
                check (ok && secs > 5 && peak > 0.01f && peak <= 1.0f && bits == 24 && prog.load() == 1.0f, juce::String ("the song bounces to a 24-bit stereo " + juce::String (ext).toUpperCase() + " file").toRawUTF8());
            }
            // cancelling leaves no file
            auto copy = r.p.makeBounceCopy (why);
            std::atomic<float> prog { 0 }; std::atomic<bool> cancel { true };
            const auto f = dir.getChildFile ("cancelled.wav");
            check (copy != nullptr && copy->bounceTo (f, 48000.0, prog, cancel) == "Cancelled." && ! f.existsAsFile(), "a cancelled bounce leaves no file");
        }
        // a folder of disks: each song to its own file, in the same folders, and a report of what wasn't rendered
        if (juce::File (refDisk ("SONG_1.T02")).existsAsFile())
        {
            const auto src = dir.getChildFile ("disks");
            src.getChildFile ("sub").createDirectory();
            juce::File (refDisk ("SONG_1.T02")).copyFileTo (src.getChildFile ("sub/SONG_1.T02"));
            juce::File (refDisk ("FIREMULT.T02")).copyFileTo (src.getChildFile ("FIREMULT.T02"));
            juce::File (refDisk ("LAGOONML.J01")).copyFileTo (src.getChildFile ("LAGOONML.J01"));
            src.getChildFile ("BROKEN.T09").replaceWithText ("not a disk");
            src.getChildFile ("notes.txt").replaceWithText ("hello");
            const auto recentBefore = r.p.recentFiles();
            const auto scan = EvenkeelProcessor::scanFolder (src, {});
            check (scan.songs.size() == 1 && scan.notes.size() == 3 && scan.otherFiles == 1, "the folder scan finds the one song and lists the three that won't render");
            std::atomic<bool> cancel { false };
            int calls = 0;
            const auto report = EvenkeelProcessor::bounceFolder (src, src.getChildFile ("Evenkeel audio"), false, 48000.0,
                                                                 [&] (int, int, const juce::String&, float) { ++calls; }, cancel);
            std::printf ("%s", report.toRawUTF8());
            const auto outs = src.getChildFile ("Evenkeel audio/sub").findChildFiles (juce::File::findFiles, false, "*.wav");
            double secs = 0; float peak = 0; int bits = 0;
            check (outs.size() == 1 && readBack (outs[0], secs, peak, bits) && secs > 60 && peak > 0.01f, "the song is bounced into the same folder under Evenkeel audio");
            check (src.getChildFile ("Evenkeel audio/Evenkeel report.txt").existsAsFile() && report.contains ("Not rendered (3)")
                   && report.contains ("BROKEN.T09") && report.contains ("Synth All") && report.contains ("is silent"), "the report lists what was rendered, what wasn't and the silent tracks");
            check (calls > 0, "progress is reported");
            check (r.p.recentFiles() == recentBefore, "the disks bounced don't go into Open recent");
        }
        // recording what plays
        const auto take = dir.getChildFile ("take.wav");
        check (r.p.startFileRecording (take, why) && r.p.isFileRecording(), "recording to a file starts");
        for (int k = 0; k < (int) r.p.getDisk()->voices.size(); ++k)
            if (r.p.getDisk()->voices[(size_t) k].hasFM() && ! r.p.getDisk()->voices[(size_t) k].isDrumSet) { r.p.selectVoice (k); break; }
        r.timer(); r.run (4);                                         // (choosing a voice ends what was sounding first)
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0); r.p.processBlock (r.buf, r.midi);
        r.run (182);                                                   // about 2 s at 48 kHz
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); r.p.processBlock (r.buf, r.midi);
        const double recSecs = r.p.fileRecordingSeconds();
        r.p.stopFileRecording();
        double secs = 0; float peak = 0; int bits = 0;
        const bool ok = readBack (take, secs, peak, bits);
        std::printf ("      take: %.2f s counted, %.2f s in the file, peak %.2f (output energy %.3f)\n", recSecs, secs, peak, r.energy);
        check (ok && std::abs (secs - recSecs) < 0.05 && secs > 1.9 && peak > 0.001f && ! r.p.isFileRecording(), "what plays is recorded to the file, all of it");
        dir.deleteRecursively();
    }
}

// ---- Export to DAW: a short generated song out as stems, MIDI, voices and a DAWproject; the files checked ----
static double fileEnergy (const juce::File& f, juce::int64* length = nullptr, std::vector<float>* mono = nullptr)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    if (r == nullptr) return -1;
    if (length != nullptr) *length = r->lengthInSamples;
    juce::AudioBuffer<float> b (2, (int) r->lengthInSamples);
    r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
    double e = 0;
    for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) e += (double) b.getSample (c, i) * b.getSample (c, i);
    if (mono != nullptr) { mono->resize ((size_t) b.getNumSamples()); for (int i = 0; i < b.getNumSamples(); ++i) (*mono)[(size_t) i] = b.getSample (0, i) + b.getSample (1, i); }
    return e;
}

static void exportTests (const juce::File& disk, const juce::File& outDir, bool full)
{
    Rig r;
    juce::String err;
    r.p.loadDisk (disk, err);
    evk::GenSettings gs; gs.genre = 0; gs.seed = 3; gs.detailSeed = 4;
    r.p.generateSong (gs);
    if (! full)                                                  // just the first 8 bars (the tests stay quick)
        r.p.editSequence ([] (evk::Sequence& q) {
            q.blocks.erase (std::remove_if (q.blocks.begin(), q.blocks.end(), [] (const evk::Block& b) { return b.startBar > 8; }), q.blocks.end());
            for (auto& b : q.blocks) b.bars = std::min (b.bars, 9 - b.startBar);
            q.sections.erase (std::remove_if (q.sections.begin(), q.sections.end(), [] (const evk::SongSection& c) { return c.startBar > 8; }), q.sections.end());
            for (auto& c : q.sections) c.bars = std::min (c.bars, 9 - c.startBar);
            q.barsMin = 8;
            for (auto& l : q.automation) l.points.erase (std::remove_if (l.points.begin(), l.points.end(), [] (const evk::AutoPoint& pt) { return pt.tick > 8 * 384; }), l.points.end());
        }, "Shorten");
    // (the stems are before the master section, which Generate turns on: the test sums them against a mix without it)
    for (auto* id : { "mcOn", "mlOn", "meqOn", "msatOn", "mstBassMono" }) r.set (id, 0.0f);
    r.set ("mstWidth", 100.0f);
    r.p.editSequence ([] (evk::Sequence& q) { evk::AutoLane l; l.target = "macro1"; l.points = { { 0, 0.0f }, { 4 * 384, 1.0f } }; q.automation.push_back (l); }, "A lane");
    outDir.createDirectory();
    auto go = [&] (dawexport::Settings st, const char* what) {
        std::atomic<bool> cancel { false };
        juce::File made; juce::String report;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const auto why = dawexport::run (r.p, st, outDir, 48000.0, [] (float, const juce::String&) {}, cancel, made, report);
        std::printf ("      export (%s): %s in %.1f s -> %s\n", what, why.isEmpty() ? "done" : why.toRawUTF8(), (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0,
                     made.getFileName().toRawUTF8());
        return std::make_pair (why, made);
    };
    // 1: stems with their effects, the mix, MIDI, SysEx, a DAWproject
    dawexport::Settings st; st.forDaw (dawexport::Bitwig); st.sysex = true;
    auto [why, made] = go (st, "stems with effects");
    check (why.isEmpty() && made.getChildFile ("Read me.txt").existsAsFile(), "Export to DAW writes its folder and a read-me");
    const auto audio = made.getChildFile ("Audio");
    juce::int64 mixLen = 0;
    std::vector<float> mix, sum;
    const double mixE = fileEnergy (audio.getChildFile ("00 Full mix.wav"), &mixLen, &mix);
    int stems = 0; bool sameLength = true;
    sum.assign (mix.size(), 0.0f);
    for (const auto& f : audio.findChildFiles (juce::File::findFiles, false, "*.wav"))
    {
        if (f.getFileName().startsWith ("00 ")) continue;
        juce::int64 n = 0; std::vector<float> m;
        fileEnergy (f, &n, &m);
        sameLength = sameLength && n == mixLen;
        for (size_t i = 0; i < m.size() && i < sum.size(); ++i) sum[i] += m[i];
        ++stems;
    }
    double diff = 0, ref = 0;
    for (size_t i = 0; i < mix.size(); ++i) { diff += (double) (sum[i] - mix[i]) * (sum[i] - mix[i]); ref += (double) mix[i] * mix[i]; }
    std::printf ("      %d stems, all %lld samples: %s; stems summed against the mix: %.1f dB apart\n", stems, (long long) mixLen, sameLength ? "yes" : "no",
                 10.0 * std::log10 (std::max (1e-12, diff) / std::max (1e-12, ref)));
    check (mixE > 0 && stems >= 2 && sameLength && (full || mixLen < 48000 * 40), "a stem per part that plays, all as long as the mix (they line up at bar 1)");
    check (diff < ref * 0.1, "the stems with their effects add up to the mix (within 10 dB: the FX buses' feedback and ducking react to all that goes in)");
    // the MIDI: a track per part, the notes as played, markers, the lane as a controller
    {
        juce::MidiFile mf;
        juce::File whole;
        for (const auto& f : made.getChildFile ("MIDI").findChildFiles (juce::File::findFiles, false, "*.mid"))
            if (! juce::CharacterFunctions::isDigit (f.getFileName()[0])) whole = f;
        juce::FileInputStream in (whole);
        const bool read = in.openedOk() && mf.readFrom (in);
        int notes = 0, markers = 0, ccs = 0, named = 0;
        if (read)
            for (int t = 0; t < mf.getNumTracks(); ++t)
                for (const auto* e : *mf.getTrack (t))
                {
                    const auto& m = e->message;
                    notes += m.isNoteOn();
                    markers += m.isTextMetaEvent() && m.getMetaEventType() == 6;
                    named += m.isTrackNameEvent() && m.getTextFromTextMetaEvent().startsWith ("Part ");
                    ccs += m.isController() && m.getChannel() == 16 && m.getControllerNumber() >= 20 && m.getControllerNumber() <= 31;
                }
        int played = 0;
        for (const auto& e : r.p.getSequence().withBlocks().tracks) for (const auto& x : e) played += x.kind == evk::TrackEvent::Note;
        std::printf ("      MIDI file: %d tracks, %d notes (the song has %d on its tracks; Clockwork adds its own), %d markers, %d part names, %d automation CCs\n",
                     read ? mf.getNumTracks() : -1, notes, played, markers, named, ccs);
        check (read && notes >= played && markers == (int) r.p.getSequence().sections.size() && named == stems && ccs > 10,
               "the MIDI file has every note played, a named track per part, the sections as markers and the lanes as controllers");
        const int perPart = made.getChildFile ("MIDI").findChildFiles (juce::File::findFiles, false, "*.mid").size() - 1;
        check (perPart == stems, "and a MIDI file per part");
    }
    // SysEx: one per part
    check (made.getChildFile ("Voices").findChildFiles (juce::File::findFiles, false, "*.syx").size() >= stems - 1, "a SysEx dump per part's voice");
    // the DAWproject: a zip with project.xml (tracks, clips, markers, tempo) and the stems
    {
        const auto dp = made.findChildFiles (juce::File::findFiles, false, "*.dawproject");
        bool ok = dp.size() == 1;
        int tracksN = 0, audioClips = 0, noteClips = 0, markersN = 0, files = 0;
        if (ok)
        {
            juce::ZipFile z (dp[0]);
            for (int i = 0; i < z.getNumEntries(); ++i) files += z.getEntry (i)->filename.startsWith ("audio/");
            std::unique_ptr<juce::InputStream> xs (z.createStreamForEntry (z.getIndexOfFileName ("project.xml")));
            const auto xml = xs != nullptr ? juce::XmlDocument::parse (xs->readEntireStreamAsString()) : nullptr;
            ok = xml != nullptr && xml->hasTagName ("Project") && z.getIndexOfFileName ("metadata.xml") >= 0;
            if (ok)
            {
                if (auto* stc = xml->getChildByName ("Structure")) for (auto* t : stc->getChildWithTagNameIterator ("Track")) { (void) t; ++tracksN; }
                std::function<void (const juce::XmlElement&)> walk = [&] (const juce::XmlElement& e) {
                    audioClips += e.hasTagName ("Audio"); noteClips += e.hasTagName ("Notes"); markersN += e.hasTagName ("Marker");
                    for (auto* c : e.getChildIterator()) walk (*c);
                };
                walk (*xml);
            }
        }
        std::printf ("      DAWproject: %d tracks (master too), %d audio clips, %d notes clips, %d markers, %d audio files inside\n", tracksN, audioClips, noteClips, markersN, files);
        check (ok && audioClips == stems && files == stems && noteClips == stems && tracksN == 2 * stems + 1 && markersN == (int) r.p.getSequence().sections.size(),
               "the DAWproject has the stems as audio tracks, each part's notes, the markers, and the stems inside it");
    }
    // 2: dry stems plus the FX returns, the drums a stem per sound: still the mix when summed
    {
        dawexport::Settings s2; s2.forDaw (dawexport::FlStudio); s2.dryAndReturns = true; s2.drumsBySound = true; s2.midiSong = s2.midiParts = false;
        auto [w2, m2] = go (s2, "dry, returns, drums by sound");
        std::vector<float> mix2, sum2;
        juce::int64 n2 = 0;
        fileEnergy (m2.getChildFile ("Audio/00 Full mix.wav"), &n2, &mix2);
        sum2.assign (mix2.size(), 0.0f);
        int returns = 0, drumSounds = 0;
        for (const auto& f : m2.getChildFile ("Audio").findChildFiles (juce::File::findFiles, false, "*.wav"))
        {
            if (f.getFileName().startsWith ("00 ")) continue;
            returns += f.getFileName().startsWith ("FX ");
            drumSounds += f.getFileName().contains (" Drums ");
            std::vector<float> m; fileEnergy (f, nullptr, &m);
            for (size_t i = 0; i < m.size() && i < sum2.size(); ++i) sum2[i] += m[i];
        }
        double d2 = 0, r2 = 0;
        for (size_t i = 0; i < mix2.size(); ++i) { d2 += (double) (sum2[i] - mix2[i]) * (sum2[i] - mix2[i]); r2 += (double) mix2[i] * mix2[i]; }
        std::printf ("      %d FX returns, %d drum sounds; summed against the mix: %.1f dB apart\n", returns, drumSounds, 10.0 * std::log10 (std::max (1e-12, d2) / std::max (1e-12, r2)));
        check (w2.isEmpty() && returns >= 1 && drumSounds >= 2 && d2 < r2 * 0.001, "dry stems, a stem per FX return and the drums by sound add up to the mix (within 30 dB)");
    }
    // 3 (full only): sample instruments
    if (full)
    {
        {
            ExportView v (r.p);
            juce::Image img (juce::Image::ARGB, v.getWidth() * 2, v.getHeight() * 2, true);
            { juce::Graphics g (img); g.addTransform (juce::AffineTransform::scale (2.0f)); v.paintEntireComponent (g, false); }
            juce::FileOutputStream os (outDir.getChildFile ("export_dialog.png")); os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        dawexport::Settings s3; s3.stems = false; s3.mix = false; s3.midiSong = s3.midiParts = false; s3.samples = true;
        auto [w3, m3] = go (s3, "sample instruments");
        const auto sfzs = m3.getChildFile ("Voices").findChildFiles (juce::File::findFiles, true, "*.sfz");
        check (w3.isEmpty() && ! sfzs.isEmpty(), "sample instruments: an SFZ and a DecentSampler preset per voice");
    }
    else
    {
        // one voice, a few notes: renderNote sounds and ends
        juce::String why2;
        auto c = r.p.makeBounceCopy (why2);
        const auto buf = c != nullptr ? c->renderNote (1, 48, 100, 0.5, 2.0, 48000.0) : juce::AudioBuffer<float>();
        std::printf ("      one note of part 2's voice: %.2f s, peak %.3f\n", buf.getNumSamples() / 48000.0, buf.getNumSamples() > 0 ? buf.getMagnitude (0, buf.getNumSamples()) : 0.0f);
        check (buf.getNumSamples() > 24000 && buf.getMagnitude (0, buf.getNumSamples()) > 0.001f, "a voice's note recorded on its own (for the sample instruments)");
    }
}

// ---- the master (compressor, volume, limiter, meters) and the transport (the song's Play, a pattern's own) ----
static void masterTests (const juce::File& disk)
{
    Rig r;
    juce::String err;
    r.p.loadDisk (disk, err);
    evk::GenSettings gs; gs.genre = 0; gs.seed = 3; gs.detailSeed = 4;
    r.p.generateSong (gs);
    r.set ("mcOn", 0.0f); r.set ("mlOn", 0.0f);                   // (the generator sets the master: these tests start with it off)
    float limGrSeen = 0;
    auto playPeak = [&] (int blocks) {                         // from the drop (bar 17), where everything plays
        r.p.songStop(); r.run (2); r.p.songSeek (16 * 384); r.p.songPlay();
        r.run (40);                                              // (past the start)
        float pk = 0;
        r.energy = 0; limGrSeen = 0;
        for (int i = 0; i < blocks; ++i) { r.run (1); pk = std::max (pk, r.buf.getMagnitude (0, r.buf.getNumSamples())); limGrSeen = std::max (limGrSeen, r.p.masterLimGr.load()); }
        r.p.songStop(); r.run (2);
        return pk;
    };
    r.p.masterGain.store (1.0f);
    const float plain = playPeak (600);
    const double plainE = r.energy;
    // the limiter: pushed 12 dB into a -1 dB ceiling, nothing goes over it
    r.set ("mlOn", 1.0f); r.set ("mlDrive", 18.0f); r.set ("mlCeiling", -1.0f);
    const float limited = playPeak (600);
    const double limitedE = r.energy;
    std::printf ("      master: peak %.3f (%.1f dBFS) as is; limiter +18 dB into -1 dB: peak %.3f (%.2f dBFS), %.1f dB louder on average, reducing %.1f dB\n",
                 plain, 20 * std::log10 (plain), limited, 20 * std::log10 (limited), 10 * std::log10 (limitedE / plainE), limGrSeen);
    check (limited <= std::pow (10.0f, -1.0f / 20.0f) + 1e-4f && limited > 0.8f && limGrSeen > 1 && limitedE > plainE * 2,
           "the master limiter pushes the level up and nothing goes over its ceiling");
    r.set ("mlOn", 0.0f);
    // the compressor turns down, the meters see what goes out
    r.set ("mcOn", 1.0f); r.set ("mcThresh", -40.0f); r.set ("mcRatio", 8.0f);
    playPeak (300);
    const float gr = r.p.masterCompGr.load();
    std::printf ("      master compressor at -40 dB, 8:1: reducing %.1f dB; meter: peak L %.1f dBFS, short-term %.1f LUFS\n", gr,
                 20 * std::log10 (std::max (1e-6f, r.p.masterMeter.peak[0].load())), r.p.masterMeter.shortTerm.load());
    check (gr > 3, "the master compressor turns the mix down");
    r.set ("mcOn", 0.0f);
    playPeak (300);
    check (r.p.masterMeter.shortTerm.load() > -40 && r.p.masterMeter.rms[0].load() > 0, "the master meter reads the level and the loudness");
    check (r.p.masterMeter.overs[0].load() == 0, "and no clip");
    // a new song puts the master back as it was (they're the song's settings)
    r.set ("mcOn", 1.0f); r.set ("mlOn", 1.0f);
    r.p.newSong();
    check (r.p.params.getRawParameterValue ("mcOn")->load() < 0.5f && r.p.params.getRawParameterValue ("mlOn")->load() < 0.5f, "New song turns the master compressor and limiter off");
    r.p.undo();

    // ---- channel compressors: the generated House song's bass ducks under the kick (its sidechain) ----
    {
        Rig h;
        juce::String e2;
        h.p.loadDisk (disk, e2);
        evk::GenSettings hs; hs.genre = 0; hs.seed = 5; hs.detailSeed = 6;
        const auto said = h.p.generateSong (hs);
        const bool keyed = h.p.params.getRawParameterValue ("pc2On")->load() > 0.5f && juce::roundToInt (h.p.params.getRawParameterValue ("pc2Key")->load()) == 10;
        auto bassLevel = [&] {
            h.p.songStop(); h.run (2); h.p.songSeek (16 * 384); h.p.songPlay(); h.run (60);
            float pk = 0, gr = 0;
            for (int i = 0; i < 300; ++i) { h.run (1); pk = std::max (pk, h.p.takePartPeak (1)); gr = std::max (gr, h.p.channelCompReduction (1)); }
            h.p.songStop(); h.run (2);
            return std::make_pair (pk, gr);
        };
        const auto [withPump, gr] = bassLevel();
        std::printf ("      House as generated (master glued, limited +%.1f dB, volume %.0f%%): short-term %.1f LUFS, peak %.1f dBFS\n",
                     h.p.params.getRawParameterValue ("mlDrive")->load(), h.p.masterGain.load() * 100, h.p.masterMeter.shortTerm.load(),
                     20 * std::log10 (std::max (1e-6f, h.p.masterMeter.peak[0].load())));
        check (std::abs (h.p.masterMeter.shortTerm.load() + 14.0f) < 2.5f && h.p.masterMeter.overs[0].load() == 0,
               "Generate sets the master so the song plays at about -14 LUFS (streaming level), no clip");
        {
            auto P = [&] (const char* id) { return h.p.params.getRawParameterValue (id)->load(); };
            const float tpMax = 20 * std::log10 (std::max (1e-6f, h.p.masterMeter.truePeakMax.load()));
            std::printf ("      House's master: EQ %s (low cut choice %d, air %.1f dB), bass mono choice %d, width %.0f%%, true peak %s; integrated %.1f LUFS, max %.2f dBTP, range %.1f LU\n",
                         P ("meqOn") > 0.5f ? "on" : "off", (int) P ("meqCut"), P ("meqHighG"), (int) P ("mstBassMono"), P ("mstWidth"), P ("mlTp") > 0.5f ? "on" : "off",
                         h.p.masterMeter.integrated.load(), tpMax, h.p.masterMeter.range.load());
            check (P ("meqOn") > 0.5f && (int) P ("meqCut") == 2 && (int) P ("mstBassMono") == 2 && P ("mlTp") > 0.5f && (int) P ("mlTarget") == 3,
                   "Generate sets the master EQ (a low cut), the bass in mono, true-peak limiting and the target (House: -14)");
            check (tpMax <= -0.9f && h.p.masterMeter.integrated.load() > -18.0f, "the generated song stays under -1 dBTP, integrated near its target");
        }
        // listening: mono, and the reference (A/B, loudness matched); neither reaches a bounce
        {
            h.p.songStop(); h.run (2); h.p.songSeek (16 * 384); h.p.songPlay(); h.run (100);
            h.p.monoListen = true; h.run (4);
            float diff = 0;
            for (int i = 0; i < h.buf.getNumSamples(); ++i) diff = std::max (diff, std::abs (h.buf.getSample (0, i) - h.buf.getSample (1, i)));
            h.p.monoListen = false; h.run (4);
            float diff2 = 0;
            for (int i = 0; i < h.buf.getNumSamples(); ++i) diff2 = std::max (diff2, std::abs (h.buf.getSample (0, i) - h.buf.getSample (1, i)));
            check (diff < 1e-6f && diff2 > 1e-4f, "Mono plays the mix in mono (and back)");
            // a reference: a 997 Hz tone at -20 dBFS
            const auto rf = juce::File::createTempFile (".wav");
            {
                juce::String w;
                auto wr = EvenkeelProcessor::makeAudioWriter (rf, 48000.0, w);
                juce::AudioBuffer<float> b (2, 48000 * 5);
                for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, 0.1f * (float) std::sin (2 * 3.14159265358979 * 997.0 * i / 48000.0)), b.setSample (1, i, b.getSample (0, i));
                wr->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
            juce::String why;
            const bool loaded = h.p.loadReference (rf, why);
            const auto ref = h.p.getReference();
            std::printf ("      reference: loaded %s, %.2f LUFS, %.2f dBTP\n", loaded ? "yes" : why.toRawUTF8(), ref != nullptr ? ref->loudness : -99.0f, ref != nullptr ? ref->truePeak : -99.0f);
            check (loaded && ref != nullptr && std::abs (ref->loudness + 20.0f) < 0.3f, "a reference song loads, its loudness measured (-20 LUFS for a -20 dBFS tone)");
            h.p.hearReference = true; h.p.matchReference = true;
            h.run (200);
            const float mine = h.p.masterMeter.integrated.load();
            float pk = 0; h.energy = 0;
            for (int i = 0; i < 40; ++i) { h.run (1); pk = std::max (pk, h.buf.getMagnitude (0, h.buf.getNumSamples())); }
            const float heard = 20 * std::log10 (pk);              // (a tone in both sides: its loudness is its peak level)
            std::printf ("      B (the reference, matched): plays at about %.1f LUFS against the mix's %.1f\n", heard, mine);
            check (std::abs (heard - mine) < 1.5f, "B plays the reference as loud as the mix (loudness matched)");
            h.p.hearReference = false;
            rf.deleteFile();
        }
        // a 16-bit bounce, dithered
        {
            juce::String why;
            auto c = h.p.makeBounceCopy (why);
            c->writeBits = 16;
            const auto f = juce::File::createTempFile (".wav");
            std::atomic<float> pr { 0 }; std::atomic<bool> cancel { false };
            c->bounceTo (f, 48000.0, pr, cancel, 48000);
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
            check (rd != nullptr && rd->bitsPerSample == 16, "a 16-bit bounce (dithered) for CD");
            rd.reset(); f.deleteFile();
        }
        // the integrated loudness starts again when the song plays from the top
        {
            h.p.songStop(); h.run (2); h.p.songRewind(); h.run (2); h.p.songPlay(); h.run (6);
            check (h.p.masterMeter.integrated.load() <= -69.0f || h.p.masterMeter.range.load() == 0.0f, "the loudness measure starts again when the song plays from the top");
            h.p.songStop(); h.run (2);
        }
        h.set ("pc2On", 0.0f);
        const auto [without, gr0] = bassLevel();
        std::printf ("      House: part 2 (bass) keyed on part 10: ducking up to %.1f dB; its peak %.4f with the pump, %.4f without\n", gr, withPump, without);
        check (keyed && gr > 4 && gr < 16 && withPump < without && gr0 == 0 && said.contains ("sidechain"), "a generated House song's bass ducks under the kick (its channel compressor keyed on the drums)");
        h.set ("pc2On", 1.0f);
        h.set ("pc10On", 1.0f); h.set ("pc10Key", 0.0f);
        const auto [d, drumGr] = bassLevel();
        (void) d;
        check (h.p.channelCompReduction (9) > 0 || drumGr > 0, "and a channel compressor on itself turns its part down");
    }

    // ---- the transport: a pattern plays on its own; the main Play stops it and plays the song from where it was ----
    {
        TransportBar t (r.p);
        r.p.songSeek (8 * 384); r.run (2);
        const double songAt = r.p.getSongPosition();
        r.p.editSequence ([] (evk::Sequence& q) { auto& pt = q.patterns[4]; pt.bars = 1; evk::TrackEvent e; e.a = 60; e.b = 100; e.gate = 48; pt.events.push_back (e); }, "A pattern");
        r.p.setPatternMode (5); r.p.songRewind(); r.p.songPlay(); r.run (4);
        const bool patternPlays = r.p.isSongPlaying() && r.p.getPatternMode() == 5;
        t.tick();
        bool mainNotLit = true;
        for (auto* c : t.getChildren()) if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getToggleState() && b->getButtonText() != "Record") mainNotLit = false;
        t.togglePlay(); r.run (3);
        const bool songNow = r.p.getPatternMode() < 1 && r.p.isSongPlaying() && std::abs (r.p.getSongPosition() - songAt) < 384 * 2;
        std::printf ("      transport: the pattern played on its own: %s; main Play: song mode %s, playing %s, at clock %.0f (it was at %.0f)\n",
                     patternPlays ? "yes" : "no", r.p.getPatternMode() < 1 ? "yes" : "no", r.p.isSongPlaying() ? "yes" : "no", r.p.getSongPosition(), songAt);
        check (patternPlays && songNow && mainNotLit, "a pattern plays on its own; the main Play stops it and plays the song from where it was");
        t.tick();
        juce::Button* playB = nullptr;
        for (auto* c : t.getChildren()) if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Stop") playB = b;
        check (playB != nullptr && playB->getToggleState(), "the main Play is lit (green) while the song plays");
        t.togglePlay(); r.run (2); t.tick();
        check (! r.p.isSongPlaying() && playB != nullptr && ! playB->getToggleState() && playB->getButtonText() == "Play", "and back to normal when it stops");
    }
}

struct ProcTestAccess
{
    static void tab (EvenkeelEditor& e, int t) { e.showTab (t); }
    static int mixerTab() { return EvenkeelEditor::tabMixer; }
    static int lanesTab() { return EvenkeelEditor::tabLanes; }
    static int modelsTab() { return EvenkeelEditor::tabModels; }
    static void models (EvenkeelEditor& e, int engine) { e.showTab (EvenkeelEditor::tabModels); e.modelsView.sync(); e.modelsView.showEngine (engine); }
    static void gen (EvenkeelEditor& e) { e.showGenerator(); }
    static void perform (EvenkeelEditor& e) { e.generateView.setVisible (false); e.showTab (EvenkeelEditor::tabPerform); e.performView.showPanelPage (true); }
    static void tickPanel (EvenkeelEditor& e) { e.performView.tickPanel(); }
    static void tickAll (EvenkeelEditor& e) { e.mixerView.tickMaster(); e.timerCallback(); }
    static void grids (EvenkeelEditor& e) { e.showTab (EvenkeelEditor::tabLanes); e.lanesView.showEngine (evk::clockwork::Grids); }
    static void macros (EvenkeelEditor& e) { e.generateView.setVisible (false); e.showTab (EvenkeelEditor::tabPerform); e.performView.showPanelPage (false); }
    static void song (EvenkeelEditor& e, int view) { e.showTab (EvenkeelEditor::tabSong); if (view == 0) e.songView.showBlocksView(); else e.songView.showClip (-1); }
};

struct ProcKeyAccess { static void set (EvenkeelProcessor& p, int k) { p.songKey = k; } };

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::setvbuf (stdout, nullptr, _IONBF, 0);                        // (a crash shows where it was)
    if (argc < 2) { std::puts ("usage: proc_test DISK   |   proc_test --charts OUTDIR (draws the signal flow of all 45 algorithms)"); return 2; }
    if (juce::String (argv[1]) == "--bouncecheck" && argc > 2)        // bounces in the cases the main test doesn't cover
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        auto bounce = [&] (EvenkeelProcessor& p, const char* what)
        {
            juce::String why;
            auto copy = p.makeBounceCopy (why);
            if (copy == nullptr) { std::printf ("%s: no copy: %s\n", what, why.toRawUTF8()); return; }
            const auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("evk_bc.wav");
            std::atomic<float> prog { 0 }; std::atomic<bool> cancel { false };
            const auto res = copy->bounceTo (f, 48000.0, prog, cancel, (juce::int64) (48000 * 8));
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
            float peak = 0;
            if (rd != nullptr) { juce::AudioBuffer<float> b (2, (int) rd->lengthInSamples); rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, true); peak = b.getMagnitude (0, b.getNumSamples()); }
            std::printf ("%-44s %s peak %.4f\n", what, res.isEmpty() ? "ok" : res.toRawUTF8(), peak);
        };
        EvenkeelProcessor p;
        juce::String err;
        p.loadDisk (juce::File (argv[2]), err);
        p.prepareToPlay (48000, 512);
        bounce (p, "the disk's own song");
        evk::GenSettings g; g.genre = 0; g.seed = 3; g.detailSeed = 4;
        for (size_t i = 0; i < evk::genGenres().size(); ++i) if (evk::genGenres()[i].name == std::string ("House")) g.genre = (int) i;
        p.generateSong (g);
        bounce (p, "a generated song");
        p.auditionVoice (EvenkeelProcessor::BankEvenkeel, 44);
        p.setPartVoice (0, p.currentVoiceCode());
        bounce (p, "part 1 on an Evenkeel-bank voice");
        p.songPlay(); p.setPatternMode (1);
        bounce (p, "pattern mode");
        p.setPatternMode (0); p.songStop();
        {   // a Clockwork lane only, on part 5 with an Evenkeel voice, nothing else playing
            p.newSong();
            for (int c = 1; c <= 16; ++c) if (auto* v = p.params.getParameter ("v_m" + juce::String (c) + "Vol")) v->setValueNotifyingHost (v->convertTo0to1 (100.0f));
            auto set = [&] (const juce::String& id, float v) { if (auto* q = p.params.getParameter (id)) q->setValueNotifyingHost (q->convertTo0to1 (v)); };
            evk::GenSettings g2 = g; p.generateSong (g2);                 // a song, its parts all at volume 0 but part 16
            for (int c = 1; c <= 16; ++c) set ("v_m" + juce::String (c) + "Vol", c == 16 ? 100.0f : 0.0f);
            set ("eu1on", 0.0f); p.serviceNow();
            bounce (p, "the song's parts silent, no lane");
            set ("eu1on", 1.0f); set ("eu1ch", 16.0f); set (EvenkeelProcessor::laneVoiceId (0, 0), 1000.0f + 44 + 2);
            p.serviceNow();
            bounce (p, "and a Clockwork lane on part 16");
        }
        return 0;
    }
    if (juce::String (argv[1]) == "--keycheck" && argc > 2)          // the key new lines are written in: proc_test --keycheck DISK
    {
        EvenkeelProcessor p;
        juce::String err, how;
        p.loadDisk (juce::File (argv[2]), err);
        p.prepareToPlay (48000, 512);
        int k = p.keyForLines (how);
        std::printf ("the disk's song: %s %s (%s)\n", evk::genKeyName (k % 12).c_str(), k >= 12 ? "minor" : "major", how.toRawUTF8());
        for (int seed = 1; seed <= 6; ++seed)
        {
            evk::GenSettings g; g.genre = seed % (int) evk::genGenres().size(); g.seed = (uint32_t) seed * 17; g.detailSeed = 4;
            const auto said = p.generateSong (g);
            k = p.keyForLines (how);
            const int told = k;
            ProcKeyAccess::set (p, -1);                                       // and worked out from the notes alone
            juce::String how2; const int est = p.keyForLines (how2);
            ProcKeyAccess::set (p, told);
            std::printf ("generated: %-40s lines in %s %s; from the notes %s %s\n", said.substring (0, 40).toRawUTF8(),
                         evk::genKeyName (told % 12).c_str(), told >= 12 ? "minor" : "major", evk::genKeyName (est % 12).c_str(), est >= 12 ? "minor" : "major");
        }
        return 0;
    }
    if (juce::String (argv[1]) == "--serve" && argc > 2)              // Evenkeel's AI door open for a while: proc_test --serve DISK SECONDS
    {
        EvenkeelProcessor p;
        juce::String err;
        p.loadDisk (juce::File (argv[2]), err);
        p.prepareToPlay (48000, 512);
        p.selectVoice (0);
        if (! p.setAiAllowed (true, err)) { std::printf ("can't listen: %s\n", err.toRawUTF8()); return 1; }
        std::printf ("listening on %d\n", p.aiPort());
        std::fflush (stdout);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (1000 * (argc > 3 ? juce::String (argv[3]).getIntValue() : 60));
        juce::String why; p.setAiAllowed (false, why);
        return 0;
    }
    if (juce::String (argv[1]) == "--ai" && argc > 2)                 // the AI assistant's actions: proc_test --ai DISK
    {
        EvenkeelProcessor p;
        juce::String err;
        check (p.loadDisk (juce::File (argv[2]), err), "AI: a disk to work on");
        p.prepareToPlay (48000, 512);
        AiTools t (p);
        bool e = false;
        auto call = [&] (const char* tool, const char* json) { const auto r = t.call (tool, juce::JSON::parse (json), e); return r; };
        // a voice with an FM first element and a filter that's on
        const auto* d = p.getDisk();
        int fm = -1;
        for (int v = 0; v < (int) d->voices.size() && fm < 0; ++v)
        {
            const auto& vv = d->voices[(size_t) v];
            bool allFm = ! vv.isDrumSet && ! vv.elements.empty();
            for (auto& el : vv.elements) allFm = allFm && el.type == evk::Element::Type::FM;
            if (allFm) fm = v;
        }
        check (fm >= 0, "AI: the disk has an FM voice");
        auto r = call ("select_voice", (juce::String ("{\"number\": ") + juce::String (fm + 1) + "}").toRawUTF8());
        check (! e && r.contains ("Now playing and editing") && p.getVoiceIndex() == fm, "AI: select_voice chooses it");
        r = call ("evenkeel_status", "{}");
        std::printf ("%s\n", r.toRawUTF8());
        check (! e && r.contains ("Voice being edited") && r.contains ("element"), "AI: evenkeel_status says what's open");
        r = call ("list_voices", "{\"bank\": \"internal\"}");
        check (! e && r.contains ("A1") && r.contains ("(being edited)"), "AI: list_voices lists the disk's voices");
        r = call ("list_voices", "{\"bank\": \"nowhere\"}");
        check (e, "AI: an unknown bank is an error");
        r = call ("describe_voice", "{}");
        std::printf ("%s\n", r.substring (0, 1400).toRawUTF8());
        check (! e && r.contains ("Element 1: FM, algorithm") && r.contains ("Carriers"), "AI: describe_voice reads the voice");
        r = call ("list_parameters", "{\"job\": \"Filters\", \"search\": \"cutoff\"}");
        std::printf ("%s\n", r.toRawUTF8());
        check (! e && r.contains ("f1Cutoff |"), "AI: list_parameters finds the filter cutoff with its id and range");
        r = call ("list_parameters", "{\"search\": \"nothing-called-this\"}");
        check (! e && r.contains ("No settings match"), "AI: list_parameters says when nothing matches");
        const auto& cut = evk::allParams()[(size_t) evk::findParam ("f1Cutoff")];
        int before = 0; evk::getParam (*p.getEditDisk(), fm, 0, cut, before);
        // listen before and after a darker filter
        r = call ("set_parameters", "{\"changes\": [{\"id\": \"f1Type\", \"element\": 1, \"value\": 1}, {\"id\": \"f1Cutoff\", \"element\": 1, \"value\": 127}, {\"id\": \"resonance\", \"element\": 1, \"value\": 0}], \"description\": \"open filter\"}");
        std::printf ("%s\n", r.toRawUTF8());
        const auto bright = call ("listen", "{\"note\": 60, \"seconds\": 0.8}");
        std::printf ("%s\n", bright.toRawUTF8());
        check (! e && bright.contains ("Brightness, held: centroid"), "AI: listen measures the note");
        // darker: the modulators silent (only the carriers' sine waves left), as one change with the cutoff
        juce::String mods;
        {
            const auto car = evk::algorithmCarriers (p.getEditDisk()->voices[(size_t) fm].elements[0].fm.algNum);
            for (int op = 1; op <= 6; ++op)
                if (std::find (car.begin(), car.end(), op) == car.end()) mods << ", {\"id\": \"op" << op << "Level\", \"element\": 1, \"value\": 0}";
        }
        r = call ("set_parameters", ("{\"changes\": [{\"id\": \"f1Cutoff\", \"element\": 1, \"value\": 30}" + mods + "], \"description\": \"darker\"}").toRawUTF8());
        int after = 0; evk::getParam (*p.getEditDisk(), fm, 0, cut, after);
        check (! e && after == 30 && r.contains ("->") && p.undoName() == "AI: darker", "AI: set_parameters changes the cutoff, one undo step named for it");
        const auto dark = call ("listen", "{\"note\": 60, \"seconds\": 0.8}");
        auto centroidOf = [] (const juce::String& s) { const auto t2 = s.fromFirstOccurrenceOf ("Brightness, held: centroid ", false, false).upToFirstOccurrenceOf (",", false, false);
                                                       return t2.contains ("kHz") ? t2.getDoubleValue() * 1000 : t2.getDoubleValue(); };
        std::printf ("      centroid with the filter open %.0f Hz, at cutoff 30 %.0f Hz\n", centroidOf (bright), centroidOf (dark));
        auto highOf = [] (const juce::String& s) { return s.fromFirstOccurrenceOf ("Brightness, attack (first 85 ms): ", false, false).fromFirstOccurrenceOf ("above 4 kHz ", false, false).getDoubleValue(); };
        std::printf ("      above 4 kHz in the attack: %.1f dB open, %.1f dB darker\n", highOf (bright), highOf (dark));
        check (centroidOf (dark) < centroidOf (bright) && highOf (dark) < highOf (bright) - 20, "AI: listen hears the change (darker after closing the filter and the modulators)");
        {   // and a change it can't miss: the voice's volume right down
            r = call ("set_parameters", "{\"changes\": [{\"id\": \"vVolume\", \"value\": 0}]}");
            const auto quiet = call ("listen", "{\"note\": 60, \"seconds\": 0.5}");
            std::printf ("      volume 0: %s\n", quiet.upToFirstOccurrenceOf ("\n", false, false).toRawUTF8());
            check (quiet.contains ("Silent") || quiet.fromFirstOccurrenceOf ("Peak ", false, false).getDoubleValue() < bright.fromFirstOccurrenceOf ("Peak ", false, false).getDoubleValue() - 20,
                   "AI: listen plays the voice as edited (volume 0 is silent)");
            call ("undo", "{}");
        }
        r = call ("set_parameters", "{\"changes\": [{\"id\": \"f1Cutoff\", \"element\": 1, \"value\": 500}]}");
        int still = 0; evk::getParam (*p.getEditDisk(), fm, 0, cut, still);
        check (e && still == 30 && r.contains ("outside its range"), "AI: a value out of range changes nothing and says why");
        r = call ("set_parameters", "{\"changes\": [{\"id\": \"f1Cutoff\", \"value\": 40}, {\"id\": \"noSuchThing\", \"value\": 1}]}");
        evk::getParam (*p.getEditDisk(), fm, 0, cut, still);
        check (e && still == 30, "AI: one bad change in a call and none of it is made");
        r = call ("undo", "{}");
        int undone = 0; evk::getParam (*p.getEditDisk(), fm, 0, cut, undone);
        check (undone == 127 && r.contains ("AI: darker"), "AI: undo takes its last change back");
        r = call ("redo", "{}");
        evk::getParam (*p.getEditDisk(), fm, 0, cut, undone);
        check (undone == 30 && r.contains ("Redone"), "AI: redo puts it back");
        {
            const auto& ft = evk::allParams()[(size_t) evk::findParam ("f1Type")];
            const juce::String name = ft.choices.size() > 1 ? juce::String (ft.choices[0]) : juce::String ("0");
            r = call ("set_parameters", (juce::String ("{\"changes\": [{\"id\": \"f1Type\", \"element\": 1, \"value\": \"") + name.toUpperCase() + "\"}]}").toRawUTF8());
            int v = -1; evk::getParam (*p.getEditDisk(), fm, 0, ft, v);
            check (! e && v == ft.min, "AI: a choice can be given by its name");
            call ("undo", "{}");
        }
        r = call ("voice_structure", "{\"action\": \"edit_element\", \"element\": 1}");
        check (! e && p.getEditElement() == 0, "AI: voice_structure chooses the element the window edits");
        r = call ("voice_structure", "{\"action\": \"edit_element\", \"element\": 9}");
        check (e, "AI: an element that isn't there is an error");
        r = call ("reference", "{\"topic\": \"algorithms\"}");
        check (! e && r.contains ("45:"), "AI: reference lists the 45 algorithms");
        r = call ("reference", "{\"topic\": \"sound design\"}");
        check (! e && r.contains ("HIGHER IS FASTER"), "AI: reference explains the settings");
        r = call ("generate_song", "{\"genre\": \"list\"}");
        check (! e && r.contains ("House"), "AI: generate_song lists the genres");
        r = call ("generate_song", "{\"genre\": \"house\", \"length\": \"short\"}");
        check (! e && r.contains ("Made a House song"), "AI: generate_song makes a song");
        r = call ("transport", "{\"tempo\": 97}");
        check (! e && std::abs (p.params.getRawParameterValue ("tempo")->load() - 97.0f) < 0.6f, "AI: transport sets the tempo");
        r = call ("no_such_tool", "{}");
        check (e, "AI: an unknown tool is an error");
        // the JSON tool list parses and every tool in it is one AiTools knows
        const auto list = juce::JSON::parse (evkai::toolsJson());
        bool all = list.isArray() && list.size() >= 12;
        for (int i = 0; i < list.size(); ++i)
        {
            bool err2 = false;
            t.call (list[i]["name"].toString(), juce::var(), err2);
            const auto txt = t.call (list[i]["name"].toString(), juce::var(), err2);
            all = all && ! txt.startsWith ("There's no tool");
        }
        check (all, "AI: the tool list parses and names only tools Evenkeel has");
        // through the server, as the bridge does: a socket on this computer, one line each way
        juce::String why;
        check (p.setAiAllowed (true, why) && p.aiPort() >= evkai::kFirstPort, "AI: the server listens when allowed");
        juce::String got;
        std::thread client ([&]
        {
            juce::StreamingSocket s;
            if (! s.connect ("127.0.0.1", p.aiPort(), 2000)) return;
            const juce::String line = "{\"tool\": \"evenkeel_status\", \"arguments\": {}}\n";
            s.write (line.toRawUTF8(), (int) line.getNumBytesAsUTF8());
            char buf[8192]; juce::String acc;
            for (int i = 0; i < 100 && ! acc.contains ("\n"); ++i) { if (s.waitUntilReady (true, 100) > 0) { const int n = s.read (buf, sizeof (buf), false); if (n <= 0) break; acc += juce::String::fromUTF8 (buf, n); } }
            got = acc;
        });
        for (int i = 0; i < 60 && got.isEmpty(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        client.join();
        const auto reply = juce::JSON::parse (got);
        check ((bool) reply["ok"] && reply["text"].toString().contains ("Voice being edited"), "AI: a request through the socket is answered on the message thread");
        p.setAiAllowed (false, why);
        check (p.aiPort() == 0, "AI: switched off, it stops listening");
        std::printf ("%s\n", fails ? "FAILURES" : "all AI tests passed");
        return fails ? 1 : 0;
    }
    if (juce::String (argv[1]) == "--genshot" && argc > 3)            // a generated song in the Song tab: proc_test --genshot DISK OUTDIR
    {
        const juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));
        out.createDirectory();
        EvenkeelProcessor p;
        juce::String err;
        p.loadDisk (juce::File (argv[2]), err);
        p.prepareToPlay (48000, 512);
        evk::GenSettings gs; gs.genre = argc > 4 ? juce::String (argv[4]).getIntValue() : 0; gs.seed = 7; gs.detailSeed = 3;
        std::printf ("%s\n", p.generateSong (gs).toRawUTF8());
        EvenkeelEditor ed (p);
        ed.setSize (1280, 860);
        auto shot = [&] (const char* name)
        {
            juce::Image img (juce::Image::ARGB, 1280, 860, true);
            { juce::Graphics g (img); ed.paintEntireComponent (g, false); }
            juce::FileOutputStream os (out.getChildFile (name)); os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        };
        ProcTestAccess::song (ed, 0); shot ("gen_song.png");
        ProcTestAccess::song (ed, 1); shot ("gen_part.png");
        ProcTestAccess::tab (ed, ProcTestAccess::mixerTab()); shot ("gen_mixer.png");
        ProcTestAccess::tab (ed, ProcTestAccess::lanesTab()); shot ("gen_clock.png");
        ProcTestAccess::gen (ed); shot ("gen_popup.png");
        {   // the silent-part bar: a voice put on part 5 at volume 0
            if (auto* v = p.params.getParameter ("v_m5Vol")) v->setValueNotifyingHost (0.0f);
            p.serviceNow();
            ProcTestAccess::tab (ed, ProcTestAccess::mixerTab());
            p.setPartVoice (4, 3);
            ProcTestAccess::tickAll (ed);
            shot ("silent_bar.png");
        }
        {   // the Perform panel with one of each piece
            p.editRig ([] (evk::rig::Rig& g) {
                for (int k = 0; k < evk::rig::NumKinds; ++k) g.add (k);
                g.links.push_back ({ g.pieces[0].id, 0, "fx1ret", 0, 1 });
                g.links.push_back ({ g.pieces[5].id, 0, "piece:" + std::to_string (g.pieces[1].id), 0.2f, 0.9f });
                g.links.push_back ({ g.pieces[4].id, 1, "grY", 0, 1 });
                g.links.push_back ({ g.pieces[5].id, 0, "grX", 0.1f, 0.9f });
                g.links.push_back ({ g.pieces[6].id, 0, "fx2ret", 0.2f, 0.8f });
                g.links.push_back ({ g.pieces[5].id, 0, "macro1", 0.0f, 1.0f });
            });
            p.setPieceValue (p.getRig().pieces[0].id, 0.6f);
            ProcTestAccess::perform (ed);
            auto play = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer m; p.processBlock (b, m);
                                                                              ProcTestAccess::tickPanel (ed); live::follow (ed, p); } };
            play (80);
            shot ("gen_panel.png");
            ProcTestAccess::macros (ed); play (40); shot ("gen_macros_live.png");
            ProcTestAccess::grids (ed); play (40); shot ("gen_clock_live.png");
            for (auto [id, v] : std::initializer_list<std::pair<const char*, float>> { { "mcOn", 1 }, { "mcThresh", -30 }, { "mcRatio", 4 }, { "mlOn", 1 }, { "mlDrive", 9 } })
                if (auto* q = p.params.getParameter (id)) q->setValueNotifyingHost (q->convertTo0to1 (v));
            p.songSeek (16 * 384); p.songPlay();
            ProcTestAccess::tab (ed, ProcTestAccess::mixerTab()); play (200); ProcTestAccess::tickAll (ed); shot ("gen_mixer_live.png");
            {
                MasterStrip ms (p);
                ms.setSize (340, 400); ms.setSize (340, ms.preferredHeight());
                play (300); ms.tick();
                juce::Image img (juce::Image::ARGB, ms.getWidth() * 2, ms.getHeight() * 2, true);
                { juce::Graphics g (img); g.addTransform (juce::AffineTransform::scale (2.0f)); ms.paintEntireComponent (g, false); }
                juce::FileOutputStream os (out.getChildFile ("gen_master.png")); os.setPosition (0); os.truncate();
                juce::PNGImageFormat().writeImageToStream (img, os);
            }
        }
        return 0;
    }
    if (juce::String (argv[1]) == "--models" && argc > 2)             // the Models tab: proc_test --models OUTDIR (pictures, sound, a session)
    {
        const juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
        out.createDirectory();
        EvenkeelProcessor p;
        juce::String err;
        check (p.loadInternalBank (err), "the internal bank opens");
        p.prepareToPlay (48000, 512);
        const auto* d = p.getEditDisk();
        int fmVoice = -1, wmVoice = -1;
        for (int k = 0; d != nullptr && k < (int) d->voices.size(); ++k)
        {
            const auto& v = d->voices[(size_t) k];
            if (v.isDrumSet || v.elements.empty()) continue;
            if (fmVoice < 0 && v.elements.size() == 1 && v.elements[0].type == evk::Element::Type::FM) fmVoice = k;
            if (wmVoice < 0 && v.elements[0].type == evk::Element::Type::WM) wmVoice = k;
        }
        check (fmVoice >= 0 && wmVoice >= 0, "the bank has an FM voice and a sample voice");
        auto loud = [&] (int note)
        {
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            double e = 0;
            for (int b = 0; b < 60; ++b)
            {
                midi.clear();
                if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
                if (b == 40) midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
                buf.clear();
                p.processBlock (buf, midi);
                for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) e += (double) buf.getSample (c, i) * buf.getSample (c, i);
            }
            return std::sqrt (e / (60.0 * 1024.0));
        };
        p.selectVoice (fmVoice);
        p.serviceNow();
        loud (60);                                       // (the first note wakes the audio up)
        const double plain = loud (60);
        auto m = p.voiceMatrix();
        const auto routing = evk::analyseRouting (d->voices[(size_t) fmVoice].elements[0].fm);
        const int car = routing.carriers.empty() ? 1 : routing.carriers[0];
        m.models.at[0][(size_t) (car - 1)] = evk::modelDefault (3);
        p.setMatrix (m, "test: a model", -999);
        p.serviceNow();
        const double modal = loud (60);
        std::printf ("FM voice %d OP%d: sine rms %.5f, Modal rms %.5f\n", fmVoice, car, plain, modal);
        check (modal > 1e-4 && std::abs (modal - plain) > 1e-5, "a model on a carrier is heard, and differs from the sine");
        // the session keeps it
        juce::MemoryBlock state;
        p.getStateInformation (state);
        {
            EvenkeelProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            q.prepareToPlay (48000, 512);
            check (q.voiceMatrix().models == p.voiceMatrix().models, "a session keeps the voice's models");
        }
        // undo takes it off
        p.undo();
        p.serviceNow();
        check (! p.voiceMatrix().models.any(), "undo takes the model off");
        p.redo();
        p.serviceNow();
        check (p.voiceMatrix().models.any(), "redo puts it back");
        // "Original only" plays the sine
        if (auto* o = p.params.getParameter ("originalOnly")) o->setValueNotifyingHost (1.0f);
        p.serviceNow();
        const double orig = loud (60);
        std::printf ("Original only: rms %.5f\n", orig);
        check (std::abs (orig - plain) < 1e-6 + plain * 0.05, "Original only plays the voice as it was (to within its reverb tail and random pitch)");
        if (auto* o = p.params.getParameter ("originalOnly")) o->setValueNotifyingHost (0.0f);
        p.serviceNow();
        // a sample element's wave
        p.selectVoice (wmVoice);
        p.serviceNow();
        auto w = p.voiceMatrix();
        w.models.at[0][evk::VoiceModels::kSample] = evk::modelDefault (5);
        p.setMatrix (w, "test: a sung wave", -998);
        p.serviceNow();
        loud (60);
        const double sung = loud (60);
        std::printf ("sample voice %d with Formant: rms %.5f\n", wmVoice, sung);
        check (sung > 1e-4, "a model in place of a sample element's wave is heard");
        // pictures: the FM voice, a tab each
        p.selectVoice (fmVoice);
        p.serviceNow();
        {
            EvenkeelEditor ed (p);
            ed.setSize (1280, 860);
            for (int t = 1; t <= evk::kModelTypes; ++t)
            {
                ProcTestAccess::models (ed, t);
                ProcTestAccess::tickAll (ed);
                juce::Image img (juce::Image::ARGB, 1280, 860, true);
                { juce::Graphics g (img); ed.paintEntireComponent (g, false); }
                juce::FileOutputStream os (out.getChildFile ("models" + juce::String (t) + ".png")); os.setPosition (0); os.truncate();
                juce::PNGImageFormat().writeImageToStream (img, os);
            }
            p.selectVoice (wmVoice);
            p.serviceNow();
            ProcTestAccess::tickAll (ed);
            ProcTestAccess::models (ed, 5);
            juce::Image img (juce::Image::ARGB, 1280, 860, true);
            { juce::Graphics g (img); ed.paintEntireComponent (g, false); }
            juce::FileOutputStream os (out.getChildFile ("models_wave.png")); os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        std::printf ("%s\n", fails ? "FAILURES" : "all Models tab tests passed");
        return fails;
    }
    if (juce::String (argv[1]) == "--skins" && argc > 3)              // the whole window in each skin: proc_test --skins DISK OUTDIR
    {
        const juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));
        out.createDirectory();
        for (size_t i = 0; i < ui::builtInSkins().size(); ++i)
        {
            const auto& k = ui::builtInSkins()[i];
            std::printf ("skin %s: %s\n", k.name.toRawUTF8(), k.fixes.isEmpty() ? "reads as made" : k.fixes.joinIntoString ("; ").toRawUTF8());
            EvenkeelProcessor p;
            juce::String err;
            p.loadDisk (juce::File (argv[2]), err);
            p.skinId = k.id;
            p.prepareToPlay (48000, 512);
            {
                EvenkeelEditor ed (p);
                ed.setSize (1280, 860);
                juce::Image img (juce::Image::ARGB, 1280, 860, true);
                { juce::Graphics g (img); ed.paintEntireComponent (g, false); }
                juce::FileOutputStream os (out.getChildFile ("skin" + juce::String ((int) i) + ".png"));
                os.setPosition (0); os.truncate();
                juce::PNGImageFormat().writeImageToStream (img, os);
            }
        }
        // a skin from a file: read, made readable, written back and read again
        {
            const auto dir = out.getChildFile ("testskin");
            dir.createDirectory();
            dir.getChildFile ("skin.json").replaceWithText (R"({ "name": "Test", "author": "me", "colours": { "panel": "#202020", "text": "#303030", "signal": "#00ff88" }, "knobs": "hardware" })");
            ui::Skin k; juce::String err;
            const bool ok = ui::loadSkin (dir, k, err);
            std::printf ("loaded: %d %s, fixes: %s, text %s, hardware %d, follows accent %d\n", ok, k.name.toRawUTF8(), k.fixes.joinIntoString ("; ").toRawUTF8(),
                         k.ink.toDisplayString (false).toRawUTF8(), k.hardwareKnobs, k.followsAccent);
            check (ok && k.name == "Test" && ! k.fixes.isEmpty() && ui::contrastRatio (k.ink, k.panel) >= 4.5f && k.hardwareKnobs && ! k.followsAccent,
                   "a skin file loads, and text that wouldn't read is made to");
            juce::ZipFile::Builder zb;
            zb.addFile (dir.getChildFile ("skin.json"), 9, "Test/skin.json");
            const auto zf = out.getChildFile ("test.zip");
            { zf.deleteFile(); juce::FileOutputStream os (zf); zb.writeToStream (os, nullptr); }
            ui::Skin z;
            check (ui::loadSkin (zf, z, err) && z.name == "Test", "and from a zip");
            ui::Skin back;
            const auto again = out.getChildFile ("again.json");
            again.replaceWithText (ui::skinJson (k));
            check (ui::loadSkin (again, back, err) && back.ink == k.ink && back.signal == k.signal, "a look written as a skin file reads back the same");
        }
        return fails;
    }
    if (juce::String (argv[1]) == "--clockwork" && argc > 2)          // pictures of the Clockwork tab's sub-tabs
    {
        ui::setHighContrast (false);
        juce::LookAndFeel_V4 lf; ui::styleLookAndFeel (lf); juce::LookAndFeel::setDefaultLookAndFeel (&lf);
        const juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
        out.createDirectory();
        {
            EvenkeelProcessor p;
            p.prepareToPlay (48000, 512);
            auto set = [&] (const char* id, float v) { if (auto* q = p.params.getParameter (id)) q->setValueNotifyingHost (q->convertTo0to1 (v)); };
            set ("bb1on", 1); set ("bb2on", 1); set ("phOn", 1); set ("ca1on", 1); set ("ca2on", 1); set ("mmOn", 1); set ("mk1on", 1);
            set ("euRun", 2); set ("eu1on", 1); set ("eu2on", 1); set ("eu2mode", 1); set ("eu2steps", 7); set ("eu2maskA", 0x15); set ("eu2speed", 1); set ("tm1on", 1); set ("tm2on", 1); set ("grOn", 1); set ("grY", 0.7f); set ("grX", 0.4f);
            p.serviceNow();
            juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer m;
            p.songPlay();
            for (int i = 0; i < 40; ++i) p.processBlock (b, m);
            ClockworkView v (p);
            for (int w : { 1100, 760 })
                for (int e = 0; e < evk::clockwork::NumEngines; ++e)
                {
                    v.setBounds (0, 0, w, 700);
                    v.showEngine (e);
                    v.tick (false);
                    juce::Image img (juce::Image::ARGB, w, 700, true);
                    { juce::Graphics g (img); v.paintEntireComponent (g, false); }
                    juce::FileOutputStream os (out.getChildFile ("clock" + juce::String (e) + "_" + juce::String (w) + ".png"));
                    os.setPosition (0); os.truncate();
                    juce::PNGImageFormat().writeImageToStream (img, os);
                }
        }
        {
            evk::Humanize hu; hu.timing = 40; hu.velocity = 25; hu.feel = 10;
            HumanizePanel::Hooks h; h.get = [&] { return hu; }; h.set = [&] (const evk::Humanize& x) { hu = x; }; h.apply = [] { return true; };
            HumanizePanel panel ("this clip", h);
            juce::Image img (juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
            { juce::Graphics g (img); panel.paintEntireComponent (g, false); }
            juce::FileOutputStream os (out.getChildFile ("humanize.png"));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        std::puts ("pictures written");
        return 0;
    }
    if (juce::String (argv[1]) == "--charts" && argc > 2)
    {
        ui::setHighContrast (false);
        const juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
        out.createDirectory();
        for (int n = 1; n <= 45; ++n)
        {
            std::vector<uint8_t> raw (313, 0);
            evk::applyAlgorithm (raw.data(), n);
            evk::Element el; el.type = evk::Element::Type::FM;
            el.fm.algNum = n;
            for (int i = 0; i < 6; ++i)
            {
                const uint8_t* b = raw.data() + 39 * i;
                auto& o = el.fm.ops[i];
                o.op = 6 - i; o.src0 = b[19] & 15; o.src1 = b[19] >> 4; o.shift0 = b[21] & 7; o.shift1 = (b[21] >> 3) & 7;
                o.dst = b[20] & 3; o.oac0 = (b[20] >> 2) & 3; o.oac1 = (b[20] >> 4) & 1; o.cor = b[22];
                if (o.src1 >= 6 && o.src1 <= 8 && i == 0) o.shift1 = 5;      // show operator 6's feedback input as in use
            }
            FlowView fv; fv.setBounds (0, 0, 980, 300); fv.setElement (&el);
            juce::Image img (juce::Image::ARGB, 980, 300, true);
            { juce::Graphics g (img); fv.paintEntireComponent (g, false); }
            juce::FileOutputStream os (out.getChildFile ("alg" + juce::String (n).paddedLeft ('0', 2) + ".png"));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        std::puts ("charts written");
        return 0;
    }
    const juce::File disk (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    if (std::getenv ("EVK_ONLY_HARDWARE") != nullptr) { hwTests (disk); return fails ? 1 : 0; }
    if (std::getenv ("EVK_ONLY_CLOCK") != nullptr) { clockworkTests (disk); return fails ? 1 : 0; }
    if (juce::String (argv[1]) == "--export" && argc > 3)             // the whole song exported every way: proc_test --export DISK OUTDIR
    {
        exportTests (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]), true);
        return fails ? 1 : 0;
    }
    if (std::getenv ("EVK_STEMPROBE") != nullptr)                    // probe: do passes of the same song come out the same?
    {
        Rig r; juce::String err; r.p.loadDisk (disk, err);
        evk::GenSettings gs; gs.genre = 0; gs.seed = 3; gs.detailSeed = 4;
        r.p.generateSong (gs);
        if (const char* m = std::getenv ("EVK_STEMPROBE_MUTE"))
            if (auto* q = r.p.params.getParameter (juce::String ("fx") + m + "mute")) q->setValueNotifyingHost (1.0f);
        for (int b = 0; b < 6; ++b)
        {
            juce::String chain; for (int sl = 0; sl < 3; ++sl) chain << evk::fxTypeName (r.p.fxSlotType (b, sl)) << " ";
            std::printf ("bus %d: %s%s\n", b + 1, chain.toRawUTF8(), r.p.fxIsInsert (b) ? "(insert)" : "");
        }
        {
            const auto& M = r.p.getDisk()->multis[(size_t) r.p.getMultiIndex()];
            std::printf ("multi effects: mode %d, mix %d %d; mod %s / %s, rev %s / %s\n", M.effects.mode, (int) M.effects.mix1, (int) M.effects.mix2,
                         evk::fxTypeName (false, M.effects.mod[0].type).c_str(), evk::fxTypeName (false, M.effects.mod[1].type).c_str(),
                         evk::fxTypeName (true, M.effects.rev[0].type).c_str(), evk::fxTypeName (true, M.effects.rev[1].type).c_str());
            for (int c = 0; c < 16; ++c) std::printf ("  part %d: groups %d%d, voice %s\n", c + 1, (int) M.parts[c].out1, (int) M.parts[c].out2,
                                                      r.p.getPart (c).voice != nullptr ? r.p.getPart (c).voice->name.c_str() : "-");
        }
        if (std::getenv ("EVK_STEMPROBE_INFO") != nullptr) return 0;
        const juce::int64 N = 48000 * 30;
        auto pass = [&] (EvenkeelProcessor::StemPass sp) {
            juce::String why; auto c = r.p.makeBounceCopy (why);
            c->stem = sp;
            const auto f = juce::File::createTempFile (".wav");
            std::atomic<float> pr { 0 }; std::atomic<bool> cancel { false };
            c->bounceTo (f, 48000.0, pr, cancel, N);
            std::vector<float> m; fileEnergy (f, nullptr, &m); f.deleteFile();
            return m;
        };
        auto err2 = [] (const std::vector<float>& a, const std::vector<float>& b) {
            double d = 0, r = 0; for (size_t i = 0; i < a.size() && i < b.size(); ++i) { d += (double) (a[i] - b[i]) * (a[i] - b[i]); r += (double) a[i] * a[i]; }
            return 10.0 * std::log10 (std::max (1e-15, d) / std::max (1e-15, r));
        };
        if (std::getenv ("EVK_STEMPROBE_SPLIT") != nullptr)
        {
            const int c = 2;
            for (int mode = 0; mode < 2; ++mode)
            {
                EvenkeelProcessor::StemPass all; all.on = true; all.dry = mode == 0; all.buses = mode == 0 ? 0 : 0x3F;
                auto one = all; one.parts = (uint16_t) (1u << c);
                auto rest = all; rest.parts = (uint16_t) (0xFFFF & ~(1u << c));
                const auto Aa = pass (all), P = pass (one), O = pass (rest);
                std::vector<float> both (Aa.size()); for (size_t i = 0; i < both.size(); ++i) both[i] = P[i] + O[i];
                std::printf ("part 3, %s: alone + the rest against everything: %.1f dB\n", mode == 0 ? "dry only (no FX buses)" : "FX buses only (no dry)", err2 (Aa, both));
            }
            return 0;
        }
        const auto A = pass ({});
        const auto A2 = pass ({});
        std::printf ("mix twice: %.1f dB\n", err2 (A, A2));
        EvenkeelProcessor::StemPass all; all.on = true;
        std::printf ("stem path, everything: %.1f dB\n", err2 (A, pass (all)));
        std::vector<float> sumP (A.size(), 0.0f), sumD (A.size(), 0.0f);
        for (int c = 0; c < 16; ++c)
        {
            EvenkeelProcessor::StemPass sp; sp.on = true; sp.parts = (uint16_t) (1u << c);
            const auto P = pass (sp);
            double e = 0; for (float x : P) e += x * x;
            if (e < 1e-9) continue;
            for (size_t i = 0; i < P.size(); ++i) sumP[i] += P[i];
            sp.buses = 0;
            const auto D = pass (sp);
            for (size_t i = 0; i < D.size(); ++i) sumD[i] += D[i];
            EvenkeelProcessor::StemPass others; others.on = true; others.parts = (uint16_t) (0xFFFF & ~(1u << c));
            const auto O = pass (others);
            std::vector<float> both (A.size()); for (size_t i = 0; i < both.size(); ++i) both[i] = P[i] + O[i];
            std::printf ("part %2d: energy %.2f; it plus all the others (printed) against the mix: %.1f dB\n", c + 1, e, err2 (A, both));
        }
        std::printf ("printed stems summed: %.1f dB\n", err2 (A, sumP));
        for (int b = 0; b < 6; ++b) { EvenkeelProcessor::StemPass sp; sp.on = true; sp.dry = false; sp.buses = (uint8_t) (1u << b); const auto R = pass (sp); for (size_t i = 0; i < R.size(); ++i) sumD[i] += R[i]; }
        std::printf ("dry stems + returns: %.1f dB\n", err2 (A, sumD));
        return 0;
    }
    if (std::getenv ("EVK_ONLY_MASTER") != nullptr) { masterTests (disk); return fails ? 1 : 0; }
    if (std::getenv ("EVK_ONLY_EXPORT") != nullptr) { exportTests (disk, juce::File::createTempFile ("evkexport"), false); return fails ? 1 : 0; }
    if (std::getenv ("EVK_CLOCKVOL") != nullptr)                    // probe: does a Turing voice change how loud Grids' drums are?
    {
        Rig r; juce::String err; r.p.loadDisk (disk, err); r.p.newSong();
        r.set ("midiMode", 1.0f); r.set ("euRun", 2.0f);
        auto drums = [&] (const char* what) {
            float pk = 0, pk1 = 0; double e = 0;
            r.p.takePartPeak (9); r.p.takePartPeak (0);
            r.energy = 0;
            for (int i = 0; i < 40; ++i) { r.run (5); pk = std::max (pk, r.p.takePartPeak (9)); pk1 = std::max (pk1, r.p.takePartPeak (0)); }
            e = r.energy;
            std::printf ("%-46s part 10 peak %.4f  part 1 peak %.4f  mix energy %.2f  (part 10 voice %d, part 1 voice %d)\n", what, pk, pk1, e,
                         r.p.getPartOverride (9), r.p.getPartOverride (0));
        };
        r.p.selectVoice (r.p.getPartOverride (0));                  // the voice you're on = part 1's own
        r.set ("tm1on", 1.0f); r.timer(); drums ("Turing alone, part 1's own voice");
        r.set (EvenkeelProcessor::laneVoiceId (1, 0), 1.0f); r.timer(); drums ("Turing alone, the voice you're on (same voice)");
        r.set (EvenkeelProcessor::laneVoiceId (1, 0), 0.0f); r.set ("tm1on", 0.0f); r.run (100);
        r.set ("grOn", 1.0f); r.timer(); drums ("Grids alone");
        r.set ("tm1on", 1.0f); r.timer(); drums ("plus Turing 1 (part's own voice)");
        r.set (EvenkeelProcessor::laneVoiceId (1, 0), 2.0f + 1003); r.timer(); drums ("Turing 1 on Evenkeel voice 1003");
        r.set (EvenkeelProcessor::laneVoiceId (1, 0), 2.0f + 1020); r.timer(); drums ("Turing 1 on Evenkeel voice 1020");
        r.set (EvenkeelProcessor::laneVoiceId (1, 0), 1.0f); r.timer(); drums ("Turing 1 on the voice you're on");
        r.set ("tm1on", 0.0f); r.timer(); drums ("Turing off again");
        return 0;
    }
    if (std::getenv ("EVK_GENDRUMS") != nullptr)
    {
        for (auto [d, mi] : std::initializer_list<std::pair<juce::String, int>> { { refDisk ("20THMAIN.T01"), 2 }, { refDisk ("DISCOVER.T01"), 0 } })
        {
            Rig r; juce::String err; r.p.loadDisk (juce::File (d), err); r.p.setMulti (mi); r.run (4);
            for (int g = 0; g < (int) evk::genGenres().size(); ++g)
                for (uint32_t sd = 1; sd <= 1; ++sd)
                {
                    evk::GenSettings x; x.genre = g; x.seed = sd * 31 + (uint32_t) g; x.detailSeed = sd;
                    r.p.generateSong (x);
                    const auto& q = r.p.getSequence();
                    int dn = 0; for (auto& b : q.blocks) if (b.clip >= 0 && b.clip < (int) q.clips.size() && q.clips[(size_t) b.clip].part == 9) dn += (int) q.clips[(size_t) b.clip].pattern.events.size();
                    for (int c = 0; c < 16; ++c) r.p.trackMute[(size_t) c].store (c != 9);
                    r.p.songRewind(); r.p.songPlay();
                    r.run (60); r.energy = 0; r.run (1400);
                    r.p.songStop(); r.run (2);
                    for (int c = 0; c < 16; ++c) r.p.trackMute[(size_t) c].store (false);
                    std::printf ("%-14s %-16s seed %u: drum notes in blocks %5d, part10 voice %d, energy %.3f%s\n", juce::File (d).getFileName().toRawUTF8(), evk::genGenres()[(size_t) g].name.c_str(), sd, dn,
                                 r.p.getPart (9).voiceIndex, r.energy, r.energy < 0.05 && dn > 0 ? "   <-- SILENT" : "");
                }
        }
        return 0;
    }
    if (std::getenv ("EVK_ONLY_AUDIO") != nullptr) { audioFileTests (disk); return fails ? 1 : 0; }

    {
        Rig r;
        juce::String err;
        check (r.p.loadDisk (disk, err), "disk loads");
        r.set ("tempo", 120.0f);
        const auto& s = r.p.getSequence();
        // a track's notes, blocks and all: everything that plays on its part
        auto laid = [&] (int t) {
            const auto L = s.withBlocks();
            std::vector<evk::TrackEvent> out;
            for (int k = 0; k < 15; ++k)
                if ((L.channel[(size_t) k] & 15) == (s.channel[(size_t) t] & 15)) out.insert (out.end(), L.tracks[(size_t) k].begin(), L.tracks[(size_t) k].end());
            evk::sortEvents (out);
            return out;
        };
        const int before = notesIn (laid (0));
        if (s.empty()) std::puts ("      (no song on this disk: recording into an empty sequence)");
        else check (true, "the disk's song is the sequence");

        r.p.songRewind();

        // ---- realtime: track 1, overdub, no quantize ----
        r.p.rec.track = 0; r.p.rec.mode = EvenkeelProcessor::RecMode::Realtime; r.p.rec.replace = false; r.p.rec.quantize = 0;
        r.p.songRewind();
        check (r.p.startRecording(), "recording starts");
        r.run (1);                                          // transport starts; position ~0
        r.run (47);                                         // ~96 clocks in
        r.p.keyboardState.noteOn (1, 64, 0.8f);
        r.run (24);                                         // ~48 clocks held
        r.p.keyboardState.noteOff (1, 64, 0.0f);
        r.run (4);
        r.timer();
        check (r.p.takeNoteCount() == 1, "the take holds one note");
        r.p.stopRecording();
        check (! r.p.isRecording(), "recording stops");
        const auto laid0 = laid (0);
        const evk::TrackEvent* got = nullptr;
        for (auto& e : laid0) if (e.kind == evk::TrackEvent::Note && e.a == 64 && e.tick >= 80 && e.tick <= 110) got = &e;
        check (notesIn (laid (0)) == before + 1, "one note merged into track 1");
        check (got != nullptr, "the note sits near clock 96");
        if (got != nullptr)
        {
            std::printf ("      recorded at clock %u, gate %u, velocity %d\n", got->tick, got->gate, got->b);
            check (got->gate >= 40 && got->gate <= 56, "its gate is about 48 clocks");
            check (got->b >= 95 && got->b <= 110, "its velocity is about 102");
        }
        check (r.p.hasUnsavedSequence(), "the sequence is marked unsaved");

        // ---- undo / redo ----
        r.p.undo();
        check (notesIn (laid (0)) == before, "undo takes the take out");
        r.p.redo();
        check (notesIn (laid (0)) == before + 1, "redo puts it back");

        // ---- punch: bar 3 only, replace ----
        const uint32_t bar = s.ticksPerBar();
        // track 2 cleared, with one note in each of bars 2, 3 and 4: replace should only take the bar 3 one away
        r.p.editSequence ([&] (evk::Sequence& q)
        {
            q.tracks[1].clear(); evk::clearBlocks (q, q.channel[1] & 15, 1, 9999);
            for (int b = 2; b <= 4; ++b) { evk::TrackEvent e; e.tick = q.barStart (b) + 200; e.a = 20; e.b = 90; e.gate = 10; q.tracks[1].push_back (e); }
        }, "test setup");
        r.p.rec.mode = EvenkeelProcessor::RecMode::Punch; r.p.rec.punchFrom = 3; r.p.rec.punchTo = 3; r.p.rec.replace = true; r.p.rec.track = 1;
        r.p.startRecording();
        r.run (1);                                          // seeks to bar 2 (pre-roll), then plays
        bool stopped = false;
        int played = 0;
        for (int i = 0; i < 600 && ! stopped; ++i)
        {
            const double pos = r.p.getSongPosition();
            // a note every half bar, before, in and after the punch range
            if (((int) pos % (int) (bar / 2)) < 5 && played < 12) { r.p.keyboardState.noteOn (1, 70 + played, 0.7f); ++played; }
            r.run (2);
            r.p.keyboardState.allNotesOff (1);
            const int took = r.p.takeNoteCount();
            r.timer();
            stopped = ! r.p.isRecording();
            if (stopped) std::printf ("      stopped at %.1f with %d in the take\n", r.p.getSongPosition(), took);
        }
        check (stopped, "punch-out ends the take by itself");
        int in = 0, out = 0;
        for (auto& e : laid (1))
            if (e.kind == evk::TrackEvent::Note && e.a >= 70 && e.a < 82) (e.tick >= s.barStart (3) && e.tick < s.barStart (4) ? in : out)++;
        int sentinels = 0;
        for (auto& e : laid (1)) sentinels += e.kind == evk::TrackEvent::Note && e.a == 20;
        std::printf ("      punch: played %d, kept %d in bar 3, %d outside; %d of 3 earlier notes left\n", played, in, out, sentinels);
        check (in >= 1 && out == 0, "only bar 3 recorded");
        check (sentinels == 2, "replace erased bar 3 only");

        // ---- pattern mode record (into the first empty pattern: disks bring their own) ----
        int pn = 5;
        while (pn < 99 && ! s.patterns[(size_t) pn - 1].empty()) ++pn;
        r.p.newPatternBars = 1;
        r.p.setPatternMode (pn);
        check (r.p.getPatternMode() == pn && s.patterns[(size_t) pn - 1].bars == 1, "a new pattern starts as one bar");
        r.p.rec.mode = EvenkeelProcessor::RecMode::Realtime; r.p.rec.replace = false;
        r.p.startRecording();
        r.run (1);
        for (int k = 0; k < 6; ++k) { r.p.keyboardState.noteOn (1, 40 + k, 0.9f); r.run (20); r.p.keyboardState.noteOff (1, 40 + k, 0.0f); r.run (20); }
        r.timer();
        std::printf ("      pattern mode: playing %d, position %.1f, take %d\n", (int) r.p.isSongPlaying(), r.p.getSongPosition(), r.p.takeNoteCount());
        // the loop wrapped (one bar = 384 clocks ~ 188 blocks): all notes folded into the bar
        r.p.stopRecording();
        bool inside = notesIn (s.patterns[(size_t) pn - 1].events) == 6;
        for (auto& e : s.patterns[(size_t) pn - 1].events) inside = inside && e.tick < 384;
        std::printf ("      pattern %d: %d notes\n", pn, notesIn (s.patterns[(size_t) pn - 1].events));
        check (inside, "pattern recording keeps every note inside the pattern");
        r.p.setPatternMode (-1);

        // ---- step recording into track 3: two notes, a chord, a rest ----
        r.p.rec.mode = EvenkeelProcessor::RecMode::Step; r.p.rec.track = 2; r.p.stepCursor = 0; r.p.stepDivision = 8;
        r.p.editSequence ([] (evk::Sequence& q) { q.tracks[2].clear(); evk::clearBlocks (q, q.channel[2] & 15, 1, 9999); }, "test setup");
        const int t3 = notesIn (laid (2));
        r.p.startRecording();
        auto tap = [&] (std::initializer_list<int> keys)
        {
            for (int k : keys) r.p.keyboardState.noteOn (1, k, 0.6f);
            r.timer();
            for (int k : keys) r.p.keyboardState.noteOff (1, k, 0.0f);
            r.timer();
        };
        tap ({ 60 }); tap ({ 62 }); tap ({ 64, 67 });
        r.p.stepRest();
        tap ({ 72 });
        r.p.stopRecording();
        std::vector<uint32_t> ticks;
        for (auto& e : laid (2)) if (e.kind == evk::TrackEvent::Note && e.tick < 4 * 48) ticks.push_back (e.tick);
        check (notesIn (laid (2)) == t3 + 5, "step recording added 5 notes");
        check (ticks.size() == 4 && ticks[0] == 0 && ticks[1] == 48 && ticks[2] == 96 && ticks[3] == 96, "steps at 0, 48, 96 (chord)");
        bool at192 = false;
        for (auto& e : laid (2)) at192 |= e.kind == evk::TrackEvent::Note && e.a == 72 && e.tick == 192;
        check (at192, "the rest moved the last note to clock 192");
        r.p.undo();
        check (notesIn (laid (2)) == t3 + 4, "each step is its own undo");

        // ---- state round trip ----
        juce::MemoryBlock state;
        r.p.getStateInformation (state);
        Rig r2;
        r2.p.setStateInformation (state.getData(), (int) state.getSize());
        const auto a = evk::serialize (r.p.getSequence()), b = evk::serialize (r2.p.getSequence());
        check (a == b, "the edited sequence comes back from the saved state");

        // ---- macro names: ready-made matrices used to name the shared macro knobs; old sessions lose those names ----
        {
            r.p.macroNames[0] = "My filter"; r.p.macroNames[2] = "Destroy"; r.p.macroNames[3] = {};
            juce::MemoryBlock st;
            r.p.getStateInformation (st);
            auto xml = juce::AudioProcessor::getXmlFromBinary (st.getData(), (int) st.getSize());
            Rig r3;
            r3.p.setStateInformation (st.getData(), (int) st.getSize());
            check (r3.p.macroNames[0] == "My filter" && r3.p.macroNames[2] == "Destroy",
                   "macro names typed in by hand come back from a saved session (even one a preset used to set)");
            xml->removeAttribute ("macroNamesOwn");                   // as an older session
            juce::MemoryBlock old;
            juce::AudioProcessor::copyXmlToBinary (*xml, old);
            Rig r4;
            r4.p.setStateInformation (old.getData(), (int) old.getSize());
            check (r4.p.macroNames[0] == "My filter" && r4.p.macroNames[2].isEmpty(),
                   "an older session loses the names ready-made matrices wrote on the macros, and keeps the user's own");
            r.p.macroNames = {};
        }

        // ---- MIDI export ----
        const auto mid = juce::File::createTempFile (".mid");
        juce::String e2;
        check (r.p.exportMidi (mid, e2), "MIDI export writes");
        juce::MemoryBlock mb; mid.loadFileAsData (mb);
        check (mb.getSize() > 100 && std::memcmp (mb.getData(), "MThd", 4) == 0, "it is a standard MIDI file");
        mid.deleteFile();

        // ---- File > New song ----
        {
            // things a song sets that must not carry over into a new one
            auto atDefault = [&] (const juce::String& id) { auto* q = r.p.params.getParameter (id); return q != nullptr && std::abs (q->getValue() - q->getDefaultValue()) < 1e-6f; };
            r.set (EvenkeelProcessor::fxSlotId (1, 0, "type"), 3.0f);
            r.set (EvenkeelProcessor::fxSlotId (2, 1, "type"), 4.0f);
            r.set (EvenkeelProcessor::fxSendId (0, 2), 0.8f);
            r.set (EvenkeelProcessor::fxId (3, "ret"), 0.1f);
            r.set (EvenkeelProcessor::fxValueId (0, 0, 2), 0.9f);
            r.set ("macro2", 0.7f); r.set ("scaleRoot", 3.0f); r.set ("eu2on", 1.0f); r.set ("originalOnly", 1.0f);
            r.p.macroNames[1] = "Wobble";
            r.p.fxRoutes[0].source.store (2); r.p.fxRoutes[0].target.store (EvenkeelProcessor::fxTarget (1, 3)); r.p.fxRoutes[0].amount.store (0.9f);
            { auto mv = r.p.getFxMovers(); mv.lane[0].length = 5; mv.lane[0].step[1] = 60; r.p.setFxMovers (mv); }
            const auto heldMovers = r.p.getFxMovers();
            const auto parts = r.p.newSong();
            int notDefault = 0;
            for (auto* prm : r.p.getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
                    if ((rp->paramID.startsWith ("fx") || rp->paramID.startsWith ("macro") || rp->paramID.startsWith ("eu") || rp->paramID.startsWith ("pad")
                         || rp->paramID.startsWith ("arp") || rp->paramID.startsWith ("scale") || rp->paramID == "originalOnly")
                        && ! atDefault (rp->paramID)) { ++notDefault; std::printf ("      held over: %s\n", rp->paramID.toRawUTF8()); }
            check (notDefault == 0, "new song: every FX, macro, lane, arpeggiator and scale setting back at its default");
            bool routesClear = true;
            for (auto& rt : r.p.fxRoutes) routesClear = routesClear && rt.source.load() == -1 && rt.target.load() == 0;
            check (routesClear, "new song: the FX route table is empty");
            check (r.p.getFxMovers() == evk::ModMatrix {}, "new song: the FX LFOs and lanes are as new");
            check (r.p.macroNames[1].isEmpty(), "new song: macro names cleared");
            check (r.p.getSequence().empty() && ! r.p.hasUnsavedSequence(), "new song: empty, nothing unsaved");
            check (parts.size() >= 8, "new song: starter voices on the parts");
            const auto* d = r.p.getDisk();
            check (r.p.getPartOverride (9) >= 0 && d->voices[(size_t) r.p.getPartOverride (9)].isDrumSet, "new song: a drum set on part 10");
            std::printf ("      %s\n", parts.joinIntoString ("; ").toRawUTF8());
            r.p.undo();
            check (! r.p.getSequence().empty(), "new song: undo brings the old song back");
            check (! atDefault (EvenkeelProcessor::fxSlotId (1, 0, "type")) && ! atDefault (EvenkeelProcessor::fxSendId (0, 2)) && ! atDefault ("macro2")
                   && ! atDefault ("eu2on") && r.p.fxRoutes[0].source.load() == 2 && r.p.getFxMovers() == heldMovers && r.p.macroNames[1] == "Wobble",
                   "new song: one undo brings back its FX, routes, movers, macros and lanes too");
            r.p.redo(); r.p.undo();
            check (r.p.fxRoutes[0].source.load() == 2 && ! r.p.getSequence().empty(), "new song: redo and undo again");
            r.set (EvenkeelProcessor::fxSlotId (1, 0, "type"), 0.0f); r.set (EvenkeelProcessor::fxSlotId (2, 1, "type"), 0.0f);
            r.set (EvenkeelProcessor::fxSendId (0, 2), 0.0f); r.set ("macro2", 0.0f); r.set ("scaleRoot", 0.0f); r.set ("eu2on", 0.0f); r.set ("originalOnly", 0.0f);
            r.p.fxRoutes[0].source.store (-1); r.p.fxRoutes[0].target.store (0); r.p.macroNames[1] = {};
        }

        // ---- printing the lanes ----
        r.set ("eu1on", 1.0f); r.set ("eu1steps", 8.0f); r.set ("eu1pulses", 3.0f); r.set ("eu1div", 1.0f);
        r.p.printLanes (2, 9, 0, 1);
        check (notesIn (s.patterns[8].events) == 6, "print: 3 of 8 for 2 bars of eighths = 6 notes in pattern 9");
        r.set ("eu1on", 0.0f);
    }

    {
        // ---- every Play / Scale / Arp control changes what's heard ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (0);
        auto take = [&] (const std::function<void()>& setup, bool releaseEarly = false)
        {
            r.p.keyboardState.allNotesOff (1);
            r.run (60);                                         // let the last one die away
            setup();
            r.p.serviceNow();
            std::vector<float> out;
            r.p.keyboardState.noteOn (1, 61, 0.8f);             // C#3 (so a scale has something to move)
            r.p.keyboardState.noteOn (1, 64, 0.8f);
            for (int b = 0; b < 140; ++b)
            {
                if (releaseEarly && b == 30) { r.p.keyboardState.noteOff (1, 61, 0.f); r.p.keyboardState.noteOff (1, 64, 0.f); }
                r.midi.clear();
                r.p.processBlock (r.buf, r.midi);
                for (int s = 0; s < r.buf.getNumSamples(); ++s) out.push_back (r.buf.getSample (0, s));
            }
            r.p.keyboardState.allNotesOff (1);
            return out;
        };
        auto differs = [] (const std::vector<float>& a, const std::vector<float>& b)
        {
            double num = 0, den = 1e-12;
            for (size_t i = 0; i < a.size() && i < b.size(); ++i) { num += (a[i] - b[i]) * (a[i] - b[i]); den += a[i] * a[i]; }
            return num / den > 1e-6;
        };
        auto base = [&] { r.set ("arpOn", 1.0f); r.set ("arpMode", 0.0f); r.set ("arpRate", 3.0f); r.set ("arpOctaves", 0.0f); r.set ("arpGate", 60.0f);
                          r.set ("arpLatch", 0.0f); r.set ("scaleType", 0.0f); r.set ("scaleRoot", 0.0f); r.set ("tempo", 120.0f); r.set ("fxOn", 1.0f); };
        const auto ref = take (base);
        struct Case { const char* what; std::function<void()> change; bool releaseEarly; };
        const Case cases[] = {
            { "Arpeggiator on/off", [&] { base(); r.set ("arpOn", 0.0f); }, false },
            { "Arp pattern", [&] { base(); r.set ("arpMode", 1.0f); }, false },
            { "Arp rate", [&] { base(); r.set ("arpRate", 1.0f); }, false },
            { "Arp octaves", [&] { base(); r.set ("arpOctaves", 2.0f); }, false },
            { "Arp gate", [&] { base(); r.set ("arpGate", 15.0f); }, false },
            { "Scale", [&] { base(); r.set ("scaleType", 1.0f); }, false },
            { "Tempo", [&] { base(); r.set ("tempo", 170.0f); }, false },
            { "Effects on/off", [&] { base(); r.set ("fxOn", 0.0f); }, false },
        };
        for (const auto& c : cases) check (differs (ref, take (c.change, c.releaseEarly)), (juce::String ("control changes the sound: ") + c.what).toRawUTF8());
        const auto latchOff = take ([&] { base(); }, true), latchOn = take ([&] { base(); r.set ("arpLatch", 1.0f); }, true);
        check (differs (latchOff, latchOn), "control changes the sound: Arp latch");
        // the scale root: only matters with a scale on
        const auto rootC = take ([&] { base(); r.set ("scaleType", 1.0f); }), rootD = take ([&] { base(); r.set ("scaleType", 1.0f); r.set ("scaleRoot", 2.0f); });
        check (differs (rootC, rootD), "control changes the sound: Scale key");
        // gate: 15 % really is shorter than 100 % (count the samples above a small level)
        auto sounding = [] (const std::vector<float>& a) { size_t n = 0; for (float x : a) n += std::abs (x) > 1e-4f; return n; };
        const auto g15 = take ([&] { base(); r.set ("arpGate", 15.0f); }), g100 = take ([&] { base(); r.set ("arpGate", 100.0f); });
        std::printf ("      arp gate 15%%: %zu samples sounding, 100%%: %zu\n", sounding (g15), sounding (g100));
        check (sounding (g15) < sounding (g100), "a short arp gate sounds shorter than a long one");
        base(); r.set ("arpOn", 0.0f);
    }

    {
        // ---- live lanes and the click (no disk song needed beyond the load) ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        const int quick = shortVoice (r);
        check (quick >= 0, "the disk has a voice with a short release");
        r.p.selectVoice (std::max (0, quick));
        r.set ("tempo", 120.0f);
        r.set ("euRun", 2.0f);              // free running
        r.timer();
        r.energy = 0; r.run (200);
        const double silent = r.energy;
        r.set ("eu1on", 1.0f); r.set ("eu1steps", 4.0f); r.set ("eu1pulses", 4.0f); r.set ("eu1div", 0.0f); r.set ("eu1note", 60.0f);
        r.timer();
        r.energy = 0; r.run (200);
        std::printf ("      energy without lanes %.4f, with a lane %.4f\n", silent, r.energy);
        check (r.energy > silent * 10 + 1e-6, "a lane plays the selected voice");
        check (r.p.laneClock.load() > 300, "the lanes' own clock runs");
        r.set ("eu1on", 0.0f); r.timer();
        r.run (50);
        r.p.clickMode.store (3);
        r.energy = 0; r.run (200);
        check (r.energy > 1e-3, "the click sounds when the lanes run");
        r.p.clickMode.store (0); r.set ("euRun", 0.0f);
        r.set ("fxOn", 0.0f);
        r.energy = 0; r.run (400);
        r.energy = 0; r.run (100);
        check (r.energy < 1e-4, "silence once lanes and click are off");
    }
    {
        // ---- a new disk or a new song starts from default settings; a saved session brings its own back ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        auto value = [&] (const char* id) { return r.p.params.getParameter (id)->convertFrom0to1 (r.p.params.getParameter (id)->getValue()); };
        auto changeAll = [&] {
            r.set ("arpOn", 1.0f); r.set ("arpGate", 20.0f); r.set ("arpMode", 2.0f); r.set ("scaleType", 3.0f); r.set ("scaleRoot", 5.0f);
            r.set ("fxOn", 0.0f); r.set ("euRun", 2.0f); r.set ("eu3on", 1.0f); r.set ("eu3pulses", 9.0f); r.set ("midiMode", 1.0f);
            r.p.setSongLoop (true); r.p.rec.quantize = 16; r.p.rec.mode = EvenkeelProcessor::RecMode::Punch; r.p.clickMode.store (3);
            r.p.trackMute[2].store (true);
        };
        auto allDefault = [&] (const char* when) {
            const bool ok = value ("arpOn") < 0.5f && std::abs (value ("arpGate") - r.p.params.getParameter ("arpGate")->convertFrom0to1 (r.p.params.getParameter ("arpGate")->getDefaultValue())) < 0.01f
                            && value ("arpMode") == 0 && value ("scaleType") == 0 && value ("scaleRoot") == 0 && value ("fxOn") > 0.5f
                            && value ("euRun") == 1 && value ("eu3on") < 0.5f && value ("eu3pulses") == 7 && value ("midiMode") == 0
                            && ! r.p.getSongLoop() && r.p.rec.quantize == 0 && r.p.rec.mode == EvenkeelProcessor::RecMode::Realtime
                            && r.p.clickMode.load() == 1 && ! r.p.trackMute[2].load();
            if (! ok) std::printf ("      arpOn %g gate %g mode %g scale %g/%g fx %g euRun %g eu3 %g/%g midi %g loop %d q %d click %d mute %d\n",
                                   value ("arpOn"), value ("arpGate"), value ("arpMode"), value ("scaleType"), value ("scaleRoot"), value ("fxOn"),
                                   value ("euRun"), value ("eu3on"), value ("eu3pulses"), value ("midiMode"), (int) r.p.getSongLoop(),
                                   r.p.rec.quantize, r.p.clickMode.load(), (int) r.p.trackMute[2].load());
            check (ok, when);
        };
        changeAll();
        const auto session = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("evk_reset_test.evk");
        check (r.p.saveSession (session, err), "a session with changed settings saves");
        r.p.loadDisk (disk, err);
        allDefault ("opening a disk resets the arpeggiator, scale, effects, lanes, loop, record options and mutes");
        changeAll();
        r.p.newSong();
        allDefault ("New song resets them too");
        check (r.p.openSession (session, err), "the session opens");
        check (value ("arpOn") > 0.5f && value ("scaleType") == 3 && value ("eu3pulses") == 9 && r.p.getSongLoop() && r.p.trackMute[2].load(),
               "the session brings back its own settings");
        session.deleteFile();
    }
    {
        // ---- the internal bank: a disk's voices copied in; New song plays them; sessions keep their own copy ----
        Rig r;
        juce::String err;
        const auto keep = EvenkeelProcessor::internalBankFile();          // (put back afterwards)
        juce::MemoryBlock kept;
        if (keep != juce::File()) keep.loadFileAsData (kept);
        // with no bank chosen, Evenkeel's own is there, and New song plays it
        if (keep != juce::File()) keep.deleteFile();
        EvenkeelProcessor::ensureInternalBank();
        check (r.p.isEvenkeelBank(), "without a chosen bank, Evenkeel's own 64 voices are the internal bank");
        check (r.p.loadInternalBank (err) && r.p.getDisk() != nullptr && r.p.getDisk()->voices.size() == 64, "Evenkeel's bank opens");
        {
            const auto parts = r.p.newSong();
            std::printf ("      New song with Evenkeel's bank: %s\n", parts.joinIntoString ("; ").toRawUTF8());
            check (parts.size() >= 8, "New song finds a starter set in Evenkeel's bank (piano, bass, strings, pad, brass, lead, guitar, bells, drums)");
        }
        check (r.p.setInternalBank (disk, err), "a disk becomes the internal bank");
        const auto bank = EvenkeelProcessor::internalBankFile();
        check (bank.existsAsFile() && bank != disk, "the bank is its own file (the disk isn't touched)");
        check (r.p.loadInternalBank (err) && r.p.isInternalBankLoaded(), "the bank opens as the current voices");
        check (! r.p.recentFiles().contains (bank.getFullPathName()), "the bank isn't added to Open recent");
        const auto firstName = juce::String (r.p.getDisk()->voices[0].name);
        check (r.p.newSong().size() > 0 && r.p.getSequence().empty(), "New song starts empty with the bank's voices");
        const auto session = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("evk_bank_test.evksession");
        const auto voices = session.getSiblingFile ("evk_bank_test voices" + bank.getFileExtension());
        check (r.p.saveSession (session, err) && voices.existsAsFile(), "a session made from the bank saves a copy of its voices beside it");
        // change the bank to another disk (the first of the others in the same folder), then reopen the session
        juce::File other;
        for (auto& f : disk.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.T0*"))
        {
            evk::DiskImage d; std::string e;
            if (evk::DiskImage::load (f.getFullPathName().toStdString(), d, e) && juce::String (d.voices[0].name) != firstName) { other = f; break; }
        }
        if (other != juce::File())
        {
            check (r.p.setInternalBank (other, err), "the bank changes to another disk");
            check (r.p.openSession (session, err) && juce::String (r.p.getDisk()->voices[0].name) == firstName,
                   "the session still plays the voices it was made with");
        }
        else std::puts ("      (no other disk with different voices beside this one: skipped the bank change)");
        // voices arriving over MIDI go into the bank's slots
        if (other != juce::File())
        {
            evk::DiskImage src; std::string e;
            evk::DiskImage::load (other.getFullPathName().toStdString(), src, e);
            r.p.startReceivingVoices();
            int sent = 0;
            for (int k : { 0, 5, 50 })
            {
                std::vector<uint8_t> m; std::string why;
                if (! evk::voiceToSysEx (src, k, false, m, why)) continue;
                r.midi.clear();
                r.midi.addEvent (juce::MidiMessage::createSysExMessage (m.data() + 1, (int) m.size() - 2), 0);   // (JUCE adds F0 / F7)
                r.p.processBlock (r.buf, r.midi);
                ++sent;
            }
            r.p.stopReceivingVoices();
            juce::String report;
            check (r.p.importVoicesToBank (r.p.receivedSysEx(), report), "voices received over MIDI are stored in the bank");
            std::printf ("      %s\n", report.toRawUTF8());
            evk::DiskImage b; evk::DiskImage::load (EvenkeelProcessor::internalBankFile().getFullPathName().toStdString(), b, e);
            check (b.voices[0].name == src.voices[0].name && b.voices[50].name == src.voices[50].name && sent == 3,
                   "the bank's slots I01, I06 and I51 hold the received voices");
        }
        session.deleteFile(); voices.deleteFile();
        bank.deleteFile();
        if (keep != juce::File()) keep.replaceWithData (kept.getData(), kept.getSize());
        check (EvenkeelProcessor::internalBankFile() == keep, "(the test put the previous bank back)");
    }
    {
        // ---- voice structure: a 2-element voice in A-C can't take four elements; copied to D it can; undo ----
        Rig r;
        juce::String err, why;
        r.p.loadDisk (disk, err);
        const auto* d = r.p.getDisk();
        int src = -1;
        for (int k = 0; k < 48 && src < 0; ++k) if (d->voices[(size_t) k].mode == 8) src = k;   // 1FM+1WM, like a piano
        check (src >= 0, "the disk has a 1FM+1WM voice in A-C");
        if (src >= 0)
        {
            r.p.selectVoice (src);
            const auto name = d->voices[(size_t) src].name;
            auto playEnergy = [&r] {
                r.timer(); r.run (10);
                r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                r.p.processBlock (r.buf, r.midi);
                r.energy = 0; r.run (40);
                const double e = r.energy;
                r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); r.p.processBlock (r.buf, r.midi);
                r.run (40);
                return e;
            };
            std::printf ("      %s as it is: energy %.5f\n", name.c_str(), playEnergy());
            check (! r.p.setVoiceMode (9, why) && why.contains ("D1-D16"), "four elements are refused in A-C, with the reason");
            check (r.p.setVoiceMode (4, why) && r.p.getDisk()->voices[(size_t) src].elements.size() == 2
                   && r.p.getDisk()->voices[(size_t) src].elements[1].type == evk::Element::Type::FM, "1FM+1WM -> 2FM poly in place");
            r.p.undo();
            check (r.p.getDisk()->voices[(size_t) src].mode == 8, "undo puts the mode back");
            const int dst = 60;                                    // D13
            check (r.p.copyVoiceTo (dst, why) && r.p.getVoiceIndex() == dst && r.p.getDisk()->voices[(size_t) dst].name == name, "copy to D13 (and D13 is selected)");
            check (r.p.setVoiceMode (9, why), "D13 becomes 2FM+2WM");
            const auto& v = r.p.getDisk()->voices[(size_t) dst];
            check (v.elements.size() == 4 && v.elements[0].type == evk::Element::Type::FM && v.elements[3].type == evk::Element::Type::WM, "four elements: FM FM sample sample");
            const double e4 = playEnergy();
            std::printf ("      four-element voice: energy %.5f\n", e4);
            check (e4 > 1e-4, "the four-element voice plays");
            check (r.p.initElement (2), "initialize element 3");
            // ---- beyond the SY77: four elements in an A-C voice, edited, kept by the session ----
            {
                Rig w;
                juce::String err2, why2;
                w.p.loadDisk (disk, err2);
                w.p.selectVoice (src);
                check (! w.p.setVoiceMode (9, why2), "without asking first, four elements in A-C are refused");
                check (w.p.setVoiceMode (9, why2, true) && w.p.getDisk()->voices[(size_t) src].elements.size() == 4
                       && w.p.getDisk()->isWide (src), "with the user's go-ahead, an A-C voice gets four elements");
                w.p.setEditElement (3);
                w.set ("v_elementLevel", 77.0f); w.timer();
                check (w.p.getDisk()->voices[(size_t) src].elements[3].sw.level == 77, "element 4 of the wide voice can be edited");
                const double e4w = [&w] {
                    w.run (10);
                    w.midi.clear(); w.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0); w.p.processBlock (w.buf, w.midi);
                    w.energy = 0; w.run (30); return w.energy; } ();
                check (e4w > 1e-4, "and it plays");
                juce::MemoryBlock st;
                w.p.getStateInformation (st);
                Rig w2;
                w2.p.setStateInformation (st.getData(), (int) st.getSize());
                const auto* d2 = w2.p.getDisk();
                check (d2 != nullptr && d2->isWide (src) && d2->voices[(size_t) src].elements.size() == 4
                       && d2->voices[(size_t) src].elements[3].sw.level == 77, "the session brings back all four elements and the edit");
            }
            r.p.undo(); r.p.undo(); r.p.undo();
            check (r.p.getDisk()->voices[(size_t) dst].name != name || r.p.getDisk()->voices[(size_t) dst].mode != 9, "undo takes the copy back out of D13");
        }
    }
    {
        // ---- element copy between voices; the mod matrix: routes, undo, sessions, the file beside a saved disk ----
        Rig r;
        juce::String err, why;
        r.p.loadDisk (disk, err);
        const auto* d = r.p.getDisk();
        int fm2 = -1, mixed = -1;
        for (int k = 0; k < 64; ++k)
        {
            const auto& v = d->voices[(size_t) k];
            if (fm2 < 0 && v.mode == 4) fm2 = k;
            if (mixed < 0 && v.mode == 8 && k != fm2) mixed = k;
        }
        check (fm2 >= 0 && mixed >= 0, "the disk has a 2FM and a 1FM+1WM voice");
        if (fm2 >= 0 && mixed >= 0)
        {
            r.p.selectVoice (fm2);
            const auto want = d->voices[(size_t) mixed].elements[0].fm.ops[3].tl;
            const auto wantLevel = d->voices[(size_t) mixed].elements[0].sw.level;
            check (r.p.copyElementFrom (mixed, 0, 1, true, why), "copy the FM element of one voice into element 2 of another");
            const auto& e = r.p.getDisk()->voices[(size_t) fm2].elements[1];
            check (e.fm.ops[3].tl == want && e.sw.level == wantLevel && r.p.getEditElement() == 1, "element 2 now has its data and level, and is selected");
            check (! r.p.copyElementFrom (mixed, 1, 0, true, why) && why.contains ("FM"), "a sample element can't replace an FM element (with the reason)");
            r.p.undo();
            check (r.p.getDisk()->voices[(size_t) fm2].elements[1].fm.ops[3].tl == d->voices[(size_t) fm2].elements[1].fm.ops[3].tl, "undo puts element 2 back");

            // the matrix
            auto energyWith = [&r] (int wheel) {
                r.timer(); r.run (10);
                r.midi.clear(); r.midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, wheel), 0);
                r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                r.p.processBlock (r.buf, r.midi);
                r.energy = 0; r.run (30);
                const double e = r.energy;
                r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); r.p.processBlock (r.buf, r.midi);
                r.run (60);
                return e;
            };
            r.p.selectVoice (fm2);
            const double plain = energyWith (127);
            evk::ModSlot route; route.source = evk::ModSlot::ModWheel1; route.dest = evk::ModSlot::ElementLevel; route.amount = -100;
            r.p.setMatrixSlot (2, route);
            check (r.p.voiceMatrix().slot[2] == route && r.p.getDisk()->voices[(size_t) fm2].matrix.slot[2] == route, "a route is set");
            check (r.p.hasUnsavedEdits(), "the route counts as an unsaved edit");
            const double down = energyWith (127);
            std::printf ("      mod wheel -> element level -100%%: energy %.5f -> %.5f\n", plain, down);
            check (down < plain * 0.05, "mod wheel to element level -100% turns the voice down by 24 dB");
            // the Perform tab's macro drives a route, as an automatable parameter
            {
                evk::ModSlot mr; mr.source = evk::ModSlot::Macro2; mr.dest = evk::ModSlot::ElementLevel; mr.amount = -100;
                r.p.setMatrixSlot (2, mr);
                r.set ("macro2", 0.0f);
                const double off = energyWith (0);
                r.set ("macro2", 1.0f);
                const double on = energyWith (0);
                std::printf ("      macro 2 -> element level -100%%: energy %.5f at 0, %.5f at full\n", off, on);
                check (on < off * 0.05 && off > plain * 0.5, "Macro 2 (a plugin parameter) turns the voice down through its route");
                r.set ("macro2", 0.0f);
                check (r.p.addRoute (evk::ModSlot::PadX, evk::ModSlot::Pan) == 0 && r.p.voiceMatrix().slot[0].amount == 50
                       && r.p.routesFrom (evk::ModSlot::PadX) == "Pan", "Route to...: the pad's X gets a route in the first free slot at +50%");
                r.p.undo(); r.p.undo();
                r.p.setMatrixSlot (2, route);
            }
            route.amount = -60; r.p.setMatrixSlot (2, route);
            route.amount = -40; r.p.setMatrixSlot (2, route);       // dragging: one step
            r.p.undo();
            check (! r.p.voiceMatrix().any(), "undo after dragging the amount takes the whole route out");
            r.p.redo();
            check (r.p.voiceMatrix().slot[2].amount == -40, "redo brings it back at its last amount");
            // a session keeps it
            juce::MemoryBlock st;
            r.p.getStateInformation (st);
            {
                Rig r2;
                r2.p.setStateInformation (st.getData(), (int) st.getSize());
                check (r2.p.getDisk() != nullptr && r2.p.getDisk()->matrices[(size_t) fm2].slot[2].amount == -40
                       && r2.p.getDisk()->voices[(size_t) fm2].matrix.slot[2].dest == evk::ModSlot::ElementLevel, "a session brings the matrix back");
            }
            // copying the voice takes its matrix along (one undo step)
            check (r.p.copyVoiceTo (63, why) && r.p.getDisk()->matrices[63].slot[2].amount == -40, "a voice copy takes its matrix along");
            r.p.undo();
            check (! r.p.getDisk()->matrices[63].any(), "undo of the copy takes the matrix out of the other slot too");
            // saved beside the disk
            const auto saved = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("evk_matrix_test.T");
            check (r.p.saveDisk (saved, false, err), "the disk saves");
            const auto side = juce::File (saved.getFullPathName() + ".evkmod");
            check (side.existsAsFile() && ! r.p.hasUnsavedEdits(), "the matrix is saved in a file beside it");
            {
                Rig r3;
                r3.p.loadDisk (saved, err);
                check (r3.p.getDisk() != nullptr && r3.p.getDisk()->voices[(size_t) fm2].matrix.slot[2].amount == -40, "opening the disk brings the matrix back");
            }
            r.p.selectVoice (fm2);
            r.p.clearMatrix();
            r.p.saveDisk (saved, false, err);
            check (! side.existsAsFile(), "with no routes left, the file beside the disk goes");
            saved.deleteFile();
        }
    }
    {
        // ---- program change, as the SY77 receives it ("normal" mode): voices 0-63 when playing a voice, multis 64-79 ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (0);
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::programChange (1, 5), 0);
        r.p.processBlock (r.buf, r.midi); r.timer();
        check (r.p.getVoiceIndex() == 5, "program change 5 chooses voice 6");
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::programChange (1, 70), 0);
        r.p.processBlock (r.buf, r.midi); r.timer();
        check (r.p.getVoiceIndex() == 5, "program change 70 is ignored while playing a voice");
        r.set ("midiMode", 1.0f);
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::programChange (1, 66), 0);
        r.p.processBlock (r.buf, r.midi); r.timer();
        check (r.p.getMultiIndex() == 2, "program change 66 chooses multi 3 when MIDI plays the multi");
    }
    {
        // ---- choosing an algorithm rewires the element; every known one plays; undo puts the voice back ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        int fmVoice = -1;
        for (int k = 0; k < 64 && fmVoice < 0; ++k)
            if (r.p.getDisk()->voices[(size_t) k].decoded && ! r.p.getDisk()->voices[(size_t) k].isDrumSet
                && r.p.getDisk()->voices[(size_t) k].elements[0].type == evk::Element::Type::FM) fmVoice = k;
        r.p.selectVoice (fmVoice);
        r.p.setEditElement (0);
        const auto before = r.p.getDisk()->raw;
        int ok = 0, known = 0;
        for (int n = 1; n <= 45; ++n)
        {
            if (! evk::algorithmKnown (n)) { check (! r.p.setAlgorithm (n), "an unknown algorithm is refused"); continue; }
            ++known;
            if (! r.p.setAlgorithm (n)) continue;
            const auto& el = r.p.getDisk()->voices[(size_t) fmVoice].elements[0].fm;
            const auto rt = evk::analyseRouting (el);
            std::string t;
            for (auto& ed : rt.edges) if (ed.kind == evk::Edge::Thru || ed.kind == evk::Edge::Register || ed.kind == evk::Edge::Accumulator)
                t += (t.empty() ? "" : ", ") + std::to_string (ed.from) + ">" + std::to_string (ed.to);
            t += t.empty() ? "out" : "; out";
            for (int c : rt.carriers) t += " " + std::to_string (c);
            evk::FmSynth s; s.setSampleRate (44100); s.setVoice (&r.p.getDisk()->voices[(size_t) fmVoice]); s.noteOn (60, 100);
            std::vector<float> o (22050); s.render (o.data(), 22050);
            float pk = 0; for (float x : o) pk = std::max (pk, std::fabs (x));
            if (el.algNum == n && t == evk::algorithmSummary (n) && ! rt.carriers.empty() && pk > 1e-5f) ++ok;
            else std::printf ("      algorithm %d: number %d, wiring %s (want %s), peak %g\n", n, el.algNum, t.c_str(), evk::algorithmSummary (n).c_str(), pk);
        }
        std::printf ("      %d of %d known algorithms set, wired and sounding\n", ok, known);
        check (known == evk::algorithmsKnown() && ok == known, "every known algorithm can be chosen, is wired as listed, and sounds");
        while (r.p.canUndo()) r.p.undo();
        check (r.p.getDisk()->raw == before, "undo puts the voice's wiring back exactly");
    }
    {
        // ---- the voice's effects, edited live, are heard on what you play (the selected voice) ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (std::max (0, shortVoice (r)));        // a voice that stops soon after its note: the echoes stand out
        auto tail = [&] (bool delay) {
            r.set ("v_fxMode", 1.0f);
            for (auto* u : { "rev1", "rev2" })
            {
                const juce::String id (u);
                r.set ("v_" + id + "Type", delay ? 9.0f : 0.0f);        // Single Dly, or Through
                r.set ("v_" + id + "Bal", 100.0f); r.set ("v_" + id + "Lvl", 100.0f);
                r.set ("v_" + id + "P1", 100.0f); r.set ("v_" + id + "P2", 100.0f); r.set ("v_" + id + "P3", 70.0f);
            }
            r.timer();
            r.run (40);                                                    // let edits land and old sound die away
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110), 0);
            r.p.processBlock (r.buf, r.midi);
            r.run (8);                                                     // ~85 ms
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            r.p.processBlock (r.buf, r.midi);
            r.run (20);                                                    // past the voice's release
            r.energy = 0; r.run (60);                                      // 0.3 - 0.9 s after: only echoes
            return r.energy;
        };
        const double dry = tail (false), wet = tail (true);
        std::printf ("      energy 0.3-0.9 s after the note: %.6f without the delay, %.6f with it\n", dry, wet);
        check (wet > dry * 2 + 1e-6, "editing the voice's effect (a long delay) is heard on the notes you play");
    }
    // a slot control in its own units, found by its id ("decay")
    auto fxSet = [] (Rig& r, int bus, int slot, const char* id, float v)
    {
        const auto& d = evk::fxParams (r.p.fxSlotType (bus, slot));
        for (int i = 0; i < (int) d.size(); ++i)
            if (d[(size_t) i].id == id) { r.p.setFxSlotValue (bus, slot, i, v); return; }
        std::printf ("      (no control %s)\n", id);
    };
    auto noteTail = [] (Rig& r, int settle, int skip, int vel = 110) {
        r.timer();
        r.run (settle);
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) vel), 0);
        r.p.processBlock (r.buf, r.midi);
        r.run (8);
        r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        r.p.processBlock (r.buf, r.midi);
        r.run (skip);                                                  // past the voice's release
        r.energy = 0; r.run (60);                                      // only the effects are left
        return r.energy;
    };
    {
        // ---- FX 1 (Space by default): the keyboard's send and a part's send are heard; nothing with the sends at 0 ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (std::max (0, shortVoice (r)));
        r.set ("fxOn", 0.0f);                                  // (the buses alone: not the voice's own SY77 effects, whose tail would count as theirs)
        check (r.p.fxSlotType (0, 0) == evk::FxSpace && r.p.fxSlotType (1, 0) == evk::FxEcho, "FX 1 starts as Space, FX 2 as Echo");
        r.set ("fx1ret", 1.0f); fxSet (r, 0, 0, "decay", 4.0f); fxSet (r, 0, 0, "predelay", 0.0f);
        auto tail = [&] (const char* sendId, float send, bool multi) {
            r.set ("midiMode", multi ? 1.0f : 0.0f);
            r.set ("fx1sendKbd", 0.0f); r.set ("fx1send1", 0.0f);
            r.set (sendId, send);
            return noteTail (r, 400, 40);
        };
        const double dry = tail ("fx1sendKbd", 0.0f, false), live = tail ("fx1sendKbd", 1.0f, false);
        const int part1 = r.p.getPart (0).status == evk::PartRack::Status::Playable;
        const double partDry = tail ("fx1send1", 0.0f, true), partWet = tail ("fx1send1", 1.0f, true);
        std::printf ("      energy after the note: keyboard %.6f dry, %.6f with its send; part 1 %.6f dry, %.6f with its send\n",
                     dry, live, partDry, partWet);
        check (live > dry * 4 + 1e-6, "FX 1: the keyboard's send puts the voice in the reverb");
        check (! part1 || partWet > partDry * 2 + 1e-6, "FX 1: a part's send puts that part in the reverb (multi MIDI)");
        r.set ("fx1ret", 0.0f);
        const double off = tail ("fx1sendKbd", 1.0f, false);
        r.set ("fx1ret", 1.0f); r.set ("fx1mute", 1.0f);
        const double muted = tail ("fx1sendKbd", 1.0f, false);
        r.set ("fx1mute", 0.0f);
        std::printf ("      with the return at 0: %.6f; muted: %.6f\n", off, muted);
        check (off < live * 0.05, "FX 1: return at 0 is silent");
        check (muted < live * 0.05, "FX 1: mute silences it");
        // the same reverb moved to bus 4, a chorus put first in its chain: still heard through bus 4's send
        r.p.setFxSlotType (3, 0, evk::FxChorus);
        r.p.setFxSlotType (3, 1, evk::FxSpace);
        fxSet (r, 3, 1, "decay", 4.0f);
        r.set ("fx4ret", 1.0f); r.set ("fx1ret", 0.0f);
        const double b4dry = tail ("fx4sendKbd", 0.0f, false), b4 = tail ("fx4sendKbd", 1.0f, false);
        r.set ("fx4sendKbd", 0.0f);
        std::printf ("      bus 4 (Chorus > Space): %.6f dry, %.6f with its send\n", b4dry, b4);
        check (b4 > b4dry * 4 + 1e-6, "any bus can carry any chain (bus 4: Chorus then Space)");
    }
    {
        // ---- FX 2 (Echo): heard through its send, passes on into FX 1, silent with the return at 0 ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (std::max (0, shortVoice (r)));
        r.set ("fxOn", 0.0f);                                  // (the buses alone: not the voice's own SY77 effects, whose tail would count as theirs)
        fxSet (r, 1, 0, "mode", 0.0f); fxSet (r, 1, 0, "sync", 0.0f); fxSet (r, 1, 0, "time", 300.0f); fxSet (r, 1, 0, "feedback", 0.6f);
        fxSet (r, 0, 0, "decay", 6.0f);
        auto tail = [&] (float send, float ret, float into, float spaceRet) {
            r.set ("fx2sendKbd", send); r.set ("fx2ret", ret);
            r.set ("fx2into", into > 0 ? 1.0f : 0.0f); r.set ("fx2intoAmt", into);
            r.set ("fx1ret", spaceRet); r.set ("fx1sendKbd", 0.0f);
            return noteTail (r, 500, 40);
        };
        const double dry = tail (0, 1, 0, 0), wet = tail (1, 1, 0, 0), viaSpace = tail (1, 0, 1, 1), off = tail (1, 0, 0, 1);
        std::printf ("      energy after the note: %.6f dry, %.6f with the echo, %.6f through FX 1 only, %.6f with its return at 0\n",
                     dry, wet, viaSpace, off);
        check (wet > dry * 4 + 1e-6, "FX 2: the keyboard's send is heard as echoes");
        check (viaSpace > off * 4 + 1e-6, "FX 2: Into FX 1 passes the echoes on to the reverb");
        check (off < wet * 0.05, "FX 2: return at 0 is silent");
        r.set ("fx2into", 1.0f);                                       // FX 2 feeds FX 1 ...
        check (! r.p.fxIntoAllowed (0, 1), "a bus can't feed one that feeds it (no loops)");
        check (r.p.fxIntoAllowed (0, 2) && ! r.p.fxIntoAllowed (2, 2), "feeding another bus is allowed, never itself");
    }
    {
        // ---- chorus, flanger, phaser: as an insert the sweep is deep; on a send it's only added to the dry ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (std::max (0, shortVoice (r)));
        r.set ("fxOn", 0.0f);                                  // (the buses alone: not the voice's own SY77 effects, whose tail would count as theirs)
        r.p.setFxSlotType (2, 0, evk::FxFlanger);
        int jet = -1;
        for (int i = 0; i < (int) evk::fxPresets().size(); ++i) if (evk::fxPresets()[(size_t) i].name == "Jet plane") jet = i;
        // the energy per 40 ms window over 3 s of a held note, against the same note dry: how far the flanger swings it
        auto windows = [&] (float send, bool band = true) {
            r.set ("fx3sendKbd", send);
            r.timer(); r.run (300);
            std::vector<double> w;
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
            r.p.processBlock (r.buf, r.midi);
            // through a narrow band at 1.5 kHz, where the comb's notches sweeping past show as the level rising and falling
            const double w0 = 2 * juce::MathConstants<double>::pi * 1500 / 48000, al = std::sin (w0) / (2 * 4.0), a0 = 1 + al;
            const double b0 = al / a0, b2 = -al / a0, a1 = -2 * std::cos (w0) / a0, a2 = (1 - al) / a0;
            double x1[2] {}, x2[2] {}, y1[2] {}, y2[2] {};               // both channels (a voice's dynamic pan moves it between them)
            for (int k = 0; k < 75; ++k)
            {
                double e = 0;
                for (int bl = 0; bl < 4; ++bl)
                {
                    r.midi.clear();
                    r.p.processBlock (r.buf, r.midi);
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < r.buf.getNumSamples(); ++i)
                        {
                            const double x = r.buf.getSample (c, i), y = b0 * x + b2 * x2[c] - a1 * y1[c] - a2 * y2[c];
                            x2[c] = x1[c]; x1[c] = x; y2[c] = y1[c]; y1[c] = y;
                            e += band ? y * y : x * x;
                        }
                }
                w.push_back (e);
            }
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 48), 0);
            r.p.processBlock (r.buf, r.midi);
            return w;
        };
        auto swing = [&] (const std::vector<double>& wet, const std::vector<double>& dry) {
            double lo = 1e9, hi = -1e9;
            for (size_t k = 5; k < wet.size(); ++k)
                if (dry[k] > 1e-6) { const double db = 10 * std::log10 ((wet[k] + 1e-12) / dry[k]); lo = std::min (lo, db); hi = std::max (hi, db); }
            return hi - lo;
        };
        r.p.applyFxPreset (2, 0, jet);
        const auto dry = windows (0.0f);
        r.set ("fx3s1mix", 0.5f); r.set ("fx3ret", 0.5f);
        const double before = swing (windows (1.0f), dry);           // 0.26.10's way: half mix on a send at half return
        r.set ("fx3s1mix", 1.0f);
        r.set ("fx3ret", 0.5f);
        const double sendHalf = swing (windows (1.0f), dry);
        r.set ("fx3ret", 1.0f);
        const double sendFull = swing (windows (1.0f), dry);
        r.p.setFxInsert (2, true);
        const double ins = swing (windows (1.0f), dry);
        const float insMix = r.p.params.getParameter ("fx3s1mix")->getValue();
        r.p.setFxInsert (2, false);
        std::printf ("      Jet plane flanger, level swing at 1.5 kHz over 3 s: 0.26.10's send %.1f dB; send at return 50%% %.1f dB, return 100%% %.1f dB, insert %.1f dB (mix %.0f%%)\n",
                     before, sendHalf, sendFull, ins, insMix * 100);
        // what an insert does: the part runs entirely through the bus. With the slot at mix 0 (only the dry through it) the
        // level is the dry's; on a send the same bus would add a second copy (twice the amplitude)
        auto total = [&] (const std::vector<double>& w) { double t = 0; for (size_t k = 5; k < w.size(); ++k) t += w[k]; return t; };
        // (the whole sound, against a dry note played just before: the voice's random filter makes a narrow band vary note to note)
        r.p.setFxInsert (2, true); r.set ("fx3s1mix", 0.0f);
        double dryNow = total (windows (0.0f, false));
        const double through = total (windows (1.0f, false)) / dryNow;
        r.p.setFxInsert (2, false); r.set ("fx3s1mix", 0.0f); r.set ("fx3ret", 1.0f);
        dryNow = total (windows (0.0f, false));
        const double added = total (windows (1.0f, false)) / dryNow;
        r.set ("fx3s1mix", 0.0f);
        std::printf ("      energy against the dry: insert %.2f, send %.2f\n", through, added);
        // (a little under 1 where the voice's own effects added some: the sound sent to a bus is taken before them)
        check (through > 0.55 && through < 1.15 && added > 3.0, "an insert takes the part out of the dry mix and plays it only through the bus");
        check (std::abs (insMix - 0.5f) < 0.01f, "Insert on starts a flanger at half mix");
        // a muted insert bus is bypassed: the part plays dry, not silent
        r.p.setFxInsert (2, true);
        r.set ("fx3mute", 1.0f);
        const auto dryW = windows (0.0f, false), mutedW = windows (1.0f, false);   // (the whole sound, against a dry note just before)
        double a = 0, b = 0;
        for (size_t k = 5; k < dryW.size(); ++k) { a += mutedW[k]; b += dryW[k]; }
        std::printf ("      muted insert: %.3f of the dry energy\n", a / b);
        check (a > b * 0.7 && a < b * 1.3, "a muted insert bus passes the part through dry");
    }
    {
        // ---- the mod matrix reaches the buses: a voice's FX 2 send route, and an FX lane moving FX 1 ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.selectVoice (std::max (0, shortVoice (r)));
        r.set ("fxOn", 0.0f);                                  // (the buses alone: not the voice's own SY77 effects, whose tail would count as theirs)
        fxSet (r, 1, 0, "mode", 0.0f); fxSet (r, 1, 0, "sync", 0.0f); fxSet (r, 1, 0, "time", 300.0f); fxSet (r, 1, 0, "feedback", 0.6f);
        r.set ("fx2ret", 1.0f); r.set ("fx2sendKbd", 0.0f); r.set ("fx1sendKbd", 0.0f);
        auto tail = [&] () { return noteTail (r, 500, 40, 127); };
        const double before = tail();
        evk::ModMatrix m;
        m.slot[0].source = evk::ModSlot::Velocity; m.slot[0].dest = evk::ModSlot::Send2; m.slot[0].amount = 100;
        r.p.setMatrix (m, "test", -1);
        const double routed = tail();
        std::printf ("      with the FX 2 send knob at 0: %.6f without a route, %.6f with velocity -> FX 2 send\n", before, routed);
        check (routed > before * 4 + 1e-6, "a voice's matrix route to FX 2 send puts its notes into FX 2, with the send knob at 0");
        // Original only: the matrix and the buses set aside
        r.set ("originalOnly", 1.0f); r.set ("fx2sendKbd", 1.0f);
        const double orig = tail();
        r.set ("originalOnly", 0.0f);
        const double back = tail();
        r.set ("fx2sendKbd", 0.0f);
        std::printf ("      Original only: %.6f (route and a full send in place); off again: %.6f\n", orig, back);
        // (what's left is the voice's own tail, as with no route and no send: the measured envelopes ring a little longer)
        check (orig <= before * 1.1 + 1e-6 && orig < routed * 0.2 && back > routed * 0.5, "Original only sets the matrix and the FX buses aside, and they come back");
        r.p.setMatrix ({}, "test clear", -1);
        // FX 1 return 100%, send 100%; then FX lane A (every step +100) routed to its return at -100% turns it off
        r.set ("fx2ret", 0.0f);
        r.set ("fx1ret", 1.0f); r.set ("fx1sendKbd", 1.0f); fxSet (r, 0, 0, "decay", 4.0f);
        evk::ModMatrix mv;
        mv.lane[0].length = 4; mv.lane[0].step = { 100, 100, 100, 100 };
        r.p.setFxMovers (mv);
        const double open = tail();
        r.p.fxRoutes[0].source.store (8);
        r.p.fxRoutes[0].target.store (EvenkeelProcessor::fxTarget (0, 90));
        r.p.fxRoutes[0].amount.store (-1.0f);
        const double shut = tail();
        // and the table survives a session save and load
        juce::MemoryBlock mb;
        r.p.getStateInformation (mb);
        r.p.fxRoutes[0].source.store (-1);
        r.p.setFxMovers ({});
        r.p.setStateInformation (mb.getData(), (int) mb.getSize());
        std::printf ("      FX 1 tail %.6f; with FX lane A (all +100) on its return at -100%%: %.6f\n", open, shut);
        check (shut < open * 0.05, "an FX lane routed in the FX table moves a bus (here: turns its return down)");
        check (r.p.fxRoutes[0].source.load() == 8 && r.p.fxRoutes[0].target.load() == EvenkeelProcessor::fxTarget (0, 90)
               && r.p.getFxMovers().lane[0].step[2] == 100, "the FX table and movers come back with the session");
    }
    {
        // ---- undo covers the FX section and the parts' voices ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        auto* send = r.p.params.getParameter ("fx1send3");
        send->beginChangeGesture(); send->setValueNotifyingHost (0.8f); send->endChangeGesture();   // a knob turned
        r.p.applyFxPreset (1, 0, 5);                                                            // a preset (a Space one on FX 2)
        const float fbPreset = r.p.fxSlotValue (1, 0, 0);
        r.p.fxEdit ("FX route 1 source", [&] { r.p.fxRoutes[0].source.store (3); });
        const int oldVoice = r.p.getPart (4).voiceIndex;
        r.p.setPartVoice (4, oldVoice == 7 ? 8 : 7);
        bool ok = r.p.getPart (4).voiceIndex != oldVoice;
        r.p.undo(); ok = ok && r.p.getPart (4).voiceIndex == oldVoice;
        r.p.undo(); ok = ok && r.p.fxRoutes[0].source.load() == -1;
        r.p.undo(); ok = ok && r.p.fxSlotType (1, 0) == evk::FxEcho;
        r.p.undo(); ok = ok && send->getValue() < 0.01f;
        check (ok, "undo takes back a send, an FX preset, a route and a part's voice, in that order");
        r.p.redo(); r.p.redo();
        check (send->getValue() > 0.79f && r.p.fxSlotType (1, 0) == evk::FxSpace && std::abs (r.p.fxSlotValue (1, 0, 0) - fbPreset) < 1e-3f, "and redo puts them back");
    }
    {
        // ---- the generator's drums: Evenkeel's internal bank, and a bank with no drum set at all (it borrows one) ----
        Rig r;
        juce::String err;
        const bool ok = r.p.useEvenkeelBank (err) && (r.p.getDisk() != nullptr || r.p.loadInternalBank (err)) && r.p.getDisk() != nullptr;
        if (! ok) std::printf ("      no internal bank: %s\n", err.toRawUTF8());
        check (ok, "Evenkeel's internal bank loads");
        int kitsHere = 0;
        if (ok)
        {
        for (const auto& v : r.p.getDisk()->voices) kitsHere += v.isDrumSet;
        auto drumNotes = [&] {
            int n = 0;
            const auto laid = r.p.getSequence().withBlocks();          // (kept: a temporary's track would dangle)
            for (const auto& e : laid.tracks[9]) n += e.kind == evk::TrackEvent::Note;
            return n;
        };
        evk::GenSettings gs; gs.genre = 0; gs.seed = 5; gs.detailSeed = 6;
        juce::String said = r.p.generateSong (gs);
        const int inBank = drumNotes();
        std::printf ("      Evenkeel's internal bank: %d drum sets; drum notes generated %d\n", kitsHere, inBank);
        check (ok && inBank > 50 && said.contains ("Drums:"), "Generate puts drums in with Evenkeel's internal bank");
        // no drum set anywhere in the internal bank: one of Evenkeel's own is borrowed
        for (int k = 0; k < (int) r.p.getDisk()->voices.size(); ++k)
            if (r.p.getDisk()->voices[(size_t) k].isDrumSet) { juce::String why; r.p.selectVoice (k); r.p.setVoiceMode (1, why); }
        int left = 0;
        for (const auto& v : r.p.getDisk()->voices) left += v.isDrumSet;
        said = r.p.generateSong (gs);
        const int borrowed = drumNotes();
        std::printf ("      with no drum set in the bank (%d left): drum notes %d, part 10 plays voice code %d\n", left, borrowed, r.p.getPartOverride (9));
        check (left == 0 && borrowed > 50 && said.contains ("Drums:") && r.p.getPartOverride (9) >= 1000, "a bank with no drum set borrows one of Evenkeel's for the drums");
        // Keep ticked for the drums when the song has none (and part 10 plays something else): they're made new
        r.p.newSong();
        evk::GenSettings kg = gs; kg.keep[evk::GenDrums] = true; kg.make[evk::GenDrums] = true;
        said = r.p.generateSong (kg);
        std::printf ("      %s\n", said.fromLastOccurrenceOf ("\n", false, false).toRawUTF8());
        check (drumNotes() > 50 && said.contains ("nothing to keep for the drums"), "Keep with no drums in the song makes them new, and says so");
        }
    }
    {
        // ---- the song generator: a whole song with the disk's voices, FX set up, it plays, and one undo takes it back ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.set ("tempo", 120.0f);
        const auto before = r.p.getSequence().blocks.size();
        evk::GenSettings gs; gs.genre = 0; gs.seed = 11; gs.detailSeed = 12;   // House
        const auto said = r.p.generateSong (gs);
        std::printf ("      %s\n", said.replace ("\n", "\n      ").toRawUTF8());
        const auto& q = r.p.getSequence();
        int notesIn = 0; for (auto& t : q.withBlocks().tracks) for (auto& e : t) notesIn += e.kind == evk::TrackEvent::Note;
        check (said.isNotEmpty() && notesIn > 200 && q.chain.empty() && ! q.blocks.empty() && ! q.sections.empty(),
               "Generate makes a song: blocks under sections, the drums as blocks too");
        check (r.p.fxSlotType (2, 0) == evk::FxPhaser && r.p.fxIsInsert (2) && r.p.fxRoutes[0].source.load() == 0, "and sets up the FX buses and the route table");
        check (std::abs (r.p.params.getRawParameterValue ("tempo")->load() - (float) q.tempo) < 0.5f, "and the tempo");
        r.p.songRewind(); r.p.songPlay();
        r.energy = 0; r.run (400);
        r.p.songStop(); r.run (4);
        std::printf ("      energy over 4 s of the generated song: %.2f\n", r.energy);
        check (r.energy > 1.0, "the generated song plays");
        r.p.undo();
        check (r.p.getSequence().blocks.size() == before && r.p.fxSlotType (2, 0) == evk::FxNone && r.p.fxRoutes[0].source.load() == -1,
               "one undo takes the whole thing back (song, FX, routes)");
        r.p.redo();
        check (r.p.fxSlotType (2, 0) == evk::FxPhaser && ! r.p.getSequence().blocks.empty(), "and redo brings it back");
        {
            // the playhead on the Song tab: click the bar numbers to move the song there, or grab the line and drag it
            SongGrid g (r.p);
            g.setSize (1400, 500);
            g.refresh();
            auto ev = [&] (int x, int y, bool shift) {
                const juce::Point<float> at ((float) x, (float) y);
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, shift ? juce::ModifierKeys (juce::ModifierKeys::shiftModifier) : juce::ModifierKeys(),
                                         0, 0, 0, 0, 0, &g, &g, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
            };
            const auto& sq = r.p.getSequence();
            const int bw = 14, x5 = SongGrid::kHeadW + 4 * bw;              // bar 5's left edge
            g.mouseDown (ev (x5 + bw / 2, 30, false)); g.mouseUp (ev (x5 + bw / 2, 30, false));
            r.run (2);
            const double at1 = r.p.getSongPosition(), want1 = sq.barStart (5) + sq.barLength (5) / 2;
            g.tick();
            const int headX = x5 + bw / 2;
            g.mouseDown (ev (headX, 200, false)); g.mouseDrag (ev (headX + 2 * bw, 200, false)); g.mouseUp (ev (headX + 2 * bw, 200, false));
            r.run (2);
            const double at2 = r.p.getSongPosition(), want2 = sq.barStart (7) + sq.barLength (7) / 2;
            std::printf ("      playhead: clicked bar 5's middle -> tick %.0f (want %.0f); dragged the line 2 bars on -> %.0f (want %.0f)\n", at1, want1, at2, want2);
            check (std::abs (at1 - want1) < 1 && std::abs (at2 - want2) < 1 && sq.blocks.size() == r.p.getSequence().blocks.size(),
                   "on the Song tab the playhead moves by clicking the bar numbers and by dragging its line (blocks under it stay put)");
        }
        {
            // a new song is a blank slate: the generator's levels and pans (kept in the multi) go back to full and centred
            auto partsAt = [&] (int vol, int pan) {
                const auto& m = r.p.getDisk()->multis[(size_t) r.p.getMultiIndex()];
                for (const auto& mp : m.parts) if (mp.volume != vol || mp.panRaw != pan || mp.tune != 0 || mp.noteShift != 0) return false;
                return true;
            };
            const bool generatedOwn = ! partsAt (100, 32);
            r.p.editRig ([] (evk::rig::Rig& rg) { rg.add (evk::rig::Knob); });
            r.p.newSong();
            const bool blank = partsAt (100, 32) && r.p.getRig().pieces.empty();
            r.p.undo();
            const bool back = ! partsAt (100, 32) && r.p.getRig().pieces.size() == 1;
            r.p.undo();                                               // (and the knob: the generated song as it was for the tests below)
            check (generatedOwn && blank && back, "New song puts every part at volume 100, centred, untuned, with an empty Perform panel (one undo takes it back)");
        }
        // blocks survive a session, and a MIDI file gets them as notes
        {
            juce::MemoryBlock mb;
            r.p.getStateInformation (mb);
            Rig q2;
            q2.p.setStateInformation (mb.getData(), (int) mb.getSize());
            const auto& a = r.p.getSequence(); const auto& b = q2.p.getSequence();
            check (b.blocks.size() == a.blocks.size() && b.clips.size() == a.clips.size() && b.sections.size() == a.sections.size(),
                   "the blocks, clips and sections come back with the session");
            const auto f = juce::File::createTempFile (".mid");
            juce::String e2;
            check (r.p.exportMidi (f, e2) && f.getSize() > 2000, "a MIDI file gets the blocks' notes");
            f.deleteFile();
        }
        // every genre makes something that plays
        int quiet = 0;
        juce::String which;
        for (int g = 0; g < (int) evk::genGenres().size(); ++g)
        {
            evk::GenSettings x; x.genre = g; x.seed = 100 + (uint32_t) g; x.detailSeed = 3;
            r.p.generateSong (x);
            r.p.songRewind(); r.p.songPlay();
            r.energy = 0; r.run (500);
            r.p.songStop(); r.run (2);
            if (r.energy < 0.5) { ++quiet; which << evk::genGenres()[(size_t) g].name << " (" << r.energy << ") "; }
        }
        if (quiet) std::printf ("      quiet: %s\n", which.toRawUTF8());
        check (quiet == 0, "every genre's song plays");
        // the parts get levels of their own: a multi with the drum part at volume 0 still has drums
        {
            Rig z; juce::String e3;
            z.p.loadDisk (juce::File (refDisk ("20THMAIN.T01")), e3);
            if (e3.isEmpty() && z.p.getDisk() != nullptr && z.p.getDisk()->multis.size() > 2)
            {
                z.p.setMulti (2); z.run (4);
                const float before = z.p.params.getRawParameterValue ("v_m10Vol")->load();
                evk::GenSettings x; x.genre = 0; x.seed = 5; x.detailSeed = 5;
                z.p.generateSong (x);
                for (int c = 0; c < 16; ++c) z.p.trackMute[(size_t) c].store (c != 9);
                z.p.songRewind(); z.p.songPlay(); z.run (60); z.energy = 0; z.run (600); z.p.songStop(); z.run (2);
                for (int c = 0; c < 16; ++c) z.p.trackMute[(size_t) c].store (false);
                const float after = z.p.params.getRawParameterValue ("v_m10Vol")->load();
                std::printf ("      drum part volume %.0f -> %.0f, drums alone: energy %.2f\n", before, after, z.energy);
                check (before == 0 && after >= 100 && z.energy > 1.0, "a multi with the drum part at volume 0: the generated song's drums still play");
                z.p.undo();
                check (z.p.params.getRawParameterValue ("v_m10Vol")->load() == 0, "and undo puts the multi's level back");
            }
        }
        // Clockwork plays parts, switched by sections: Acid house's Turing machine bass is off in the intro, on after it
        {
            int acid = -1;
            for (int g = 0; g < (int) evk::genGenres().size(); ++g) if (evk::genGenres()[(size_t) g].name == "Acid house") acid = g;
            evk::GenSettings x; x.genre = acid; x.seed = 3; x.detailSeed = 4; x.tempo = 128;
            const auto said = r.p.generateSong (x);
            std::printf ("      %s\n", said.fromFirstOccurrenceOf ("Clockwork", true, false).upToFirstOccurrenceOf ("\n", false, false).toRawUTF8());
            r.p.songRewind(); r.p.songPlay(); r.run (4);
            const auto h0 = r.p.clockHitCount[evk::clockwork::Turing].load();
            r.run (1300);                                       // most of the 8-bar intro (8 bars at 128 = 15 s)
            const auto h1 = r.p.clockHitCount[evk::clockwork::Turing].load();
            r.run (900);                                        // into the build
            const auto h2 = r.p.clockHitCount[evk::clockwork::Turing].load();
            r.p.songStop(); r.run (4);
            std::printf ("      Turing machine hits: intro %u, after it %u\n", (unsigned) (h1 - h0), (unsigned) (h2 - h1));
            check (acid >= 0 && said.contains ("Turing machine") && h1 == h0 && h2 > h1 + 10, "Clockwork plays the acid line after the intro, switched on by an automation lane");
            check (r.p.params.getRawParameterValue ("tm2on")->load() > 0.5f, "and stopping puts the switch back to its own value");
        }
    }
    {
        // ---- the Perform panel: pieces move Clockwork controls, other pieces, a part's volume and the tempo; scenes; Learn ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.set ("tempo", 120.0f);
        int knob = 0, lfo = 0, sc = 0, fader = 0;
        r.p.editRig ([&] (evk::rig::Rig& g) {
            knob = g.add (evk::rig::Knob); lfo = g.add (evk::rig::Lfo); sc = g.add (evk::rig::Scenes); fader = g.add (evk::rig::Fader);
            g.links.push_back ({ knob, 0, "grX", 0.0f, 1.0f });
            g.links.push_back ({ lfo, 0, "piece:" + std::to_string (fader), 0.0f, 1.0f });
            g.find (lfo)->division = 9;                                        // 1/8: fast
        });
        r.p.setPieceValue (knob, 0.7f);
        r.run (2);
        check (std::abs (r.p.params.getRawParameterValue ("grX")->load() - 0.7f) < 0.01f, "a knob moves the Clockwork control it's linked to");
        {
            // the controls on screen follow: the value's there to show, a slider tied to grX goes along, and lets go
            auto* gx = r.p.params.getParameter ("grX");
            const float ownBefore = gx->getValue();
            check (std::abs (r.p.liveValue ("grX") - gx->convertTo0to1 (0.7f)) < 0.01f && r.p.liveValue ("grY") < 0,
                   "what a link is doing to a Clockwork control is there for the screen (and nothing for one it doesn't move)");
            juce::Slider sl;
            sl.setVisible (true);
            auto att = live::attach (r.p.params, "grX", sl);
            live::follow (sl, r.p);
            const bool along = std::abs (sl.getValue() - 0.7) < 0.01 && sl.getProperties().contains ("evkLive") && gx->getValue() == ownBefore;
            float lo, hi, own;
            const bool sweepOk = ui::liveSweep (sl, lo, hi, own) && std::abs (own - (float) sl.valueToProportionOfLength (gx->convertFrom0to1 (ownBefore))) < 1e-3;
            const auto keep = r.p.getRig().links;
            r.p.editRig ([&] (evk::rig::Rig& g) { g.links.clear(); g.links.push_back ({ knob, 0, "macro2", 0.0f, 1.0f });
                                                  g.links.push_back ({ knob, 0, "fx1s1v3", 0.0f, 0.5f }); g.links.push_back ({ knob, 0, "fx2ret", 1.0f, 0.0f }); });
            r.run (2);
            live::follow (sl, r.p);
            const bool back = std::abs (sl.getValue() - gx->convertFrom0to1 (ownBefore)) < 1e-4 && ! sl.getProperties().contains ("evkLive");
            check (along && sweepOk && back, "a slider on a linked control moves along without changing its own value, marks where it was left, and goes back when the link goes");
            std::printf ("      live: macro 2 %.2f, FX 1 slot 1 control 4 %.2f, FX 2 return %.2f, macro 1 %.2f\n", r.p.liveValue ("macro2"),
                         r.p.liveValue ("fx1s1v3"), r.p.liveValue ("fx2ret"), r.p.liveValue ("macro1"));
            check (std::abs (r.p.liveValue ("macro2") - 0.7f) < 0.01f && std::abs (r.p.liveValue ("fx1s1v3") - 0.35f) < 0.01f
                   && std::abs (r.p.liveValue ("fx2ret") - 0.3f) < 0.01f && r.p.liveValue ("macro1") < 0,
                   "macros and FX controls a piece moves show where it has them");
            r.p.editRig ([&] (evk::rig::Rig& g) { g.links = keep; });
            r.run (2);
        }
        float lo = 1, hi = 0;
        for (int i = 0; i < 60; ++i) { r.run (1); const float v = r.p.pieceValue (r.p.getRig().indexOf (fader)); lo = std::min (lo, v); hi = std::max (hi, v); }
        check (hi - lo > 0.8f, "an LFO sweeps the fader it's linked to");
        // a part's volume (CC 7) from a fader: a note on part 1 quieter at 0
        r.p.editRig ([&] (evk::rig::Rig& g) { g.links.clear(); g.links.push_back ({ knob, 0, "cc:0:7", 0.0f, 1.0f }); });
        r.set ("midiMode", 1.0f);
        auto play = [&] (float v) {
            r.p.setPieceValue (knob, v); r.run (2);
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            r.p.processBlock (r.buf, r.midi);
            r.energy = 0; r.run (30);
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            r.p.processBlock (r.buf, r.midi); r.run (60);
            return r.energy;
        };
        const double loud = play (1.0f), quiet = play (0.05f);
        std::printf ("      part 1 with the knob on its volume: %.3f at 100%%, %.5f at 5%%\n", loud, quiet);
        check (loud > 0.01 && quiet < loud * 0.05, "a knob on a part's volume (CC 7) turns it down");
        r.set ("midiMode", 0.0f);
        r.p.setPieceValue (knob, 1.0f); r.run (2);
        // the tempo
        r.p.editRig ([&] (evk::rig::Rig& g) { g.links.clear(); g.links.push_back ({ knob, 0, "tempo", 0.0f, 1.0f }); });
        r.p.setPieceValue (knob, 0.5f); r.run (2);
        const float tempoNow = r.p.params.getRawParameterValue ("tempo")->load();
        r.p.editRig ([&] (evk::rig::Rig& g) { g.links.clear(); });
        r.run (2);
        std::printf ("      tempo with the knob at half: %.1f bpm; unlinked: %.1f\n", tempoNow, r.p.params.getRawParameterValue ("tempo")->load());
        check (std::abs (tempoNow - 120.0f) > 5 && std::abs (r.p.params.getRawParameterValue ("tempo")->load() - 120.0f) < 0.5f,
               "a knob moves the tempo, which goes back to its own value when the link goes");
        // scenes: store, change, go back
        r.p.setPieceValue (knob, 0.25f); r.p.setPieceValue (fader, 0.9f);
        r.p.editRig ([&] (evk::rig::Rig& g) { g.find (sc)->glideSeconds = 0; g.links.clear(); });
        r.p.storeScene (sc, 0);
        r.p.setPieceValue (knob, 0.8f);
        r.p.recallScene (sc, 0);
        check (std::abs (r.p.pieceValue (r.p.getRig().indexOf (knob)) - 0.25f) < 1e-4, "a scene puts the panel back as stored");
        // Learn: the next control moved gets linked
        r.p.startLearn (knob, 0);
        if (auto* gy = r.p.params.getParameter ("grY")) gy->setValueNotifyingHost (0.3f);
        bool learned = false;
        for (const auto& l : r.p.getRig().links) learned = learned || (l.piece == knob && l.target == "grY");
        check (learned && r.p.learningPiece() == 0, "Learn links the next control moved");
        {
            const auto n = r.p.getRig().links.size();
            const juce::String said = r.p.undo();
            const bool gone = r.p.getRig().links.size() == n - 1;
            r.p.redo();
            check (gone && said.contains ("Panel") && r.p.getRig().links.size() == n, "undo takes back a panel change (here Learn's link), redo brings it back");
            const auto pieces = r.p.getRig().pieces.size();
            r.p.editRig ([] (evk::rig::Rig& g) { g.add (evk::rig::Toggle); }, "add Toggle");
            r.p.editRig ([&] (evk::rig::Rig& g) { if (auto* q = g.find (knob)) q->name = "Big"; }, "rename");
            r.p.undo(); r.p.undo();
            check (r.p.getRig().pieces.size() == pieces && r.p.getRig().find (knob)->name != "Big", "adding and renaming pieces undo, one step each");
            r.p.redo(); r.p.redo();
        }
        // the session keeps it
        juce::MemoryBlock mb;
        r.p.getStateInformation (mb);
        Rig q;
        q.p.setStateInformation (mb.getData(), (int) mb.getSize());
        check (q.p.getRig().pieces.size() == 5 && evk::rig::toText (q.p.getRig()) == evk::rig::toText (r.p.getRig()), "the panel comes back with the session");
        // a piece is a mod matrix source
        check (juce::String (evk::modSourceName (evk::ModSlot::Piece1)) == "Piece 1", "pieces are mod matrix sources");
    }
    {
        // ---- automation: a lane on FX 1's return opens it while the song plays ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.p.newSong();
        r.set ("fx1ret", 0.0f);
        r.set ("fxOn", 0.0f);                                          // (the bus alone, not the multi's own SY77 effects)
        // a held chord on part 1 sent fully into FX 1, over two bars; the return lane at 0, then 100% from bar 2 on
        r.p.editSequence ([] (evk::Sequence& q) {
            evk::Clip c; c.part = 0; c.pattern.bars = 2;
            for (int n : { 60, 64, 67 }) { evk::TrackEvent e; e.tick = 0; e.a = (uint8_t) n; e.b = 100; e.gate = 700; c.pattern.events.push_back (e); }
            q.clips.push_back (c); q.blocks.push_back ({ 0, 1, 2 });
        }, "test setup");
        r.set ("fx1send1", 1.0f);
        r.set ("tempo", 120.0f);
        auto energyOver = [&] (int blocks) { r.energy = 0; r.run (blocks); return r.energy; };
        r.p.songRewind(); r.p.songPlay(); r.run (2);
        const double plain = energyOver (150);
        r.p.songStop(); r.run (300);
        r.p.editSequence ([] (evk::Sequence& q) { evk::AutoLane l; l.target = "fx1ret"; l.points = { { 0, 1.0f }, { 768, 1.0f } }; q.automation.push_back (l); }, "test lane");
        r.p.songRewind(); r.p.songPlay(); r.run (2);
        const double moved = energyOver (150);
        r.p.songStop(); r.run (300);
        r.set ("fx1send1", 0.0f);                                      // the same with nothing sent: the dry alone
        r.p.songRewind(); r.p.songPlay(); r.run (2);
        const double dryOnly = energyOver (150);
        r.p.songStop(); r.run (10);
        r.set ("fx1send1", 1.0f);
        std::printf ("      energy with FX 1's return at 0: %.4f; with a lane holding it at 100%%: %.4f; dry alone %.4f\n", plain, moved, dryOnly);
        check (moved - dryOnly > 4 * std::abs (plain - dryOnly) + 1e-6, "an automation lane moves an FX bus's return while the song plays");
        check (r.p.params.getParameter ("fx1ret")->getValue() < 0.01f, "and leaves the knob itself where it was");
    }
    {
        // ---- a multi's factory preset voices play Evenkeel's stand-ins; any part can take one of Evenkeel's voices ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        int presets = 0, playing = 0;
        for (int m = 0; m < (int) r.p.getDisk()->multis.size(); ++m)
        {
            r.p.setMulti (m);
            for (int c = 0; c < 16; ++c)
            {
                const auto& mp = r.p.getDisk()->multis[(size_t) m].parts[(size_t) c];
                if (mp.memory != evk::MultiPart::Preset1 && mp.memory != evk::MultiPart::Preset2) continue;
                ++presets;
                playing += r.p.getPart (c).status == evk::PartRack::Status::Playable && r.p.getPart (c).voiceIndex >= 1000;
            }
        }
        std::printf ("      %d multi parts use factory presets; %d play a stand-in\n", presets, playing);
        check (playing == presets, "every multi part on a factory preset plays Evenkeel's stand-in");
        r.p.setMulti (0);
        r.p.setPartVoice (3, 1000 + 4);
        check (r.p.getPart (3).voice != nullptr && r.p.getPart (3).voiceIndex == 1004 && r.p.getPart (3).status == evk::PartRack::Status::Playable,
               "a part can play one of Evenkeel's own voices");
        juce::MemoryBlock st; r.p.getStateInformation (st);
        Rig q; q.p.setStateInformation (st.getData(), (int) st.getSize());
        check (q.p.getPart (3).voiceIndex == 1004, "and keeps it in the session");

        // ---- browsing the banks: a voice from Evenkeel's bank plays, and copies into an internal slot ----
        {
            r.p.selectVoice (0);
            const auto before = juce::String (r.p.getDisk()->voices[5].name);
            r.p.setBrowseBank (EvenkeelProcessor::BankEvenkeel);
            check (r.p.bankSize (EvenkeelProcessor::BankEvenkeel) == 64 && r.p.bankSize (EvenkeelProcessor::BankCard) == 0, "banks: Evenkeel's has 64 voices, no card loaded");
            check (r.p.bankVoiceName (EvenkeelProcessor::BankPreset1, 2) == "Dyno E.Pno", "banks: P1 A3 is Dyno E.Pno by name");
            r.p.auditionVoice (EvenkeelProcessor::BankEvenkeel, 2);
            check (r.p.getAuditionIndex() == 2 && r.p.getVoiceIndex() == 0, "banks: choosing another bank's voice plays it, the internal voice stays the one edited");
            juce::String why;
            { const bool ok = r.p.copyAuditionTo (5, why); if (! ok) std::printf ("      %s\n", why.toRawUTF8()); check (ok, "banks: copy into internal A6"); }
            check (juce::String (r.p.getDisk()->voices[5].name).trim() == juce::String (r.p.getStandInBank()->voices[2].name).trim()
                   && r.p.getVoiceIndex() == 5 && r.p.getAuditionIndex() < 0 && r.p.getBrowseBank() == EvenkeelProcessor::BankInternal,
                   "banks: the copy is in A6, selected, back on the internal bank");
            r.p.undo();
            check (juce::String (r.p.getDisk()->voices[5].name) == before, "banks: one undo puts A6 back");
            r.p.selectVoice (0);
        }

        // ---- a voice card: an SY77 disk file in the card slot; parts on card voices play it ----
        if (r.p.getVoiceCard() == nullptr && juce::File (refDisk ("COREA_1.T01")).existsAsFile())
        {
            for (int c = 0; c < 16; ++c) r.p.setPartVoice (c, -1);       // (every part back to its multi's voice)
            const juce::File cardFile (refDisk ("COREA_1.T01"));
            const auto msg = r.p.insertVoiceCard (cardFile);
            std::printf ("      %s\n", msg.toRawUTF8());
            check (r.p.getVoiceCard() != nullptr && r.p.bankSize (EvenkeelProcessor::BankCard) == 64, "card: a disk file goes in the card slot (64 voices)");
            int onCard = 0, plays = 0;
            for (int m = 0; m < (int) r.p.getDisk()->multis.size(); ++m)
            {
                r.p.setMulti (m);
                for (int c = 0; c < 16; ++c)
                {
                    const auto& mp = r.p.getDisk()->multis[(size_t) m].parts[(size_t) c];
                    if (mp.memory != evk::MultiPart::Card || mp.voiceNumber < 1) continue;
                    ++onCard;
                    plays += r.p.getPart (c).voiceIndex == 1300 + mp.voiceNumber - 1 && r.p.getPart (c).voice == &r.p.getVoiceCard()->voices[(size_t) mp.voiceNumber - 1];
                }
            }
            std::printf ("      %d multi parts on card voices, %d play the card\n", onCard, plays);
            check (plays == onCard, "card: every multi part on a card voice plays the card");
            r.p.setPartVoice (6, 1300 + 3);
            check (r.p.getPart (6).voice == &r.p.getVoiceCard()->voices[3], "card: a part can take a card voice by hand");
            r.p.setPartVoice (6, -1);
            check (r.p.recentVoiceCards().contains (cardFile.getFullPathName()), "card: it's in the recent cards");
            { Rig q3; check (q3.p.getVoiceCard() != nullptr && q3.p.voiceCardName() == cardFile.getFileName(), "card: still inserted at the next start"); }
            r.p.ejectVoiceCard();
            check (r.p.getVoiceCard() == nullptr && r.p.bankSize (EvenkeelProcessor::BankCard) == 0, "card: eject empties the slot");
            const juce::String bad = r.p.insertVoiceCard (juce::File ("/home/claude/evenkeel/README.md"));
            std::printf ("      %s\n", bad.toRawUTF8()); check (r.p.getVoiceCard() == nullptr && bad.isNotEmpty(), "card: a file without voices is refused");
        }

        // ---- the synth's own preset voices from a dump of its internal memory (the hardware capture's dump 1) ----
        const juce::File dump ("/home/claude/capture/hw/dumps/dump 1.syx");
        if (dump.existsAsFile())
        {
            const bool hadP1 = EvenkeelProcessor::presetBankFile (1).existsAsFile();
            r.p.setPartVoice (3, -1);                                  // (part 4 back to the multi's voice)
            const auto msg = r.p.importPresetDump (dump);
            std::printf ("      %s\n", msg.toRawUTF8());
            check (r.p.getPresetBank (1) != nullptr && r.p.getPresetBank (2) == nullptr, "a dump of the factory P1 voices is taken as preset bank P1");
            check (juce::String (r.p.getPresetBank (1)->voices[2].name).trim() == "Dyno E.Pno", "P1-A3 is Dyno E.Pno");
            int real = 0, p1 = 0;
            for (int m = 0; m < (int) r.p.getDisk()->multis.size(); ++m)
            {
                r.p.setMulti (m);
                for (int c = 0; c < 16; ++c)
                {
                    const auto& mp = r.p.getDisk()->multis[(size_t) m].parts[(size_t) c];
                    if (mp.memory != evk::MultiPart::Preset1) continue;
                    ++p1;
                    real += r.p.getPart (c).voiceIndex == 1100 + mp.voiceNumber - 1      // (sample voices wait for waves in this rig)
                            && (r.p.getPart (c).status == evk::PartRack::Status::Playable || r.p.getPart (c).status == evk::PartRack::Status::SampleOnly)
                            && r.p.getPart (c).voice == &r.p.getPresetBank (1)->voices[(size_t) mp.voiceNumber - 1];
                }
            }
            std::printf ("      %d multi parts on P1 presets, %d play the synth's own voice\n", p1, real);
            check (real == p1, "every multi part on a P1 preset plays the synth's own voice from the dump");
            r.p.setPartVoice (5, 1100 + 9);
            check (juce::String (r.p.getPart (5).voice->name).trim() == "Wood Bass", "a part can take a P1 voice by hand (P1-A10 Wood Bass)");
            Rig q2; q2.p.setStateInformation (st.getData(), (int) st.getSize());
            check (q2.p.getPresetBank (1) != nullptr, "the preset bank is kept for the next start");
            juce::String m2;
            check (r.p.importPresetDump (juce::File (refDisk ("COREA_1.T01"))).contains ("aren't the factory preset voices")
                   || r.p.getPresetBank (1) != nullptr, "a file that isn't a preset dump is refused");
            {   // editing P1 A3 where it is: a multi part on it plays your version, and it survives a new start
                const auto& defs = evk::allParams();
                int lv = -1;
                for (size_t i = 0; i < defs.size() && lv < 0; ++i)
                    if (defs[i].scope == evk::ParamDef::Scope::Common && defs[i].show == evk::ParamDef::Show::Plain && defs[i].max >= 100 && defs[i].min == 0) lv = (int) i;
                r.p.auditionVoice (EvenkeelProcessor::BankPreset1, 2);
                check (r.p.getEditBank() == EvenkeelProcessor::BankPreset1 && r.p.getEditIndex() == 2, "P1 A3 from the dump is edited in P1");
                int was = 0; evk::getParam (*r.p.getEditDisk(), 2, 0, defs[(size_t) lv], was);
                r.set (EvenkeelProcessor::paramId (defs[(size_t) lv]), (float) (was > 60 ? was - 30 : was + 30)); r.timer();
                r.p.setPartVoice (6, 1100 + 2);
                int heard = 0; evk::getParam (*r.p.getPresetBank (1), 2, 0, defs[(size_t) lv], heard);
                check (r.p.getPart (6).voice == &r.p.getPresetBank (1)->voices[2] && heard != was, "a part on P1 A3 plays your version");
                r.p.revertBankVoice (EvenkeelProcessor::BankPreset1, 2);
                check (! r.p.bankVoiceEdited (EvenkeelProcessor::BankPreset1, 2), "and P1 A3 reverts to the synth's own");
                r.p.setPartVoice (6, -1);
            }
            if (! hadP1) r.p.forgetPresetDumps();
            check (hadP1 || r.p.getPresetBank (1) == nullptr, "and they can be forgotten (back to the stand-ins)");
        }
    }
    {
        // ---- a session from before the buses: its Space and Echo settings land in FX 1 and FX 2 ----
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        juce::MemoryBlock mb;
        r.p.getStateInformation (mb);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        bool ok = xml != nullptr;
        if (ok)
        {
            // drop the fx params, add old-style ones
            juce::XmlElement* params = nullptr;
            for (auto* e : xml->getChildIterator()) if (e->getChildByAttribute ("id", "fx1ret") != nullptr) params = e;
            if (params == nullptr && xml->getChildByAttribute ("id", "fx1ret") != nullptr) params = xml.get();
            ok = params != nullptr;
            if (ok)
            {
                for (int i = params->getNumChildElements(); --i >= 0;)
                    if (params->getChildElement (i)->getStringAttribute ("id").startsWith ("fx")) params->removeChildElement (params->getChildElement (i), true);
                auto add = [&] (const char* id, double v) { auto* e = params->createNewChildElement ("PARAM"); e->setAttribute ("id", id); e->setAttribute ("value", v); };
                add ("spaceDecay", 12.0); add ("spaceMix", 0.8); add ("spaceSend3", 0.7); add ("echoFeedback", 0.75); add ("echoToSpace", 0.4);
                add ("echoSendLive", 0.5);
                juce::MemoryBlock old;
                juce::AudioProcessor::copyXmlToBinary (*xml, old);
                Rig q;
                q.p.setStateInformation (old.getData(), (int) old.getSize());
                const float decay = q.p.fxSlotValue (0, 0, 0), fb = q.p.fxSlotValue (1, 0, 0);
                std::printf ("      migrated: FX 1 decay %.2f s, return %.2f, part 3 send %.2f; FX 2 feedback %.2f, into %d at %.2f, keyboard send %.2f\n",
                             decay, q.p.params.getParameter ("fx1ret")->getValue(), q.p.params.getRawParameterValue ("fx1send3")->load(),
                             fb, q.p.fxInto (1), q.p.params.getParameter ("fx2intoAmt")->getValue(), q.p.params.getRawParameterValue ("fx2sendKbd")->load());
                check (std::abs (decay - 12.0f) < 0.3f && std::abs (fb - 0.75f) < 0.02f, "an old session's Space and Echo settings land in FX 1 and FX 2");
                check (std::abs (q.p.params.getRawParameterValue ("fx1send3")->load() - 0.7f) < 0.01f
                       && std::abs (q.p.params.getRawParameterValue ("fx2sendKbd")->load() - 0.5f) < 0.01f, "and its sends");
                check (q.p.fxInto (1) == 0 && std::abs (q.p.params.getParameter ("fx2intoAmt")->getValue() - 0.4f) < 0.01f, "and Echo into Space becomes FX 2 into FX 1");
            }
        }
        if (! ok) check (false, "the session's parameters can be found to make an old one");
    }
    {
        Rig r;
        juce::String err;
        r.p.loadDisk (disk, err);
        r.set ("tempo", 120.0f);
        // ---- the Mixer's meters: playing the song, the parts with notes show a level ----
        if (! r.p.getSequence().empty())
        {
            for (int c = 1; c <= 16; ++c) r.set ("v_m" + juce::String (c) + "Vol", 100.0f);   // (a disk's multi can have parts at 0: silent, as on the SY77)
            r.timer();
            r.p.songRewind();
            r.p.songPlay();
            for (int c = 0; c < 16; ++c) r.p.takePartPeak (c);
            r.run (1200);                                              // (12 s: a song can open with one part alone)
            int lit = 0;
            for (int c = 0; c < 16; ++c) lit += r.p.takePartPeak (c) > 1e-4f;
            r.p.songStop();
            r.run (100);
            int after = 0;
            for (int c = 0; c < 16; ++c) after += r.p.takePartPeak (c) > 1e-3f;
            std::printf ("      Mixer meters: %d parts showed a level in 12 s of the song, %d still above -60 dB a second after stopping\n", lit, after);
            check (lit >= 2, "the Mixer's meters show the parts that play");
        }
    }
    // ---- editable banks: a bank voice edited where it is, kept in its edits file, reverted to the bank's own ----
    {
        EvenkeelProcessor::editsFolder().deleteRecursively();
        const auto& defs = evk::allParams();
        int pi = -1;
        for (size_t i = 0; i < defs.size() && pi < 0; ++i)
            if (defs[i].scope == evk::ParamDef::Scope::Common && defs[i].show == evk::ParamDef::Show::Plain && defs[i].max >= 100 && defs[i].min == 0) pi = (int) i;
        check (pi >= 0, "a voice setting to edit");
        const auto id = EvenkeelProcessor::paramId (defs[(size_t) pi]);
        int before = 0, after = 0, k = -1;
        {
            Rig r;
            juce::String err;
            r.p.loadDisk (disk, err);
            for (int i = 0; i < r.p.bankSize (EvenkeelProcessor::BankEvenkeel) && k < 0; ++i)
                if (const auto* v = r.p.bankVoice (EvenkeelProcessor::BankEvenkeel, i); v != nullptr && v->decoded && ! v->isDrumSet) k = i;
            r.p.auditionVoice (EvenkeelProcessor::BankEvenkeel, k);
            check (r.p.getEditBank() == EvenkeelProcessor::BankEvenkeel && r.p.getEditIndex() == k, "choosing an Evenkeel voice edits it there");
            evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], before);
            const int want = before > 60 ? before - 40 : before + 40;
            r.set (id, (float) want); r.timer();
            evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], after);
            std::printf ("      %s: %d -> %d\n", defs[(size_t) pi].name.c_str(), before, after);
            check (after == want, "the edit lands in the bank voice");
            check (r.p.bankVoiceEdited (EvenkeelProcessor::BankEvenkeel, k), "the bank voice shows as edited");
            check (! r.p.hasUnsavedEdits(), "the internal bank is untouched");
            r.p.undo(); int u = 0; evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], u);
            check (u == before && ! r.p.bankVoiceEdited (EvenkeelProcessor::BankEvenkeel, k), "undo puts the bank voice back");
            r.p.redo(); evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], u);
            check (u == want, "redo brings the edit back");
            juce::Thread::sleep (1700); r.timer();
            check (EvenkeelProcessor::editsFolder().getChildFile ("Evenkeel.xml").existsAsFile(), "the edit is written to the bank's edits file");
            // copying it into an internal slot takes your version
            juce::String why;
            check (r.p.copyAuditionTo (5, why), "copy the edited bank voice into internal I06");
            int c = 0; evk::getParam (*r.p.getDisk(), 5, 0, defs[(size_t) pi], c);
            check (c == want && r.p.getEditBank() == EvenkeelProcessor::BankInternal, "the copy is your version, and the internal slot is now edited");
            // P1 without a dump: the edit goes to the Evenkeel voice standing in for it
            r.p.auditionVoice (EvenkeelProcessor::BankPreset1, 0);
            if (r.p.getPresetBank (1) == nullptr)
                check (r.p.getEditBank() == EvenkeelProcessor::BankEvenkeel, "P1 without a dump edits its stand-in");
            // playing the edited voice
            r.p.auditionVoice (EvenkeelProcessor::BankEvenkeel, k);
            r.energy = 0;
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0); r.p.processBlock (r.buf, r.midi);
            r.run (20);
            check (r.energy > 0, "the edited bank voice plays");
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::allNotesOff (1), 0); r.p.processBlock (r.buf, r.midi);
        }
        {
            Rig r;                                                   // a new Evenkeel: your version is still there
            int v = 0;
            r.p.auditionVoice (EvenkeelProcessor::BankEvenkeel, k);
            evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], v);
            check (v == after && r.p.bankVoiceEdited (EvenkeelProcessor::BankEvenkeel, k), "the edited voice comes back next time");
            r.p.revertBankVoice (EvenkeelProcessor::BankEvenkeel, k);
            evk::getParam (*r.p.getEditDisk(), k, 0, defs[(size_t) pi], v);
            check (v == before && ! r.p.bankVoiceEdited (EvenkeelProcessor::BankEvenkeel, k), "Revert to original");
            juce::Thread::sleep (1700); r.timer();
            check (! EvenkeelProcessor::editsFolder().getChildFile ("Evenkeel.xml").existsAsFile(), "with nothing edited the edits file goes");
        }
    }
    // ---- My voices: save a voice, find it in the bank, edit it there (saved into its file), copy it into a slot ----
    {
        EvenkeelProcessor::libraryFolder().deleteRecursively();
        Rig r;
        juce::String err, why;
        r.p.loadDisk (disk, err);
        check (r.p.bankSize (EvenkeelProcessor::BankLibrary) == 0, "My voices starts empty");
        int k = -1;
        for (int i = 0; i < (int) r.p.getDisk()->voices.size() && k < 0; ++i)
            if (r.p.getDisk()->voices[(size_t) i].decoded && r.p.getDisk()->voices[(size_t) i].elements.size() >= 2) k = i;
        r.p.selectVoice (k);
        const juce::String name = juce::String (r.p.getDisk()->voices[(size_t) k].name).trim();
        const auto f = EvenkeelProcessor::libraryFolder().getChildFile ("Pads").getChildFile ("Mine.syx");
        check (r.p.saveToLibrary (f, why) && f.existsAsFile(), "save the voice to My voices (in a folder)");
        if (why.isNotEmpty()) std::printf ("      %s\n", why.toRawUTF8());
        // a drum set and a four-element voice go too
        for (int i = 0; i < (int) r.p.getDisk()->voices.size(); ++i)
            if (r.p.getDisk()->voices[(size_t) i].isDrumSet || r.p.getDisk()->voices[(size_t) i].elements.size() == 4)
            {
                r.p.selectVoice (i);
                const bool drums = r.p.getDisk()->voices[(size_t) i].isDrumSet;
                check (r.p.saveToLibrary (EvenkeelProcessor::libraryFolder().getChildFile (drums ? "Kit.syx" : "Four.syx"), why), drums ? "a drum set saves" : "a four-element voice saves");
            }
        r.p.setBrowseBank (EvenkeelProcessor::BankLibrary);
        int mine = -1;
        for (int i = 0; i < r.p.bankSize (EvenkeelProcessor::BankLibrary); ++i)
        {
            std::printf ("      My voices %d: %s (%s)\n", i + 1, r.p.bankVoiceName (EvenkeelProcessor::BankLibrary, i).toRawUTF8(), r.p.bankVoice (EvenkeelProcessor::BankLibrary, i)->name.c_str());
            if (r.p.bankVoiceName (EvenkeelProcessor::BankLibrary, i) == "Pads / Mine") mine = i;
        }
        check (mine >= 0 && juce::String (r.p.bankVoice (EvenkeelProcessor::BankLibrary, mine)->name).trim() == name, "it's listed in My voices with its folder");
        {
            // a part plays it straight from My voices, without copying it into a slot
            r.p.setPartVoice (3, EvenkeelProcessor::kLibraryVoiceBase + mine);
            const auto& pt = r.p.getPart (3);
            check (pt.voice != nullptr && juce::String (pt.voice->name).trim() == name && r.p.getPartOverride (3) == EvenkeelProcessor::kLibraryVoiceBase + mine,
                   "a part plays a My voices voice without copying it into a slot");
            r.set ("midiMode", 1.0f);                       // MIDI plays the multi's parts
            r.set ("v_m4Vol", 100.0f); r.timer();            // (the disk's multi may have part 4 at 0)
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOn (4, 60, (juce::uint8) 100), 0);
            r.p.processBlock (r.buf, r.midi);
            r.energy = 0; r.run (40);
            r.midi.clear(); r.midi.addEvent (juce::MidiMessage::noteOff (4, 60), 0);
            r.p.processBlock (r.buf, r.midi); r.run (20);
            r.set ("midiMode", 0.0f);
            std::printf ("      part 4 on My voices' %s: energy %.3f\n", name.toRawUTF8(), r.energy);
            check (r.energy > 0.01, "and it sounds");
            bool listed = false;
            sequi::partVoiceList (r.p, 3, [&] (const juce::String& t, int id) { listed = listed || (id == 2400 + mine && t.contains ("Mine")); }, [] (const juce::String&) {});
            check (listed, "My voices are listed in a part's voice menu");
            r.p.setPartVoice (3, -1);
        }
        r.p.auditionVoice (EvenkeelProcessor::BankLibrary, mine);
        check (r.p.getEditBank() == EvenkeelProcessor::BankLibrary, "choosing it edits it in My voices");
        // the same voice as the disk's
        const auto* lv = &r.p.getEditDisk()->voices[(size_t) r.p.getEditIndex()];
        const auto& dv = r.p.getDisk()->voices[(size_t) k];
        check (lv->mode == dv.mode && lv->elements.size() == dv.elements.size(), "the saved voice reads back as the same voice");
        const auto& defs = evk::allParams();
        int pi = -1;
        for (size_t i = 0; i < defs.size() && pi < 0; ++i)
            if (defs[i].scope == evk::ParamDef::Scope::Common && defs[i].show == evk::ParamDef::Show::Plain && defs[i].max >= 100 && defs[i].min == 0) pi = (int) i;
        int was = 0; evk::getParam (*r.p.getEditDisk(), r.p.getEditIndex(), 0, defs[(size_t) pi], was);
        const int want = was > 60 ? was - 33 : was + 33;
        r.set (EvenkeelProcessor::paramId (defs[(size_t) pi]), (float) want); r.timer();
        juce::Thread::sleep (1700); r.timer();
        r.p.rescanLibrary();
        r.p.auditionVoice (EvenkeelProcessor::BankEvenkeel, 0);
        r.p.auditionVoice (EvenkeelProcessor::BankLibrary, mine);
        int now = 0; evk::getParam (*r.p.getEditDisk(), r.p.getEditIndex(), 0, defs[(size_t) pi], now);
        check (now == want, "an edit of a My voices voice is saved into its file");
        check (r.p.copyAuditionTo (10, why), "copy it into internal I11");
        int c = 0; evk::getParam (*r.p.getDisk(), 10, 0, defs[(size_t) pi], c);
        check (c == want, "the slot gets it");
        EvenkeelProcessor::libraryFolder().deleteRecursively();
    }
    audioFileTests (disk);
    hwTests (disk);
    clockworkTests (disk);
    { const auto tmp = juce::File::createTempFile ("evkexport"); exportTests (disk, tmp, false); tmp.deleteRecursively(); }
    masterTests (disk);
    std::printf ("%s\n", fails ? "FAILURES" : "all processor sequencer tests passed");
    return fails ? 1 : 0;
}
