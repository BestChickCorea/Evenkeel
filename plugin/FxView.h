// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the FX tab: six send buses side by side (an Evenkeel addition, separate from the original synth's own
// effects). Each bus is a chain of three slots; a slot shows its effect's three main controls and its mix, and "Edit"
// opens every control with the presets. Below: the FX section's own two Tempo LFOs and two step lanes, and a table of
// what moves what (macros, pad, those LFOs and lanes, mod wheel, aftertouch onto any slot control, mix, return or send).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "MatrixPanel.h"
#include "Theme.h"

class FxView : public juce::Component, private juce::Timer
{
public:
    explicit FxView (EvenkeelProcessor& p);
    ~FxView() override;
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();                                  // after a session loads: types, movers, routes
    void openEditor (int bus, int slot);
    std::function<void()> onShowMixer;
private:
    void timerCallback() override;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    // a knob on one slot control (its parameter holds 0..1 of the control's travel; the text is in the control's units)
    struct ValueKnob
    {
        juce::Slider s { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
        juce::Label name;
        std::unique_ptr<SA> att;
    };
    void bindValue (ValueKnob& k, int bus, int slot, int index, bool withText);   // index 20: the slot's mix

    struct Slot : public juce::Component
    {
        Slot (FxView& owner, int bus, int slot);
        void sync();                                 // the type changed somewhere: rebind
        void resized() override;
        void paint (juce::Graphics&) override;
        FxView& v;
        int bus, slot, shownType = -1;
        juce::ComboBox type;
        juce::TextButton edit { "Edit" };
        std::array<ValueKnob, 4> knobs;              // the three main controls, then the mix
    };
    struct Meter : public juce::Component
    {
        float level = 0;
        void set (float l) { if (std::abs (l - level) > 0.004f) { level = l; repaint(); } }
        void paint (juce::Graphics&) override;
    };
    struct Bus : public juce::Component
    {
        Bus (FxView& owner, int bus);
        void sync();
        void resized() override;
        void paint (juce::Graphics&) override;
        FxView& v;
        int bus;
        juce::Label name, note;
        Meter meter;
        juce::ToggleButton mute { "Mute" }, insert { "Insert" };
        std::unique_ptr<BA> muteA;
        juce::OwnedArray<Slot> slots;
        juce::Label retL { {}, "Return" }, intoL { {}, "Into" };
        juce::Slider ret { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                     intoAmt { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        std::unique_ptr<SA> retA, intoAmtA;
        juce::ComboBox into;
    };

    // every control of one slot, over the tab
    struct Editor : public juce::Component
    {
        explicit Editor (FxView& owner);
        void open (int bus, int slot);
        void build();
        void sync();
        void resized() override;
        void paint (juce::Graphics&) override;
        bool keyPressed (const juce::KeyPress&) override;
        void mouseDown (const juce::MouseEvent&) override;
        juce::Rectangle<int> box() const;
        FxView& v;
        int bus = 0, slot = 0, shownType = -1;
        juce::Label title, desc;
        juce::TextButton presets { "Presets..." }, close { "Close" };
        juce::OwnedArray<ValueKnob> knobs;           // continuous controls (and the mix, last)
        juce::OwnedArray<juce::ComboBox> choices;    // choice controls
        juce::OwnedArray<juce::Label> choiceNames;
        juce::OwnedArray<juce::ToggleButton> toggles;
        std::vector<std::pair<int, int>> order;      // (kind 0 knob / 1 choice / 2 toggle, index) per control, in order
        std::vector<int> controlOf;                  // the control index each knob / choice / toggle shows
        std::vector<int> knobControl, choiceControl, toggleControl;
    };

    void moversChanged (const evk::ModMatrix& m);
    void syncMovers();
    void syncRoutes();
    void showTargetMenu (int route);

    EvenkeelProcessor& proc;
    juce::Label title, help;
    juce::TextButton toMixer { "Sends: Mixer tab >" };
    juce::Viewport view;
    juce::Component holder;
    juce::OwnedArray<Bus> buses;

    // the FX section's movers and the modulation table
    juce::Label moversH { {}, "FX LFOs and lanes" }, routesH { {}, "What moves what" }, moversHelp, routesHelp;
    struct LfoRow { juce::Label name; juce::ComboBox div, shape; juce::ToggleButton retrig { "Restart on play" }; };
    struct LaneRow { juce::Label name; juce::ComboBox div, length; juce::ToggleButton glide { "Glide" }; StepEditor steps; };
    std::array<LfoRow, 2> lfos;
    std::array<LaneRow, 2> lanes;
    struct RouteRow { juce::ComboBox source; juce::TextButton target; juce::Slider amount { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight }; };
    std::array<RouteRow, EvenkeelProcessor::kFxRoutes> routes;

    Editor editor { *this };
    int seenMacros = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FxView)
};
