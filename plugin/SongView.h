// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the "Song" view: transport, multi selection, and one row per song track (voice, mute, solo).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "MasterView.h"
#include "Theme.h"
#include "ParamControls.h"
#include "SeqViews.h"

class ActivityLed : public juce::Component
{
public:
    ActivityLed() { setAccessible (false); }
    void setLevel (float l) { if (std::abs (l - level) > 0.02f) { level = l; repaint(); } }
    void paint (juce::Graphics& g) override;
private:
    float level = 0.0f;
};

class TrackRow : public juce::Component
{
public:
    TrackRow (EvenkeelProcessor& p, int trackNumber, std::function<void (int)> onEdit);   // 0-14, or 15 = the pattern track
    void refresh();                       // voice choice + status from the processor
    void resized() override;
    void paint (juce::Graphics&) override;
    void setActivity (float a) { led.setLevel (reduceMotion ? 0.0f : a); }
    bool reduceMotion = false;
    int track;
    int part() const { return track == 15 ? (proc.getSequence().channel[15] & 15) : track; }   // the multi part it plays
private:
    EvenkeelProcessor& proc;
    juce::Label name, status;
    juce::ComboBox voice;
    juce::ToggleButton mute { "Mute" }, solo { "Solo" };
    juce::TextButton edit { "Edit" };
    juce::Label notes;
    ActivityLed led;
};

// One part of the selected multi: its voice, volume, tuning, note shift, static pan and output groups.
class PartRow : public juce::Component
{
public:
    PartRow (EvenkeelProcessor& p, int part);
    void refresh();
    void setStyle (bool sliders);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    EvenkeelProcessor& proc;
    int part;
    juce::Label name;
    std::vector<std::unique_ptr<ParamControl>> controls;
};

// The transport, always in the top bar: rewind, play/stop, record, loop, and where the song is.
class TransportBar : public juce::Component
{
public:
    explicit TransportBar (EvenkeelProcessor& p);
    void togglePlay();
    void toggleRecord();
    void tick();                          // ~30 Hz from the editor
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void()> onRecordStateChanged;
private:
    EvenkeelProcessor& proc;
    juce::TextButton rewindButton { "Rewind" }, playButton { "Play" }, recordButton { "Record" };
    juce::ToggleButton loop { "Loop" }, original { "Original only" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> originalA;
    juce::Label position, target;
    juce::String lastPosition, lastTarget;
    bool wasPlaying = false, wasRecording = false;
public:
    StereoMeter meter;                    // the master's level, always in sight (click: the Mixer, where the master is)
};

// The Multi tab: which multi, what incoming MIDI plays, then every part and the multi's effects, one scrolling page.
class MultiView : public juce::Component
{
public:
    explicit MultiView (EvenkeelProcessor& p);
    ~MultiView() override;
    void rebuild();                       // after a disk loads
    void refresh();
    void setControlStyle (bool sliders);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    EvenkeelProcessor& proc;
    bool sliders = false;
    juce::ComboBox multi, midiMode;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> midiModeAttach;
    juce::Label multiLabel { {}, "Multi" }, midiLabel { {}, "Incoming MIDI" }, info, empty, partsHeading { {}, "Parts" }, fxHeading { {}, "Effects" };
    ui::InfoButton about;                         // what the parts do (hover / click)
    juce::TextButton revertMulti { "Revert multi" };
    juce::Viewport view;
    juce::Component holder;
    juce::OwnedArray<PartRow> partRows;
    std::vector<std::unique_ptr<ParamControl>> fxControls;
    juce::OwnedArray<juce::Label> fxHeadings;
    std::vector<std::pair<juce::Label*, std::vector<ParamControl*>>> fxSections;
    int layoutHolder (int width);
};

// The Song tab: record settings and the 15 tracks plus the pattern track.
// The song as blocks: a row per part with its blocks (a clip's copies share a colour) and its recorded notes (grey),
// the pattern track's chain, the sections along the top, and where the song is. Blocks: drag to move (to another bar
// or part), drag the right edge to stretch, Alt-drag to copy, double-click an empty spot to place one, right-click for
// more. Sections: right-click to rename, duplicate, move or delete one with everything in it. Keys: arrows move the
// selected block (Shift: length), Delete removes it, D duplicates it after itself, U makes its clip unique, Tab next.
class SongGrid : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit SongGrid (EvenkeelProcessor& p) : proc (p) { setTitle ("Song blocks"); setWantsKeyboardFocus (true); }
    void refresh();                          // after the song changes
    void tick();                             // the playhead
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    int widthFor (int barW) const;
    std::function<void (int)> onOpenClip;        // a block double-clicked: edit its clip
    static constexpr int kRowH = 22, kHeadW = 120, kTop = 40;
private:
    EvenkeelProcessor& proc;
    struct Box { int row, from, bars; juce::String name; int colour; bool tape; int block; int track = -1; };
    std::vector<Box> boxes;
    std::vector<std::pair<juce::String, std::pair<int, int>>> sections;
    int bars = 0, barW = 14;
    float lastHead = -1;
    int selBlock = -1, selSection = -1;
    enum class Drag { None, Move, Stretch, Copy, Seek } drag = Drag::None;
    // the playhead: grabbed by the bar numbers or the line itself, and dragged to move the song there
    double tickAt (int x, bool exact) const;
    bool onHead (juce::Point<int> p) const;
    juce::Point<int> downAt;
    int dBars = 0, dRows = 0;
    int barAt (int x) const { return 1 + juce::jmax (0, (x - kHeadW) / juce::jmax (1, barW)); }
    int rowAt (int y) const { return (y - kTop) / kRowH; }
    int boxAt (juce::Point<int> p) const;    // index into boxes, -1
    int sectionAt (juce::Point<int> p) const;
    void edit (const std::function<void (evk::Sequence&)>& change, const juce::String& what);
    void placeBlock (int part, int bar);     // the menu for an empty spot
    void blockMenu (int block);
    void sectionMenu (int section, int bar);
    void announce (const juce::String& s);
    juce::String describe (int block) const;
};

