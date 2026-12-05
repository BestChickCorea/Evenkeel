// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Humanize settings in a call-out: timing, velocity and length amounts, the feel (ahead of or behind the
// beat), New take (another seed), and, for a pattern or clip, Apply (write this take into its notes).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../core/Sequence.h"
#include "Theme.h"

class HumanizePanel : public juce::Component
{
public:
    struct Hooks
    {
        std::function<evk::Humanize()> get;
        std::function<void (const evk::Humanize&)> set;
        std::function<bool()> apply;                 // nullptr: no Apply button
    };
    HumanizePanel (const juce::String& what, Hooks h) : hooks (std::move (h))
    {
        using namespace juce;
        setTitle ("Humanize " + what);
        heading.setText ("Humanize " + what, dontSendNotification);
        heading.setFont (ui::sans (13.5f, true));
        help.setText ("Loosens notes on the grid the way a player would: the timing drifts a little ahead and behind over a "
                      "phrase (notes together stay together, fast runs stay even), strong beats are played harder, lengths "
                      "vary. The notes themselves don't change, and it plays the same way each time; New take plays it another way.",
                      dontSendNotification);
        help.setFont (ui::sans (12.0f));
        help.setColour (Label::textColourId, ui::muted);
        help.setJustificationType (Justification::topLeft);
        const char* names[4] = { "Timing", "Velocity", "Length", "Feel" };
        for (int i = 0; i < 4; ++i)
        {
            auto& s = sliders[(size_t) i];
            s.setSliderStyle (Slider::LinearHorizontal);
            s.setTextBoxStyle (Slider::TextBoxRight, false, 86, 22);
            s.setRange (i == 3 ? -50 : 0, i == 3 ? 50 : 100, 1);
            s.setTitle (String (names[i]));
            s.setWantsKeyboardFocus (true);
            labels[(size_t) i].setText (names[i], dontSendNotification);
            labels[(size_t) i].setFont (ui::sans (12.0f, true));
            labels[(size_t) i].setColour (Label::textColourId, ui::muted);
            s.onValueChange = [this] { if (! loading) push(); };
            addAndMakeVisible (s);
            addAndMakeVisible (labels[(size_t) i]);
        }
        sliders[0].setTextValueSuffix ("%"); sliders[1].setTextValueSuffix ("%"); sliders[2].setTextValueSuffix ("%");
        sliders[3].textFromValueFunction = [] (double v) { return v == 0 ? String ("on the beat") : v < 0 ? String (-(int) v) + " ahead" : String ((int) v) + " behind"; };
        sliders[3].valueFromTextFunction = [] (const String& t) { const double v = t.getDoubleValue(); return t.containsIgnoreCase ("ahead") ? -std::abs (v) : v; };
        sliders[3].setTooltip ("Ahead of the beat (pushing), on it, or behind it (laid back)");
        sliders[0].setTooltip ("How far the timing drifts (at 100, about 40 ms at 120 bpm for notes on their own; less in fast runs)");
        sliders[1].setTooltip ("How much strong and weak beats differ, and how much the velocity wanders");
        sliders[2].setTooltip ("How much note lengths vary");
        take.setButtonText ("New take");
        take.setTitle ("New take: the same amounts, played another way");
        take.onClick = [this] { auto h = hooks.get(); h.seed = (uint16_t) (1 + (h.seed % 998)); hooks.set (h); load(); say ("Take " + juce::String (h.seed)); };
        apply.setButtonText ("Apply to the notes");
        apply.setTitle ("Apply: write this take into the notes, and set humanize back to none");
        apply.onClick = [this] { if (hooks.apply && hooks.apply()) { load(); say ("Applied: the notes now carry it"); } };
        for (auto* c : std::initializer_list<juce::Component*> { &heading, &help, &take }) addAndMakeVisible (c);
        if (hooks.apply) addAndMakeVisible (apply);
        load();
        setSize (420, 290);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        heading.setBounds (r.removeFromTop (22));
        help.setBounds (r.removeFromTop (62));
        for (int i = 0; i < 4; ++i)
        {
            auto row = r.removeFromTop (34);
            labels[(size_t) i].setBounds (row.removeFromLeft (70));
            sliders[(size_t) i].setBounds (row.reduced (0, 4));
        }
        r.removeFromTop (8);
        auto b = r.removeFromTop (30);
        take.setBounds (b.removeFromLeft (110));
        b.removeFromLeft (8);
        if (hooks.apply) apply.setBounds (b.removeFromLeft (170));
    }
    void paint (juce::Graphics& g) override { g.fillAll (ui::panel); }
private:
    Hooks hooks;
    juce::Label heading, help;
    std::array<juce::Slider, 4> sliders;
    std::array<juce::Label, 4> labels;
    juce::TextButton take, apply;
    bool loading = false;
    void load()
    {
        const auto h = hooks.get();
        loading = true;
        sliders[0].setValue (h.timing, juce::dontSendNotification);
        sliders[1].setValue (h.velocity, juce::dontSendNotification);
        sliders[2].setValue (h.length, juce::dontSendNotification);
        sliders[3].setValue (h.feel, juce::dontSendNotification);
        loading = false;
        apply.setEnabled (h.any());
    }
    void push()
    {
        auto h = hooks.get();
        h.timing = (uint8_t) juce::roundToInt (sliders[0].getValue());
        h.velocity = (uint8_t) juce::roundToInt (sliders[1].getValue());
        h.length = (uint8_t) juce::roundToInt (sliders[2].getValue());
        h.feel = (int8_t) juce::roundToInt (sliders[3].getValue());
        hooks.set (h);
        apply.setEnabled (h.any());
    }
    static void say (const juce::String& t) { juce::AccessibilityHandler::postAnnouncement (t, juce::AccessibilityHandler::AnnouncementPriority::medium); }
};
