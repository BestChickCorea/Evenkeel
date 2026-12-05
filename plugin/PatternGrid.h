// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the step grid on the Patterns tab: a pattern's notes as rows (drum sounds or pitches) by steps. Click a
// cell to turn it on or off, drag to paint several (one undo step), right-click or Shift-click to select a step
// without changing it. The selected step's velocity, chance and ratchet are set beside the grid. Keyboard: the arrows
// move the selection, Space turns a step on or off, Delete turns it off.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>
#include <set>
#include "PluginProcessor.h"

class PatternGrid : public juce::Component
{
public:
    explicit PatternGrid (EvenkeelProcessor& p);
    ~PatternGrid() override;
    void setPattern (int n);                 // 1-99
    int getPattern() const { return pattern; }
    void setStepTicks (int t);               // clocks per step (24 = 1/16)
    int getStepTicks() const { return stepTicks; }
    void refresh();                          // the sequence or the voice changed
    void setPlayTick (double t);             // the pattern's play position, or -1
    void addRow (int note);
    void voiceChanged();
    void reset();                            // another disk or song: forget the rows added by hand                     // the playing voice changed: empty patterns get its starting rows
    void removeRow (int note);               // its notes go too (one undo step)
    std::vector<int> rows() const;           // top to bottom
    juce::String rowName (int note) const;   // "C1 Kick 1" on a drum voice, "C3" otherwise
    // On a drum voice, the key that plays the sound a General MIDI drum key names (36 kick, 38 snare, 39 clap, 42 closed
    // hi-hat, 46 open hi-hat, 49 crash), found by the kit's sound names; the key itself when nothing matches or not drums.
    int kitKeyFor (int gmKey) const;
    void fitTo (int viewWidth, int viewHeight);   // sizes the grid for a viewport of that size
    int steps() const;
    // the selected step: its row's note, and the step index
    int selNote = -1, selStep = 0;
    int newVelocity = 100;
    std::function<void()> onSelectionChanged;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    static constexpr int labelW = 120, headH = 22, rowH = 26;
    const evk::Voice* patternVoice() const;   // the voice playing the patterns (the pattern track's part), or the selected one
private:
    const evk::Pattern* pat() const;
    juce::Rectangle<int> viewArea() const;   // the part showing in the viewport (for the sticky labels and header)
    bool cellAt (juce::Point<int> p, int& note, int& step) const;
    bool isOn (int note, int step, bool* onGrid = nullptr) const;
    void commit (const std::vector<std::pair<int, int>>& cells, bool on, const juce::String& what);
    void select (int note, int step, bool speak);
    void announce();
    EvenkeelProcessor& proc;
    int pattern = 1, stepTicks = 24, cellW = 24;
    double playTick = -1;
    std::map<int, std::set<int>> extraRows;  // rows added by hand, per pattern
    std::map<int, std::set<int>> startRows;  // the starting set, shown while a pattern has no notes
    // a drag in progress
    bool painting = false, paintOn = true;
    std::vector<std::pair<int, int>> painted;
    juce::Point<int> lastDrag;
    int auditioning = -1;
};
