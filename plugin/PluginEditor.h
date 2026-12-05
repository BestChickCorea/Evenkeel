// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "ClockworkView.h"
#include "VoiceViews.h"
#include "SongView.h"
#include "EditView.h"
#include "PerformView.h"
#include "ModelsView.h"
#include "MixerView.h"
#include "FxView.h"
#include "GenerateView.h"
#include "WelcomeView.h"
#include <map>

// Look and feel: palette from Theme, plus a clearly visible keyboard-focus ring on every control.
class EvkLookAndFeel : public juce::LookAndFeel_V4
{
public:
    EvkLookAndFeel() { ui::styleLookAndFeel (*this); }
    std::unique_ptr<juce::FocusOutline> createFocusOutlineForComponent (juce::Component&) override;
    // Steppers marked with the "bigStep" property (the Chance boxes) move to the next multiple of it per click
    // (Shift-click: 1); typing any value still works.
    juce::Button* createSliderButton (juce::Slider& s, bool isIncrement) override
    {
        if (! s.getProperties().contains ("bigStep")) return juce::LookAndFeel_V4::createSliderButton (s, isIncrement);
        struct StepButton : juce::TextButton
        {
            StepButton (juce::Slider& sl, bool i) : juce::TextButton (i ? "+" : "-"), slider (sl), inc (i) {}
            void clicked (const juce::ModifierKeys& m) override
            {
                const double big = (double) slider.getProperties()["bigStep"];
                if (! m.isShiftDown() && big > 1)        // the slider then adds its own step of 1
                {
                    const double v = slider.getValue();
                    const double target = juce::jlimit (slider.getMinimum(), slider.getMaximum(),
                                                        inc ? std::floor (v / big) * big + big : std::ceil (v / big) * big - big);
                    slider.setValue (juce::jlimit (slider.getMinimum(), slider.getMaximum(), inc ? target - 1 : target + 1), juce::dontSendNotification);
                }
                juce::TextButton::clicked (m);
            }
            juce::Slider& slider;
            bool inc;
        };
        return new StepButton (s, isIncrement);
    }
    // a fine knob (thin track, value arc, pointer) using nearly all of its space
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        ui::drawKnob (g, juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (1.0f), pos, a0, a1, s);
    }
    // sliders and bars: drawn as usual, plus what's moving them (ui::drawLiveBar)
    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle st, juce::Slider& s) override
    {
        juce::LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, st, s);
        ui::drawLiveBar (g, x, y, w, h, s);
    }
    // tooltips: wrapped at a fixed width and sized to all of their text (the default could cut the last line)
    juce::Rectangle<int> getTooltipBounds (const juce::String& tip, juce::Point<int> at, juce::Rectangle<int> area) override
    {
        const auto tl = ui::wrapText (tip, ui::tipWidth, ui::ink);
        const int w = (int) std::ceil (juce::jmin (ui::tipWidth, tl.getWidth()) + 2 * ui::tipPad) + 2;
        const int h = (int) std::ceil (tl.getHeight() + 2 * ui::tipPad) + 2;
        return juce::Rectangle<int> (at.x > area.getCentreX() ? at.x - (w + 12) : at.x + 24,
                                     at.y > area.getCentreY() ? at.y - (h + 6) : at.y + 6, w, h).constrainedWithin (area);
    }
    void drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height) override
    {
        g.fillAll (findColour (juce::TooltipWindow::backgroundColourId));
        g.setColour (findColour (juce::TooltipWindow::outlineColourId));
        g.drawRect (0, 0, width, height, 1);
        ui::wrapText (text, ui::tipWidth, findColour (juce::TooltipWindow::textColourId))
            .draw (g, juce::Rectangle<float> ((float) width, (float) height).reduced (ui::tipPad));
    }
    // tabs as wide as their names plus room either side (the default squeezes longer names)
    int getTabButtonBestWidth (juce::TabBarButton& b, int depth) override
    {
        return juce::jmax (depth * 2, juce::GlyphArrangement::getStringWidthInt (getTabButtonFont (b, (float) depth), b.getButtonText()) + 34);
    }
};

// A row of controls that wraps onto a second line when the window is narrow. One per control tab.
class ControlStrip : public juce::Component
{
public:
    // Items wrap onto more rows when narrow; items added with the same non-zero group stay on one row together.
    void add (juce::Component& c, int width, int group = 0) { items.push_back ({ &c, width, group }); addAndMakeVisible (c); }
    void resized() override { layout (getWidth(), true); }
    int heightFor (int width) const { return const_cast<ControlStrip*> (this)->layout (width, false); }
    void paint (juce::Graphics& g) override { g.fillAll (ui::panel); }
private:
    struct Item { juce::Component* c; int w; int group; };
    std::vector<Item> items;
    int layout (int width, bool place);
};

// The main tabs, in the order you'd work: sound (Voice, Edit), the multi that plays the song, then the sequencer.
class MainTabs : public juce::TabbedComponent
{
public:
    MainTabs() : juce::TabbedComponent (juce::TabbedButtonBar::TabsAtTop) {}
    std::function<void (int)> onChange;
    void currentTabChanged (int index, const juce::String&) override { if (onChange) onChange (index); }
};

