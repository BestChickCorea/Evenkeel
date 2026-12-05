// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the "Edit" tab: every setting of the voice, 1:1 with the SY77's voice data, organised by the SY77's
// edit jobs but laid out for reading rather than squeezed onto a two-line display.
// Left: the job list. Top: which element and which operator. Below: the job's settings in titled sections.
// Every control is a plugin parameter (automation, MIDI learn, undo) and is named in full for screen readers.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "ParamControls.h"
#include "Theme.h"
#include "MatrixPanel.h"
#include <map>

class EditView : public juce::Component, private juce::ListBoxModel
{
public:
    explicit EditView (EvenkeelProcessor& p);
    void refresh();                               // voice, element or edits changed
    void refreshValues();                         // only values changed (edit, learn)
    void setControlStyle (bool sliders);
    void resized() override;
    void paint (juce::Graphics&) override;
    void showJob (int index);
    void showJobNamed (const juce::String& name);  // e.g. "Mod matrix" (if the selected voice has it)
    void notePlayed (int note);
    std::function<void()> onElementChanged;      // the element (or drum key) picked here changed                   // in the Drum keys job, playing a key selects it

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void selectedRowsChanged (int last) override;
    juce::String getNameForRow (int row) override;
    void rebuildControls();
    void updateHeader();               // title and help (the algorithm job describes the current wiring)
    void refreshElementBox();
    bool applies (const evk::ParamDef& d) const;   // the setting exists for this voice and element
    int layoutContent (int width);

    struct Content : juce::Component
    {
        void paint (juce::Graphics& g) override { g.fillAll (ui::panel); }
    };

    EvenkeelProcessor& proc;
    std::vector<std::string> allJobs, jobs;      // every job / the jobs that apply to this voice and element
    std::string currentJob;
    juce::String lastShape;
    int job = 0, op = 1;                          // op 0 = all six operators
    bool sliders = false;
    juce::ListBox jobList { "Edit jobs", this };
    juce::Label jobTitle, jobHelp, elementLabel { {}, "Element" }, opLabel { {}, "Operator" }, notice;
    juce::ComboBox elementBox;
    ui::InfoButton jobInfo;                       // the job's explanation (hover / click), instead of a paragraph
    juce::ComboBox algBox;                        // job 1: choose one of the SY77's 45 algorithms
    juce::Label algLabel { {}, "Algorithm" }, algSummary;
    bool showAlg = false;
    // the Filters pages: says when the filters can't be heard (off, or wide open), with a fix
    juce::Label filterNote;
    juce::TextButton filterFix { "Turn on a low-pass filter" };
    bool showFilterNote = false;
    void refreshFilterNote();
    void setVoiceParam (const char* id, int value);
    void refreshAlgBox();
    // the voice's structure (job "Voice mode and elements"): its Mode, initialise an element, copy it to another slot
    juce::ComboBox modeBox, slotBox;
    juce::Label modeLabel { {}, "Mode" }, modeSummary, initLabel { {}, "Initialize" }, copyLabel { {}, "Copy to" };
    juce::TextButton copyButton { "Copy" };
    // copy an element from another voice: from voice, its element, into which element here, with its level and range
    juce::ComboBox elFromVoice, elFromElement, elInto;
    juce::Label elFromLabel { {}, "Element from" }, elIntoLabel { {}, "into" };
    juce::ToggleButton elWithSwitches { "with its level and key range" };
    juce::TextButton elCopyButton { "Copy element" };
    void refreshElementCopy();
    juce::OwnedArray<juce::TextButton> initButtons;
    bool showMode = false, showMatrix = false;
    MatrixPanel matrixPanel { proc };
    juce::TextButton crossLink;                   // "Tempo LFOs" on an element's LFO page, and back
    std::string crossTarget;
    juce::Viewport matrixView;                    // scrolls the matrix when the window is short
    juce::String initSig;
    void refreshModeRows();
    juce::OwnedArray<juce::TextButton> opButtons;
    juce::Viewport viewport;
    Content content;
    std::vector<std::unique_ptr<ParamControl>> controls;
    juce::OwnedArray<juce::Label> headings;
    std::vector<std::pair<juce::Label*, std::vector<ParamControl*>>> sections;
    bool jobIsPerOperator = false, jobNeedsFm = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditView)
};
