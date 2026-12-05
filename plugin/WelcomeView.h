// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - what the main area shows when no disk is open: open a disk or session, recent files,
// and (standalone) the offer to recover unsaved edits from last time.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include <functional>

class WelcomeView : public juce::Component
{
public:
    explicit WelcomeView (EvenkeelProcessor& p);
    void refresh();
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void()> onOpenDisk, onOpenSession, onRecovered, onNewSong, onGenerate;
    std::function<void (const juce::File&)> onOpenFile;
    juce::Component* firstFocus() { return proc.hasRecovery() ? static_cast<juce::Component*> (&recover) : &openDisk; }

private:
    EvenkeelProcessor& proc;
    juce::Label title { {}, "No disk open" }, intro, recoveryText, recentHeading { {}, "Recent" }, legal;
    juce::TextButton newSong { "New song" }, generate { "Generate a song..." }, openDisk { "Open disk..." }, openSession { "Open session..." }, recover { "Recover edits" }, discard { "Discard" };
    juce::OwnedArray<juce::TextButton> recentButtons;
    juce::Rectangle<int> recoveryBox;
};
