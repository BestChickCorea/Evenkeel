// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the sequencer's views (inside the Song tab):
//   RecordBar      record settings: what to record into, realtime / punch / step, overdub or replace, quantize, click
//   TrackEditView  one track or pattern: event list (read and edit every event), step grid, and the SY77's edit jobs
//   PatternsView   the 99 patterns and the pattern track (chain with repeat marks)
//   LanesView      eight Euclidean rhythm lanes, played live or printed into a pattern or track
// Every control is a standard JUCE widget with a title, so screen readers and the keyboard reach all of it.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "PatternGrid.h"
#include "Theme.h"
#include <map>
#include <set>

namespace sequi
{
    juce::String positionText (const evk::Sequence& s, uint32_t tick, int beatsPerBar = 0, int beatUnit = 0);   // "Bar 3 beat 2 clock 48"
    // beatsPerBar 0: the song's own bars (with its time signature changes)
    void barBeatClock (const evk::Sequence& s, uint32_t tick, int beatsPerBar, int beatUnit, int& bar, int& beat, int& clock);
    juce::String shortPosition (const evk::Sequence& s, uint32_t tick, int beatsPerBar = 0, int beatUnit = 0);  // "003:2:048"
    juce::String eventText (const evk::TrackEvent& e);

    // A label over a control. Lays out in a flowing row.
    struct Field
    {
        juce::Label* label;
        juce::Component* control;
        int width;
    };
    int flow (std::vector<Field>& fields, juce::Rectangle<int> area, int rowHeight = 46);   // returns the height used

    void number (juce::Slider& s, const juce::String& title, double lo, double hi, double value);

    // a note's play condition in a combo box: Always, 1:2 ... 8:8, First, Not first, Previous played / skipped
    void fillConditions (juce::ComboBox& box);
    int conditionId (const evk::TrackEvent& e);
    void applyCondition (int id, evk::TrackEvent& e);
    juce::String locksText (const evk::NoteLocks& l);     // "Cutoff +40%, Pan -20%" or "none"

    // Which voice plays a multi part: id 1 = the multi's own choice ("Multi: <name>"), 100 + k = voice k of the disk.
    void fillPartVoices (juce::ComboBox& box, const EvenkeelProcessor& proc, int part);
    void partVoiceMenu (juce::PopupMenu& m, const EvenkeelProcessor& proc, int part);   // the same choices, as a menu
    // the same choices for anything else to list (item ids as above; 1 is the multi's own)
    void partVoiceList (const EvenkeelProcessor& proc, int part, const std::function<void (const juce::String&, int)>& item,
                        const std::function<void (const juce::String&)>& header);
    int voiceForId (int id);                 // a voice menu's id -> setPartVoice's voice (-1 the multi's own)
    int idForVoice (int voice);
    juce::String partStatus (const EvenkeelProcessor& proc, int part, bool& plays);   // "Plays", "Silent: no voice" ...
}

// A step's parameter locks (up to four destinations with an amount each), shown in a call-out.
class LocksPanel : public juce::Component
{
public:
    // `changed` is called once, when the panel closes, if anything changed (one undo step)
    LocksPanel (const evk::NoteLocks& start, std::function<void (const evk::NoteLocks&)> changed);
    ~LocksPanel() override;
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    evk::NoteLocks locks, original;
    std::function<void (const evk::NoteLocks&)> onChange;
    juce::Label heading, help;
    juce::ComboBox dest[evk::kNoteLocks];
    juce::Slider amount[evk::kNoteLocks];
    juce::TextButton clear { "Clear all" };
    void send();
};

// ---------------------------------------------------------------- record settings
class RecordBar : public juce::Component
{
public:
    explicit RecordBar (EvenkeelProcessor& p);
    void refresh();
    int heightFor (int width);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    EvenkeelProcessor& proc;
    juce::ComboBox target, mode, how, quantize, click, stepLength;
    juce::Slider punchFrom, punchTo, stepVelocity;
    juce::TextButton rest { "Rest" }, back { "Back" };
    juce::Label targetL { {}, "Record into" }, modeL { {}, "Recording" }, howL { {}, "Existing notes" }, quantizeL { {}, "Quantize as recorded" },
                clickL { {}, "Click" }, fromL { {}, "Punch in bar" }, toL { {}, "Punch out bar" }, stepLengthL { {}, "Step length" },
                stepVelocityL { {}, "Step velocity" }, cursor;
    std::vector<sequi::Field> fields();
};

// ---------------------------------------------------------------- one track or pattern
class TrackEditView;

