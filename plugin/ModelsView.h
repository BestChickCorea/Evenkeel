// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Models tab: eight small synths (a plucked string, a tonewheel organ, struck modes, a scanned string, a
// formant voice, analog oscillators, a wave morph and a synth drum) that can take the place of any FM operator's sine, as a carrier or a modulator, or of a sample
// element's wave. Each has its own tab: a picture of what it's doing, its settings and ready-made starting points.
// They are Evenkeel's own additions: kept with the voice's mod matrix, and silent in "Original only".
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "../core/Models.h"

// What the selected model is doing: a drawing of the thing itself, and the sound it makes (rendered from the engine)
class ModelPicture : public juce::Component
{
public:
    void set (const evk::ModelSlot& s, bool live);
    void paint (juce::Graphics&) override;
private:
    void drawThing (juce::Graphics&, juce::Rectangle<float>);
    evk::ModelSlot slot;
    bool live = false;
    std::vector<float> env, cycle;              // the sound: its envelope over 1.5 s, and a few cycles of it at the start
};

class ModelsView : public juce::Component, private juce::Timer
{
public:
    explicit ModelsView (EvenkeelProcessor& p);
    ~ModelsView() override;
    void refresh();                              // the voice or its data changed
    void resized() override;
    void paint (juce::Graphics&) override;
    void showEngine (int type);                  // (tests) 1-5
    void sync();                                 // catch up with the voice and its edits (the timer does it while showing)
private:
    struct EngineBar : public juce::TabbedButtonBar
    {
        EngineBar() : juce::TabbedButtonBar (juce::TabbedButtonBar::TabsAtTop) {}
        std::function<void (int)> onChange;
        void currentTabChanged (int i, const juce::String&) override { if (onChange) onChange (i); }
    };
    void timerCallback() override;
    const evk::Voice* voice() const;
    evk::ModelSlot shown() const;                // what the controls show: the slot's own model, or this tab's draft
    bool slotUsesEngine() const;
    void buildControls();
    void updateControls();
    void updateWhere();
    void change (const evk::ModelSlot& s, const juce::String& what, int tag);
    void assign (bool on);
    void choose (int element, int slot);
    EvenkeelProcessor& proc;
    juce::Label title, voiceLine, whereHead, help, status, presetL;
    ui::InfoButton about;
    juce::OwnedArray<juce::TextButton> elementButtons, slotButtons;
    EngineBar engines;
    juce::TextButton use, off, play { "Play C3" };
    juce::ComboBox presets;
    ModelPicture picture;
    struct Control
    {
        int param = 0;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ComboBox> combo;
        juce::Label name, value;
    };
    juce::OwnedArray<Control> controls;
    juce::Component controlArea;
    int element = 0, slot = 0, engine = 1;
    std::array<evk::ModelSlot, evk::kModelTypes + 1> draft {};
    int seenSerial = -1, seenVoice = -2, seenBank = -2;
    bool updating = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModelsView)
};