// A tab page with the voice list down its left side (the Voice and Edit tabs). There's one list; it moves to the
// page that's showing, so the tabs themselves sit in the same place on every page.
class RailPage : public juce::Component
{
public:
    RailPage (juce::Component& c) : content (c) { addAndMakeVisible (content); }
    juce::Component* rail = nullptr;              // set while this page holds the voice list
    SignalStrip* strip = nullptr;                 // set while this page holds the signal flow strip (above the content)
    int railWidth = 240;
    void resized() override
    {
        auto r = getLocalBounds();
        if (rail != nullptr) { rail->setBounds (r.removeFromLeft (railWidth)); r.removeFromLeft (8); }
        if (strip != nullptr) { strip->setBounds (r.removeFromTop (strip->preferredHeight (r.getWidth()))); r.removeFromTop (8); }
        content.setBounds (r);
    }
    void paint (juce::Graphics& g) override { g.fillAll (ui::panel); }
private:
    juce::Component& content;
};

// The voice list and its heading, as one piece (it moves between the Voice and Edit tabs).
class VoiceRail : public juce::Component
{
public:
    std::function<void()> onResize;
    void resized() override { if (onResize) onResize(); }
    void paint (juce::Graphics& g) override
    {
        g.setColour (ui::chassis);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    }
};