// A DAW-style piano roll for one track or pattern. Mouse: click an empty spot to add a note, drag a note to move it,
// drag its right edge to change its length, drag across empty space to select, right-click a note to delete it,
// click the keys to hear a note, click the ruler to move the song there; the velocity strip underneath sets
// velocities. Keyboard (when it has focus): arrows move a cursor (Shift+Up/Down an octave, Ctrl/Cmd+Left/Right a
// bar), Return adds a note at the cursor or selects the one there, Alt+arrows move the selected notes,
// Shift+Left/Right shorten or lengthen them, Delete deletes them, Ctrl/Cmd+A selects all, Escape clears the
// selection. Every move is spoken.
class PianoRoll : public juce::Component, private juce::ScrollBar::Listener
{
public:
    explicit PianoRoll (TrackEditView& owner);
    ~PianoRoll() override;
    void refresh();                        // the events changed
    void setSnap (int division);           // 0 = off, else 4 ... 32 (quantizeTicks)
    void setZoom (double pixelsPerBeat);
    double getZoom() const { return pxPerTick * evk::Sequence::ppq; }
    void setPlayTick (double tick, bool playing);   // -1 = none; a quieter marker when stopped
    bool follow = true;
    int newVelocity = 100;
    void scrollToFirstNote();
    void selectAll();
    int selectedCount() const { return (int) sel.size(); }
    // chance (1-100) and ratchet (1-4) of the selected notes: set (0 = leave as is), or read the first one's
    void setSelectedCondition (int conditionId);
    bool selectedCondition (int& conditionId) const;
    void setSelectedExtras (int chance, int ratchet);
    bool selectedExtras (int& chance, int& ratchet) const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override { repaint(); }

private:
    TrackEditView& owner;
    juce::ScrollBar hbar { false }, vbar { true };
    void scrollBarMoved (juce::ScrollBar*, double) override;
    double pxPerTick = 1.0;               // 96 px per quarter note
    int rowH = 14;
    double viewTick = 0;                  // left edge of the grid
    double viewTop = 84;                  // highest note at the top edge
    uint32_t snap = 24;                   // clocks (1 = off)
    double playTick = -1;
    bool playing = false;
    static constexpr int keysW = 52, rulerH = 22, velH = 64, barW = 12;
    juce::Rectangle<int> grid() const;
    juce::Rectangle<int> velArea() const;
    double xToTick (int x) const;
    int tickToX (double t) const;
    int yToNote (int y) const;
    int noteToY (int note) const;
    uint32_t snapDown (double t) const;
    uint32_t barTicks() const;
    uint32_t totalTicks() const;
    void updateScrollBars();
    juce::Rectangle<int> noteRect (const evk::TrackEvent& e) const;

    // selection: by (tick, note) so it survives re-sorting
    std::set<std::pair<uint32_t, int>> sel;
    bool isSelected (const evk::TrackEvent& e) const { return sel.count ({ e.tick, (int) e.a }) > 0; }
    int hit (juce::Point<int> p, bool& onEdge) const;     // index into events, or -1

    enum class Drag { None, Pending, Move, Resize, Band, Velocity, Seek };
    Drag drag = Drag::None;
    juce::Point<int> downPos;
    int dTick = 0, dNote = 0, dLen = 0;
    juce::Rectangle<int> band;
    std::map<std::pair<uint32_t, int>, int> velEdits;
    int auditionNote = -1;

    // keyboard cursor
    uint32_t curTick = 0;
    int curNote = 60;
    void moveCursor (int dTicks, int dNotes);
    void ensureVisible (uint32_t tick, int note);
    void announceCursor();
    void announce (const juce::String& s);

    void addNote (uint32_t tick, int note);
    void deleteSelected();
    void transformSelected (int ticks, int notes, int lenDelta, const juce::String& what);
};

class JobsPanel;
class TrackEditView : public juce::Component, private juce::ListBoxModel
{
public:
    explicit TrackEditView (EvenkeelProcessor& p);
    ~TrackEditView() override;
    void showTarget (int target);            // 0-14 track, 100+n pattern n (1-99), 1000+n clip n
    void showChooser (bool on) { targetBox.setVisible (on); targetL.setVisible (on); resized(); }   // the Edit box (tracks, patterns)
    int  getTarget() const { return target; }
    void refresh();                          // after the sequence changed
    void tick();                             // playback position
    void resized() override;
    void paint (juce::Graphics&) override;

