// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Clockwork tab: the sequencers that play by themselves, a sub-tab each (Rhythm lanes, Turing
// machine, Grids), so no page needs much scrolling. A sub-tab whose sequencer is playing says so on the tab: a light that
// flashes with its hits (steady with Reduce motion) and "playing" in its name for screen readers. Above the sub-tabs:
// how Clockwork plays (with the sequencer, free running, or off) and Print, which writes the sequencer on show into a
// pattern or track as ordinary notes.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "SeqViews.h"
#include "Theme.h"

namespace clockui { class Page; class SubTab; }

class ClockworkView : public juce::Component
{
public:
    explicit ClockworkView (EvenkeelProcessor& p);
    ~ClockworkView() override;
    void refresh();
    void tick (bool reduceMotion);           // the lights and the pages' playheads (the editor's timer)
    void resized() override;
    void paint (juce::Graphics&) override;
    void showEngine (int engine);
private:
    EvenkeelProcessor& proc;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    juce::ComboBox run;
    std::unique_ptr<CA> runAttach;
    juce::Label runL { {}, "Clockwork plays" }, printBarsL { {}, "Bars" }, printToL { {}, "Print into" }, printAtL { {}, "At bar" };
    juce::Slider printBars, printAt;
    juce::ComboBox printTo;
    juce::TextButton print { "Print" }, humanize { "Humanize..." };
    ui::InfoButton about;
    juce::OwnedArray<clockui::SubTab> tabs;
    juce::OwnedArray<clockui::Page> pages;   // Rhythm lanes, Turing machine, Grids
    int shown = 0;
    std::array<uint32_t, evk::clockwork::NumEngines> seenHits {};
    std::array<float, evk::clockwork::NumEngines> glow {};
    juce::Component* pageFor (int engine);
};
