// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's actions, carried out (their names and descriptions: AiToolDefs). Each takes the tool's
// arguments as JSON and returns plain text for the AI to read. Message thread only (AiServer gets them there).
// Every change goes through Evenkeel's own edit paths: it lands in the edit buffer, is one undo step, and the window
// shows it; nothing is saved to a file.
#pragma once
#include <juce_core/juce_core.h>

class EvenkeelProcessor;

class AiTools
{
public:
    explicit AiTools (EvenkeelProcessor& p) : proc (p) {}
    // runs one tool; isError says whether the text explains a failure (bad arguments, nothing open...)
    juce::String call (const juce::String& tool, const juce::var& args, bool& isError);

private:
    EvenkeelProcessor& proc;
    juce::String status();
    juce::String listVoices (const juce::var& a, bool& err);
    juce::String selectVoice (const juce::var& a, bool& err);
    juce::String describeVoice (bool& err);
    juce::String listParameters (const juce::var& a, bool& err);
    juce::String setParameters (const juce::var& a, bool& err);
    juce::String voiceStructure (const juce::var& a, bool& err);
    juce::String listen (const juce::var& a, bool& err);
    juce::String play (const juce::var& a, bool& err);
    juce::String generateSong (const juce::var& a, bool& err);
    juce::String transport (const juce::var& a, bool& err);
    juce::String reference (const juce::var& a, bool& err);
};
