// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Mixer tab: every part on one page. Its voice, volume, pan, mute and solo, how much goes into each of
// the six FX buses, and a level meter; the keyboard's own sends; and the buses' returns.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "MasterView.h"

// A part's channel compressor (and its sidechain), in a call-out from its Comp button.
class ChannelCompPanel : public juce::Component, private juce::Timer
{
public:
    ChannelCompPanel (EvenkeelProcessor& p, int part);
    void resized() override;
    void paint (juce::Graphics&) override;
    static void show (EvenkeelProcessor& p, int part, juce::Component* near);
private:
    void timerCallback() override;
    EvenkeelProcessor& proc;
    int part;
    juce::Label heading, keyL, keyFL, grL, note;
    juce::ToggleButton on;
    juce::ComboBox key, keyFilter;
    struct Knob { juce::Slider s; juce::Label l; std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> a; };
    std::array<Knob, 5> knobs;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyA, keyFA;
    float gr = 0;
    juce::Rectangle<int> grArea;
};

class MixerView : public juce::Component, private juce::Timer
{
public:
    explicit MixerView (EvenkeelProcessor& p);
    ~MixerView() override;
    void refresh();                              // voices, names, mute / solo
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void()> onShowFx;
    void tickMaster() { master.tick(); }
private:
    void timerCallback() override;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    struct Meter : public juce::Component
    {
        float level = 0;
        void set (float l) { l = std::max (l, level * 0.85f); if (std::abs (l - level) > 0.004f) { level = l; repaint(); } }
        void paint (juce::Graphics&) override;
    };
    struct Row : public juce::Component
    {
        Row (MixerView& owner, int part);         // part -1: the keyboard
        void refresh();
        void resized() override;
        void paint (juce::Graphics&) override;
        MixerView& mv;
        int part;
        juce::Label num, note;
        juce::ComboBox voice;
        juce::Slider vol { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                     pan { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        std::array<juce::Slider, evk::kFxBuses> sends;
        std::unique_ptr<SA> volA, panA;
        std::array<std::unique_ptr<SA>, evk::kFxBuses> sendA;
        juce::ToggleButton mute { "M" }, solo { "S" };
        juce::TextButton comp { "Comp" };          // the part's channel compressor (and its sidechain)
        Meter meter;
    };
    EvenkeelProcessor& proc;
    juce::Label title, help, heads[5];
    std::array<juce::Label, evk::kFxBuses> sendHeads;
    struct View : public juce::Viewport
    {
        std::function<void()> onMove;
        void visibleAreaChanged (const juce::Rectangle<int>&) override { if (onMove) onMove(); }
    };
    View view;
    juce::Rectangle<int> headArea;
    void placeHeads();
    juce::Component holder;
    juce::OwnedArray<Row> rows;                   // the keyboard, then parts 1-16
    juce::Label retH { {}, "Returns" };
    std::array<juce::Label, evk::kFxBuses> retL;
    std::array<juce::Slider, evk::kFxBuses> rets;
    std::array<std::unique_ptr<SA>, evk::kFxBuses> retA;
    juce::TextButton toFx { "FX tab >" }, setAll { "Set all sends..." };
    MasterStrip master { proc };
    juce::Viewport masterView;                    // (scrolls when the window is too short for all of it)
    int seenChains = 0;
    int seen = -1;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerView)
};