class EvenkeelEditor : public juce::AudioProcessorEditor,
                       private juce::ListBoxModel,
                       private juce::ChangeListener,
                       private juce::Timer
{
    friend struct ProcTestAccess;                    // tools/proc_test: drives the window for its pictures
public:
    explicit EvenkeelEditor (EvenkeelProcessor&);
    ~EvenkeelEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;
    void focusLost (FocusChangeType) override;

private:
    // voice list
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void selectedRowsChanged (int lastRowSelected) override;
    juce::String getNameForRow (int row) override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    void chooseDisk();
    void openFile (const juce::File& f);
    void chooseSession (bool saving);
    void showFileMenu();
    void chooseWaveFolder();
    void exportSysEx (bool allVoices);
    void saveToLibraryDialog();
    void bounceDialog();
    void folderBounceDialog();
    void showHardwarePanel();
    void recordToFileDialog();
    bool wasFileRecording = false;
    void newSong (bool fromBank = true);              // the internal bank's voices, or the open disk's
    void chooseInternalBank();
    void importSysExFile();
    void receiveVoices();
    void bankChanged (const juce::String& report);   // after an import: reopen the bank if it's playing, and say what happened
    void useNativeWindow();
    bool nativeWindowDone = false;
    void parentHierarchyChanged() override;
    void showTab (int t);
    enum Tab { tabVoice, tabEdit, tabModels, tabMulti, tabSong, tabLanes, tabPerform, tabFx, tabMixer };
    int seenNoteSerial = 0, seenRomSerial = 0, shownRomProgress = -1;
    int knobPoll = 0;
    int undoPoll = 0;
    juce::String shownUndoState;
    void refreshDiskLabel();
    void doUndo (bool redoInstead);
    void updateFileButtons();
    void refreshAll();
    void showElement (int index);
    void releaseComputerKeys();
    void shiftOctave (int delta);
    void applyDisplayPrefs();
    void buildControlTabs();
    void layoutVoicePanel();

    EvenkeelProcessor& proc;
    // The palette (skin, accent, high contrast), set before anything below is built: views and the look-and-feel read
    // ui:: colours as they're made, and made first they got none at all (the Generate summary's text, 0.27.63)
    struct PaletteFirst { explicit PaletteFirst (EvenkeelProcessor&); } paletteFirst { proc };
    EvkLookAndFeel lookAndFeel;
    juce::TooltipWindow tooltips { this, 700 };

    // top bar + voice list
    juce::TextButton fileButton { "File" }, revertButton { "Revert" }, undoButton { "Undo" }, redoButton { "Redo" };
    juce::TextButton keysToggle;                   // hides / shows the on-screen keyboard and wheels
    void updateKeysToggle();
    TransportBar transport;
    juce::Label diskLabel, voicesHeading { {}, "VOICES ON DISK" };
    juce::ListBox voiceList { "Voices", this };
    juce::ComboBox bankBox;                         // Internal / Preset 1 / Preset 2 / Card / Evenkeel
    juce::Label bankNote, auditionNote;             // an empty bank; what's playing from another bank
    juce::TextButton copyToInternal { "Copy to internal..." }, insertCard { "Insert a card..." };
    void insertCardDialog();
    void layoutVoiceRail();
    void refreshBankRail();
    void chooseCopySlot();

    // main area: Voice and Song tabs
    MainTabs mainTabs;
    VoicePanel panel;
    juce::Viewport voiceViewport;
    VoiceRail voiceRail;
    SignalStrip signalStrip;                      // the signal flow, pinned above the Voice and Edit tabs
    void showEditElement();                      // the strip and the Voice tab follow the element being edited
    void placeRail();
    MultiView multiView;
    SongView songView;
    ClockworkView lanesView;                       // the Clockwork tab (it was Lanes)
    PerformView performView;
    MixerView mixerView;
    FxView fxView;
    GenerateView generateView { proc };
    void showGenerator();
    EditView editView;
    ModelsView modelsView { proc };
    RailPage voicePage { voiceViewport }, editPage { editView }, modelsPage { modelsView };   // (after the views they hold)
    WelcomeView welcome;

    // control tabs: Play, Scale, Arp, Display
    juce::TabbedComponent controlTabs { juce::TabbedButtonBar::TabsAtTop };
    ControlStrip playStrip, scaleStrip, arpStrip, displayStrip;
    juce::Label velocityLabel { {}, "Velocity" }, volumeLabel { {}, "Volume" }, tempoLabel { {}, "Tempo" }, octaveLabel;
    juce::Slider velocity, volume, tempo;
    juce::ToggleButton keysPlay { "Computer keys play notes" };
    juce::TextButton octDown { "Octave -" }, octUp { "Octave +" }, panicButton { "All notes off" };
    juce::ToggleButton fxToggle { "Effects" };
    juce::Label rootLabel { {}, "Key" }, scaleLabel { {}, "Scale" }, scaleHelp;
    ui::InfoButton scaleInfo;
    juce::ComboBox scaleRoot, scaleType;
    juce::ToggleButton arpOn { "Arpeggiator on" }, arpLatch { "Latch" };
    juce::Label patternLabel { {}, "Pattern" }, rateLabel { {}, "Rate" }, rangeLabel { {}, "Range" }, gateLabel { {}, "Gate" };
    juce::ComboBox arpMode, arpRate, arpOctaves;
    juce::Slider arpGate;
    juce::Label sizeLabel { {}, "Size" }, accentLabel { {}, "Colour" }, skinLabel { {}, "Skin" };
    juce::ComboBox accentBox, skinBox;
    juce::TextButton skinsButton { "Skins..." };
    juce::StringArray skinIds;                    // what each of skinBox's items is
    void fillSkins();
    void chooseSkin (const juce::String& id, bool tellFixes);
    void skinsMenu();
    static bool applySkin (const juce::String& id);
    juce::ComboBox uiSize;
    juce::ToggleButton highContrast { "High contrast" }, reduceMotion { "Reduce motion" };
    juce::ToggleButton allowAi { "Allow AI assistants" };     // the AI assistant's door (AiServer)
    // "Part N is at volume 0": shown over the top of the window when a voice goes onto a silent part (see silentPartSerial)
    struct SilentPartBar : juce::Component
    {
        juce::Label text;
        juce::TextButton fix { "Turn it up" }, close { "Dismiss" };
        SilentPartBar()
        {
            text.setJustificationType (juce::Justification::centredLeft);
            for (auto* c : std::initializer_list<juce::Component*> { &text, &fix, &close }) addAndMakeVisible (c);
            setWantsKeyboardFocus (false);
        }
        void paint (juce::Graphics& g) override
        {
            const auto r = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (ui::panel2); g.fillRoundedRectangle (r, 8.0f);
            g.setColour (ui::signal); g.drawRoundedRectangle (r, 8.0f, 1.5f);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (10, 6);
            close.setBounds (r.removeFromRight (80)); r.removeFromRight (6);
            fix.setBounds (r.removeFromRight (96)); r.removeFromRight (10);
            text.setBounds (r);
        }
    } silentBar;
    int seenSilentSerial = 0;
    juce::uint32 silentBarUntil = 0;
    void updateAiToggle();
    using ComboAttach = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using ButtonAttach = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SliderAttach = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::vector<std::unique_ptr<ComboAttach>> comboAttachments;
    std::unique_ptr<ButtonAttach> arpOnAttach, arpLatchAttach, fxAttach;
    std::unique_ptr<SliderAttach> gateAttach, tempoAttach;

    juce::MidiKeyboardComponent keyboard;
    juce::Slider pitchWheel, mod1Wheel, mod2Wheel;    // the SY77's three wheels, on screen
    juce::Label pitchLabel { {}, "Pitch" }, mod1Label { {}, "Mod 1" }, mod2Label { {}, "Mod 2" };
    std::unique_ptr<juce::FileChooser> chooser;
    int elementIndex = 0;
    int seenEditSerial = -1, seenLearnSerial = -1;
    juce::ToggleButton slidersToggle { "Controls as sliders" };
    void chooseSave();
    void confirmRevert();
    void refreshAfterEdit();
    juce::String lcdLine1() const;
    int railWidth = 240, keysTop = 0;
    float drawerPos = 1.0f;                       // the bottom drawer (controls + keyboard): 0 closed .. 1 open, animated
    std::map<int, int> computerKeysDown;          // key code -> note
    int computerBaseNote = 60;
    const evk::DiskImage* shownDisk = nullptr;     // to notice a new disk (also after a DAW restores state)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EvenkeelEditor)
};