// Automation: lanes that draw a control's value over the song (a part's volume, expression, mod wheel, breath or foot
// controller; a macro or the pad; an FX bus's return, a send into it, a slot's mix or main controls). Click in a lane
// to add a point, drag one to move it, double-click (or right-click) one to remove it. Keys: Tab picks a lane, [ and ]
// a point, arrows move it (left / right by a 1/16, up / down by 5%), A adds one at the song position, Delete removes it.
class AutomationView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit AutomationView (EvenkeelProcessor& p) : proc (p) { setTitle ("Automation"); setWantsKeyboardFocus (true); }
    void refresh();
    void tick();
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    int heightFor() const;
    void addLaneMenu (juce::Component* near);
    static juce::String laneName (const EvenkeelProcessor& p, const std::string& target);
    static constexpr int kHeadW = 120, kTop = 40, kLaneH = 72;
private:
    EvenkeelProcessor& proc;
    int bars = 8, barW = 14, selLane = -1, selPoint = -1;
    float lastHead = -1;
    bool dragging = false;
    std::vector<evk::AutoPoint> dragPts;          // the lane being dragged, as it will be
    int laneAt (int y) const { return y < kTop ? -1 : (y - kTop) / kLaneH; }
    int xOf (double tick) const;
    double tickAt (int x) const;
    bool seeking = false;                         // dragging the playhead (by the bar numbers or the line)
    bool onHead (juce::Point<int> p) const;
    float valueAt (int lane, int y) const;
    int yOf (int lane, float v) const;
    int pointAt (int lane, juce::Point<int> p) const;
    void commit (int lane, std::vector<evk::AutoPoint> pts, const juce::String& what);
    void announce (const juce::String& s);
    juce::String describe (int lane) const;
};

// One part on its own (Caustic's per-machine view): its clips, and the one picked open in the step grid (with its
// tools: step length, velocity, chance, ratchets, conditions, locks, starters, randomize) or in the piano roll / event
// list (with the edit jobs). "Loop clip" plays it on a loop, and recording records into it.
class PartView : public juce::Component
{
public:
    explicit PartView (EvenkeelProcessor& p);
    void showPart (int part);                    // its first clip
    void showClip (int clip);                    // that clip, on its part
    void showTarget (int target);                // the piano roll on a pattern (100 + n) or a track (0-14)
    void refresh();                              // after the song changed
    void tick();
    void resized() override;
    void paint (juce::Graphics&) override;
    int getPart() const { return part; }
private:
    void fillClips();
    void setNotesMode (bool notes);
    EvenkeelProcessor& proc;
    int part = 0, clip = -1, lastSerial = -1;
    bool notesMode = false;
    juce::Label partL { {}, "Part" }, clipL { {}, "Clip" }, info;
    juce::ComboBox partBox, voiceBox, clipBox;
    juce::TextButton newClip { "New clip..." }, stepsButton { "Step grid" }, rollButton { "Piano roll" };
    PatternsView steps;
    TrackEditView notes;
};

class SongView : public juce::Component
{
public:
    explicit SongView (EvenkeelProcessor& p);
    ~SongView() override;
    void rebuild();                       // after a disk loads
    void refresh();                       // after multi / voice / sequence changes
    void tick (bool reduceMotion);        // ~30 Hz from the editor
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void (int)> onEditTrack;     // 0-14
    std::function<void()> onShowPatterns, onGenerate;
    void showBlocksView() { setShowBlocks (true); }
    void showClip (int clip) { partView.showClip (clip); setShowBlocks (false); }
    void showTarget (int target) { partView.showTarget (target); setShowBlocks (false); }
private:
    EvenkeelProcessor& proc;
    RecordBar recordBar;
    juce::TextButton generate { "Generate a song..." };
    juce::TextButton showBlocks { "Song" }, showTracks { "Pattern" }, showAuto { "Automation" }, addLane { "Add lane..." };
    juce::Viewport gridView, autoView;
    SongGrid grid { proc };
    AutomationView automation { proc };
    int viewMode = 0;                             // 0 song, 1 part, 2 automation
    void setView (int mode);
    PartView partView { proc };
    bool blocksShown = true;
    void setShowBlocks (bool b);
    juce::Label info, empty, heading { {}, "Song" };
    ui::InfoButton about;                         // how tracks, parts and voices relate (hover / click)
    juce::Viewport rowsView;
    juce::Component rowsHolder;
    juce::OwnedArray<TrackRow> rows;
    int lastSeqSerial = -1;
};
