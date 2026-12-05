// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../core/FmEngine.h"
#include "../core/Effects.h"
#include "../core/Dynamics.h"
#include "../core/Mastering.h"
#include "../core/NoteFx.h"
#include "../core/PartRack.h"
#include "../core/FxRack.h"
#include "../core/SongGen.h"
#include "../core/PerformRig.h"
#include "../core/SongPlayer.h"
#include "../core/Sequence.h"
#include "../core/Clockwork.h"
#include "HardwareLink.h"
#include <functional>
#include "../core/VoiceParams.h"
#include "../core/WaveRom.h"
#include <thread>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <tuple>
#include <map>
#include <set>

class AiServer;
class AiTools;

class EvenkeelProcessor : public juce::AudioProcessor, public juce::ChangeBroadcaster,
                          private juce::AudioProcessorValueTreeState::Listener, private juce::Timer,
                          private juce::MidiKeyboardState::Listener
{
public:
    EvenkeelProcessor();
    ~EvenkeelProcessor() override;

    // ---- disk / voice selection (message thread) ----
    bool loadDisk (const juce::File& file, juce::String& error);
    // ---- the internal bank: the 64 voices New song starts with, like the SY77's Internal memory ----
    // It is its own file in Evenkeel's settings folder ("Internal bank.T01" or ".J01"); choosing a disk copies that disk
    // there, so your disks are never written to.
    static juce::File internalBankFile();                // the bank's file, or juce::File() when none is set
    bool setInternalBank (const juce::File& fromDisk, juce::String& error);   // copies a disk's voices in as the bank
    bool useEvenkeelBank (juce::String& error);          // Evenkeel's own 64 voices become the bank
    bool isEvenkeelBank() const;                         // the bank is Evenkeel's own (not one you chose)
    // Makes sure there is a bank: Evenkeel's own when none was chosen, and a newer copy of it when it was updated.
    static void ensureInternalBank();
    juce::String internalBankName() const;               // its title, for menus ("" when none)
    bool loadInternalBank (juce::String& error);         // opens the bank as the current disk (not added to Recent)
    // voices from an SY77 (SysEx bulk dumps): from a .syx file, or received over MIDI while listening
    bool importVoicesToBank (const std::vector<uint8_t>& sysex, juce::String& report);
    bool reloadBankVoices();                             // the bank is playing and its file changed: take its voices (not with unsaved edits)
    void startReceivingVoices();
    void stopReceivingVoices();
    bool isReceivingVoices() const { return sysexListening.load(); }
    const std::vector<uint8_t>& receivedSysEx();          // everything received since start (message thread)
    bool receiveOverflowed() const { return sysexOverflow.load(); }
    bool isInternalBankLoaded() const { return diskFile != juce::File() && diskFile == internalBankFile(); }
    // Puts the song's performance settings back to their defaults: scale, arpeggiator, effects on, incoming MIDI,
    // the Euclidean lanes, tempo, song loop, the record options and the on-screen wheels. Runs on opening a disk and
    // on New song (a saved project then restores its own). Display preferences and MIDI learn are kept.
    void resetProjectSettings();
    const std::vector<juce::RangedAudioParameter*>& projectParams();   // the song's own settings (not FX, not tempo)
    const evk::DiskImage* getDisk() const { return disk.get(); }
    int  getVoiceIndex() const { return voiceIndex; }

    // ---- browsing the banks, as on the SY77: internal (the disk), the presets P1 and P2, a card, Evenkeel's own ----
    // A voice from another bank plays as you choose it, and the Voice and Edit tabs edit it there: your version is kept
    // in your own file beside the bank ("Your edits" in Evenkeel's folder), the bank's own stays as the original
    // (Revert to original), and multis that use the voice play your version.
    enum Bank { BankInternal, BankPreset1, BankPreset2, BankCard, BankEvenkeel, BankLibrary, NumBanks };
    static juce::String bankName (int bank);                   // "Internal", "Preset 1" ...
    int  getBrowseBank() const { return browseBank; }
    void setBrowseBank (int bank);
    int  bankSize (int bank) const;                            // voices to list (0: nothing, e.g. no card)
    const evk::Voice* bankVoice (int bank, int k) const;       // what plays (for P1, P2 without a dump: the stand-in)
    juce::String bankVoiceName (int bank, int k) const;        // the bank's own name for the slot ("Dyno E.Pno")
    bool bankVoiceIsStandIn (int bank, int k) const;
    int  getAuditionIndex() const { return auditionBank != BankInternal ? auditionIndex : -1; }   // in the browsed bank
    int  getAuditionBank() const { return auditionBank; }
    void auditionVoice (int bank, int k);
    bool copyAuditionTo (int slot, juce::String& why);         // into an internal slot (one undo step); selects it
    // the voice being edited: the internal voice, or one in another bank (for P1, P2 without a dump: the Evenkeel
    // voice standing in for it, which is where the edit goes)
    const evk::DiskImage* getEditDisk() const { return vdisk(); }
    int  getEditIndex() const { return vidx(); }
    int  getEditBank() const { return editBank; }
    bool bankVoiceEdited (int bank, int k) const;              // differs from the bank's own (the "edited" mark)
    void revertBankVoice (int bank, int k);                    // back to the bank's own (one undo step)
    static juce::File editsFolder();                           // "Your edits" in Evenkeel's folder
    // ---- My voices: your own library, one voice a file (.syx, the synth's own voice dump, so any librarian can read
    // it), in folders as you like, no 64-voice limit. It's a bank to browse like the others: choosing a voice plays it,
    // editing it saves into its file, and Copy to internal loads it into a slot.
    static juce::File libraryFolder();                         // "My voices" in your Documents folder
    void rescanLibrary();                                      // after files were added or moved
    juce::File libraryFile (int k) const;
    static constexpr int kLibraryVoiceBase = 1400;             // part voices 1400 + n: My voices' voice n, played on a part
    bool saveToLibrary (const juce::File& f, juce::String& why);   // the voice being edited, as a new file
    void selectVoice (int index);
    juce::File getDiskFile() const { return diskFile; }

    // ---- saving to an audio file: WAV 24-bit, or FLAC 24-bit when the file is .flac ----
    // Record to file: everything Evenkeel plays (the song, patterns, what you play, the click if it's on) until you stop.
    bool startFileRecording (const juce::File& f, juce::String& why);
    void stopFileRecording();
    bool isFileRecording() const { return fileRecording.load(); }
    double fileRecordingSeconds() const { return (double) fileRecorded.load() / juce::jmax (1.0, sampleRate); }
    juce::File getFileRecordingFile() const { return recFile; }
    // Bounce: a copy of this Evenkeel (as a saved session would bring it back) plays the song, or the pattern or clip
    // being played, once from the start into a file, faster than real time, and lets the last notes and effects ring
    // out. Make the copy on the message thread; bounce on any thread. bounceTo returns "" when done, or what went wrong.
    std::unique_ptr<EvenkeelProcessor> makeBounceCopy (juce::String& why);
    juce::String bounceTo (const juce::File& f, double sampleRate, std::atomic<float>& progress, std::atomic<bool>& cancel,
                           juce::int64 exactSamples = 0);      // exactSamples > 0: that long, whatever's still sounding
    // ---- Export to DAW: hooks used on a bounce copy, by the thread that renders it (never on the one you play) ----
    // A stem: which parts are heard (they all still play, so whatever follows a part's level moves the same in every
    // stem), whether their own dry sound is, which FX bus returns are, and (drums by sound) which keys of one part.
    struct StemPass { bool on = false; uint16_t parts = 0xFFFF; bool dry = true; uint8_t buses = 0x3F; int keyPart = -1; std::array<bool, 128> keys {}; bool master = false; };
    StemPass stem;
    // Every event the parts get while the song plays, in song clocks (96 a quarter note), and the tempo as it changes.
    struct CapturedEvent { double tick; uint8_t channel, kind, a, b; };
    std::vector<CapturedEvent>* capture = nullptr;
    std::vector<std::pair<double, double>>* captureTempo = nullptr;
    // One note on a part, played on its own: held, then let go, its tail until quiet (at most tailMax seconds).
    juce::AudioBuffer<float> renderNote (int part, int note, int velocity, double holdSeconds, double tailMax, double sampleRate);
    // (on a copy) how loud a stretch of the song is, in LUFS: `seconds` from `fromTick`, at a low rate to be quick
    float measureLoudness (double fromTick, double seconds, double sampleRate);
    bool autoLoudness = true;                                 // Generate sets the master's drive by measuring the song
    double currentSampleRate() const { return sampleRate; }
    // A folder of disks (and the folders in it): every song saved as audio by a fresh Evenkeel opening each disk as
    // you would (its own voices, multis, pans and tunings; your preset dumps, wave folder and edits), into `to`, folder
    // by folder as in `from`. Files that look like SY77 disks but have no song, or that Evenkeel can't read, are listed
    // in the report ("Evenkeel report.txt" in `to`), which is also returned. Runs on any thread (it opens each disk on
    // the message thread). progress (disk, of, file name, how far into this disk 0-1).
    struct FolderScan { juce::Array<juce::File> songs; juce::StringArray notes; int otherFiles = 0; };
    static FolderScan scanFolder (const juce::File& from, const juce::File& skip);
    static juce::String bounceFolder (const juce::File& from, const juce::File& to, bool flac, double sampleRate,
                                      const std::function<void (int, int, const juce::String&, float)>& progress, std::atomic<bool>& cancel);
    double lastBounceSeconds = 0;
    static std::unique_ptr<juce::AudioFormatWriter> makeAudioWriter (const juce::File& f, double sampleRate, juce::String& why, int bits = 24);
    int writeBits = 24;                                       // bounces (on a copy): 24, or 16 with dither

    // ---- Send to the SY77 (off unless you switch it on; settings belong to this computer, not to the song) ----
    // What you play goes out as you play it: the keyboard (the voice you're on) on one channel, as the synth's Voice mode
    // receives it, and the song's parts on their own channels, as its Multi mode does. The voice you're on (from any
    // bank, with your edits) goes into the synth's edit buffer as you choose and edit it. Its memory is written only
    // when you ask (sendMemoryToHardware).
    struct HardwareSettings { bool on = false; juce::String port; int channel = 0; bool voice = true; bool parts = true; };
    HardwareSettings getHardwareSettings() const { return hwSet; }
    bool setHardwareSettings (const HardwareSettings& s, juce::String& why);   // opens or closes the port; remembered
    bool hwConnected() const { return hw.isOpen(); }
    juce::String hwPortName() const { return hw.name(); }
    int hwSent() const { return hw.sent(); }
    int hwWaiting() const { return hw.sysexWaiting(); }
    bool sendVoiceToHardware (juce::String& why);                  // the voice you're on, into the synth's edit buffer
    juce::String sendMemoryToHardware (bool voices, bool multis, bool song);   // into its memory; says what was sent
    void startHardwareTest (std::function<void (const juce::MidiMessage&)> sink, const HardwareSettings& s)   // (tests) a function in place of the port
    {
        hwStarted = true; hwSet = s; hwCh.store (s.channel); hwParts.store (s.parts);
        hw.openSink (std::move (sink)); hwLive.store (true); hwVoicePending = s.voice; hwChangedAt = 0;
        hwSeenBank = editBank; hwSeenIndex = vidx(); hwSeenSerial = editSerial.load();
    }

    // ---- the AI assistant (AiServer, AiTools): an AI app on this computer works Evenkeel through named actions. Off
    // unless switched on (Display > Allow AI assistants); the choice is remembered for every Evenkeel. Message thread.
    bool aiAllowed() const;
    bool setAiAllowed (bool on, juce::String& why);      // false with why when it can't listen (ports taken)
    void startAiIfAllowed();                             // the editor calls it, so a bounce copy never listens
    int  aiPort() const;                                 // where it listens (0: not listening)

    // ---- song + multi (message thread) ----
    void songPlay()   { songPlayRequest.store (true); }
    void songStop()   { songStopRequest.store (true); }
    void songRewind() { songSeekRequest.store (0.0); }
    void songSeek (double tick) { songSeekRequest.store (juce::jmax (0.0, tick)); }
    bool isSongPlaying() const { return songPlaying.load(); }
    double getSongPosition() const { return songPosition.load(); }
    void setSongLoop (bool l) { songLoop.store (l); }
    bool getSongLoop() const { return songLoop.load(); }
    int  getMultiIndex() const { return multiIndex; }
    void setMulti (int index);
    void setPartVoice (int part, int voiceIndex);      // -1 = back to the multi's choice
    // The song's key for new lines (Randomize's lines): the generator's, or worked out from the notes (drum sets left
    // out). Root 0-11, + 12 when minor; how: where it came from (empty: nothing to tell, C).
    int keyForLines (juce::String& how) const;
    // A voice put on a part whose volume in the multi is 0 plays silent (as on the SY77): the window says so, with a
    // button to turn it up. silentPartSerial goes up each time; silentPart says which part (message thread).
    std::atomic<int> silentPartSerial { 0 };
    int silentPart = -1;
    void turnUpPart (int part);                          // the part's multi volume to 100 (undoable, as the Mixer's fader)
    int  currentVoiceCode() const;                     // the voice you're on as a part voice code (-1: none)
    int  getPartOverride (int part) const { return partOverride[(size_t) part]; }
    float takePartPeak (int part) { return rack.peak[(size_t) juce::jlimit (0, 15, part)].exchange (0.0f); }   // the Mixer's meters

    // ---- the FX buses (core/FxRack.h): six send buses, each a chain of three effect slots (an Evenkeel addition) ----
    static juce::String fxId (int bus, const char* what);                  // "fx1ret", "fx1mute", "fx1into", "fx1intoAmt" (bus 0-5)
    static juce::String fxSlotId (int bus, int slot, const char* what);    // "fx1s1type", "fx1s1mix"
    static juce::String fxValueId (int bus, int slot, int i);              // "fx1s1v0" (0..1: the control's travel)
    static juce::String fxSendId (int bus, int part);                      // "fx1send3"; part -1: "fx1sendKbd"
    int   fxSlotType (int bus, int slot) const;
    float fxSlotValue (int bus, int slot, int i) const;                     // in the control's own units, before any movement
    void  setFxSlotValue (int bus, int slot, int i, float value);          // message thread
    void  setFxSlotType (int bus, int slot, int type);                     // message thread: that type's default settings and mix
    void  applyFxPreset (int bus, int slot, int presetIndex);              // fxPresets(); sets the slot's type too
    // insert: what's sent to the bus leaves the dry mix and comes back only through the bus (send 100%: the part runs
    // entirely through it), so chorus, flanger and phaser sound as strong as on a guitar pedal. Message thread: also moves
    // the slots' mixes from one way's starting value to the other's, and the return to 100%
    void  setFxInsert (int bus, bool on);
    bool  fxIsInsert (int bus) const;
    int   fxInto (int bus) const;                                          // the bus this one feeds (-1: none)
    bool  fxIntoAllowed (int from, int to) const;                          // feeding it wouldn't make a loop
    // what moves FX controls: 0-3 macros, 4-5 pad X / Y, 6-7 the FX section's Tempo LFOs, 8-9 its step lanes, 10 mod wheel, 11 aftertouch
    static constexpr int kFxSources = 12, kFxRoutes = 12;
    static const char* fxSourceName (int k);
    struct FxRoute { std::atomic<int> source { -1 }, target { 0 }; std::atomic<float> amount { 0.5f }; };
    std::array<FxRoute, kFxRoutes> fxRoutes;
    // a route's target: 0 none, else 1 + bus * 100 + what; what = slot * 25 + control (0-19), slot * 25 + 20 its mix,
    // 90 the bus's return, 91 every send to the bus
    static int fxTarget (int bus, int what) { return 1 + bus * 100 + what; }
    juce::String fxTargetName (int target) const;
    evk::ModMatrix getFxMovers() const;                                    // the FX section's own Tempo LFOs and step lanes
    void setFxMovers (const evk::ModMatrix& m);
    // one undoable step for a change to the FX section that isn't a knob gesture (routes, movers): the state before and
    // after; quick changes with the same name (dragging an amount, drawing steps) are one step
    void fxEdit (const juce::String& what, const std::function<void()>& change);
    void migrateSpaceEcho (const juce::ValueTree& paramState);
    std::array<std::atomic<float>, 6> fxLevel {};                          // each bus's return level, for meters
    std::atomic<double> tempoNow { 120.0 };                                // the tempo in use (for synced echo times on screen)
    const evk::PartRack::Part& getPart (int part) const { return rack.part (part); }
    std::array<std::atomic<bool>, 16> trackMute {}, trackSolo {};     // by MIDI channel
    std::array<std::atomic<float>, 16> trackActivity {};

    // ---- sequencer (message thread). Tracks 1-15, the pattern track, 99 patterns: see core/Sequence.h ----
    const evk::Sequence& getSequence() const { return seq; }
    // Changes the sequence as one undoable step; playback follows at once (without stopping).
    void editSequence (const std::function<void (evk::Sequence&)>& change, const juce::String& what, int mergeTag = 0);   // mergeTag: changes in a row with it (and the same name) are one undo step
    // Humanize: a sequencer's settings are parameters (humanizeId: "huTmT" ...); a pattern's or clip's are in the song.
    // applyHumanize writes one take of a pattern's humanize into its notes and sets its humanize back to none.
    static juce::String humanizeId (int engine, const char* what);   // what: T timing, V velocity, L length, F feel, S take
    bool applyHumanize (int patternId);
    std::atomic<int> seqSerial { 0 };                    // bumps on every change (for the views)
    bool hasUnsavedSequence() const { return seqDirty; }
    bool exportMidi (const juce::File& file, juce::String& error);
    // pattern mode: play (and record into) one pattern on a loop; -1 = song mode
    void setPatternMode (int pattern);
    // File > New song: an empty song (120 bpm, 4/4) with a starter set of sounds from the open disk on the 16 parts
    // (piano, bass, strings, pad, brass, lead, guitar, bells, ..., drums on 10). Returns a description of the parts.
    juce::StringArray newSong();
    const evk::DiskImage* getStandInBank() const { return standIn.get(); }
    // the synth's own factory preset voices from a bulk dump (P1 / P2), in place of the stand-ins; kept beside the ROM
    juce::String importPresetDump (const juce::File& syx);      // a message saying what happened
    void forgetPresetDumps();
    // the synth's own preset pans and micro tunings (dumps from collect2.sh), kept in "Preset data" beside the wave ROM
    juce::String importPresetDataFiles (const juce::Array<juce::File>& syx);   // voices, pans or tunings; a message
    int presetPanCount() const;
    int presetTuningCount() const;
    const evk::DiskImage* getPresetBank (int presetBank) const { return presetBank == 1 || presetBank == 2 ? presetBanks[(size_t) presetBank - 1].get() : nullptr; }
    static juce::File presetBankFile (int presetBank);

    // ---- the card slots ----
    // A voice card: 64 voices from a SysEx dump (.syx) or an SY77 disk file (.T01 ...), kept in Evenkeel's folder so
    // it stays inserted; parts on card voices play it, and the Card bank lists it.
    juce::String insertVoiceCard (const juce::File& f);         // a message saying what happened
    void ejectVoiceCard();
    const evk::DiskImage* getVoiceCard() const { return voiceCard.get(); }
    juce::String voiceCardName() const { return cardName; }     // "MyCard.syx" ("" with none)
    juce::StringArray recentVoiceCards() const;                 // full paths, newest first
    // The waveform card: its waves come from the sample folder (files named C001 ...): how many are there
    int waveCardWaves() const;
    // The song generator (core/SongGen): a whole arranged song in a genre, with voices from the open disk picked for
    // each part, the FX buses, sends, FX LFOs and lanes and route table set up to suit it. One undo step. Returns what
    // it made, in a few lines (empty without a disk).
    juce::String generateSong (const evk::GenSettings& settings);
    int  getPatternMode() const { return patternMode >= 1 && patternMode <= 99 ? patternMode : -1; }
    // a clip on a loop (Caustic's pattern mode): what's played, recorded and step-recorded goes into it; -1 the song
    void setClipMode (int clip);
    int  getClipMode() const { return patternMode >= 1000 ? patternMode - 1000 : -1; }
    int  recordChannel() const;                         // the part recording plays and records
    int  newPatternBars = 2;                             // length given to a pattern recorded from empty

    // recording
    enum class RecMode { Realtime, Punch, Step };
    struct RecSettings
    {
        int track = 0;                  // 0-14: song track (in pattern mode the pattern is recorded)
        RecMode mode = RecMode::Realtime;
        bool replace = false;           // replace or overdub (the SY77's Rplc / Over)
        int quantize = 0;               // 0 off, or 4 / 6 / 8 / 12 / 16 / 24 / 32
        int punchFrom = 1, punchTo = 2; // bars
    };
    RecSettings rec;
    bool startRecording();                               // realtime / punch: starts playback and listens
    void stopRecording();                                // stops and merges the take (one undo step)
    bool isRecording() const { return recActive.load(); }
    void serviceNow() { timerCallback(); }               // the message-thread work the timer does (tests run it by hand)
    int  takeNoteCount() const { return (int) takeNotes.size() + (int) openTake.size(); }
    // step recording: notes go in at the cursor; the cursor moves on by the step length when you let go
    bool stepRecording = false;
    uint32_t stepCursor = 0;
    int stepDivision = 8;                               // 4 = quarter ... 32
    int stepVelocity = 88;
    int stepGatePercent = 90;
    void stepRest() { stepCursor += evk::quantizeTicks (stepDivision); ++seqSerial; }
    void stepBack();                                     // deletes the step before the cursor and moves back
    // click: 0 off, 1 when recording, 2 when recording or playing, 3 always (whenever the sequencer runs)
    std::atomic<int> clickMode { 1 }, clickDivision { 4 };

    // ---- Euclidean lanes (live; "print" writes them into a pattern or track) ----
    static constexpr int kLanes = 8;
    evk::EuclidLane laneSettings (int lane) const;
    // Clockwork: every sequencer's settings as they are now (any thread), whether one has a lane on, and its hits so far
    // (the sub-tabs' lights)
    evk::clockwork::Settings clockSettings() const;
    bool clockEngineOn (int engine) const;
    std::array<std::atomic<uint32_t>, evk::clockwork::NumEngines> clockHitCount {};
    void printClockwork (int engine, int bars, int pattern, int track, int atBar);   // engine -1: every one that's on; track -1: each lane onto its own part
    static const juce::StringArray& clockParamIds();
    static bool isClockTarget (const std::string& id);   // a Clockwork control an automation lane can move
    // ---- the Perform panel (core/PerformRig.h): pieces you put together, each moving whatever it's linked to ----
    const evk::rig::Rig& getRig() const { return rigEdit; }
    int  rigSerial() const { return rigCount; }                      // goes up with every change to the panel (undo too)
    // layout, links, settings (published to the audio thread); one undo step, changes to the same thing within a
    // second (a slider being dragged) merged into one
    void editRig (const std::function<void (evk::rig::Rig&)>& f, const juce::String& what = "Panel edit");
    void setPieceValue (int id, float v, float vy = -1.0f);         // a control moved
    float pieceValue (int index, bool y = false) const;              // where a piece is now (movers as they play)
    // What's moving a control right now (an automation lane, the Perform panel, an FX route): where it is (0-1, the
    // parameter's own scale), or -1 when nothing is and it sits where you left it. The controls on screen follow it.
    float liveValue (const juce::String& paramId) const;
    // A mover on the panel as it plays now: its settings with what links and lanes do to its depth and speed, and the beat
    double rigBeat() const { return rigBeatNow.load(); }
    evk::rig::Piece livePiece (int index) const;
    void storeScene (int scenesId, int slot);
    void recallScene (int scenesId, int slot);
    void startLearn (int pieceId, int out) { learnPiece = pieceId; learnOut = out; }   // the next control moved gets linked
    void stopLearn() { learnPiece = 0; }
    int  learningPiece() const { return learnPiece; }
    std::function<void (const juce::String&)> onLearned;            // (message thread) what Learn linked, or why it couldn't
    bool canTarget (const std::string& target);                     // a link can move it
    // each lane's voice ("voEu1" ...: 0 its part's own, 1 the voice you're on, 2 + a part voice: this disk's 0-63, Evenkeel's
    // own 1000+, P1 1100+, P2 1200+, the card 1300+) and channel setting
    static int clockLanes (int engine);
    static juce::String laneVoiceId (int engine, int lane);
    static juce::String laneChannelId (int engine, int lane);
    bool laneOn (int engine, int lane) const;
    static bool laneOnIn (const evk::clockwork::Settings& cs, int engine, int lane);     // Polymeter, Turing machine and Grids settings (the song's own)
    void printLanes (int bars, int pattern, int track, int atBar);   // pattern >= 1, or track 1-15 at a bar
    std::atomic<double> laneClock { 0.0 };                          // for the views: the lanes' position in clocks

    // ---- shared with the editor ----
    juce::MidiKeyboardState keyboardState;
    std::array<std::atomic<float>, 6> opMeters {};          // index 0 = OP1
    static constexpr int scopeSize = 2048;
    std::array<float, scopeSize> scope {};
    std::atomic<int> scopeWrite { 0 };
    std::atomic<float> masterGain { 0.7f };
    // the master section's meters (after the compressor, the volume and the limiter: what goes out), and how much the
    // compressor and the limiter are turning down (dB)
    evk::MasterMeter masterMeter;
    std::atomic<float> masterCompGr { 0.0f }, masterLimGr { 0.0f };
    // A/B against a reference: a finished song you like, played in place of the mix, its loudness matched to the song's
    // (so louder can't fool the ear); and mono, to hear the mix as a phone or a club plays it. Listening only: neither
    // reaches a bounce or an export.
    struct Reference { juce::AudioBuffer<float> audio; double rate = 44100; juce::String name; float loudness = -70, truePeak = -70, range = 0; };
    bool loadReference (const juce::File& f, juce::String& why);
    void clearReference();
    std::shared_ptr<const Reference> getReference() const { return std::atomic_load (&reference); }
    std::atomic<bool> hearReference { false }, matchReference { true }, monoListen { false };
    void panic() { panicPending.store (true); }

    // on-screen wheels (as on the SY77: PITCH, MODULATION 1 = CC 1, MODULATION 2 = CC 13 by factory default)
    static constexpr int mod2Controller = 13;
    void setPitchWheel (int value14) { uiBend.store (value14); }
    void setModWheel (int which, int value) { (which == 1 ? uiMod1 : uiMod2).store (value); }
    std::atomic<int> uiBend { 8192 }, uiMod1 { 0 }, uiMod2 { 0 };

    // ---- editing the selected voice (core controls; message thread unless noted) ----
    // Each core control is a plugin parameter "v_<id>", so DAWs can automate it and MIDI learn can drive it.
    // It always edits the selected voice's selected FM element. Changes land in the disk's bytes (not the file).
    static juce::String paramId (const evk::ParamDef& d) { return "v_" + juce::String (d.id); }
    int  getEditElement() const { return editElement; }
    void setEditElement (int elementIndex);              // which element the controls edit
    bool originalValue (int paramIndex, int& value) const;
    void revertVoice();                                  // back to the disk's version of the selected voice
    bool saveDisk (const juce::File& to, bool keepBackup, juce::String& error);
    bool hasUnsavedEdits() const { return disk != nullptr && disk->anyEdited(); }
    std::atomic<int> editSerial { 0 };                   // bumps on every applied edit (the editor polls it)

    // Undo / redo of voice edits (grouped: one knob gesture = one step). Returns what was undone, for announcements.
    bool canUndo() const { return ! undoStack.empty(); }
    bool canRedo() const { return ! redoStack.empty(); }
    juce::String undoName() const { return undoStack.empty() ? juce::String() : undoStack.back().what; }
    juce::String redoName() const { return redoStack.empty() ? juce::String() : redoStack.back().what; }
    juce::String undo();
    bool revertMulti();                                  // the selected multi back to the disk (undoable)
    // The selected FM element takes another algorithm (1-45): its operators are rewired as the SY77's algorithm job
    // does (one undo step). False if the element isn't FM or the algorithm's wiring isn't known.
    bool setAlgorithm (int number);
    // voice structure jobs (undoable): the voice's Mode (its elements), initialise one element, copy the voice to
    // another slot (then that slot is selected). False with a reason when the SY77 wouldn't allow it.
    // beyondHardware: let a voice in A-C have four elements (it gets a full-size record; saving for the SY77 cuts it to two)
    bool setVoiceMode (int mode, juce::String& why, bool beyondHardware = false);
    bool initElement (int element);
    // copies element `srcElement` of voice `srcVoice` over element `dstElement` of the selected voice (same kind;
    // withSwitches also brings its level, key / velocity range, detune and pan)
    bool copyElementFrom (int srcVoice, int srcElement, int dstElement, bool withSwitches, juce::String& why);
    bool copyVoiceTo (int slot, juce::String& why, bool beyondHardware = false);
    // Evenkeel's mod matrix of the selected voice (beyond the SY77). Setting a route is undoable; quick changes to the
    // same route (dragging its amount) are one step.
    evk::ModMatrix voiceMatrix() const;
    void setMatrixSlot (int slot, const evk::ModSlot& route);
    // replaces the whole matrix (LFO 3/4 and step lane edits); quick changes with the same mergeTag are one undo step
    void setMatrix (const evk::ModMatrix& after, const juce::String& what, int mergeTag);
    void clearMatrix();
    bool warnBeyondHardware = true;                          // ask before going past the SY77's limits (until "don't ask again")
    juce::String redo();
    // fixed-frequency mode of each operator of the edited element (1-6), so Coarse/Fine can show Hz
    bool isOpFixed (int op) const { return op >= 1 && op <= 6 && opFixedMode[(size_t) op].load(); }
    // what a setting means right now (effect parameters depend on the effect type, pan memory names on the disk)
    evk::FormatContext contextFor (const evk::ParamDef& d) const;
    juce::String labelFor (int paramIndex) const;         // short on-screen label
    juce::String nameFor (int paramIndex) const;          // full name for screen readers
    int maxFor (int paramIndex) const;                    // largest meaningful value (effect parameters: per type)

    // ---- sessions (a file with the disk path, unsaved edits, multi, track and control settings) ----
    bool saveSession (const juce::File& file, juce::String& error);
    bool openSession (const juce::File& file, juce::String& error);
    juce::File getSessionFile() const { return sessionFile; }
    void closeDisk();
    // recently opened disks and sessions (shared by the app and the plugins)
    juce::StringArray recentFiles() const;
    void noteRecent (const juce::File& f);
    void forgetRecent (const juce::File& f);

    // the last note played (keyboard or MIDI), so the Edit tab can pick a drum key by playing it
    std::atomic<int> lastNoteOn { -1 }, noteOnSerial { 0 };
    // (any thread: only stores atomics)
    void handleNoteOn (juce::MidiKeyboardState*, int, int note, float vel) override
    {
        lastNoteOn.store (note); ++noteOnSerial;
        const juce::SpinLock::ScopedLockType l (keyFifoLock);      // two writers: UI keys and external MIDI
        const auto w = keyFifo.write (1);
        if (w.blockSize1 > 0) keyBuf[(size_t) w.startIndex1] = { note, juce::jmax (1, (int) (vel * 127.0f)) };
    }
    void handleNoteOff (juce::MidiKeyboardState*, int, int note, float) override
    {
        const juce::SpinLock::ScopedLockType l (keyFifoLock);
        const auto w = keyFifo.write (1);
        if (w.blockSize1 > 0) keyBuf[(size_t) w.startIndex1] = { note, 0 };
    }

    // ---- waves for sample elements and drum sets: stand-ins, or your own samples from a folder ----
    bool setWaveFolder (const juce::File& folder, juce::String& report);   // juce::File() = stand-ins only
    juce::File getWaveFolder() const { return waveFolder; }
    // Evenkeel's own wave ROM (core/WaveRom.h): built once into the user's application data folder, then loaded at
    // start. The sample folder, if any, goes on top of it.
    static juce::File romFolder();                       // ~/Library/Application Support/Evenkeel/Wave ROM
    bool isRomInstalled() const;
    bool usingRom() const { return useRom; }
    void setUseRom (bool on);                           // off = the quick stand-ins
    void buildRom();                                     // in the background; progress in romProgress
    std::atomic<int> romProgress { -1 };                 // -1 idle, else waves done (0-112) while building
    std::atomic<int> romSerial { 0 };                    // bumps when a build finishes (the editor announces it)
    juce::String waveStatus() const;                    // "Stand-in waves" / "37 waves from Samples, 75 stand-ins"
    const evk::WaveBank& getWaveBank() const { return *waveBank; }

    // ---- start empty (standalone): the last session is offered for recovery instead of reopening by itself ----
    bool hasRecovery() const { return recoveryState.isValid(); }
    juce::String recoveryDescription() const { return recoveryText; }
    void recoverLastSession();
    void discardRecovery() { recoveryState = {}; recoveryText = {}; sendChangeMessage(); }

    // MIDI learn: the next controller moved on any channel is tied to this parameter
    void startLearn (int paramIndex) { learnParam.store (paramIndex); }
    void cancelLearn() { learnParam.store (-1); }
    int  learningParam() const { return learnParam.load(); }
    int  ccForParam (int paramIndex) const;              // -1 when none
    void forgetLearn (int paramIndex);
    std::atomic<int> learnSerial { 0 };

    // display / accessibility preferences (saved with the project, not automatable)
    float uiScale = 1.0f;
    bool highContrast = false, reduceMotion = false, computerKeysPlay = true, slidersNotKnobs = false;
    int accentColour = 0;                              // ui::accentNames()
    juce::String skinId = "builtin:0";                // the skin: "builtin:N" or a folder in skinsFolder()
    static juce::File skinsFolder();
    bool showFlowDiagram = true;
    bool showKeyboard = true;                            // the on-screen keyboard and wheels                         // the signal flow strip's diagram (Voice and Edit tabs)

    // ---- scale lock, arpeggiator, tempo, MIDI routing (automatable, saved with the project) ----
    std::array<std::atomic<bool>, 7> opFixedMode {};      // (before params: their text functions read it)
    std::array<std::atomic<int>, 8> fxTypes {};           // effect types: units 0-3 of the selected voice, 4-7 of the multi
    std::shared_ptr<const std::vector<std::string>> panLabels;   // read with std::atomic_load
    juce::AudioProcessorValueTreeState params;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout (EvenkeelProcessor* owner);
    // the Perform tab's macro names (yours; empty = "Macro n"), kept in the project and sessions
    std::array<juce::String, 4> macroNames;
    // what routes the selected voice's matrix has from a source (for the Perform tab's labels): "Pitch, Filter cutoff"
    juce::String routesFrom (int source) const;
    // adds a route from `source` to `dest` (every element, +50%) in the first free slot; the slot, or -1 (none free / a drum set)
    int addRoute (int source, int dest);
    std::atomic<bool> padSpring { false };
    std::atomic<double> matrixClockBeat { 0.0 };    // the matrix clock (beats) at the last block, for the lanes' play marks       // the XY pad returns to the centre when let go (kept in the project)
    // MIDI learn for the Perform tab's controls: learn indices kPerformLearn + 0..3 (macros), + 4 (pad X), + 5 (pad Y)
    static constexpr int kPerformLearn = 100000;
    static juce::String performParamId (int k) { static const char* id[] = { "macro1", "macro2", "macro3", "macro4", "padX", "padY" }; return id[juce::jlimit (0, 5, k)]; }
    static const juce::StringArray& rateNames();
    static const juce::StringArray& noteNames();
    bool hostProvidesTempo() const { return hostTempo.load(); }
    double currentTempo() const { return tempoNow.load(); }

    // ---- juce::AudioProcessor ----
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Evenkeel"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return juce::jmax (0, voiceIndex); }
    void setCurrentProgram (int index) override { selectVoice (index); }
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    void applyNoteFxSettings();
    void parameterChanged (const juce::String& id, float newValue) override;
    void timerCallback() override;                       // applies pending edits (message thread)
    bool rewriteVoice (int index, const std::function<bool (uint8_t*, size_t, int)>& job, const juce::String& what, int bank = -1);   // -1: the bank being edited
    std::atomic<int> pendingProgram { -1 };              // a received program change (voice 0-63, or 1000 + multi), applied by the timer
    void applyPendingEdits();
    void syncParamsFromVoice();                          // controls show the selected voice/element
    void updateFixedModes();
    // which record a setting lives in: the selected multi for multi settings, the selected voice otherwise
    int recordFor (const evk::ParamDef& d) const { return d.multi() ? multiIndex : vidx(); }
    evk::DiskImage* imageFor (const evk::ParamDef& d) const { return d.multi() ? disk.get() : vdisk(); }
    // the bank images voices are edited in (Internal: the disk), and the one being edited now
    evk::DiskImage* bankImage (int bank) const;
    evk::DiskImage* vdisk() const { return bankImage (editBank); }
    int vidx() const { return editBank == BankInternal ? voiceIndex : editIndex; }
    bool bankTarget (int bank, int k, int& imageBank, int& index) const;   // where a listed bank voice lives (and is edited)
    void selectEdit (int listBank, int listIndex, int imageBank, int index);
    void editedBank (int bank);                          // a bank voice changed: its edits file is written soon
    juce::File editsFile (int bank) const;
    void saveBankEdits (int bank);
    void loadBankEdits (int bank, evk::DiskImage* img = nullptr);   // after the bank's image is (re)built
    static void settle (evk::DiskImage& img);            // what it holds now is the bank's own (the original)
    static std::shared_ptr<evk::DiskImage> pristineCopy (const evk::DiskImage& from);
    void rebindEditVoice();                              // (under synthLock) after a bank image was replaced
    int editBank = BankInternal, editIndex = -1;
    struct LibEntry { juce::File file; juce::String name; evk::Voice voice; };
    std::vector<LibEntry> library;
    std::shared_ptr<evk::DiskImage> libImage;            // the library voice being played or edited (one at a time)
    int libLoaded = -1, libSlot = -1;
    bool loadLibraryVoice (int k);
    // My voices on parts (part voice 1400 + n): each loaded into an image of its own, kept while anything may play it
    struct PartLib { std::shared_ptr<evk::DiskImage> img; int slot = -1; };
    std::map<juce::String, PartLib> partLibs;             // by file path
    std::array<juce::File, 16> partLibFile;              // which file a part on a library voice plays (found again after a rescan)
    const evk::Voice* libraryVoiceForPart (int k);
    void assignPartVoice (int part, int code);           // in the rack (under the synth lock): any bank, My voices too
    bool writeVoiceFile (const evk::DiskImage& img, int k, const juce::File& f, juce::String& why) const;
    std::array<bool, NumBanks> bankDirty {};
    juce::uint32 bankDirtyAt = 0;
    void refreshEffects();                                // (under synthLock) voice and multi effect settings into the racks
    void setPanLabels();
    juce::ValueTree makeState();
    void applyState (const juce::ValueTree& state, const juce::File& sessionFolder);
    void clearHistory() { undoStack.clear(); redoStack.clear(); }
    juce::String applyStep (bool undoing);
    // the whole FX section (its parameters, the route table and the movers), for undo
    struct FxSnap
    {
        std::vector<float> v;
        std::array<int, 12> src {}, tgt {};
        std::array<float, 12> amt {};
        evk::ModMatrix movers;
        bool operator== (const FxSnap& o) const { return v == o.v && src == o.src && tgt == o.tgt && amt == o.amt && movers == o.movers; }
    };
    FxSnap takeFxSnap() const;
    void restoreFxSnap (const FxSnap& s);
    void pushFxStep (const FxSnap& before, const FxSnap& after, const juce::String& what);
    std::vector<juce::RangedAudioParameter*> fxAllParams;
    std::vector<juce::RangedAudioParameter*> projParams;   // every FX bus, slot and send parameter
    int fxBatch = 0;                                         // inside a helper that makes one step of many changes
    std::unique_ptr<FxSnap> fxGestureBefore;
    juce::String fxGestureName;
    struct FxGestureWatcher : public juce::AudioProcessorParameter::Listener
    {
        EvenkeelProcessor& p;
        explicit FxGestureWatcher (EvenkeelProcessor& o) : p (o) {}
        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int index, bool starting) override;
    };
    FxGestureWatcher fxWatcher { *this };
    friend struct FxGestureWatcher;
    friend class AiTools;
    friend struct ProcKeyAccess;                              // (proc_test reads and clears songKey)
    int songKey = -1;                                         // the generator's key for this song (-1: work it out)
    void warnIfSilent (int part, int voiceIndex);            // (see silentPartSerial)                                     // (its changes go through the edit buffer and undo, as the window's do)
    std::unique_ptr<AiServer> aiServer;
    struct FxScope                                           // helpers that change many FX parameters: one step
    {
        EvenkeelProcessor& p; juce::String what; std::unique_ptr<FxSnap> before;
        FxScope (EvenkeelProcessor& o, const juce::String& w);
        ~FxScope();
    };
    void applyPartVoice (int part, int vIndex);
    struct EditStep
    {
        int voice = 0, element = 0, param = -1;
        int bank = BankInternal;                                     // the bank image a voice edit is in
        std::vector<std::tuple<long, uint8_t, uint8_t>> bytes;   // index, before, after
        juce::String what;
        juce::uint32 time = 0;
        std::shared_ptr<const evk::Sequence> seqBefore, seqAfter;   // sequence edits
        bool hasMatrix = false;                                     // mod matrix edits
        evk::ModMatrix matrixBefore, matrixAfter;
        std::vector<std::tuple<int, evk::ModMatrix, evk::ModMatrix>> diskMatrices;
        int songKeyBefore = -2, songKeyAfter = -2;                // a generated song's key (-2: not this step's business)   // a generated song's: the disk's voice, before, after
        std::shared_ptr<const FxSnap> fxBefore, fxAfter;            // FX section edits
        int partVoicePart = -1, partVoiceBefore = -1, partVoiceAfter = -1;   // a part's voice chosen over the multi's
        bool hasParts = false;                                      // every part's voice and the tempo (a generated song)
        std::array<int, 16> partsBefore {}, partsAfter {};
        float tempoBefore = 120, tempoAfter = 120;
        std::vector<float> projBefore, projAfter;                   // the song's own settings (New song)
        std::array<juce::String, 4> namesBefore, namesAfter;        // and the macro names
        std::shared_ptr<const std::string> rigBefore, rigAfter;    // the Perform panel (as text)
    };
    void applyMatrix (int bank, int voice, const evk::ModMatrix& m);
    // sequencer internals
    evk::Sequence seq;
    bool seqDirty = false;
    bool seqChanged = false;                                         // differs from the disk's song (saved in state)
    int patternMode = -1;
    double songPosBeforePattern = 0;                 // where the song was, and whether it looped, when a pattern took over
    bool songLoopBeforePattern = false;
    void rebuildTimeline (bool keepPosition);
    struct RecEvent { double tick; uint8_t kind, a, b; };            // kind 0 on, 1 off, 2 control, 3 bend, 4 aftertouch
    std::array<RecEvent, 8192> recBuf {};
    juce::AbstractFifo recFifo { 8192 };
    std::atomic<bool> recActive { false };
    std::atomic<bool> sysexListening { false }, sysexOverflow { false };
    juce::AbstractFifo sysexFifo { 1 << 20 };
    std::vector<uint8_t> sysexBuf = std::vector<uint8_t> (1 << 20), received;
    bool makeBaseBank (evk::DiskImage& out, std::string& err);
    double recStartTick = 0;
    std::vector<evk::TrackEvent> takeNotes;
    std::map<int, evk::TrackEvent> openTake;                         // note -> its note-on, until the note-off
    double lastRecTick = 0;
    void drainTake();
    void pushRec (double tick, uint8_t kind, uint8_t a, uint8_t b);
    // step recording: keys held right now (chords go in together)
    juce::AbstractFifo keyFifo { 1024 };
    juce::SpinLock keyFifoLock;
    std::array<std::pair<int, int>, 1024> keyBuf {};                 // note, velocity (0 = off)
    int stepHeld = 0;
    void drainStepKeys();
    // click and lanes (audio thread)
    double clickPhase = 0, clickEnv = 0, clickFreq = 1000;
    double laneOwnClock = 0;
    bool lanesWereRunning = false;
    struct LaneOff { double tick; int note, channel; bool toParts; };
    std::array<LaneOff, 256> laneOffs {};
    int numLaneOffs = 0;
    std::array<std::array<std::atomic<float>*, 10>, kLanes> lanePar {};   // on steps pulses rot div note vel acc gate ch
    std::array<std::atomic<uint64_t>, kLanes> laneMask {};           // the lanes' hits (message thread computes them)
    std::atomic<float>* laneRun = nullptr;
    struct LaneMore { std::atomic<float>* mode, * maskA, * maskB, * speed, * swing; };   // the rhythm lanes' mode, drawn steps, speed, swing
    std::array<LaneMore, kLanes> laneMore {};
    std::vector<evk::clockwork::Hit> clockHits;
    std::array<std::array<std::atomic<float>*, 8>, evk::clockwork::NumEngines> laneVoiceP {};
    void syncLaneVoices();
    std::vector<std::shared_ptr<const evk::clockwork::ClipData>> clipData;   // the song's clips as Markov and Metamorph read them (swapped under synthLock)
    int clipDataSerial = -1;
    void refreshClipData();          // (audio thread) this block's, room kept for them
    using AF = std::atomic<float>*;
    struct ClockPtrs                                     // the sequencers' settings (found once, read every block)
    {
        struct Tm { AF on, len, lock, dens, note, oct, scale, div, vel, gate, ch, seed; };
        struct Gr { AF on, x, y, xfrom, yfrom, chaos, seed, div, ch, acc; std::array<AF, 3> dens, note, vel; };
        std::array<Tm, evk::clockwork::kTuringLanes> tm {};
        Gr gr {};
        struct Hu { AF t, v, l, f, s; };
        std::map<std::string, AF> more;                  // every Clockwork setting by id (the second round reads these)
        std::array<Hu, evk::clockwork::NumEngines> hu {};
    } clk;
    std::atomic<float>* macroParam[4] {};
    juce::RangedAudioParameter *fxTypeP[6][3] {}, *fxMixP[6][3] {}, *fxValP[6][3][20] {}, *fxRetP[6] {}, *fxMuteP[6] {}, *fxInsertP[6] {},
                               *fxIntoP[6] {}, *fxIntoAmtP[6] {};
    std::atomic<float>* fxSendRaw[6][17] {};                 // parts 1-16, then the keyboard
    evk::ModMatrix fxMovers;                                 // (under fxMoversLock)
    mutable juce::SpinLock fxMoversLock;
    std::atomic<float>* padXParam = nullptr;
    std::atomic<float>* padYParam = nullptr;
    std::atomic<int> barTicks { 384 };                               // clocks per bar of what's playing
    // where the song's bars start when its time signature changes (for the click's accent), double-buffered for the
    // audio thread: barStartsCount 0 = all bars barTicks long
    std::array<std::array<uint32_t, 1001>, 2> barStarts {};
    std::atomic<int> barStartsLive { 0 }, barStartsCount { 0 };
    std::atomic<int> recRoute { -1 };                                // while recording: the channel the keys play
    std::atomic<double> punchInTick { -1.0 }, punchOutTick { -1.0 };
    void updateLaneMasks();
    double clickStart = 0;
    bool clickRunning = false;
    void runLanes (double start, double ticksPerSample, int numSamples, bool midiToMulti, bool running);
    void runClick (double start, double ticksPerSample, int numSamples, bool running, float* l, float* r);
    std::vector<EditStep> undoStack, redoStack;
    juce::File sessionFile;
    juce::ValueTree recoveryState;
    juce::String recoveryText;
    juce::uint32 createdAt = juce::Time::getMillisecondCounter();
    bool startupStateSeen = false;
    std::unique_ptr<juce::PropertiesFile> appPrefs;
    std::shared_ptr<const evk::WaveBank> waveBank = evk::WaveBank::standard();
    juce::File waveFolder;
    bool useRom = true;
    int romWaves = 0, folderWaves = 0;
    std::unique_ptr<std::thread> romThread;
    std::atomic<bool> romStop { false }, romFinished { false };
    int romPoll = 0;
    bool rebuildWaveBank (juce::String& report);          // stand-ins, then the ROM, then your folder; swaps it in
    int  editElement = 0;
    std::atomic<bool> syncing { false };
    std::unique_ptr<std::atomic<int>[]> pendingValue;
    std::unique_ptr<std::atomic<bool>[]> pendingDirty;
    std::atomic<bool> anyPending { false };
    std::atomic<int> learnParam { -1 };
    std::array<std::atomic<int>, 128> ccMap;             // controller -> parameter index (-1 none)

    std::shared_ptr<evk::DiskImage> disk;
    std::array<std::shared_ptr<evk::DiskImage>, 2> presetBanks;
    std::shared_ptr<evk::DiskImage> voiceCard;
    juce::String cardName;
    juce::String loadVoiceCard (const juce::File& f, std::shared_ptr<evk::DiskImage>& out);   // "" when it worked
    static juce::File cardFolder();
    int loadPresetDump (const juce::File& f, int wantBank, juce::String& message);   // the bank it was (1, 2) or 0
    static juce::File presetDataFolder();
    bool lastImportChangedMultis = false;
    void redecodeAllVoices();      // after the preset pans or tunings change: every bank's voices decoded again
    std::shared_ptr<evk::DiskImage> standIn;         // Evenkeel's own bank: stand-ins for the SY77's preset voices
    std::shared_ptr<evk::DiskImage> retired;
    juce::File diskFile;
    int voiceIndex = -1;
    int browseBank = BankInternal, auditionBank = BankInternal, auditionIndex = -1;
    int multiIndex = 0;
    std::array<int, 16> partOverride;
    double sampleRate = 44100.0;
    // the file being recorded: the full stereo mix (both output pairs) goes to a writer on its own thread
    std::vector<float> tapL, tapR;
    juce::TimeSliceThread writerThread { "Evenkeel file writer" };
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> fileWriter;
    juce::SpinLock writerLock;
    std::atomic<bool> fileRecording { false };
    std::atomic<juce::int64> fileRecorded { 0 };
    juce::File recFile;
    HardwareLink hw;
    HardwareSettings hwSet;
    std::atomic<bool> hwLive { false }, hwParts { true };
    std::atomic<int> hwCh { 0 };
    bool hwStarted = false, hwVoicePending = false;
    int hwSeenBank = -2, hwSeenIndex = -2, hwSeenSerial = -1;
    juce::uint32 hwChangedAt = 0;
    void hwTick();                                     // (timer) starts the link from the settings; sends the voice when it changed
    bool batchCopy = false;                              // (a folder bounce's Evenkeel) opening a disk doesn't add it to Recent
    bool bouncing = false;                               // (a bounce copy) the mix goes to tapL / tapR

    evk::FmSynth synth;                     // the selected voice, played live
    evk::PartRack rack;                      // 16 parts for the song / multi-channel MIDI
    evk::SongPlayer player;
    std::array<evk::FxBus, 6> fxBuses;
    // automation lanes on Evenkeel's own controls, as the audio thread reads them (kind: 0 macro a, 1 pad X, 2 pad Y,
    // 3 FX a return, 4 FX a slot b mix, 5 FX a slot b control c, 6 FX a send from part b (16: the keyboard))
    struct ParamAuto { int kind = -1, a = 0, b = 0, c = 0; std::vector<evk::AutoPoint> points; std::atomic<float>* raw = nullptr; juce::RangedAudioParameter* par = nullptr; };
    std::shared_ptr<const std::vector<ParamAuto>> paramAuto;
    bool clockAutoApplied = false;
    // the Perform panel
    evk::rig::Rig rigEdit;
    struct RigLive { evk::rig::Rig rig; std::vector<ParamAuto> targets; std::vector<int> source; };
    std::shared_ptr<const RigLive> rigLive;
    std::array<std::atomic<float>, evk::rig::kMaxPieces> pieceV {}, pieceVY {};   // by panel place
    std::array<float, evk::rig::kMaxPieces> followNow {}, depthOv {}, rateOv {}, piecePerf {};
    std::array<std::atomic<float>, evk::rig::kMaxPieces> liveDepth {}, liveRate {};     // depthOv, rateOv for the screen
    std::atomic<double> rigBeatNow { 0.0 };
    // what's moving the macros, the pad and the FX controls (-1: nothing), and liveValue's map to them by parameter id
    std::atomic<float> liveMacro[4], livePad[2], liveFxVal[6][3][20], liveFxMix[6][3], liveFxRet[6], liveFxSend[6][17];
    std::map<juce::String, std::atomic<float>*> liveMap;
    std::array<int, evk::rig::kMaxLinks> lastCc {};
    double rigFreeBeat = 0;
    int learnPiece = 0, learnOut = 0, rigCount = 0;
    std::set<std::string> rigRaw;                        // controls the panel overrides (put back when no link moves them)
    struct SceneGlide { int scenesId = 0; std::vector<evk::rig::Piece::Snap> from, to; double start = 0, seconds = 0; } glide;
    void publishRig();
    void syncRigValues();                                // the controls' positions from the audio thread back into rigEdit
    bool resolveTarget (const std::string& tg, ParamAuto& a);          // an automation lane moved a Clockwork control (put back when the song stops)
    float autoMacroNow[4] { -1, -1, -1, -1 }, autoPadNow[2] { -1, -1 };       // the FX send buses (an Evenkeel addition)
    evk::EffectRack voiceFx, multiFx;        // the selected voice's effects (live play), the multi's (song / multi MIDI)
    evk::Compressor masterComp;
    evk::MasterEq masterEq;
    evk::Saturator masterSat;
    evk::StereoTool masterStereo;
    struct MasterParams2 { std::atomic<float> *tp, *eqOn, *cut, *lowF, *lowG, *b1F, *b1G, *b1Q, *b2F, *b2G, *b2Q, *hiF, *hiG,
                                              *satOn, *satType, *satDrive, *satMix, *width, *bassMono; } mst2 {};
    std::shared_ptr<const Reference> reference;
    double refPos = 0;
    float refGain = 1;
    bool loudnessWasPlaying = false;
    uint32_t ditherSeed = 12345;
    evk::Limiter masterLim;
    std::vector<float> mstL, mstR;
    struct ChannelCompParams { std::atomic<float> *on, *thresh, *ratio, *attack, *release, *makeup, *key, *keyF; };
    std::array<ChannelCompParams, 16> chP {};