    // the edit target's events (and its bar length / time signature)
    const std::vector<evk::TrackEvent>* events() const;
    void timeSignature (int& beats, int& unit) const;
    // The target's bars: a pattern's are all alike; the song's follow its time signature changes.
    uint32_t barStartTick (int bar) const;
    int barOfTick (uint32_t tick) const;
    uint32_t beatTicksAt (int bar) const;
    void positionArgs (int& beats, int& unit) const;    // for sequi::positionText: the pattern's, or 0 (the song's own bars)
    int  lengthBars() const;
    void change (const std::function<void (std::vector<evk::TrackEvent>&, evk::Sequence&)>& f, const juce::String& what);
    juce::String targetName() const;
    EvenkeelProcessor& proc;

private:
    int target = 0;
    int lastSerial = -1;
    juce::ComboBox targetBox, snapBox;
    juce::Label targetL { {}, "Edit" }, snapL { {}, "Snap" }, velL { {}, "New velocity" }, zoomL { {}, "Zoom" }, summary;
    juce::Slider vel, selChance, selRatchet;
    juce::Label chanceL { {}, "Chance" }, ratchetL { {}, "Ratchet" }, condL { {}, "Condition" };
    juce::ComboBox selCond;
    juce::TextButton zoomOut { "-" }, zoomIn { "+" }, showRoll { "Piano roll" }, showList { "Event list" }, jobsButton { "Edit jobs..." };
    juce::ToggleButton follow { "Follow playback" };
    bool listMode = false;
    PianoRoll roll;

    // event list
    juce::ListBox list;
    std::vector<int> rowsToEvents;
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    juce::String getNameForRow (int row) override;
    void selectedRowsChanged (int row) override;
    void deleteKeyPressed (int row) override;
    juce::Slider eBar, eBeat, eClock, eNote, eVel, eGate, eChance, eRatchet;
    juce::ComboBox eCond;
    juce::Label eCondL { {}, "Condition" };
    juce::TextButton eLocks { "Locks..." };
    juce::Label eBarL { {}, "Bar" }, eBeatL { {}, "Beat" }, eClockL { {}, "Clock" }, eNoteL { {}, "Note" }, eVelL { {}, "Velocity" }, eGateL { {}, "Gate (clocks)" },
                eChanceL { {}, "Chance %" }, eRatchetL { {}, "Ratchet" };
    juce::TextButton insert { "Insert note" }, remove { "Delete event" };
    bool loadingEvent = false;
    void loadSelected();
    void applyEventEdit();
    uint32_t fieldsTick() const;
    void setListMode (bool on);
    void openJobs();
    void updatePlayhead();
    juce::VBlankAttachment vblank { this, [this] { if (isShowing() && ! listMode) updatePlayhead(); } };   // the playhead moves with the display
};

// The SY77's edit jobs for the track or pattern being edited (opened from the Track tab).
class JobsPanel : public juce::Component
{
public:
    explicit JobsPanel (TrackEditView& owner);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    TrackEditView& owner;
    juce::ComboBox job, choice;
    juce::Label jobL { {}, "Job" }, fromL { {}, "From bar" }, toL { {}, "To bar" }, p1L, p2L, p3L, choiceL, jobHelp, heading;
    ui::InfoButton jobInfo;                       // what the chosen job does (hover / click)
    juce::Slider from, to, p1, p2, p3;
    juce::ToggleButton t1, t2, t3;
    juce::TextButton apply { "Apply job" }, close { "Close" };
    void configure();
    void run();
};

