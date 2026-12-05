// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - controls that show what's moving them. A slider tied to a parameter with live::attach follows an
// automation lane, a link of the Perform panel or an FX route as it plays: it moves along, draws the stretch it has
// swept lately, and marks where you left it (where it goes back to when nothing moves it any more). Grab it and it's
// yours while you hold it; it isn't changed by being moved, so nothing is saved or undone.
#pragma once
#include "PluginProcessor.h"

namespace live
{
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    // a SliderAttachment that also tells the slider which parameter it shows
    std::unique_ptr<SA> attach (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::Slider& slider);
    // every showing slider under root follows what's moving it (call ~30 times a second)
    void follow (juce::Component& root, const EvenkeelProcessor& p);

}
