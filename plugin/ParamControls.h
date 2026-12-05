// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - one editable control (knob, bar or menu) bound to a core voice parameter.
// Mouse: drag, wheel, double-click resets to the disk value, right-click for MIDI learn.
// Keyboard: arrows (Shift = 10x), Home/End, Shift+F10 or the context-menu key opens the same menu.
// Screen readers hear the name and the value in real units ("Filter 1 cutoff, 2.40 kHz").
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"

class ParamControl : public juce::Component
{
public:
    ParamControl (EvenkeelProcessor& p, int paramIndex, int width = preferredWidth);
    ~ParamControl() override;
    void setStyle (bool sliders);                 // knobs (default) or horizontal bars
    void refreshFromVoice();                      // after a voice/element change: reset target, learn label
    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    int paramIndex() const { return index; }
    static constexpr int preferredWidth = 64, preferredHeight = 80;
    int widthWanted() const { return boxWidth; }
    bool wantsWide() const;                      // a menu whose choices don't fit one cell

private:
    class Knob : public juce::Slider
    {
    public:
        explicit Knob (ParamControl& o) : owner (o) {}
        void mouseDown (const juce::MouseEvent& e) override;
        bool keyPressed (const juce::KeyPress& k) override;
        ParamControl& owner;
    };
    class Menu : public juce::ComboBox
    {
    public:
        explicit Menu (ParamControl& o) : owner (o) {}
        void mouseDown (const juce::MouseEvent& e) override;
        bool keyPressed (const juce::KeyPress& k) override;
        ParamControl& owner;
    };
    void showMenu();
    void updateName();

    EvenkeelProcessor& proc;
    const int index;
    const evk::ParamDef& def;
    const bool isChoice;
    Knob knob { *this };
    Menu menu { *this };
    juce::Label name;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sliderAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> comboAttach;
    bool sliderStyle = false;
    int boxWidth = preferredWidth;
    bool cardNames = false;
    friend class Knob;
    friend class Menu;
};
