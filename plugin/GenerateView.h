// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Generate a song: pick a genre and a few dials, and get a whole arranged song with the open disk's
// voices, drum patterns on the pattern track, the FX buses and their modulation set up to suit it. Generate makes a
// new one; Mutate keeps the song's shape (tempo, key, sections, chords, sounds) and makes new notes. Each part can be made
// new, kept as it is, or left out (only drums, only chords, drums and chords ...).
// Shown over the window; one undo step each time.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"

class GenerateView : public juce::Component
{
public:
    explicit GenerateView (EvenkeelProcessor& p);
    void open();
    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    std::function<void()> onGenerated;               // the song changed: refresh the views
    std::function<bool()> ensureDisk;                // a disk is open (opens the most recent one if it can)
private:
    void run (bool mutate);
    void restyle();                                  // the palette's colours again (see GenerateView.cpp)
    juce::Rectangle<int> box() const;
    EvenkeelProcessor& proc;
    juce::Label title, intro, genreL { {}, "Genre" }, genreDesc, lengthL { {}, "Length" }, tempoL { {}, "Tempo" }, keyL { {}, "Key" },
                densityL { {}, "Density" }, weirdL { {}, "Weirdness" }, keepL { {}, "Parts" },
                movementL { {}, "Movement" }, expressionL { {}, "Expression" }, toneL { {}, "Tone" };
    juce::ComboBox genre, length, key;
    juce::Slider tempo { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                 density { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                 weird { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                 movement { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                 expression { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
                 tone { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    std::array<juce::Label, evk::GenNumRoles> roleL;
    std::array<juce::ToggleButton, evk::GenNumRoles> makeNew, keep;   // per part: make it new, keep it as it is, or (neither) leave it out
    juce::TextButton allParts { "All" }, noParts { "None" };
    void partsChanged();
    juce::ToggleButton playAfter { "Play it" };
    juce::TextButton generate { "Generate" }, mutate { "Mutate" }, close { "Close" };
    juce::TextEditor summary;
    evk::GenSettings last;
    bool made = false;
};
