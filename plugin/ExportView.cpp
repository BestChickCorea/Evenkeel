// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ExportView.h"
#include "SongView.h"
#include "Theme.h"
#include "../core/DawExport.h"
#include "../core/SysEx.h"
#include "../core/WmWaves.h"
#include <map>
#include <set>

using namespace juce;

namespace dawexport
{
const char* dawName (int d)
{
    static const char* n[] = { "FL Studio", "Ableton Live", "Logic Pro", "Bitwig Studio", "Studio One", "Cubase", "Reaper", "Another DAW" };
    return d >= 0 && d < NumDaws ? n[d] : "?";
}

void Settings::forDaw (int d)
{
    daw = d;
    stems = true; dryAndReturns = false; mix = true; midiSong = true; midiParts = true;
    dawproject = d == Bitwig || d == StudioOne || d == Cubase;
}

namespace
{
void onMessageThread (const std::function<void()>& fn)
{
    struct Ctx { const std::function<void()>* fn; };
    Ctx c { &fn };
    MessageManager::getInstance()->callFunctionOnMessageThread ([] (void* x) -> void* { (*static_cast<Ctx*> (x)->fn)(); return nullptr; }, &c);
}

String safeName (const String& s) { return File::createLegalFileName (s.trim().replace ("#", String (CharPointer_UTF8 ("\xe2\x99\xaf")))).replaceCharacter ('/', '-'); }   // (# as a sharp sign: files can't have #)
String two (int n) { return String (n).paddedLeft ('0', 2); }
String noteName (int k) { static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; return String (n[k % 12]) + String (k / 12 - 2); }
const char* colours[16] = { "#e06c75", "#d19a66", "#e5c07b", "#98c379", "#56b6c2", "#61afef", "#c678dd", "#be5046",
                            "#e8a87c", "#a3be8c", "#88c0d0", "#81a1c1", "#b48ead", "#d08770", "#8fbcbb", "#ebcb8b" };

// a part voice's name, and where its SysEx comes from
struct PartVoice { int code = -1; const evk::Voice* voice = nullptr; String name; };
PartVoice partVoice (const EvenkeelProcessor& p, int c)
{
    PartVoice v;
    v.code = p.getPartOverride (c) >= 0 ? p.getPartOverride (c) : p.getPart (c).voiceIndex;
    v.voice = p.getPart (c).voice;
    v.name = v.voice != nullptr ? String (v.voice->name).trim() : String();
    if (v.name.isEmpty()) v.name = "Part " + String (c + 1);
    return v;
}

bool voiceSysEx (const EvenkeelProcessor& p, int code, std::vector<uint8_t>& out, String& why)
{
    const evk::DiskImage* img = nullptr;
    int k = -1;
    if (code >= 0 && code < 64) { img = p.getDisk(); k = code; }
    else if (code >= 1000 && code < 1100) { img = p.getStandInBank(); k = code - 1000; }
    else if (code >= 1100 && code < 1300) { img = p.getPresetBank (code >= 1200 ? 2 : 1); k = code % 100; }
    else if (code >= 1300 && code < 1400) { img = p.getVoiceCard(); k = code - 1300; }
    else if (code >= EvenkeelProcessor::kLibraryVoiceBase)
    {
        const auto f = p.libraryFile (code - EvenkeelProcessor::kLibraryVoiceBase);
        MemoryBlock mb;
        if (f.existsAsFile() && f.loadFileAsData (mb)) { out.assign ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize()); return true; }
        why = "its My voices file wasn't found"; return false;
    }
    if (img == nullptr || k < 0 || k >= (int) img->voices.size()) { why = "it isn't in a bank Evenkeel can dump"; return false; }
    std::string reason;
    if (! evk::voiceToSysEx (*img, k, false, out, reason)) { why = String (reason); return false; }
    return true;
}

// a WAV of an AudioBuffer
bool writeWav (const File& f, const AudioBuffer<float>& b, double sr)
{
    String why;
    auto w = EvenkeelProcessor::makeAudioWriter (f, sr, why);
    return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}
}

