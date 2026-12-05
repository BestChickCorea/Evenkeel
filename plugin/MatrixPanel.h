// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the "Mod matrix" edit job: eight routes per voice, each a source (LFO, envelope, velocity, a wheel or
// pedal, the Perform tab's macros and XY pad ...) moving a destination (pitch, an operator's level, the filter ...) by
// an amount, through a curve and with an optional lag. Below the routes: the matrix's own tempo-synced LFOs (3 and 4)
// and two 16-step lanes. Beyond the SY77: it travels in sessions and in a small file beside a saved disk, not in SY77
// files or SysEx.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// 16 bars, -100..+100: drag to draw; arrow keys pick a step (left/right) and change it (up/down, Shift fine).
class StepEditor : public juce::Component
{
public:
    StepEditor();
    void setSteps (const std::array<int, evk::StepLane::kSteps>& s, int length);
    const std::array<int, evk::StepLane::kSteps>& getSteps() const { return steps; }
    void setPlayStep (int step) { if (step != play) { play = step; repaint(); } }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    std::function<void (const std::array<int, evk::StepLane::kSteps>&)> onChange;
private:
    void setAt (juce::Point<float> p);
    void announce();
    std::array<int, evk::StepLane::kSteps> steps {};
    int length = 16, selected = 0, play = -1;
};

class MatrixPanel : public juce::Component, private juce::Timer
{
public:
    explicit MatrixPanel (EvenkeelProcessor& p);
    enum class Section { Routes, TempoLfos, StepLanes };    // the Modulation pages: one part of the matrix each
    void setSection (Section s);
    void refresh();                    // the voice (or its matrix) changed
    void resized() override;
    void paint (juce::Graphics&) override;
    int preferredHeight() const;

private:
    struct Row
    {
        juce::Label number, range, curveL, lagL;
        juce::ComboBox source, dest, element, op, curve;
        juce::Slider amount { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        juce::Slider lag { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    };
    struct LfoRow
    {
        juce::Label name, used;
        juce::ComboBox division, shape;
        juce::ToggleButton retrigger { "Restart with each note" };
    };
    struct LaneRow
    {
        juce::Label name, lengthL, used;
        juce::Slider length { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
        juce::ComboBox division;
        juce::ToggleButton glide { "Glide" };
        juce::TextButton clear { "Clear" }, random { "Randomize" };
        StepEditor steps;
    };
    void timerCallback() override;
    void changed (int slot);          // a control of route `slot` moved: store it
    void lfoChanged (int which);
    void laneChanged (int which, int tag);
    void refreshRow (int slot, const evk::ModSlot& s, const evk::Voice& v);
    EvenkeelProcessor& proc;
    juce::Label intro, heads[6], lfoHead, laneHead;
    juce::OwnedArray<Row> rows;
    std::array<LfoRow, 2> lfos;
    std::array<LaneRow, 2> lanes;
    juce::TextButton clearAll { "Clear all routes" }, presets { "Load a ready-made matrix..." }, randomize { "Randomize..." };
    juce::Label presetNote;           // what the last ready-made matrix does
    juce::Label filterWarn;           // routes to the filter on a voice whose filters are off or wide open
    void showPresets();
    bool updating = false;
    Section section = Section::Routes;
    juce::String usedBy (int source) const;       // "Used by route 3 (Pitch)" or a hint
    juce::Random rng;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MatrixPanel)
};
