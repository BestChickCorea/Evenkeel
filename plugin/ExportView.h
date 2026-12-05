// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Export to DAW: the song as a folder any DAW can take in. Audio stems (a WAV per part, from the song's
// start, all the same length; with their effects, or dry plus a stem per FX return; drums split by sound if you like),
// the full mix, MIDI (the whole song, and a file per part: what the parts actually played, Clockwork and humanize
// included, with track names, the sections as markers, and the automation lanes as controllers), the voices (as SysEx
// for the SY77, and as sample instruments any DAW's sampler plays), a DAWproject for the DAWs that read one, and a
// read-me saying what's what.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

namespace dawexport
{
    enum Daw { FlStudio, Ableton, Logic, Bitwig, StudioOne, Cubase, Reaper, OtherDaw, NumDaws };
    const char* dawName (int d);

    struct Settings
    {
        int daw = FlStudio;
        bool stems = true;
        bool dryAndReturns = false;          // false: each stem with its effects
        bool drumsBySound = false;
        bool mix = true;
        bool midiSong = true, midiParts = true;
        bool sysex = false, samples = false;
        bool dawproject = false;
        int bits = 24;                       // the WAVs: 24-bit, or 16-bit with dither (for CD)
        void forDaw (int d);                 // that DAW's sensible choices
    };

    // Writes the folder "<song> - Evenkeel export" inside `into`. Runs on any thread (copies of Evenkeel are made on the
    // message thread). Returns what went wrong, or "" (then `made` is the folder and `report` says what's in it).
    juce::String run (EvenkeelProcessor& p, const Settings& s, const juce::File& into, double sampleRate,
                      const std::function<void (float, const juce::String&)>& progress, std::atomic<bool>& cancel,
                      juce::File& made, juce::String& report);
}

// The dialog: what to export, then the folder to put it in.
class ExportView : public juce::Component
{
public:
    explicit ExportView (EvenkeelProcessor& p);
    void resized() override;
    void paint (juce::Graphics&) override;
    static void show (EvenkeelProcessor& p, juce::Component* parent);
private:
    EvenkeelProcessor& proc;
    dawexport::Settings settings;
    juce::Label title, forL, stemsL, midiL, voicesL, projectL, note;
    juce::ComboBox daw, effects, bitDepth;
    juce::ToggleButton stems { "A stem per part (WAV)" }, drums { "Drums: a stem per sound" }, mix { "The full mix" },
                       midiSong { "The whole song in one MIDI file" }, midiParts { "A MIDI file per part" },
                       sysex { "SysEx (.syx), for the SY77" }, samples { "Sample instruments (SFZ and DecentSampler; large)" },
                       dawproject { "DAWproject (Bitwig Studio, Studio One, Cubase)" };
    juce::TextButton go { "Export..." }, cancel { "Cancel" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Component::SafePointer<juce::Component> owner;      // the window the export's progress shows over
    void load();                 // the settings into the controls
    void take();                 // the controls into the settings
    void start();
};