String run (EvenkeelProcessor& p, const Settings& s, const File& into, double sr,
            const std::function<void (float, const String&)>& progress, std::atomic<bool>& cancel, File& made, String& report)
{
    if (p.getDisk() == nullptr) return "Open a disk or start a song first.";
    const auto& sq = p.getSequence();
    const String songName = sq.name.empty() ? String ("Song") : String (sq.name).trim();
    File folder = into.getChildFile (safeName (songName) + " - Evenkeel export");
    for (int n = 2; folder.exists() && n < 1000; ++n) folder = into.getChildFile (safeName (songName) + " - Evenkeel export " + String (n));
    if (! folder.createDirectory()) return "Couldn't make the folder " + folder.getFullPathName() + ".";
    made = folder;
    const File audioDir = folder.getChildFile ("Audio"), midiDir = folder.getChildFile ("MIDI"), voiceDir = folder.getChildFile ("Voices");

    // ---- how many passes, for the progress bar
    std::atomic<float> passProgress { 0 };
    int passesDone = 0, passesTotal = 1;
    auto newCopy = [&] (String& why) {
        std::unique_ptr<EvenkeelProcessor> c;
        onMessageThread ([&] { c = p.makeBounceCopy (why); });
        return c;
    };
    auto say = [&] (const String& what) { progress ((float) (passesDone + passProgress.load()) / (float) jmax (1, passesTotal), what); };

    // ---- the full mix: what everything plays (captured for the MIDI), and how long the song is with its tail
    std::vector<EvenkeelProcessor::CapturedEvent> cap;
    std::vector<std::pair<double, double>> tempos;
    juce::int64 totalSamples = 0;
    {
        String why;
        auto c = newCopy (why);
        if (c == nullptr) return why;
        c->capture = &cap; c->captureTempo = &tempos;
        c->writeBits = s.bits;
        const File mixFile = s.mix ? audioDir.getChildFile ("00 Full mix.wav") : File::createTempFile (".wav");
        if (s.mix) audioDir.createDirectory();
        say ("The full mix");
        std::atomic<float> pr { 0 };
        std::thread watch ([&] { while (pr.load() < 1.0f && ! cancel.load()) { passProgress.store (pr.load()); say (s.mix ? "The full mix" : "Listening through the song"); Thread::sleep (100); } });
        why = c->bounceTo (mixFile, sr, pr, cancel);
        pr.store (1.0f); watch.join();
        totalSamples = (juce::int64) std::llround (c->lastBounceSeconds * sr);
        if (! s.mix) mixFile.deleteFile();
        if (why.isNotEmpty()) return why;
    }
    if (cancel.load()) return "Cancelled.";
    ++passesDone; passProgress.store (0);

    // ---- what played: per part (channel), the song's end, the tempo
    std::array<std::vector<evk::dawx::Ev>, 16> byPart;
    std::array<std::set<int>, 16> keys;
    double endTick = 0;
    for (const auto& e : cap)
    {
        byPart[(size_t) e.channel].push_back ({ e.tick, e.kind, e.a, e.b });
        if (e.kind == 0 && e.b > 0) { keys[(size_t) e.channel].insert (e.a); endTick = std::max (endTick, e.tick); }
    }
    endTick = std::max ({ endTick, (double) sq.lengthTicks(), 1.0 });
    std::vector<int> parts;
    for (int c = 0; c < 16; ++c) if (! keys[(size_t) c].empty()) parts.push_back (c);
    if (parts.empty()) return "Nothing played: the song has no notes yet.";

    evk::dawx::Song song;
    song.name = songName.toStdString();
    song.ppq = evk::Sequence::ppq;
    song.tempo = tempos.empty() ? std::vector<std::pair<double, double>> { { 0.0, (double) sq.tempo } } : tempos;
    song.tempo.front().first = 0;
    {
        int b0 = 4, u0 = 4; sq.meterAt (1, b0, u0);
        song.meters.push_back ({ 0, b0, u0 });
        for (const auto& m : sq.meterChanges) if (m.bar > 1) song.meters.push_back ({ sq.barStart (m.bar), m.beats, m.unit });
    }
    for (const auto& sec : sq.sections) song.markers.push_back ({ sq.barStart (sec.startBar), sec.name });
    song.endTick = endTick;

    std::array<PartVoice, 16> pv;
    for (int c : parts) pv[(size_t) c] = partVoice (p, c);
    auto partLabel = [&] (int c) { return two (c + 1) + " " + safeName (pv[(size_t) c].name); };
    int drumPart = -1;
    for (int c : parts) if (pv[(size_t) c].voice != nullptr && pv[(size_t) c].voice->isDrumSet) { drumPart = c; break; }

    std::vector<int> buses;
    if (s.stems && s.dryAndReturns)
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            bool any = false;
            for (int sl = 0; sl < evk::kFxSlots; ++sl) any = any || p.fxSlotType (b, sl) != evk::FxNone;
            if (any) buses.push_back (b);
        }
    const int drumKeys = s.drumsBySound && drumPart >= 0 ? (int) keys[(size_t) drumPart].size() : 0;
    passesTotal = 1 + (s.stems ? (int) parts.size() + (int) buses.size() + drumKeys : 0) + (s.samples ? (int) parts.size() : 0);

    StringArray wrote, notes;
    struct Stem { String name, file; int part; };
    std::vector<Stem> stemFiles;
    if (s.mix) wrote.add ("Audio/00 Full mix.wav: everything, as Evenkeel plays it");

    // ---- stems
    auto renderStem = [&] (const String& label, const File& f, EvenkeelProcessor::StemPass pass) -> String
    {
        String why;
        auto c = newCopy (why);
        if (c == nullptr) return why;
        c->stem = pass;
        c->writeBits = s.bits;
        std::atomic<float> pr { 0 };
        std::thread watch ([&] { while (pr.load() < 1.0f && ! cancel.load()) { passProgress.store (pr.load()); say (label); Thread::sleep (100); } });
        why = c->bounceTo (f, sr, pr, cancel, totalSamples);
        pr.store (1.0f); watch.join();
        ++passesDone; passProgress.store (0);
        return why;
    };
    if (s.stems)
    {
        audioDir.createDirectory();
        for (int c : parts)
        {
            if (cancel.load()) return "Cancelled.";
            const bool split = c == drumPart && drumKeys > 0;
            EvenkeelProcessor::StemPass pass;
            pass.on = true; pass.parts = (uint16_t) (1u << c); pass.dry = true; pass.buses = s.dryAndReturns ? 0 : 0x3F;
            if (! split)
            {
                const File f = audioDir.getChildFile (partLabel (c) + ".wav");
                if (auto why = renderStem ("Part " + String (c + 1) + ": " + pv[(size_t) c].name, f, pass); why.isNotEmpty()) return why;
                stemFiles.push_back ({ partLabel (c), "Audio/" + f.getFileName(), c });
            }
            else
            {
                ++passesDone;                              // (the drum part counts as its sounds)
                for (int k : keys[(size_t) c])
                {
                    if (cancel.load()) return "Cancelled.";
                    auto ps = pass;
                    ps.keyPart = c; ps.keys.fill (false); ps.keys[(size_t) k] = true;
                    String what = noteName (k);
                    if (const auto* v = pv[(size_t) c].voice; v != nullptr && k >= 36 && k - 36 < (int) v->drumKeys.size())
                    {
                        const auto& dk = v->drumKeys[(size_t) (k - 36)];
                        if (dk.source == evk::WmElement::Card) { if (const auto n = evk::WaveBank::cardName (dk.wave); ! n.empty()) what << " " << String (n).fromFirstOccurrenceOf (") ", false, false); }
                        else if (const char* wn = evk::presetWaveName (dk.wave + 1); wn != nullptr) what << " " << String (wn).trim();
                    }
                    const String label = two (c + 1) + " Drums " + String (k).paddedLeft ('0', 3) + " " + safeName (what);
                    const File f = audioDir.getChildFile (label + ".wav");
                    if (auto why = renderStem ("Drums: " + what, f, ps); why.isNotEmpty()) return why;
                    stemFiles.push_back ({ label, "Audio/" + f.getFileName(), c });
                }
            }
        }
        for (int b : buses)
        {
            if (cancel.load()) return "Cancelled.";
            StringArray chain;
            for (int sl = 0; sl < evk::kFxSlots; ++sl) if (const int t = p.fxSlotType (b, sl); t != evk::FxNone) chain.add (evk::fxTypeName (t));
            const String label = "FX " + String (b + 1) + " return (" + chain.joinIntoString (", ") + ")";
            EvenkeelProcessor::StemPass pass;
            pass.on = true; pass.parts = 0xFFFF; pass.dry = false; pass.buses = (uint8_t) (1u << b);
            const File f = audioDir.getChildFile (safeName (label) + ".wav");
            if (auto why = renderStem (label, f, pass); why.isNotEmpty()) return why;
            stemFiles.push_back ({ label, "Audio/" + f.getFileName(), -1 });
        }
        wrote.add ("Audio/: a stem per part" + String (s.dryAndReturns ? ", dry (without the FX buses), and a stem per FX bus return: together they add up to the full mix exactly"
                                                                       : ", with its effects (each part through the FX buses on its own: where an effect reacts to everything "
                                                                         "going in, its echo ducking or the feedback's grit, it can sound a little different than in the mix; "
                                                                         "dry plus returns adds up to the mix exactly)")
                   + (drumKeys > 0 ? ", the drums a stem per sound" : String()) + ". All start at the song's start and are the same length: "
                     "drop them in at bar 1 and they line up.");
    }

    // ---- MIDI
    std::vector<evk::dawx::Track> tracks;
    for (int c : parts) tracks.push_back ({ ("Part " + String (c + 1) + " " + pv[(size_t) c].name).toStdString(), c, byPart[(size_t) c] });
    // the automation lanes as controllers on channel 16 (what each moves is in the read-me)
    StringArray ccLines;
    evk::dawx::Track autoTrack { "Automation", 15, {} };
    {
        static const int ccs[] = { 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119 };
        int n = 0;
        for (const auto& lane : sq.automation)
        {
            if (lane.points.empty() || n >= (int) std::size (ccs)) continue;
            int part = -1, cc = -1;
            if (lane.isController (&part, &cc)) continue;        // a part's own controller: already in that part's events
            const int num = ccs[n++];
            ccLines.add ("CC " + String (num) + " (channel 16): " + AutomationView::laneName (p, lane.target));
            int last = -1;
            for (double t = 0; t <= endTick; t += 12)
            {
                const int v = jlimit (0, 127, roundToInt (lane.valueAt (t) * 127.0f));
                if (v != last) { autoTrack.events.push_back ({ t, 2, (uint8_t) num, (uint8_t) v }); last = v; }
            }
        }
    }
    if (s.midiSong || s.midiParts) midiDir.createDirectory();
    if (s.midiSong)
    {
        auto all = tracks;
        if (! autoTrack.events.empty()) all.push_back (autoTrack);
        const auto bytes = evk::dawx::midiFile (song, all);
        const File f = midiDir.getChildFile (safeName (songName) + ".mid");
        if (! f.replaceWithData (bytes.data(), bytes.size())) return "Couldn't write " + f.getFullPathName();
        wrote.add ("MIDI/" + f.getFileName() + ": the whole song, a track per part (named for its voice, on its own channel), the sections as markers"
                   + String (autoTrack.events.empty() ? "" : ", and the automation lanes as controllers on an Automation track"));
    }
    if (s.midiParts)
    {
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            const auto bytes = evk::dawx::midiFile (song, { tracks[i] });
            const File f = midiDir.getChildFile (partLabel (parts[i]) + ".mid");
            if (! f.replaceWithData (bytes.data(), bytes.size())) return "Couldn't write " + f.getFullPathName();
        }
        wrote.add ("MIDI/NN <voice>.mid: a file per part, for DAWs that take one part at a time best");
    }

    // ---- voices
    if (s.sysex)
    {
        voiceDir.createDirectory();
        int n = 0;
        for (int c : parts)
        {
            std::vector<uint8_t> bytes; String why;
            if (voiceSysEx (p, pv[(size_t) c].code, bytes, why))
            {
                const File f = voiceDir.getChildFile (partLabel (c) + ".syx");
                if (f.replaceWithData (bytes.data(), bytes.size())) ++n;
            }
            else notes.add ("No SysEx for part " + String (c + 1) + " (" + pv[(size_t) c].name + "): " + why + ".");
        }
        wrote.add ("Voices/NN <voice>.syx: each part's voice as a SysEx dump (" + String (n) + "), to send to an SY77 or a librarian");
    }
    if (s.samples)
    {
        voiceDir.createDirectory();
        for (int c : parts)
        {
            if (cancel.load()) return "Cancelled.";
            String why;
            auto copy = newCopy (why);
            if (copy == nullptr) return why;
            const String label = partLabel (c);
            const File dir = voiceDir.getChildFile (label);
            const File samplesDir = dir.getChildFile ("Samples");
            samplesDir.createDirectory();
            std::vector<evk::dawx::Zone> zones;
            const bool drum = pv[(size_t) c].voice != nullptr && pv[(size_t) c].voice->isDrumSet;
            std::vector<int> roots;
            if (drum) for (int k : keys[(size_t) c]) roots.push_back (k);
            else for (int k = 24; k <= 96; k += 4) roots.push_back (k);
            const std::vector<std::pair<int, int>> layers = drum ? std::vector<std::pair<int, int>> { { 1, 127 } } : std::vector<std::pair<int, int>> { { 1, 90 }, { 91, 127 } };
            int done = 0;
            const int total = (int) (roots.size() * layers.size());
            for (size_t ri = 0; ri < roots.size(); ++ri)
                for (const auto& [lo, hi] : layers)
                {
                    if (cancel.load()) return "Cancelled.";
                    const int k = roots[ri];
                    const int vel = drum ? 110 : (hi <= 90 ? 64 : 120);
                    passProgress.store ((float) done++ / (float) jmax (1, total));
                    say ("Sampling " + pv[(size_t) c].name + ": " + noteName (k));
                    const auto buf = copy->renderNote (c, k, vel, drum ? 0.25 : 2.0, drum ? 4.0 : 3.0, sr);
                    const String file = safeName (pv[(size_t) c].name) + " " + noteName (k) + (drum ? String() : " v" + String (vel)) + ".wav";
                    if (! writeWav (samplesDir.getChildFile (file), buf, sr)) return "Couldn't write " + samplesDir.getChildFile (file).getFullPathName();
                    evk::dawx::Zone z;
                    z.file = file.toStdString(); z.root = k; z.loVel = lo; z.hiVel = hi;
                    if (drum) { z.lo = z.hi = k; }
                    else
                    {
                        z.lo = ri == 0 ? 0 : k - 1;
                        z.hi = ri + 1 == roots.size() ? 127 : k + 2;
                    }
                    zones.push_back (z);
                }
            const double release = drum ? 0.05 : 0.4;
            dir.getChildFile (label + ".sfz").replaceWithText (evk::dawx::sfz (zones, "Samples", release));
            dir.getChildFile (label + ".dspreset").replaceWithText (evk::dawx::decentSampler (zones, "Samples", release));
            ++passesDone; passProgress.store (0);
        }
        wrote.add ("Voices/NN <voice>/: each part's voice recorded note by note, as an SFZ instrument and a DecentSampler preset "
                   "(any sampler that reads SFZ, or the free DecentSampler plugin). Every 4th key at two velocities, held 2 s; "
                   "notes held longer than that stop. Drum kits: each sound the song uses.");
    }

    // ---- DAWproject
    if (s.dawproject)
    {
        say ("The DAWproject");
        std::vector<evk::dawx::ProjectTrack> pts;
        auto audioTrack = [&] (const String& name, const String& path, int c) {
            evk::dawx::ProjectTrack t;
            t.name = name.toStdString(); t.color = colours[(size_t) (c < 0 ? 15 : c)];
            t.audioPath = ("audio/" + File (path).getFileName()).toStdString();
            t.audioSeconds = (double) totalSamples / sr; t.sampleRate = (int) sr;
            pts.push_back (t);
        };
        StringArray inProject;
        if (! stemFiles.empty()) for (const auto& st : stemFiles) { audioTrack (st.name, st.file, st.part); inProject.add (folder.getChildFile (st.file).getFullPathName()); }
        else if (s.mix) { audioTrack ("Full mix", "Audio/00 Full mix.wav", -1); inProject.add (audioDir.getChildFile ("00 Full mix.wav").getFullPathName()); }
        for (int c : parts)
        {
            evk::dawx::ProjectTrack t;
            t.name = ("Part " + String (c + 1) + " " + pv[(size_t) c].name + " (notes)").toStdString();
            t.color = colours[(size_t) c];
            evk::dawx::Track tr { t.name, c, byPart[(size_t) c] };
            t.notes = evk::dawx::notesOf (tr, endTick);
            pts.push_back (t);
        }
        const auto xml = evk::dawx::projectXml (song, pts, JucePlugin_VersionString);
        const auto meta = evk::dawx::metadataXml (songName.toStdString(), "Exported from Evenkeel");
        ZipFile::Builder zb;
        zb.addEntry (new MemoryInputStream (xml.data(), xml.size(), true), 9, "project.xml", Time::getCurrentTime());
        zb.addEntry (new MemoryInputStream (meta.data(), meta.size(), true), 9, "metadata.xml", Time::getCurrentTime());
        for (const auto& path : inProject) zb.addFile (File (path), 0, "audio/" + File (path).getFileName());
        const File f = folder.getChildFile (safeName (songName) + ".dawproject");
        {
            FileOutputStream os (f);
            if (! os.openedOk()) return "Couldn't write " + f.getFullPathName();
            zb.writeToStream (os, nullptr);
        }
        wrote.add (f.getFileName() + ": a DAWproject (opens in Bitwig Studio, Studio One 6.5 or later and Cubase 14 or later): "
                   + String (stemFiles.empty() ? "the full mix" : "the stems") + " as audio tracks, each part's notes on a track of its own (add an "
                   "instrument to play them), the tempo and the sections as markers");
    }

    // ---- the read-me
    {
        String r;
        r << songName << ", exported from Evenkeel " << JucePlugin_VersionString << " for " << dawName (s.daw) << "\n\n";
        r << "Tempo " << String (song.tempo.front().second, 1) << " bpm" << (song.tempo.size() > 1 ? " (it changes: the MIDI files and the DAWproject have the changes)" : "")
          << ", " << song.meters.front().beats << "/" << song.meters.front().unit << ", " << String ((double) totalSamples / sr, 1) << " s with the last notes' tails.\n\n";
        r << "What's here:\n";
        for (const auto& w : wrote) r << "  - " << w << "\n";
        {
            auto P = [&] (const char* id) { return p.params.getRawParameterValue (id)->load(); };
            const bool anyMaster = P ("mcOn") > 0.5f || P ("mlOn") > 0.5f || P ("meqOn") > 0.5f || P ("msatOn") > 0.5f
                                   || std::abs (P ("mstWidth") - 100.0f) > 0.5f || P ("mstBassMono") > 0.5f;
            if (s.stems && anyMaster)
            {
                r << "\nThe stems are before the master section (the full mix has it). To hear the stems as "
                     "Evenkeel plays them, put these on your DAW's master, in this order:\n";
                if (P ("meqOn") > 0.5f)
                {
                    static const char* cuts[6] = { "off", "20 Hz", "30 Hz", "40 Hz", "60 Hz", "80 Hz" };
                    r << "  EQ: low cut " << cuts[jlimit (0, 5, roundToInt (P ("meqCut")))] << " (24 dB/octave); low shelf " << String (roundToInt (P ("meqLowF"))) << " Hz "
                      << String (P ("meqLowG"), 1) << " dB; bell " << String (roundToInt (P ("meqB1F"))) << " Hz " << String (P ("meqB1G"), 1) << " dB Q "
                      << String (P ("meqB1Q"), 1) << "; bell " << String (roundToInt (P ("meqB2F"))) << " Hz " << String (P ("meqB2G"), 1) << " dB Q " << String (P ("meqB2Q"), 1)
                      << "; high shelf " << String (roundToInt (P ("meqHighF"))) << " Hz " << String (P ("meqHighG"), 1) << " dB\n";
                }
                if (P ("mcOn") > 0.5f)
                    r << "  Compressor: threshold " << String (P ("mcThresh"), 1) << " dB, ratio " << String (P ("mcRatio"), 1) << ":1, attack "
                      << String (P ("mcAttack"), 1) << " ms, release " << String (P ("mcRelease"), 0) << " ms, knee " << String (P ("mcKnee"), 1)
                      << " dB, makeup " << String (P ("mcMakeup"), 1) << " dB, mix " << String (P ("mcMix"), 0) << "%\n";
                if (P ("msatOn") > 0.5f)
                    r << "  Saturation: " << (P ("msatType") > 0.5f ? "tube" : "tape") << ", drive " << String (roundToInt (P ("msatDrive"))) << "%, mix "
                      << String (roundToInt (P ("msatMix"))) << "%\n";
                if (std::abs (P ("mstWidth") - 100.0f) > 0.5f || P ("mstBassMono") > 0.5f)
                {
                    static const char* bm[5] = { "off", "80 Hz", "120 Hz", "160 Hz", "200 Hz" };
                    r << "  Stereo: width " << String (roundToInt (P ("mstWidth"))) << "%, the bass in mono below " << bm[jlimit (0, 4, roundToInt (P ("mstBassMono")))] << "\n";
                }
                r << "  Volume: " << String (20.0 * std::log10 (std::max (0.001f, p.masterGain.load())), 1) << " dB\n";
                if (P ("mlOn") > 0.5f)
                    r << "  Limiter: " << String (P ("mlDrive"), 1) << " dB into it, ceiling " << String (P ("mlCeiling"), 1) << (P ("mlTp") > 0.5f ? " dBTP (true peak)" : " dB") << ", release "
                      << String (P ("mlRelease"), 0) << " ms\n";
            }
        }
        r << "\nThe parts:\n";
        for (int c : parts)
            r << "  Part " << (c + 1) << " (MIDI channel " << (c + 1) << "): " << pv[(size_t) c].name
              << (pv[(size_t) c].voice != nullptr && pv[(size_t) c].voice->isDrumSet ? " (drum kit)" : "") << "\n";
        if (! ccLines.isEmpty())
        {
            r << "\nThe automation lanes, as controllers on the Automation track (map them to anything in your DAW):\n";
            for (const auto& l : ccLines) r << "  " << l << "\n";
        }
        if (! sq.sections.empty())
        {
            r << "\nThe sections (markers in the MIDI file and the DAWproject):\n";
            for (const auto& sec : sq.sections) r << "  Bar " << sec.startBar << ": " << String (sec.name) << " (" << sec.bars << " bars)\n";
        }
        r << "\nIn " << dawName (s.daw) << ": ";
        switch (s.daw)
        {
            case FlStudio:  r << "drag the Audio folder's WAVs into the Playlist at bar 1 (they line up), and the MIDI files onto the Channel rack or the Playlist; set the project's tempo first."; break;
            case Ableton:   r << "drag the WAVs into audio tracks at bar 1 with Warp off (or on with the project at the song's tempo), and the MIDI files into MIDI tracks; set the tempo first."; break;
            case Logic:     r << "File > Import > MIDI File for the whole song (Logic makes a track per part), and drag the WAVs in at bar 1; let Logic take the tempo from the MIDI file."; break;
            case Bitwig: case StudioOne: case Cubase:
                            r << "open the .dawproject (File > Import or Open). It brings the tracks, the tempo and the markers. The notes tracks have no instrument: add one, or Evenkeel."; break;
            case Reaper:    r << "Insert > Media file for the WAVs at the start, and the MIDI file (Reaper asks whether to make a track per channel: yes); set the tempo first."; break;
            default:        r << "set the tempo, then bring the WAVs in at the very start (bar 1) and the MIDI files into instrument tracks."; break;
        }
        r << "\n\nNot in the files: the Perform panel's live moves and anything you play by hand while the song runs. Evenkeel's sound is in the "
             "stems; to keep editing the sound itself, use the MIDI with Evenkeel as an instrument in your DAW, or the sample instruments.\n";
        if (! notes.isEmpty()) { r << "\nNotes:\n"; for (const auto& n : notes) r << "  " << n << "\n"; }
        folder.getChildFile ("Read me.txt").replaceWithText (r);
        report = r;
    }
    progress (1.0f, "Done");
    return {};
}
} // namespace dawexport