public:
    float channelCompReduction (int part) const { return rack.compGr[(size_t) (part & 15)].load(); }
private:
    struct MasterParams { std::atomic<float> *compOn, *thresh, *ratio, *attack, *release, *knee, *makeup, *mix, *limOn, *drive, *ceiling, *limRelease; } mstP {};
    std::vector<float> busMem;               // 12 channels: voice groups, part groups, effect outputs
    std::vector<evk::SeqEvent> injectNext;   // (renderNote) notes for the parts in the next block
    double captureClock = 0, captureLastTempo = -1;
    juce::SpinLock synthLock;
    std::vector<float> mono;
    evk::NoteFx noteFx;
    std::vector<evk::NoteEvent> fxIn, fxOut;
    std::vector<evk::SeqEvent> partEvents;
    struct CtlEvent { int offset; int kind; int a = 0, b = 0; };   // 2 all notes off, 3 controller a=value b, 4 pitch bend a, 5 aftertouch a
    std::vector<CtlEvent> ctl;
    std::vector<evk::NoteEvent> carryNotes;          // held over when a block was skipped
    std::vector<CtlEvent> carryCtl;
    float dcX[4] {}, dcY[4] {};                     // output DC blocker state
    std::vector<evk::SeqEvent> carryParts;
    juce::MidiBuffer uiMidi;
    std::array<bool, 16> lastAudible {};
    std::array<std::atomic<int>, 16> trackChannel { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };   // each track's channel
    int sentBend = 8192, sentMod1 = 0, sentMod2 = 0;
    std::atomic<bool> hostTempo { false }, panicPending { false };
    std::atomic<bool> songPlayRequest { false }, songStopRequest { false }, songPlaying { false }, songLoop { false };
    std::atomic<double> songSeekRequest { -1.0 }, songPosition { 0.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EvenkeelProcessor)
};
