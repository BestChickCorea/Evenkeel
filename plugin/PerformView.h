// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Perform tab: four macro knobs and an XY pad. They do nothing by themselves: each is a source for the
// selected voice's mod matrix (Edit > Mod matrix), so one knob or one finger on the pad can move several things at once.
// Every control is a plugin parameter (automatable in a DAW) and can be tied to a MIDI controller.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "PanelView.h"

class XYPad : public juce::Component, private juce::Timer
{
public:
    explicit XYPad (EvenkeelProcessor& p);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    void refresh();                              // the parameters moved (automation, MIDI) or the routes changed
    std::function<void (const juce::MouseEvent&)> onRightClick;
    juce::String xRoutes, yRoutes;               // what X and Y move, for the axis labels
private:
    void timerCallback() override;
    void moveTo (float x, float y, bool gesture);
    juce::Point<float> toScreen (float x, float y) const;
    EvenkeelProcessor& proc;
    float x = 0, y = 0;
    bool dragging = false, springing = false;
    std::vector<juce::Point<float>> trail;
};

class PerformView : public juce::Component, private juce::Timer
{
public:
    explicit PerformView (EvenkeelProcessor& p);
    ~PerformView() override;
    void refresh();                              // the voice or its matrix changed
    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;   // right-click on a macro: MIDI learn
    std::function<void()> onOpenMatrix;          // "Edit routes": Edit tab > Mod matrix
    void showPanelPage (bool p) { setPage (p); }
    void tickPanel() { panel.tick(); }                // (tests: what the panel's timer does)
private:
    struct Macro
    {
        juce::Slider knob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
        juce::Label name, routes;
        juce::TextButton assign { "Route to..." };
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    };
    void timerCallback() override;
    void assignMenu (int source, juce::Component* target);
    void learnMenu (int learnIndex, const juce::String& what, juce::Component* target);
    juce::String macroName (int k) const;
    EvenkeelProcessor& proc;
    juce::Label title, voiceLine, help, padTitle;
    ui::InfoButton about;
    XYPad pad;
    juce::Slider padX { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight }, padY { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label padXL { {}, "X" }, padYL { {}, "Y" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> padXAtt, padYAtt;
    juce::TextButton assignX { "Route X to..." }, assignY { "Route Y to..." }, centre { "Centre" }, editRoutes { "Edit routes" };
    juce::ToggleButton spring { "Spring back to the centre when let go" };
    std::array<Macro, 4> macros;
    int seenSerial = -1, seenVoice = -2;
    // the two pages: the four macros and the pad, or the panel you put together
    juce::TextButton showMacros { "Macros and pad" }, showPanel { "Panel" };
    juce::Viewport panelView;
    RigPanel panel;
    bool panelShown = false;
    void setPage (bool panelPage);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PerformView)
};