// ---------------------------------------------------------------- the dialog
namespace
{
class ExportWindow : public ThreadWithProgressWindow
{
public:
    ExportWindow (EvenkeelProcessor& p, dawexport::Settings s, File to, double rate, Component* parent)
        : ThreadWithProgressWindow ("Exporting for your DAW", true, true, 10000, "Cancel", parent), proc (p), settings (s), into (std::move (to)), sr (rate) {}
    void run() override
    {
        result = dawexport::run (proc, settings, into, sr,
                                 [this] (float f, const String& what) { setProgress (f); setStatusMessage (what); if (threadShouldExit()) cancel.store (true); },
                                 cancel, made, report);
    }
    void threadComplete (bool userPressedCancel) override
    {
        if (userPressedCancel || result == "Cancelled.")
        {
            if (made.isDirectory()) made.deleteRecursively();
            AccessibilityHandler::postAnnouncement ("Export cancelled", AccessibilityHandler::AnnouncementPriority::high);
        }
        else if (result.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't export", result);
        else
        {
            const auto f = made;
            AccessibilityHandler::postAnnouncement ("Exported to " + f.getFileName(), AccessibilityHandler::AnnouncementPriority::high);
            AlertWindow::showOkCancelBox (MessageBoxIconType::InfoIcon, "Exported",
                                          "Saved to " + f.getFullPathName() + ". \"Read me.txt\" in it says what's what and how to bring it in.",
                                          "Show the folder", "OK", nullptr,
                                          ModalCallbackFunction::create ([f] (int show) { if (show != 0) f.getChildFile ("Read me.txt").revealToUser(); }));
        }
        delete this;
    }
private:
    EvenkeelProcessor& proc;
    dawexport::Settings settings;
    File into, made;
    double sr;
    String result, report;
    std::atomic<bool> cancel { false };
};
}

ExportView::ExportView (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Export to DAW");
    title.setText ("Export to DAW", dontSendNotification);
    title.setFont (ui::sans (17.0f, true));
    for (auto* l : { &forL, &stemsL, &midiL, &voicesL, &projectL })
    {
        l->setFont (ui::sans (12.5f, true));
        l->setColour (Label::textColourId, ui::muted);
    }
    forL.setText ("For", dontSendNotification);
    stemsL.setText ("Audio", dontSendNotification);
    midiL.setText ("MIDI", dontSendNotification);
    voicesL.setText ("Voices", dontSendNotification);
    projectL.setText ("Project", dontSendNotification);
    note.setFont (ui::sans (12.0f));
    note.setColour (Label::textColourId, ui::muted);
    note.setText ("Everything goes into one folder, with a read-me saying what's what and how to bring it into your DAW. The MIDI is what the "
                  "parts actually played: Clockwork, humanize and all.", dontSendNotification);
    note.setJustificationType (Justification::topLeft);
    for (int d = 0; d < dawexport::NumDaws; ++d) daw.addItem (dawexport::dawName (d), d + 1);
    daw.setTitle ("Export for");
    daw.onChange = [this] { settings.forDaw (daw.getSelectedId() - 1); load(); };
    effects.addItem ("with their effects", 1);
    effects.addItem ("dry, plus a stem per FX bus return", 2);
    effects.setTitle ("The stems' effects");
    stems.onClick = [this] { effects.setEnabled (stems.getToggleState()); drums.setEnabled (stems.getToggleState()); };
    bitDepth.addItem ("24-bit", 1);
    bitDepth.addItem ("16-bit, dithered (for CD)", 2);
    bitDepth.setTitle ("The audio files' bit depth");
    bitDepth.setTooltip ("24-bit for your DAW (no dither needed); 16-bit for a CD, with dither so the quietest sounds fade into a faint, even hiss instead of distorting");
    go.onClick = [this] { start(); };
    cancel.onClick = [this] { if (auto* dw = findParentComponentOfClass<DialogWindow>()) dw->exitModalState (0); };
    for (Component* c : std::initializer_list<Component*> { &title, &forL, &stemsL, &midiL, &voicesL, &projectL, &note, &daw, &effects, &bitDepth, &stems, &drums, &mix,
                                                            &midiSong, &midiParts, &sysex, &samples, &dawproject, &go, &cancel })
        addAndMakeVisible (c);
    settings.forDaw (dawexport::FlStudio);
    load();
    setSize (560, 470);
}

void ExportView::load()
{
    daw.setSelectedId (settings.daw + 1, dontSendNotification);
    stems.setToggleState (settings.stems, dontSendNotification);
    effects.setSelectedId (settings.dryAndReturns ? 2 : 1, dontSendNotification);
    drums.setToggleState (settings.drumsBySound, dontSendNotification);
    mix.setToggleState (settings.mix, dontSendNotification);
    bitDepth.setSelectedId (settings.bits == 16 ? 2 : 1, dontSendNotification);
    midiSong.setToggleState (settings.midiSong, dontSendNotification);
    midiParts.setToggleState (settings.midiParts, dontSendNotification);
    sysex.setToggleState (settings.sysex, dontSendNotification);
    samples.setToggleState (settings.samples, dontSendNotification);
    dawproject.setToggleState (settings.dawproject, dontSendNotification);
    effects.setEnabled (settings.stems);
    drums.setEnabled (settings.stems);
}

void ExportView::take()
{
    settings.daw = daw.getSelectedId() - 1;
    settings.stems = stems.getToggleState();
    settings.dryAndReturns = effects.getSelectedId() == 2;
    settings.drumsBySound = drums.getToggleState();
    settings.mix = mix.getToggleState();
    settings.bits = bitDepth.getSelectedId() == 2 ? 16 : 24;
    settings.midiSong = midiSong.getToggleState();
    settings.midiParts = midiParts.getToggleState();
    settings.sysex = sysex.getToggleState();
    settings.samples = samples.getToggleState();
    settings.dawproject = dawproject.getToggleState();
}

void ExportView::paint (Graphics& g) { g.fillAll (ui::panel); }

void ExportView::resized()
{
    auto r = getLocalBounds().reduced (18);
    title.setBounds (r.removeFromTop (28));
    r.removeFromTop (6);
    auto row = [&] (int h) { auto x = r.removeFromTop (h); r.removeFromTop (4); return x; };
    { auto x = row (28); forL.setBounds (x.removeFromLeft (80)); daw.setBounds (x.removeFromLeft (220)); }
    r.removeFromTop (6);
    { auto x = row (26); stemsL.setBounds (x.removeFromLeft (80)); stems.setBounds (x.removeFromLeft (230)); effects.setBounds (x.removeFromLeft (230)); }
    { auto x = row (24); x.removeFromLeft (80); drums.setBounds (x); }
    { auto x = row (24); x.removeFromLeft (80); mix.setBounds (x.removeFromLeft (230)); bitDepth.setBounds (x.withSizeKeepingCentre (x.getWidth(), 24).removeFromLeft (230)); }
    r.removeFromTop (6);
    { auto x = row (24); midiL.setBounds (x.removeFromLeft (80)); midiSong.setBounds (x); }
    { auto x = row (24); x.removeFromLeft (80); midiParts.setBounds (x); }
    r.removeFromTop (6);
    { auto x = row (24); voicesL.setBounds (x.removeFromLeft (80)); sysex.setBounds (x); }
    { auto x = row (24); x.removeFromLeft (80); samples.setBounds (x); }
    r.removeFromTop (6);
    { auto x = row (24); projectL.setBounds (x.removeFromLeft (80)); dawproject.setBounds (x); }
    auto buttons = r.removeFromBottom (32);
    go.setBounds (buttons.removeFromRight (120));
    buttons.removeFromRight (8);
    cancel.setBounds (buttons.removeFromRight (100));
    r.removeFromBottom (8);
    note.setBounds (r);
}

void ExportView::start()
{
    take();
    if (! settings.stems && ! settings.mix && ! settings.midiSong && ! settings.midiParts && ! settings.sysex && ! settings.samples && ! settings.dawproject)
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Nothing to export", "Tick at least one thing to export.");
        return;
    }
    chooser = std::make_unique<FileChooser> ("Choose where to put the export (a folder is made inside it)",
                                             File::getSpecialLocation (File::userMusicDirectory), "*");
    SafePointer<ExportView> safe (this);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [safe] (const FileChooser& fc)
    {
        if (safe == nullptr) return;
        const auto dir = fc.getResult();
        if (! dir.isDirectory()) return;
        auto& p = safe->proc;
        const auto s = safe->settings;
        Component* parent = safe->owner.getComponent();
        const double sr = p.currentSampleRate() > 0 ? p.currentSampleRate() : 48000.0;
        if (auto* dw = safe->findParentComponentOfClass<DialogWindow>()) dw->exitModalState (1);
        (new ExportWindow (p, s, dir, sr, parent))->launchThread();
    });
}

void ExportView::show (EvenkeelProcessor& p, Component* parent)
{
    DialogWindow::LaunchOptions o;
    auto* v = new ExportView (p);
    v->owner = parent;
    o.content.setOwned (v);
    o.dialogTitle = "Export to DAW";
    o.dialogBackgroundColour = ui::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.componentToCentreAround = parent;
    o.launchAsync();
}