// ---------------------------------------------------------------- patterns and the pattern track
class PatternsView : public juce::Component, private juce::ListBoxModel, private juce::Timer
{
public:
    PatternsView (EvenkeelProcessor& p, std::function<void (int)> editTarget);
    void refresh();
    void showClip (int clip);                     // edit a clip (its part's) instead of the 99 patterns; -1 back to them
    void tick();                                  // the play position (the grid's playing step)
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    EvenkeelProcessor& proc;
    std::function<void (int)> openEditor;
    int lastSerial = -1, lastVoiceKey = -1, clipId = -1;
    const void* lastDisk = nullptr;
    struct ChainModel : juce::ListBoxModel
    {
        PatternsView* v = nullptr;
        int getNumRows() override;
        void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
        juce::String getNameForRow (int row) override;
        void selectedRowsChanged (int) override;
    } chainModel;
    struct GridView : juce::Viewport            // repaints the grid's sticky names and header as it scrolls
    {
        void visibleAreaChanged (const juce::Rectangle<int>&) override { if (auto* c = getViewedComponent()) c->repaint(); }
    } gridView;
    PatternGrid grid;
    juce::ListBox patterns, chain;
    std::vector<int> shown;                       // the pattern numbers the list shows (all, or those in use)
    int getNumRows() override { return (int) shown.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    juce::String getNameForRow (int row) override;
    void selectedRowsChanged (int row) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void returnKeyPressed (int row) override;
    int selected() const;
    void selectPattern (int n);
    void rebuildShown();
    juce::String patternLine (int n, bool withNumber = true) const;
    juce::String chainLine (int row) const;
    void loadPattern();
    void showPlayState();                       // the pattern's own Play: lit while it plays
    void timerCallback() override;
    void loadStep();                              // the inspector: the selected step's velocity, chance, ratchet
    void editStep (const std::function<void (evk::TrackEvent&)>& f, const juce::String& what);
    void editChain (const std::function<void (std::vector<evk::ChainStep>&, int&)>& f, const juce::String& what);

    juce::Label modeLine, heading, chainHeading, chainSummary, chainEmpty, patTitle,
                lenH { {}, "Length" }, copyH { {}, "Copy" }, getH { {}, "From the song" }, putH { {}, "Into the song" };
    ui::InfoButton about;
    juce::ToggleButton inUseOnly { "In use only" };
    juce::TextEditor name;
    juce::Slider bars, beats, copyTo, getTrack, getFrom, getTo, putTrack, putBar, times, stepVel, stepChance, stepRatchet;
    juce::ComboBox stepCond;
    juce::Label stepCondL { {}, "Condition" };
    juce::ComboBox patChannel, patVoice;              // where the patterns play: the pattern track's channel, and its part's voice
    juce::Label patChannelL { {}, "Channel" }, patVoiceL { {}, "Voice" }, patStatus;
    juce::TextButton stepLocks { "Locks..." };
    juce::ComboBox unit, stepSize, addRowBox;
    juce::Label barsL { {}, "Bars" }, beatsL { {}, "Beats per bar" }, unitL { {}, "Beat" }, copyToL { {}, "To pattern" },
                getTrackL { {}, "Track" }, getFromL { {}, "From bar" }, getToL { {}, "To bar" }, putTrackL { {}, "Track" }, putBarL { {}, "At bar" },
                timesL { {}, "Times" }, nameL { {}, "Name" }, stepSizeL { {}, "Step" }, addRowL { {}, "Add row" },
                stepVelL { {}, "Velocity" }, stepChanceL { {}, "Chance" }, stepRatchetL { {}, "Ratchet" }, stepInfo;
    juce::TextButton play { "Play pattern" }, edit { "Open in piano roll" }, copy { "Copy" }, get { "Get bars" }, put { "Put pattern" },
                     clear { "Clear" }, setLength { "Set length" }, removeRow { "Remove row" }, starter { "Starter..." },
                     randomize { "Randomize..." }, humanize { "Humanize..." };
    void randomizeMenu();
    juce::TextButton addPlay { "Add pattern" }, addBegin { "Repeat start" }, addEnd { "Repeat end" }, removeStep { "Remove" },
                     up { "Move up" }, down { "Move down" }, songMode { "Back to the song" };
    bool loading = false;
};

// ---------------------------------------------------------------- Euclidean lanes
class LaneRing;
class LanesView : public juce::Component
{
public:
    explicit LanesView (EvenkeelProcessor& p, bool embedded = false);   // embedded: in Clockwork (its play and print controls are Clockwork's)
    ~LanesView() override;
    void refresh();
    void tick (bool reduceMotion);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    EvenkeelProcessor& proc;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    struct Lane
    {
        juce::ToggleButton on;
        juce::Slider steps, pulses, rot, note, vel, acc, gate, ch;
        juce::ComboBox div;
        std::unique_ptr<LaneRing> ring;
        std::vector<std::unique_ptr<SA>> sa;
        std::unique_ptr<CA> ca;
        std::unique_ptr<BA> ba;
    };
    std::array<Lane, EvenkeelProcessor::kLanes> lanes;
    juce::Component rows;
    juce::Viewport rowsView;
    juce::ComboBox run;
    std::unique_ptr<CA> runAttach;
    juce::Label runL { {}, "Lanes play" }, info, headers;
    ui::InfoButton about;                         // what the lanes do (hover / click)
    juce::Slider printBars, printAt;
    juce::ComboBox printTo;
    juce::Label printBarsL { {}, "Bars" }, printToL { {}, "Print into" }, printAtL { {}, "At bar" };
    juce::TextButton print { "Print" };
    std::vector<std::pair<int, juce::String>> headerX;
    bool embedded = false;
};
