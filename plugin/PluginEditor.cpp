// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PluginEditor.h"
#include "LiveControls.h"
#include "ExportView.h"
#include "../core/VoiceJobs.h"
#if JucePlugin_Build_Standalone
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif
#include "../core/SysEx.h"
#include <algorithm>
#include <thread>

using namespace juce;

// Listens for voice bulk dumps from an SY77 over MIDI and stores them in the internal bank when you say so.
class ReceiveVoicesPanel : public Component, private Timer
{
public:
    ReceiveVoicesPanel (EvenkeelProcessor& p, std::function<void (String)> done) : proc (p), onDone (std::move (done))
    {
        setTitle ("Receive voices from the hardware synth");
        help.setText ("Connect the synth's MIDI OUT to this computer's MIDI input (choose it in File > Audio and MIDI settings). "
                      "On the synth, send a bulk dump of the internal voices (the bulk dump job is in its Utility mode). "
                      "To bring in factory voices, copy them into the synth's internal memory first. "
                      "Each voice goes into the internal bank slot it was sent from.", dontSendNotification);
        help.setFont (ui::sans (14.0f));
        help.setJustificationType (Justification::topLeft);
        help.setColour (Label::textColourId, ui::ink);
        status.setFont (ui::mono (14.0f));
        status.setColour (Label::textColourId, ui::signal);
        status.setText ("Waiting for the synth...", dontSendNotification);
        status.setTitle ("Status");
        store.setButtonText ("Store in the internal bank");
        cancel.setButtonText ("Cancel");
        store.setEnabled (false);
        for (auto* c : std::initializer_list<Component*> { &help, &status, &store, &cancel }) addAndMakeVisible (c);
        store.onClick = [this] { finish (true); };
        cancel.onClick = [this] { finish (false); };
        proc.startReceivingVoices();
        startTimer (250);
        setSize (560, 250);
    }
    ~ReceiveVoicesPanel() override { proc.stopReceivingVoices(); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (16);
        help.setBounds (r.removeFromTop (110));
        status.setBounds (r.removeFromTop (40));
        auto row = r.removeFromBottom (34);
        cancel.setBounds (row.removeFromRight (110));
        row.removeFromRight (10);
        store.setBounds (row.removeFromRight (230));
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
private:
    void timerCallback() override
    {
        const auto& data = proc.receivedSysEx();
        if (data.size() == seenBytes) return;
        seenBytes = data.size();
        std::vector<std::string> problems;
        const auto voices = evk::parseVoiceDumps (data, nullptr, problems);
        String t = String ((int) voices.size()) + ((int) voices.size() == 1 ? " voice" : " voices") + " received";
        if (! voices.empty()) t << ", last: I" << String (voices.back().slot + 1).paddedLeft ('0', 2) << " " << String (voices.back().name);
        if (! problems.empty()) t << ". " << (int) problems.size() << " not readable";
        if (proc.receiveOverflowed()) t << ". Some data was lost: send fewer voices at a time";
        status.setText (t, dontSendNotification);
        store.setEnabled (! voices.empty());
        if ((int) voices.size() != announced && Time::getMillisecondCounter() - lastAnnounce > 2000)
        {
            announced = (int) voices.size(); lastAnnounce = Time::getMillisecondCounter();
            AccessibilityHandler::postAnnouncement (t, AccessibilityHandler::AnnouncementPriority::low);
        }
    }
    void finish (bool keep)
    {
        stopTimer();
        proc.stopReceivingVoices();
        String report;
        if (keep && ! proc.importVoicesToBank (proc.receivedSysEx(), report)) report = "Couldn't store the voices: " + report;
        if (auto* w = findParentComponentOfClass<DialogWindow>()) w->exitModalState (0);
        if (onDone) onDone (keep ? report : String());
    }
    EvenkeelProcessor& proc;
    std::function<void (String)> onDone;
    Label help, status;
    TextButton store, cancel;
    size_t seenBytes = 0;
    int announced = -1;
    uint32 lastAnnounce = 0;
};

static String noteName (int n)   // Yamaha convention: middle C (60) = C3
{
    return EvenkeelProcessor::noteNames()[n % 12] + String (n / 12 - 2);
}

// ---------------------------------------------------------------- look and feel
std::unique_ptr<FocusOutline> EvkLookAndFeel::createFocusOutlineForComponent (Component&)
{
    struct Props : FocusOutline::OutlineWindowProperties
    {
        Rectangle<int> getOutlineBounds (Component& c) override { return c.getScreenBounds().expanded (3); }
        void drawOutline (Graphics& g, int w, int h) override
        {
            g.setColour (ui::focus);
            g.drawRoundedRectangle (Rectangle<float> (0, 0, (float) w, (float) h).reduced (1.5f), 6.0f, 2.5f);
        }
    };
    return std::make_unique<FocusOutline> (std::make_unique<Props>());
}

int ControlStrip::layout (int width, bool place)
{
    const int avail = width - 20, rowH = 36;
    int x = 0, row = 0;
    for (size_t i = 0; i < items.size();)
    {
        size_t j = i + 1;                                       // a run: one item, or a group of items that stay together
        int runW = items[i].w + 10;
        while (items[i].group != 0 && j < items.size() && items[j].group == items[i].group) { runW += items[j].w + 10; ++j; }
        if (x > 0 && x + runW > avail) { ++row; x = 0; }
        for (size_t k = i; k < j; ++k)
        {
            if (place) items[k].c->setBounds (10 + x, 2 + row * rowH + 5, items[k].w, 26);
            x += items[k].w + 10;
        }
        i = j;
    }
    return (row + 1) * rowH + 4;
}

// ---------------------------------------------------------------- editor
void EvenkeelEditor::updateAiToggle()
{
    const bool on = proc.aiAllowed() && proc.aiPort() > 0;
    allowAi.setToggleState (on, dontSendNotification);
    allowAi.setTooltip ("Lets an AI app on this computer (such as the Claude desktop app, with the Evenkeel extension that comes with "
                        "Evenkeel) read and change voices, play and measure them and make songs, when you ask it to. Only programs on "
                        "this computer can connect; every change shows here and Undo takes it back. "
                        + String (on ? "On: listening on port " + String (proc.aiPort()) + "." : String ("Off.")));
}

EvenkeelEditor::PaletteFirst::PaletteFirst (EvenkeelProcessor& p)
{
    if (! applySkin (p.skinId)) { p.skinId = "builtin:0"; applySkin (p.skinId); }
    ui::setAccent (p.accentColour);
    ui::setHighContrast (p.highContrast);
}

EvenkeelEditor::EvenkeelEditor (EvenkeelProcessor& p)
    : AudioProcessorEditor (&p), proc (p), transport (p), panel (p), multiView (p), songView (p),
      lanesView (p), performView (p), mixerView (p), fxView (p), editView (p), welcome (p),
      keyboard (p.keyboardState, MidiKeyboardComponent::horizontalKeyboard)
{
    if (! applySkin (proc.skinId)) { proc.skinId = "builtin:0"; applySkin (proc.skinId); }
    ui::setAccent (proc.accentColour);
    ui::setHighContrast (proc.highContrast);
    ui::styleLookAndFeel (lookAndFeel);
    setLookAndFeel (&lookAndFeel);
    setTitle ("Evenkeel");

    // ---- top bar ----
    fileButton.setTitle ("File menu");
    fileButton.setTooltip ("Open or save disks and sessions, recent files");
    fileButton.onClick = [this] { showFileMenu(); };
    addAndMakeVisible (fileButton);
    undoButton.onClick = [this] { doUndo (false); };
    redoButton.onClick = [this] { doUndo (true); };
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);
    addAndMakeVisible (transport);
    transport.onRecordStateChanged = [this] { songView.refresh(); };
    transport.meter.onClick = [this] { showTab (tabMixer); };
    revertButton.setTitle ("Revert voice");
    revertButton.setTooltip ("Undo all changes to this voice since the disk was loaded or last saved");
    revertButton.onClick = [this] { confirmRevert(); };
    voiceRail.setTitle ("Voices on disk");
    voiceRail.onResize = [this] { layoutVoiceRail(); };
    // ---- the banks, as on the SY77 ----
    for (int b = 0; b < EvenkeelProcessor::NumBanks; ++b) bankBox.addItem (EvenkeelProcessor::bankName (b), b + 1);
    bankBox.setTitle ("Voice bank");
    bankBox.setTooltip ("Which bank the list shows: the internal voices (the disk), the factory presets P1 and P2, a card, Evenkeel's own, "
                        "or My voices (your library). Choosing a voice plays it, and the Voice and Edit tabs edit it where it is: "
                        "the bank's own stays as the original, and Copy to internal puts your version in a slot.");
    bankBox.onChange = [this] { proc.setBrowseBank (bankBox.getSelectedId() - 1); refreshBankRail(); };
    voiceRail.addAndMakeVisible (bankBox);
    bankNote.setJustificationType (Justification::centred);
    bankNote.setFont (ui::sans (12.0f));
    bankNote.setColour (Label::textColourId, ui::muted);
    voiceRail.addChildComponent (bankNote);
    auditionNote.setFont (ui::sans (11.5f));
    auditionNote.setColour (Label::textColourId, ui::ink);
    auditionNote.setJustificationType (Justification::topLeft);
    voiceRail.addChildComponent (auditionNote);
    copyToInternal.setTooltip ("Copy the voice you're playing into an internal slot, where it can be edited (one undo step)");
    copyToInternal.onClick = [this] { chooseCopySlot(); };
    voiceRail.addChildComponent (copyToInternal);
    insertCard.setTooltip ("Load a voice card: a SysEx dump of its voices (.syx) or an SY77 disk file");
    insertCard.onClick = [this] { insertCardDialog(); };
    voiceRail.addChildComponent (insertCard);
    voiceRail.addAndMakeVisible (revertButton);
    diskLabel.setFont (ui::mono (13.0f));
    diskLabel.setJustificationType (Justification::centredRight);
    addAndMakeVisible (diskLabel);

    // ---- voice list ----
    voicesHeading.setFont (ui::sans (11.0f, true));
    voiceRail.addAndMakeVisible (voicesHeading);
    voiceList.setRowHeight (26);
    voiceList.setTitle ("Voices on disk");
    voiceList.setHelpText ("Up and down arrows choose a voice.");
    voiceRail.addAndMakeVisible (voiceList);

    // ---- main tabs ----
    voiceViewport.setViewedComponent (&panel, false);
    voiceViewport.setScrollBarsShown (true, false);
    voiceViewport.setScrollBarThickness (10);
    voiceViewport.setTitle ("Voice");
    mainTabs.addTab ("Voice", ui::panel, &voicePage, false);
    mainTabs.addTab ("Edit", ui::panel, &editPage, false);
    voicePage.setTitle ("Voice");
    editPage.setTitle ("Edit");
    mainTabs.addTab ("Models", ui::panel, &modelsPage, false);
    modelsPage.setTitle ("Models");
    mainTabs.addTab ("Multi", ui::panel, &multiView, false);
    mainTabs.addTab ("Song", ui::panel, &songView, false);
    mainTabs.addTab ("Clockwork", ui::panel, &lanesView, false);
    mainTabs.addTab ("Perform", ui::panel, &performView, false);
    mainTabs.addTab ("FX", ui::panel, &fxView, false);
    mainTabs.addTab ("Mixer", ui::panel, &mixerView, false);
    performView.onOpenMatrix = [this] { showTab (tabEdit); editView.showJobNamed ("Mod matrix"); };
    mainTabs.onChange = [this] (int) { placeRail(); refreshAfterEdit(); };
    signalStrip.setDiagramShown (proc.showFlowDiagram);
    signalStrip.onToggle = [this] {
        proc.showFlowDiagram = signalStrip.diagramShown();
        if (auto* page = signalStrip.getParentComponent()) page->resized();
        layoutVoicePanel();
    };
    editView.onElementChanged = [this] { showEditElement(); };
    placeRail();
    songView.onEditTrack = [this] (int t) { songView.showTarget (t); showTab (tabSong); };
    songView.onShowPatterns = [this] { showTab (tabSong); };
    mixerView.onShowFx = [this] { showTab (tabFx); };
    fxView.onShowMixer = [this] { showTab (tabMixer); };
    mainTabs.setTabBarDepth (30);
    mainTabs.setOutline (0);
    mainTabs.setTitle ("Main view");
    addAndMakeVisible (mainTabs);
    welcome.onOpenDisk = [this] { chooseDisk(); };
    welcome.onOpenSession = [this] { chooseSession (false); };
    welcome.onNewSong = [this] { newSong(); };
    welcome.onGenerate = [this] { showGenerator(); };
    songView.onGenerate = [this] { showGenerator(); };
    generateView.onGenerated = [this] { refreshAll(); showTab (tabSong); songView.showBlocksView(); };
    generateView.ensureDisk = [this]
    {
        if (proc.getDisk() != nullptr) return true;
        for (auto& path : proc.recentFiles())                 // the voices come from a disk: the most recent one
            if (File f (path); f.existsAsFile() && ! f.hasFileExtension ("evksession"))
            {
                String err;
                if (proc.loadDisk (f, err)) { refreshAll(); return true; }
            }
        return false;
    };
    addChildComponent (generateView);
    welcome.onOpenFile = [this] (const File& f) { openFile (f); };
    welcome.onRecovered = [this] { refreshAll(); voiceList.grabKeyboardFocus(); };
    addChildComponent (welcome);

    // ---- control tabs ----
    buildControlTabs();
    controlTabs.setTabBarDepth (28);
    controlTabs.setOutline (0);
    controlTabs.setTitle ("Controls");
    addAndMakeVisible (controlTabs);

    // ---- keyboard ----
    keyboard.clearKeyMappings();                 // the editor plays computer keys itself (see keyPressed)
    keyboard.setWantsKeyboardFocus (false);
    keyboard.setLowestVisibleKey (36);
    keyboard.setTitle ("On-screen keyboard");
    keyboard.setHelpText ("Computer keys A to apostrophe play white keys; W E T Y U O P play black keys.");
    addAndMakeVisible (keyboard);

    // ---- wheels: pitch (springs back to centre), modulation 1 (CC 1), modulation 2 (CC 13) ----
    auto wheel = [this] (Slider& w, Label& l, const String& title, const String& help) {
        w.setSliderStyle (Slider::LinearBarVertical);
        w.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
        w.setTitle (title);
        w.setHelpText (help);
        w.setTooltip (help);
        addAndMakeVisible (w);
        l.setFont (ui::sans (10.5f, true));
        l.setJustificationType (Justification::centred);
        addAndMakeVisible (l);
    };
    wheel (pitchWheel, pitchLabel, "Pitch wheel", "Bends the pitch by the voice's bend range. Springs back to the centre.");
    pitchWheel.setRange (-8192, 8191, 1);
    pitchWheel.setValue (0, dontSendNotification);
    pitchWheel.setDoubleClickReturnValue (true, 0);
    pitchWheel.onValueChange = [this] { proc.setPitchWheel (8192 + (int) pitchWheel.getValue()); };
    pitchWheel.onDragEnd = [this] { pitchWheel.setValue (0); };
    wheel (mod1Wheel, mod1Label, "Modulation wheel 1", "Controller 1. What it does depends on the voice (often vibrato).");
    mod1Wheel.setRange (0, 127, 1);
    mod1Wheel.onValueChange = [this] { proc.setModWheel (1, (int) mod1Wheel.getValue()); };
    wheel (mod2Wheel, mod2Label, "Modulation wheel 2", "Controller 13, the original factory setting for wheel 2. What it does depends on the voice.");
    mod2Wheel.setRange (0, 127, 1);
    mod2Wheel.onValueChange = [this] { proc.setModWheel (2, (int) mod2Wheel.getValue()); };

    // every interactive control shows a focus ring when reached with Tab
    for (auto* c : std::initializer_list<Component*> { &fileButton, &undoButton, &redoButton, &revertButton, &slidersToggle, &bankBox, &voiceList, &velocity, &volume, &tempo, &keysPlay, &octDown, &octUp,
                                                      &panicButton, &fxToggle, &scaleRoot, &scaleType, &arpOn, &arpLatch, &arpMode, &arpRate,
                                                      &arpOctaves, &arpGate, &uiSize, &accentBox, &highContrast, &reduceMotion, &allowAi,
                                                      &pitchWheel, &mod1Wheel, &mod2Wheel })
    {
        c->setHasFocusOutline (true);
        if (dynamic_cast<Slider*> (c) != nullptr) c->setWantsKeyboardFocus (true);   // sliders don't take focus by default
    }

    proc.addChangeListener (this);

    // fit the screen we open on
    auto area = Rectangle<int> (0, 0, 1220, 900);
    if (auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
        area = d->userArea;
    setResizable (true, true);
    setResizeLimits (720, 480, 3000, 2000);
    setSize (jlimit (760, 1220, area.getWidth() - 40), jlimit (500, 920, area.getHeight() - 80));
    setWantsKeyboardFocus (true);
    applyDisplayPrefs();
    refreshAll();
    startTimerHz (30);
}

EvenkeelEditor::~EvenkeelEditor()
{
    proc.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void EvenkeelEditor::buildControlTabs()
{
    auto label = [] (Label& l) { l.setFont (ui::sans (11.5f, true)); l.setJustificationType (Justification::centredRight); };
    auto slider = [] (Slider& s, const String& title) {
        s.setSliderStyle (Slider::LinearHorizontal);
        s.setTextBoxStyle (Slider::TextBoxRight, true, 58, 22);
        s.setTitle (title);
    };

    // Play: velocity, volume, tempo, computer keys, octave, panic
    for (auto* l : { &velocityLabel, &volumeLabel, &tempoLabel }) label (*l);
    slider (velocity, "Velocity of on-screen and computer-key notes");
    velocity.setRange (1, 127, 1);
    velocity.setValue (100, dontSendNotification);
    velocity.onValueChange = [this] { keyboard.setVelocity ((float) velocity.getValue() / 127.0f, false); };
    keyboard.setVelocity (100.0f / 127.0f, false);
    slider (volume, "Master volume");
    volume.setRange (0, 100, 1);
    volume.setTextValueSuffix ("%");
    volume.setValue (proc.masterGain.load() * 100.0, dontSendNotification);
    volume.onValueChange = [this] { proc.masterGain.store ((float) volume.getValue() / 100.0f); };
    slider (tempo, "Tempo for the song and arpeggiator");
    tempoAttach = live::attach (proc.params, "tempo", tempo);
    tempo.setTextValueSuffix (" bpm");
    keysPlay.setTitle ("Computer keys play notes");
    keysPlay.setTooltip ("When on, letter keys play notes from anywhere in the window");
    keysToggle.setHasFocusOutline (true);
    keysToggle.setConnectedEdges (Button::ConnectedOnBottom);       // a tab on the drawer's edge
    drawerPos = proc.showKeyboard ? 1.0f : 0.0f;
    keysToggle.onClick = [this] {
        proc.showKeyboard = ! proc.showKeyboard;
        updateKeysToggle();
        if (proc.reduceMotion) { drawerPos = proc.showKeyboard ? 1.0f : 0.0f; resized(); }   // (otherwise the timer slides it)
        AccessibilityHandler::postAnnouncement (proc.showKeyboard ? "Keyboard shown" : "Keyboard hidden", AccessibilityHandler::AnnouncementPriority::low);
    };
    addAndMakeVisible (keysToggle);
    updateKeysToggle();
    keysPlay.setToggleState (proc.computerKeysPlay, dontSendNotification);
    keysPlay.onClick = [this] { proc.computerKeysPlay = keysPlay.getToggleState(); if (! proc.computerKeysPlay) releaseComputerKeys(); };
    octDown.setTitle ("Computer keys one octave down (Z)");
    octUp.setTitle ("Computer keys one octave up (X)");
    octDown.onClick = [this] { shiftOctave (-12); };
    octUp.onClick = [this] { shiftOctave (12); };
    octaveLabel.setFont (ui::mono (12.0f));
    panicButton.setTitle ("All notes off");
    panicButton.setTooltip ("Stops every sounding note");
    panicButton.onClick = [this] { proc.panic(); releaseComputerKeys(); };
    playStrip.add (velocityLabel, 58); playStrip.add (velocity, 170);
    playStrip.add (volumeLabel, 52);   playStrip.add (volume, 160);
    playStrip.add (tempoLabel, 48);    playStrip.add (tempo, 190);
    playStrip.add (keysPlay, 200);
    playStrip.add (octDown, 76, 1); playStrip.add (octaveLabel, 90, 1); playStrip.add (octUp, 76, 1);   // stay together
    playStrip.add (panicButton, 110);
    fxToggle.setTitle ("Effects on");
    fxToggle.setTooltip ("Turn the effect section off to hear the voice dry (the voice's own effect settings stay as they are)");
    fxAttach = std::make_unique<ButtonAttach> (proc.params, "fxOn", fxToggle);
    playStrip.add (fxToggle, 90);

    // Scale
    label (rootLabel); label (scaleLabel);
    scaleRoot.addItemList (EvenkeelProcessor::noteNames(), 1);
    StringArray scales, modes;
    for (int i = 0; i < evk::NoteFx::numScales(); ++i) scales.add (evk::NoteFx::scaleName (i));
    for (int i = 0; i < evk::NoteFx::numArpModes(); ++i) modes.add (evk::NoteFx::arpModeName (i));
    scaleType.addItemList (scales, 1);
    scaleRoot.setTitle ("Scale key");
    scaleType.setTitle ("Scale");
    scaleStrip.add (rootLabel, 34); scaleStrip.add (scaleRoot, 70);
    scaleStrip.add (scaleLabel, 44); scaleStrip.add (scaleType, 170);
    scaleStrip.add (scaleInfo, ui::InfoButton::size + 4);
    scaleInfo.setInfo ("Notes you play snap to the nearest note of the scale (halfway goes down).", "the scale");

    // Arp
    for (auto* l : { &patternLabel, &rateLabel, &rangeLabel, &gateLabel }) label (*l);
    arpMode.addItemList (modes, 1);
    arpRate.addItemList (EvenkeelProcessor::rateNames(), 1);
    arpOctaves.addItemList ({ "1 octave", "2 octaves", "3 octaves", "4 octaves" }, 1);
    arpMode.setTitle ("Arpeggiator pattern");
    arpRate.setTitle ("Arpeggiator rate");
    arpOctaves.setTitle ("Arpeggiator range");
    arpOn.setTitle ("Arpeggiator on");
    arpLatch.setTitle ("Arpeggiator latch");
    arpLatch.setTooltip ("Keep the pattern going after you let go; a new chord replaces it");
    slider (arpGate, "Arpeggiator gate length");
    arpGate.setTextValueSuffix ("%");
    arpStrip.add (arpOn, 140);
    arpStrip.add (patternLabel, 56); arpStrip.add (arpMode, 120);
    arpStrip.add (rateLabel, 36);    arpStrip.add (arpRate, 120);
    arpStrip.add (rangeLabel, 46);   arpStrip.add (arpOctaves, 104);
    arpStrip.add (gateLabel, 38);    arpStrip.add (arpGate, 170);
    arpStrip.add (arpLatch, 80);

    const std::pair<ComboBox*, const char*> combos[] = { { &scaleRoot, "scaleRoot" }, { &scaleType, "scaleType" }, { &arpMode, "arpMode" },
                                                         { &arpRate, "arpRate" }, { &arpOctaves, "arpOctaves" } };
    for (auto& [box, id] : combos)
        comboAttachments.push_back (std::make_unique<ComboAttach> (proc.params, id, *box));
    arpOnAttach = std::make_unique<ButtonAttach> (proc.params, "arpOn", arpOn);
    arpLatchAttach = std::make_unique<ButtonAttach> (proc.params, "arpLatch", arpLatch);
    gateAttach = live::attach (proc.params, "arpGate", arpGate);

    // Display / accessibility
    label (sizeLabel);
    uiSize.addItemList ({ "100%", "125%", "150%", "175%", "200%" }, 1);
    uiSize.setTitle ("Interface size");
    uiSize.setSelectedId (1 + jlimit (0, 4, roundToInt ((proc.uiScale - 1.0f) / 0.25f)), dontSendNotification);
    uiSize.onChange = [this] { proc.uiScale = 1.0f + 0.25f * (float) (uiSize.getSelectedId() - 1); applyDisplayPrefs(); };
    highContrast.setTitle ("High contrast colours");
    highContrast.setToggleState (proc.highContrast, dontSendNotification);
    highContrast.onClick = [this] { proc.highContrast = highContrast.getToggleState(); applyDisplayPrefs(); };
    reduceMotion.setTitle ("Reduce motion");
    reduceMotion.setTooltip ("Stops the moving scope, meters and activity lights");
    reduceMotion.setToggleState (proc.reduceMotion, dontSendNotification);
    reduceMotion.onClick = [this] { proc.reduceMotion = reduceMotion.getToggleState(); applyDisplayPrefs(); };
    label (accentLabel);
    accentBox.addItemList (ui::accentNames(), 1);
    accentBox.setTitle ("Accent colour");
    accentBox.setTooltip ("The colour of knobs, selections and lit keys");
    accentBox.setSelectedId (proc.accentColour + 1, dontSendNotification);
    accentBox.onChange = [this] { proc.accentColour = accentBox.getSelectedId() - 1; applyDisplayPrefs(); repaint(); };
    label (skinLabel);
    skinBox.setTitle ("Skin");
    skinBox.setTooltip ("Evenkeel's look: its colours, fonts and knobs (nothing about the sound). Add your own with Skins...");
    skinBox.onChange = [this] { const int i = skinBox.getSelectedId() - 1; if (i >= 0 && i < skinIds.size() && skinIds[i] != proc.skinId) chooseSkin (skinIds[i], true); };
    skinsButton.setTitle ("Skins: add one, show the folder, or make a skin file from this look");
    skinsButton.onClick = [this] { skinsMenu(); };
    fillSkins();
    displayStrip.add (skinLabel, 34); displayStrip.add (skinBox, 140); displayStrip.add (skinsButton, 76);
    displayStrip.add (sizeLabel, 34); displayStrip.add (uiSize, 90);
    displayStrip.add (accentLabel, 46); displayStrip.add (accentBox, 100);
    displayStrip.add (highContrast, 130);
    displayStrip.add (reduceMotion, 130);
    allowAi.setTitle ("Allow AI assistants");
    allowAi.onClick = [this]
    {
        String why;
        if (! proc.setAiAllowed (allowAi.getToggleState(), why))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Allow AI assistants", "Evenkeel couldn't open its door for AI assistants: " + why + ".");
        updateAiToggle();
    };
    displayStrip.add (allowAi, 160);
    silentBar.fix.onClick = [this] { if (proc.silentPart >= 0) proc.turnUpPart (proc.silentPart); silentBar.setVisible (false); };
    silentBar.close.onClick = [this] { silentBar.setVisible (false); };
    silentBar.setTitle ("Silent part");
    addChildComponent (silentBar);
    seenSilentSerial = proc.silentPartSerial.load();
    proc.startAiIfAllowed();
    updateAiToggle();
    slidersToggle.setTitle ("Show controls as sliders instead of knobs");
    slidersToggle.setToggleState (proc.slidersNotKnobs, dontSendNotification);
    slidersToggle.onClick = [this] {
        proc.slidersNotKnobs = slidersToggle.getToggleState();
        panel.setControlStyle (proc.slidersNotKnobs);
        editView.setControlStyle (proc.slidersNotKnobs);
        multiView.setControlStyle (proc.slidersNotKnobs);
        ui::styleKnobs (*this, proc.slidersNotKnobs);
    };
    displayStrip.add (slidersToggle, 170);
    panel.setControlStyle (proc.slidersNotKnobs);
    editView.setControlStyle (proc.slidersNotKnobs);
    multiView.setControlStyle (proc.slidersNotKnobs);

    controlTabs.addTab ("Play", ui::panel, &playStrip, false);
    controlTabs.addTab ("Scale", ui::panel, &scaleStrip, false);
    controlTabs.addTab ("Arp", ui::panel, &arpStrip, false);
    controlTabs.addTab ("Display", ui::panel, &displayStrip, false);
    shiftOctave (0);
}

// ---------------------------------------------------------------- skins
bool EvenkeelEditor::applySkin (const String& id)
{
    const auto& built = ui::builtInSkins();
    if (id.startsWith ("builtin:"))
    {
        const int n = id.fromFirstOccurrenceOf (":", false, false).getIntValue();
        if (n < 0 || n >= (int) built.size()) return false;
        ui::setSkin (built[(size_t) n]);
        return true;
    }
    ui::Skin k;
    String err;
    if (! ui::loadSkin (EvenkeelProcessor::skinsFolder().getChildFile (id), k, err)) return false;
    k.id = id;
    ui::setSkin (k);
    return true;
}

void EvenkeelEditor::fillSkins()
{
    skinBox.clear (dontSendNotification);
    skinIds.clear();
    const auto& built = ui::builtInSkins();
    for (size_t i = 0; i < built.size(); ++i) { skinIds.add (built[i].id); skinBox.addItem (built[i].name, skinIds.size()); }
    bool first = true;
    for (const auto& d : EvenkeelProcessor::skinsFolder().findChildFiles (File::findDirectories, false))
    {
        if (! d.getChildFile ("skin.json").existsAsFile()) continue;
        if (first) { skinBox.addSeparator(); first = false; }
        ui::Skin k; String err;
        const String name = ui::loadSkin (d, k, err) ? k.name : d.getFileName();
        skinIds.add (d.getFileName());
        skinBox.addItem (name, skinIds.size());
    }
    skinBox.setSelectedId (jmax (1, skinIds.indexOf (proc.skinId) + 1), dontSendNotification);
}

void EvenkeelEditor::chooseSkin (const String& id, bool tellFixes)
{
    if (! applySkin (id))
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Skin", "That skin couldn't be read any more; Evenkeel's own look stays.");
        fillSkins();
        return;
    }
    proc.skinId = id;
    applyDisplayPrefs();
    repaint();
    const auto& k = ui::getSkin();
    AccessibilityHandler::postAnnouncement ("Skin: " + k.name + (proc.highContrast ? " (High contrast is on, so its colours wait until it's off)" : ""),
                                            AccessibilityHandler::AnnouncementPriority::medium);
    if (tellFixes && ! k.fixes.isEmpty() && ! id.startsWith ("builtin:"))
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Skin: " + k.name,
            "So that everything reads, Evenkeel changed a few of this skin's colours:\n\n" + k.fixes.joinIntoString ("\n")
            + "\n\n(If you made this skin, those are the colours to change in its skin.json.)");
    fillSkins();
}

void EvenkeelEditor::skinsMenu()
{
    PopupMenu m;
    m.addItem (1, "Add a skin... (a folder or .zip with skin.json, or a .json file)");
    m.addItem (2, "Show the Skins folder");
    m.addItem (3, "Make a skin file from this look (to start your own)");
    const auto& k = ui::getSkin();
    if (k.author.isNotEmpty()) m.addSectionHeader ("Now: " + k.name + " by " + k.author);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&skinsButton), [this] (int r)
    {
        const auto folder = EvenkeelProcessor::skinsFolder();
        if (r == 1)
        {
            chooser = std::make_unique<FileChooser> ("Add a skin: a folder or .zip with skin.json in it, or a skin .json file",
                                                     File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Downloads"), "*.zip;*.json");
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectDirectories,
                [this, folder] (const FileChooser& fc)
                {
                    const auto f = fc.getResult();
                    if (! f.exists()) return;
                    ui::Skin k; String err;
                    if (! ui::loadSkin (f, k, err)) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't add the skin", err); return; }
                    // kept in Evenkeel's Skins folder, under its own name
                    auto dest = folder.getChildFile (File::createLegalFileName (k.name.isNotEmpty() ? k.name : f.getFileNameWithoutExtension()));
                    for (int n = 2; dest.exists() && n < 100; ++n) dest = folder.getChildFile (File::createLegalFileName (k.name) + " " + String (n));
                    dest.createDirectory();
                    bool ok = true;
                    if (f.isDirectory()) ok = f.copyDirectoryTo (dest);
                    else if (f.hasFileExtension ("zip"))
                    {
                        ZipFile z (f);
                        ok = z.uncompressTo (dest).wasOk();
                        // a zip with the skin in a folder: bring that folder's files up
                        if (! dest.getChildFile ("skin.json").existsAsFile())
                            for (const auto& sub : dest.findChildFiles (File::findDirectories, false))
                                if (sub.getChildFile ("skin.json").existsAsFile())
                                {
                                    for (const auto& x : sub.findChildFiles (File::findFiles, false)) x.moveFileTo (dest.getChildFile (x.getFileName()));
                                    sub.deleteRecursively();
                                    break;
                                }
                    }
                    else ok = f.copyFileTo (dest.getChildFile ("skin.json"));
                    if (! ok || ! dest.getChildFile ("skin.json").existsAsFile())
                    {
                        dest.deleteRecursively();
                        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't add the skin", "Its files couldn't be copied into " + folder.getFullPathName() + ".");
                        return;
                    }
                    chooseSkin (dest.getFileName(), true);
                });
        }
        else if (r == 2) { folder.createDirectory(); folder.revealToUser(); }
        else if (r == 3)
        {
            auto k2 = ui::getSkin();
            k2.name = "My skin";
            k2.author = "";
            auto dest = folder.getChildFile ("My skin");
            for (int n = 2; dest.exists() && n < 100; ++n) { dest = folder.getChildFile ("My skin " + String (n)); k2.name = "My skin " + String (n); }
            dest.createDirectory();
            dest.getChildFile ("skin.json").replaceWithText (ui::skinJson (k2));
            dest.getChildFile ("How to make a skin.txt").replaceWithText (
                "A skin is this folder: skin.json and any images it names. Edit skin.json in a text editor:\n"
                "  colours: chassis (the frame), panel, panel2 (raised areas), line, text, quietText, lcd, lcdText (the display),\n"
                "           signal (knobs, selections), feedback, register, accent2, focus (the keyboard focus ring), keys (white keys); as #rrggbb\n"
                "  accent: \"yours\" lets the Colour choice (Display) set the signal colour; leave signal out for the same\n"
                "  fonts: sans and mono, by the font's name as your system knows it (\"\" for the system's own)\n"
                "  knobs: \"fine\" or \"hardware\"\n"
                "  topImage, lcdImage: a PNG or JPEG in this folder for the top bar and behind the LCD's text (\"\" for none)\n"
                "Evenkeel checks that text reads on your colours (4.5:1) and adjusts what doesn't, telling you what it changed.\n"
                "Choose it in Display > Skin (after changing the file, choose another skin and back to see the changes). To share it,\n"
                "zip this folder: Skins... > Add a skin takes the zip.\n");
            fillSkins();
            dest.revealToUser();
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "A skin to start from",
                "Made " + dest.getFullPathName() + " from this look. Edit its skin.json (see How to make a skin.txt beside it), then choose "
                + k2.name + " in Display > Skin.");
        }
    });
}

void EvenkeelEditor::applyDisplayPrefs()
{
    ui::setAccent (proc.accentColour);
    ui::setHighContrast (proc.highContrast);
    ui::styleLookAndFeel (lookAndFeel);
    for (int i = 0; i < mainTabs.getNumTabs(); ++i) mainTabs.setTabBackgroundColour (i, ui::panel);
    for (int i = 0; i < controlTabs.getNumTabs(); ++i) controlTabs.setTabBackgroundColour (i, ui::panel);
    for (auto* l : { &diskLabel, &voicesHeading, &scaleHelp, &signalStrip.note })
        l->setColour (Label::textColourId, ui::muted);
    keyboard.setColour (MidiKeyboardComponent::keyDownOverlayColourId, ui::signal);
    keyboard.setColour (MidiKeyboardComponent::whiteNoteColourId, proc.highContrast ? Colours::white : ui::getSkin().keys);
    keyboard.setColour (MidiKeyboardComponent::mouseOverKeyOverlayColourId, ui::signal.withAlpha (0.3f));
    sendLookAndFeelChange();
    panel.scopeView.frozen = proc.reduceMotion;
    ui::styleKnobs (*this, proc.slidersNotKnobs);         // palette colours set on knobs follow the switch

    // interface size: scale the whole window, keeping it on screen
    const float s = jlimit (1.0f, 2.0f, proc.uiScale);
    setScaleFactor (s);
    if (auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
    {
        const auto a = d->userArea;
        const int maxW = (int) ((a.getWidth() - 20) / s), maxH = (int) ((a.getHeight() - 60) / s);
        if (getWidth() > maxW || getHeight() > maxH)
            setSize (jmax (720, jmin (getWidth(), maxW)), jmax (480, jmin (getHeight(), maxH)));
    }
    repaint();
}

void EvenkeelEditor::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    g.setGradientFill (ColourGradient (ui::panel2, 0, 0, ui::panel, 0, 56, false));
    g.fillRect (0, 0, getWidth(), 56);
    if (const auto& img = ui::getSkin().topImage; img.isValid() && ! proc.highContrast)     // a skin's picture for the top bar
        g.drawImage (img, Rectangle<float> (0, 0, (float) getWidth(), 56), RectanglePlacement::fillDestination);
    g.setColour (ui::chassis);
    g.fillRect (0, keysTop, getWidth(), getHeight() - keysTop);
    g.setColour (ui::line);
    g.drawHorizontalLine (56, 0, (float) getWidth());
    g.drawHorizontalLine (keysTop, 0, (float) getWidth());

    g.setColour (ui::ink);
    g.setFont (ui::sans (22.0f, true));
    g.drawText ("EVENKEEL", 18, 0, 150, 56, Justification::centredLeft);
    g.setColour (ui::muted);
    g.setFont (ui::sans (11.0f, true));
    if (getWidth() > 1280)
        g.drawText ("BUILD 0.27.62", 140, 0, 100, 56, Justification::centredLeft);
}

void EvenkeelEditor::resized()
{
    silentBar.setBounds (getLocalBounds().withSizeKeepingCentre (jmin (getWidth() - 32, 720), 40).withY (60));
    auto r = getLocalBounds();
    auto top = r.removeFromTop (56).reduced (16, 9);
    top.removeFromLeft (getWidth() > 1280 ? 210 : 140);    // name (and build)
    fileButton.setBounds (top.removeFromLeft (56).reduced (0, 3));
    top.removeFromLeft (6);
    undoButton.setBounds (top.removeFromLeft (56).reduced (0, 3));
    top.removeFromLeft (4);
    redoButton.setBounds (top.removeFromLeft (56).reduced (0, 3));
    top.removeFromLeft (18);
    transport.setBounds (top.removeFromLeft (jmin (top.getWidth(), getWidth() > 1500 ? 870 : getWidth() > 1300 ? 790 : 700)));
    top.removeFromLeft (12);
    diskLabel.setBounds (top);
    diskLabel.setVisible (top.getWidth() > 140);

    // bottom: control tabs (wrap to two rows when narrow), then the keyboard
    int stripH = 40;
    for (auto* st : { &playStrip, &scaleStrip, &arpStrip, &displayStrip })
        stripH = jmax (stripH, st->heightFor (getWidth() - 16));
    const int tabsH = 28 + stripH;
    // the drawer: control tabs and keyboard, laid out at full size and slid down by the part that's hidden (the window
    // clips it); its tab ("Hide keyboard" / "Show keyboard") rides on its top edge
    const int keysH = jlimit (70, 130, getHeight() / 7);
    const int barH = 6 + tabsH + 6 + keysH + 8;
    const int shown = roundToInt ((float) barH * drawerPos), handleH = 24;
    keysTop = getHeight() - shown;
    r.removeFromBottom (shown + handleH);
    keysToggle.setBounds (getWidth() - 16 - 140, keysTop - handleH, 140, handleH);
    keysToggle.toFront (false);
    const bool open = drawerPos > 0.001f;
    for (Component* c : std::initializer_list<Component*> { &controlTabs, &keyboard, &pitchWheel, &mod1Wheel, &mod2Wheel, &pitchLabel, &mod1Label, &mod2Label })
        c->setVisible (open);
    auto bottom = Rectangle<int> (0, keysTop, getWidth(), barH);
    bottom.removeFromTop (6);
    controlTabs.setBounds (bottom.removeFromTop (tabsH).reduced (8, 0));
    bottom.removeFromTop (6);
    bottom = bottom.withTrimmedBottom (8).reduced (16, 0);
    {
        auto wheels = bottom.removeFromLeft (3 * 40);
        bottom.removeFromLeft (10);
        for (auto [w, l] : { std::pair<Slider*, Label*> { &pitchWheel, &pitchLabel }, { &mod1Wheel, &mod1Label }, { &mod2Wheel, &mod2Label } })
        {
            auto col = wheels.removeFromLeft (40);
            l->setBounds (col.removeFromBottom (16));
            w->setBounds (col.reduced (7, 2));
        }
    }
    keyboard.setBounds (bottom);
    keyboard.setKeyWidth (jmax (14.0f, bottom.getWidth() / 36.0f));

    railWidth = getWidth() < 900 ? 200 : 240;
    voicePage.railWidth = editPage.railWidth = modelsPage.railWidth = railWidth;

    mainTabs.setBounds (r.reduced (8, 6));
    welcome.setBounds (r.reduced (8, 6));
    generateView.setBounds (getLocalBounds().withTrimmedTop (56));
    layoutVoicePanel();
    repaint();
}

void EvenkeelEditor::updateKeysToggle()
{
    keysToggle.setButtonText (proc.showKeyboard ? "Hide keyboard" : "Show keyboard");
    keysToggle.setTitle (proc.showKeyboard ? "Hide the keyboard and play controls" : "Show the keyboard and play controls");
}

void EvenkeelEditor::refreshDiskLabel()
{
    const auto* disk = proc.getDisk();
    String t = disk ? (proc.isInternalBankLoaded() ? String ("Internal bank") : proc.getDiskFile().getFileName()) + "   " + String (disk->title)
                    : String ("No disk loaded");
    if (const int rp = proc.romProgress.load(); rp >= 0) t = "Building wave ROM: " + String (rp) + " of " + String (evk::rom::kWaves);
    if (proc.isFileRecording())
    {
        const int secs = (int) proc.fileRecordingSeconds();
        t = String::fromUTF8 ("\xe2\x97\x8f Recording to ") + proc.getFileRecordingFile().getFileName() + "  "
            + String (secs / 60) + ":" + String (secs % 60).paddedLeft ('0', 2) + "   (File > Stop recording to the file)";
    }
    if (diskLabel.getText() == t) return;
    diskLabel.setText (t, dontSendNotification);
    diskLabel.setTitle (t);
}

void EvenkeelEditor::placeRail()
{
    // the voice list lives in whichever of the Voice and Edit tabs is showing
    const int t = mainTabs.getCurrentTabIndex();
    RailPage* page = t == tabVoice ? &voicePage : t == tabEdit ? &editPage : t == tabModels ? &modelsPage : nullptr;
    // and so does the signal flow strip, above the content
    for (auto* p : { &voicePage, &editPage, &modelsPage })
    {
        if (p != page && p->rail != nullptr) { p->removeChildComponent (&voiceRail); p->rail = nullptr; p->resized(); }
        if (p != page && p->strip != nullptr) { p->removeChildComponent (&signalStrip); p->strip = nullptr; p->resized(); }
    }
    if (page != nullptr && page->rail == nullptr) { page->addAndMakeVisible (voiceRail); page->rail = &voiceRail; }
    // (the Models tab shows its own picture instead: the strip would leave it no room)
    if (page != nullptr && page != &modelsPage && page->strip == nullptr) { page->addAndMakeVisible (signalStrip); page->strip = &signalStrip; }
    if (page != nullptr) page->resized();
    if (page == &voicePage) layoutVoicePanel();
}

void EvenkeelEditor::showTab (int t)
{
    mainTabs.setCurrentTabIndex (t);
    if (auto* c = mainTabs.getTabContentComponent (t)) c->grabKeyboardFocus();
}

// The standalone app: the system's own title bar and window buttons (minimise, maximise/zoom, full screen, close)
// instead of JUCE's drawn one. Its Options button goes; Audio/MIDI settings move to the File menu.
void EvenkeelEditor::parentHierarchyChanged()
{
    if (nativeWindowDone || proc.wrapperType != AudioProcessor::wrapperType_Standalone) return;
    if (dynamic_cast<DocumentWindow*> (getTopLevelComponent()) == nullptr) return;
    nativeWindowDone = true;
    MessageManager::callAsync ([safe = Component::SafePointer<EvenkeelEditor> (this)] { if (safe != nullptr) safe->useNativeWindow(); });
}

void EvenkeelEditor::useNativeWindow()
{
    auto* w = dynamic_cast<DocumentWindow*> (getTopLevelComponent());
    if (w == nullptr) return;
    w->setTitleBarButtonsRequired (DocumentWindow::allButtons, false);
    w->setResizable (true, false);
    w->setUsingNativeTitleBar (true);
    for (auto* c : w->getChildren())
        if (auto* b = dynamic_cast<Button*> (c); b != nullptr && b->getButtonText() == "Options") b->setVisible (false);
    w->setName ("Evenkeel");
}

void EvenkeelEditor::newSong (bool fromBank)
{
    // Like the SY77: a new song plays the voices in internal memory. Evenkeel's internal bank is a set of 64 voices you
    // choose (File > Internal bank); without one, the open disk's voices (or the most recent disk's) are used.
    const bool hasBank = EvenkeelProcessor::internalBankFile() != File();
    const bool useBank = fromBank && hasBank;
    auto go = [this, useBank]
    {
        if (useBank && ! proc.isInternalBankLoaded())
        {
            String err;
            if (! proc.loadInternalBank (err))
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't open the internal bank", err);
                return;
            }
            refreshAll();
        }
        const auto parts = proc.newSong();
        if (parts.isEmpty()) return;
        refreshAll();
        showTab (tabVoice);                          // straight to the voices (the song starts empty)
        AccessibilityHandler::postAnnouncement ("New song, 120 bpm" + String (useBank ? ", internal bank voices. " : ". ")
                                                + parts.joinIntoString (". ") + ". Press Record to start.",
                                                AccessibilityHandler::AnnouncementPriority::high);
    };
    if (proc.getDisk() == nullptr && ! useBank)
    {
        // no bank yet: the voices come from a disk; open the most recent one, or ask for one
        for (auto& path : proc.recentFiles())
            if (File f (path); f.existsAsFile() && ! f.hasFileExtension ("evksession"))
            {
                String err;
                if (proc.loadDisk (f, err)) { refreshAll(); go(); return; }
            }
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "New song",
                                          "A new song needs 64 voices to play. Open a disk (File > Open disk), or choose an internal bank "
                                          "(File > Internal bank) so New song always starts with the same voices.");
        return;
    }
    const bool leavesDisk = useBank && proc.getDisk() != nullptr && ! proc.isInternalBankLoaded();
    if (proc.hasUnsavedSequence() || (leavesDisk && proc.hasUnsavedEdits()))
    {
        AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Start a new song?",
                                      leavesDisk && proc.hasUnsavedEdits()
                                          ? "The open disk has unsaved voice edits, and New song switches to the internal bank's voices. Save disk or Save session keeps the edits."
                                          : "The song has unsaved recording or edits. Save session keeps them; Undo also brings the song back.",
                                      "New song", "Cancel", this,
                                      ModalCallbackFunction::create ([go] (int ok) { if (ok != 0) go(); }));
        return;
    }
    go();
}

void EvenkeelEditor::showGenerator()
{
    generateView.setBounds (getLocalBounds().withTrimmedTop (56));
    generateView.open();
}

void EvenkeelEditor::bankChanged (const String& report)
{
    if (report.isEmpty()) return;
    // the bank's file changed: if it's what's playing, open it again (its voices are the new ones)
    const bool ok = ! report.startsWith ("Couldn't");
    String extra;
    if (ok && proc.isInternalBankLoaded())
        extra = proc.reloadBankVoices() ? "\n\nThe bank is playing: its new voices are in use now (your song is unchanged)."
                                        : "\n\nThe bank is open with unsaved voice edits, so they were kept: open the bank again (File > Internal bank) to hear the new voices.";
    refreshAll();
    AlertWindow::showMessageBoxAsync (ok ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon, "Internal bank", report + extra);
}

void EvenkeelEditor::importSysExFile()
{
    auto folder = proc.getDiskFile().getParentDirectory();
    if (! folder.isDirectory()) folder = File::getSpecialLocation (File::userDocumentsDirectory);
    chooser = std::make_unique<FileChooser> ("Import voices or multis (a SysEx bulk dump file)", folder, "*.syx;*.SYX;*.mid;*");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        MemoryBlock mb;
        f.loadFileAsData (mb);
        String report;
        if (! proc.importVoicesToBank (std::vector<uint8_t> ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize()), report))
            report = "Couldn't import " + f.getFileName() + ": " + report;
        bankChanged (report);
    });
}

// File > Send to the SY77: the switch, the MIDI output, what goes over, and writing the synth's memory on request.
class HardwarePanel : public Component, private Timer
{
public:
    explicit HardwarePanel (EvenkeelProcessor& p) : proc (p)
    {
        setTitle ("Send to the SY77");
        help.setText ("Connect this computer's MIDI output to the SY77's MIDI IN. With this on, the synth plays along: the voice "
                      "you're on goes into its edit buffer as you choose and edit it, and what you play goes out on the keyboard "
                      "channel (the synth in Voice mode, receiving on that channel). The song's parts go out on their own channels "
                      "(the synth in Multi mode, with the same multi). If you play the SY77's own keys into Evenkeel, set its Local "
                      "control off so notes don't sound twice. Nothing is written to the synth's memory unless you use the buttons "
                      "below.", dontSendNotification);
        help.setFont (ui::sans (13.5f));
        help.setJustificationType (Justification::topLeft);
        help.setColour (Label::textColourId, ui::ink);
        const auto s = proc.getHardwareSettings();
        on.setButtonText ("Send to the SY77");
        on.setToggleState (s.on, dontSendNotification);
        portLabel.setText ("MIDI output", dontSendNotification);
        devices = MidiOutput::getAvailableDevices();
        for (int i = 0; i < devices.size(); ++i) port.addItem (devices[i].name, i + 1);
        port.setTextWhenNoChoicesAvailable ("No MIDI outputs found");
        port.setTextWhenNothingSelected ("Choose the SY77's MIDI output");
        for (int i = 0; i < devices.size(); ++i) if (devices[i].identifier == s.port) port.setSelectedId (i + 1, dontSendNotification);
        port.setTitle ("MIDI output");
        chanLabel.setText ("Keyboard channel", dontSendNotification);
        for (int c = 1; c <= 16; ++c) chan.addItem (String (c), c);
        chan.setSelectedId (s.channel + 1, dontSendNotification);
        chan.setTitle ("Keyboard channel");
        voice.setButtonText ("The voice you're on, into its edit buffer");
        voice.setToggleState (s.voice, dontSendNotification);
        parts.setButtonText ("The song's parts, on their channels");
        parts.setToggleState (s.parts, dontSendNotification);
        memLabel.setText ("Into the synth's memory (replaces what it holds there; its memory protect must be off):", dontSendNotification);
        memLabel.setFont (ui::sans (13.0f));
        sendVoices.setButtonText ("This disk's 64 voices and 16 multis");
        sendSong.setButtonText ("This disk's song");
        status.setFont (ui::mono (13.0f));
        status.setColour (Label::textColourId, ui::signal);
        status.setTitle ("Status");
        close.setButtonText ("Close");
        for (auto* c : std::initializer_list<Component*> { &help, &on, &portLabel, &port, &chanLabel, &chan, &voice, &parts, &memLabel, &sendVoices, &sendSong, &status, &close })
            addAndMakeVisible (c);
        for (auto* b : { &on, &voice, &parts }) b->onClick = [this] { apply(); };
        port.onChange = [this] { apply(); };
        chan.onChange = [this] { apply(); };
        sendVoices.onClick = [this] { confirmMemory (true); };
        sendSong.onClick = [this] { confirmMemory (false); };
        close.onClick = [this] { if (auto* dw = findParentComponentOfClass<DialogWindow>()) dw->exitModalState (0); };
        startTimer (300);
        timerCallback();
        setSize (600, 430);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (16);
        help.setBounds (r.removeFromTop (118));
        on.setBounds (r.removeFromTop (28));
        r.removeFromTop (4);
        auto row = r.removeFromTop (28);
        portLabel.setBounds (row.removeFromLeft (130)); port.setBounds (row.removeFromLeft (300));
        r.removeFromTop (6);
        row = r.removeFromTop (28);
        chanLabel.setBounds (row.removeFromLeft (130)); chan.setBounds (row.removeFromLeft (80));
        r.removeFromTop (4);
        voice.setBounds (r.removeFromTop (26));
        parts.setBounds (r.removeFromTop (26));
        r.removeFromTop (8);
        memLabel.setBounds (r.removeFromTop (22));
        row = r.removeFromTop (30);
        sendVoices.setBounds (row.removeFromLeft (290)); row.removeFromLeft (10); sendSong.setBounds (row.removeFromLeft (160));
        auto bottom = r.removeFromBottom (32);
        close.setBounds (bottom.removeFromRight (100));
        status.setBounds (bottom);
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
private:
    void apply()
    {
        EvenkeelProcessor::HardwareSettings s;
        s.on = on.getToggleState();
        s.port = port.getSelectedId() > 0 ? devices[port.getSelectedId() - 1].identifier : String();
        s.channel = jmax (0, chan.getSelectedId() - 1);
        s.voice = voice.getToggleState();
        s.parts = parts.getToggleState();
        String why;
        if (! proc.setHardwareSettings (s, why) && s.on) problem = why; else problem = {};
        timerCallback();
    }
    void confirmMemory (bool voicesAndMultis)
    {
        const String what = voicesAndMultis ? "the 64 voices and 16 multis of this disk" : "this disk's song and patterns (as they are on the disk)";
        AlertWindow::showOkCancelBox (MessageBoxIconType::WarningIcon, "Replace the SY77's memory?",
            "This sends " + what + " into the SY77's internal memory, replacing what it holds there now. Save anything you "
            "want to keep on the synth to a card or disk first, and set its memory protect off.", "Send", "Cancel", this,
            ModalCallbackFunction::create ([this, voicesAndMultis] (int ok)
            {
                if (ok == 0) return;
                const auto msg = proc.sendMemoryToHardware (voicesAndMultis, voicesAndMultis, ! voicesAndMultis);
                problem = msg.startsWith ("Sending") ? String() : msg;
                AccessibilityHandler::postAnnouncement (msg, AccessibilityHandler::AnnouncementPriority::high);
                timerCallback();
            }));
    }
    void timerCallback() override
    {
        const bool live = proc.hwConnected() && proc.getHardwareSettings().on;
        String t = problem.isNotEmpty() ? problem
                 : live ? "Sending to " + proc.hwPortName() + ": " + String (proc.hwSent()) + " messages"
                          + (proc.hwWaiting() > 0 ? ", " + String (proc.hwWaiting()) + " dumps waiting" : String())
                 : String ("Off");
        if (status.getText() != t) status.setText (t, dontSendNotification);
        for (auto* c : std::initializer_list<Component*> { &sendVoices, &sendSong }) c->setEnabled (live && proc.getDisk() != nullptr);
    }
    EvenkeelProcessor& proc;
    Array<MidiDeviceInfo> devices;
    Label help, portLabel, chanLabel, memLabel, status;
    ToggleButton on, voice, parts;
    ComboBox port, chan;
    TextButton sendVoices, sendSong, close;
    String problem;
};

void EvenkeelEditor::receiveVoices()
{
    DialogWindow::LaunchOptions o;
    Component::SafePointer<EvenkeelEditor> self (this);
    o.content.setOwned (new ReceiveVoicesPanel (proc, [self] (String report) {
        MessageManager::callAsync ([self, report] { if (self != nullptr) self->bankChanged (report); }); }));
    o.dialogTitle = "Receive voices from the hardware synth";
    o.dialogBackgroundColour = ui::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.launchAsync();
}

void EvenkeelEditor::showHardwarePanel()
{
    DialogWindow::LaunchOptions o;
    o.content.setOwned (new HardwarePanel (proc));
    o.dialogTitle = "Send to the SY77";
    o.dialogBackgroundColour = ui::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.launchAsync();
}

void EvenkeelEditor::chooseInternalBank()
{
    auto folder = proc.getDiskFile().getParentDirectory();
    if (! folder.isDirectory() || proc.isInternalBankLoaded())
        if (auto recent = proc.recentFiles(); ! recent.isEmpty()) folder = File (recent[0]).getParentDirectory();
    chooser = std::make_unique<FileChooser> ("Choose a disk whose 64 voices become the internal bank", folder, "*.T*;*.t*;*.J*;*.j*;*");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        String err;
        if (! proc.setInternalBank (f, err)) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't use that disk", err); return; }
        AccessibilityHandler::postAnnouncement ("Internal bank set: " + proc.internalBankName() + ". New song starts with these voices.",
                                                AccessibilityHandler::AnnouncementPriority::medium);
    });
}

void EvenkeelEditor::layoutVoicePanel()
{
    const int pw = voiceViewport.getWidth() - voiceViewport.getScrollBarThickness();
    if (pw > 0)
        panel.setSize (pw, jmax (panel.layoutFor (pw), voiceViewport.getHeight()));
}

void EvenkeelEditor::chooseDisk()
{
    auto folder = proc.getDiskFile().getParentDirectory();
    if (! folder.isDirectory())
        if (auto recent = proc.recentFiles(); ! recent.isEmpty()) folder = File (recent[0]).getParentDirectory();
    chooser = std::make_unique<FileChooser> ("Open a disk file (All: .T01 ..., Synth All: .J01 ...)", folder, "*.T*;*.t*;*.J*;*.j*;*");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (f.existsAsFile()) openFile (f);
    });
}

void EvenkeelEditor::openFile (const File& f)
{
    auto go = [this, f]
    {
        String err;
        const bool session = f.hasFileExtension ("evksession");
        if (! f.existsAsFile()) err = f.getFullPathName() + " isn't there any more.";
        else if (session) proc.openSession (f, err);
        else proc.loadDisk (f, err);
        if (err.isNotEmpty())
        {
            if (! f.existsAsFile()) proc.forgetRecent (f);
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't open " + f.getFileName(), err);
            welcome.refresh();
            return;
        }
        proc.discardRecovery();
        refreshAll();
        if (const auto* d = proc.getDisk())
            AccessibilityHandler::postAnnouncement ((session ? "Opened session " : "Loaded ") + f.getFileName() + ". " + String ((int) d->voices.size()) + " voices"
                                                    + (d->song.empty() ? String (", no song.") : ", and a song with " + String ((int) d->song.tracks.size()) + " tracks."),
                                                    AccessibilityHandler::AnnouncementPriority::high);
        voiceList.grabKeyboardFocus();
    };
    if (proc.hasUnsavedEdits() || proc.hasUnsavedSequence())
    {
        AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Open " + f.getFileName() + "?",
                                      String (proc.hasUnsavedEdits() ? "The disk that's open has unsaved edits. " : "The song has unsaved recording or edits. ")
                                      + "Opening another file closes it without saving them. "
                                      "(Save session keeps everything; File > Export to DAW writes the song out as MIDI and audio.)",
                                      "Open without saving", "Cancel", this,
                                      ModalCallbackFunction::create ([go] (int ok) { if (ok != 0) go(); }));
        return;
    }
    go();
}

void EvenkeelEditor::chooseSession (bool saving)
{
    if (saving)
    {
        if (proc.getDisk() == nullptr) return;
        auto suggestion = proc.getSessionFile();
        if (suggestion == File())
            suggestion = proc.getDiskFile().getSiblingFile (proc.getDiskFile().getFileNameWithoutExtension() + " session.evksession");
        chooser = std::make_unique<FileChooser> ("Save a session (the disk's location, your unsaved edits and settings)", suggestion, "*.evksession");
        chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
            [this] (const FileChooser& fc)
            {
                auto f = fc.getResult();
                if (f == File()) return;
                if (! f.hasFileExtension ("evksession")) f = f.withFileExtension ("evksession");
                String err;
                if (! proc.saveSession (f, err)) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't save the session", err); return; }
                AccessibilityHandler::postAnnouncement ("Saved session " + f.getFileName(), AccessibilityHandler::AnnouncementPriority::high);
            });
        return;
    }
    auto folder = proc.getSessionFile().getParentDirectory();
    if (! folder.isDirectory()) folder = proc.getDiskFile().getParentDirectory();
    chooser = std::make_unique<FileChooser> ("Open a session", folder, "*.evksession");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (f.existsAsFile()) openFile (f);
    });
}

void EvenkeelEditor::showFileMenu()
{
    const bool hasDisk = proc.getDisk() != nullptr;
    PopupMenu recent;
    int n = 0;
    const auto files = proc.recentFiles();
    for (auto& path : files)
        recent.addItem (100 + n++, File (path).getFileName() + "   (" + File (path).getParentDirectory().getFileName() + ")");
    PopupMenu m;
    const auto bankName = proc.internalBankName();
    m.addItem (11, bankName.isNotEmpty() ? "New song (internal bank voices)  (Cmd+N)" : "New song  (Cmd+N)");
    if (bankName.isNotEmpty() && hasDisk && ! proc.isInternalBankLoaded())
        m.addItem (13, "New song with this disk's voices");
    m.addItem (14, "Generate a song...  (Cmd+G)");
    m.addItem (1, "Open disk...  (Cmd+O)");
    m.addSubMenu ("Open recent", recent, ! files.isEmpty());
    m.addItem (2, "Open session...  (Cmd+Shift+O)");
    m.addSeparator();
    m.addItem (3, "Save disk as...  (Cmd+S)", hasDisk);
    m.addItem (4, "Save session...  (Cmd+Shift+S)", hasDisk);
    m.addSeparator();
    m.addItem (15, "Save this voice to My voices...", hasDisk && proc.getEditIndex() >= 0);
    m.addItem (16, "Show the My voices folder");
    m.addItem (8, "Export this voice as SysEx (for the hardware synth)...", hasDisk && proc.getEditIndex() >= 0);
    m.addItem (9, "Export all voices as SysEx (for the hardware synth)...", hasDisk);
    m.addItem (10, "Export to DAW (stems, MIDI, voices, project)...", hasDisk && ! proc.getSequence().empty());
    if (proc.getPatternMode() > 0 || proc.getClipMode() >= 0)          // (the song's audio is in Export to DAW: its full mix)
        m.addItem (17, String (proc.getClipMode() >= 0 ? "Bounce the clip" : "Bounce the pattern") + " to an audio file (WAV or FLAC)...", hasDisk);
    m.addItem (19, "Bounce a folder of disks to audio files...");
    if (proc.isFileRecording()) m.addItem (18, "Stop recording to the file (" + proc.getFileRecordingFile().getFileName() + ")");
    else m.addItem (18, "Record to an audio file (everything you hear, until you stop)...");
    m.addSeparator();
    {
        PopupMenu waves;
        const bool building = proc.romProgress.load() >= 0;
        waves.addSectionHeader ("Now: " + proc.waveStatus());     // which waves are sounding (your folder or not)
        waves.addItem (20, String ("Evenkeel wave ROM ") + evk::rom::kVersion
                           + (building ? "  (building: " + String (proc.romProgress.load()) + " of " + juce::String (evk::rom::kWaves) + ")" : proc.isRomInstalled() ? String() : String ("  (builds in a minute or so)")),
                       ! building, proc.usingRom());
        waves.addItem (21, "Quick stand-ins (built in, simpler)", true, ! proc.usingRom());
        waves.addSeparator();
        waves.addItem (6, "Your sample folder...  (WAV files that replace any of the 112 waves)");
        waves.addItem (7, "Stop using your sample folder", proc.getWaveFolder() != File());
        waves.addSeparator();
        waves.addItem (22, "Rebuild the wave ROM", ! building);
        waves.addItem (23, "Show the wave ROM folder", proc.isRomInstalled());
        m.addSubMenu ("Wave sounds", waves);
    }
    {
        PopupMenu bank;
        bank.addSectionHeader (bankName.isNotEmpty() ? "Now: " + (proc.isEvenkeelBank() ? String ("Evenkeel's own 64 voices") : bankName)
                                                      : String ("No internal bank yet"));
        bank.addItem (35, "Evenkeel's own 64 voices", true, proc.isEvenkeelBank());
        bank.addItem (30, "Use this disk's voices as the internal bank", hasDisk && ! proc.isInternalBankLoaded());
        bank.addItem (31, "Choose a disk for the internal bank...");
        bank.addItem (32, "Open the internal bank (play and edit its voices)", bankName.isNotEmpty() && ! proc.isInternalBankLoaded());
        bank.addSeparator();
        bank.addItem (33, "Import voices or multis from a SysEx file (.syx)...");
        bank.addItem (34, "Receive voices from the hardware synth over MIDI...");
        m.addSubMenu ("Internal bank", bank);
    }
    {
        PopupMenu pre;
        const bool p1 = proc.getPresetBank (1) != nullptr, p2 = proc.getPresetBank (2) != nullptr;
        pre.addSectionHeader (String ("P1: ") + (p1 ? "the synth's own voices" : "Evenkeel's stand-ins")
                              + String (", P2: ") + (p2 ? "the synth's own voices" : "Evenkeel's stand-ins"));
        const int np = proc.presetPanCount(), nt = proc.presetTuningCount();
        pre.addSectionHeader ("Preset pans: " + (np > 0 ? "the synth's own (" + String (np) + " of 64)" : String ("rebuilt from the manual"))
                              + ", micro tunings: " + (nt > 0 ? "the synth's own (" + String (nt) + " dumped)" : String ("rebuilt from the manual")));
        pre.addItem (36, "Use the synth's own presets from dumps (voices, pans, micro tunings; .syx)...");
        pre.addItem (37, "Back to Evenkeel's stand-ins", p1 || p2 || np > 0 || nt > 0);
        m.addSubMenu ("Preset voices (P1, P2)", pre);
    }
    {
        PopupMenu cards;
        cards.addSectionHeader ("Voice card: " + (proc.getVoiceCard() != nullptr ? proc.voiceCardName() : String ("none inserted")));
        cards.addItem (38, "Insert a voice card (a .syx dump or an SY77 disk file)...");
        const auto recent = proc.recentVoiceCards();
        for (int i = 0; i < recent.size(); ++i)
            cards.addItem (60 + i, "Insert " + File (recent[i]).getFileName(), File (recent[i]).existsAsFile(),
                           File (recent[i]).getFileName() == proc.voiceCardName());
        cards.addItem (39, "Eject the voice card", proc.getVoiceCard() != nullptr);
        const int w = proc.waveCardWaves();
        cards.addSectionHeader ("Waveform card: " + (w > 0 ? String (w) + " waves, from your sample folder (files C001 ...)"
                                                           : String ("none (card waves play a stand-in)")));
        cards.addItem (40, "Choose a sample folder with card waves... (File > Wave sounds)", false);
        m.addSubMenu ("Cards", cards);
    }
    m.addSeparator();
   #if JucePlugin_Build_Standalone
    if (StandalonePluginHolder::getInstance() != nullptr) m.addItem (12, "Audio and MIDI settings...");
   #endif
    m.addItem (24, String ("Send to the SY77...") + (proc.getHardwareSettings().on && proc.hwConnected() ? "  (on)" : ""));
    m.addItem (5, "Close disk", hasDisk);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (fileButton), [this, files] (int r)
    {
        if (r == 1) chooseDisk();
        else if (r == 2) chooseSession (false);
        else if (r == 3) chooseSave();
        else if (r == 4) chooseSession (true);
        else if (r == 5)
        {
            auto close = [this] { proc.closeDisk(); refreshAll(); AccessibilityHandler::postAnnouncement ("Disk closed", AccessibilityHandler::AnnouncementPriority::medium); };
            if (proc.hasUnsavedEdits() || proc.hasUnsavedSequence())
                AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Close without saving?",
                                              proc.hasUnsavedEdits() ? "This disk has unsaved edits. Save disk or Save session keeps them."
                                                                     : "The song has unsaved recording or edits. Save session keeps them.",
                                              "Close without saving", "Cancel", this,
                                              ModalCallbackFunction::create ([close] (int ok) { if (ok != 0) close(); }));
            else close();
        }
        else if (r == 6) chooseWaveFolder();
        else if (r == 8 || r == 9) exportSysEx (r == 9);
        else if (r == 15) saveToLibraryDialog();
        else if (r == 17) bounceDialog();
        else if (r == 19) folderBounceDialog();
        else if (r == 24) showHardwarePanel();
        else if (r == 18)
        {
            if (proc.isFileRecording())
            {
                const auto f = proc.getFileRecordingFile();
                const int secs = (int) proc.fileRecordingSeconds();
                proc.stopFileRecording();
                refreshDiskLabel();
                AccessibilityHandler::postAnnouncement ("Recording stopped: " + String (secs) + " seconds saved to " + f.getFileName(), AccessibilityHandler::AnnouncementPriority::high);
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Recording saved",
                    String (secs / 60) + ":" + String (secs % 60).paddedLeft ('0', 2) + " saved to " + f.getFullPathName() + ".");
            }
            else recordToFileDialog();
        }
        else if (r == 16)
        {
            const auto f = EvenkeelProcessor::libraryFolder();
            f.createDirectory();
            f.revealToUser();
        }
        else if (r == 10) ExportView::show (proc, this);
        else if (r == 11) newSong();
        else if (r == 13) newSong (false);
        else if (r == 14) showGenerator();
        else if (r == 30)
        {
            String err;
            if (proc.setInternalBank (proc.getDiskFile(), err))
                AccessibilityHandler::postAnnouncement ("Internal bank set: " + proc.internalBankName() + ". New song starts with these voices.",
                                                        AccessibilityHandler::AnnouncementPriority::medium);
            else AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't set the internal bank", err);
        }
        else if (r == 31) chooseInternalBank();
        else if (r == 33) importSysExFile();
        else if (r == 35)
        {
            auto use = [this] { String err; bankChanged (proc.useEvenkeelBank (err) ? String ("The internal bank is Evenkeel's own 64 voices again.") : "Couldn't: " + err); };
            if (proc.isEvenkeelBank()) return;
            AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Use Evenkeel's own voices?",
                                          "This replaces the internal bank (" + proc.internalBankName() + ") with Evenkeel's own 64 voices. "
                                          "Your disks aren't changed; to get that bank back, choose its disk again (File > Internal bank).",
                                          "Use Evenkeel's voices", "Cancel", this,
                                          ModalCallbackFunction::create ([use] (int ok) { if (ok != 0) use(); }));
        }
        else if (r == 34) receiveVoices();
        else if (r == 36)
        {
            chooser = std::make_unique<FileChooser> ("Dumps of the synth's presets (voices, pans, micro tunings: choose any number)", File(), "*.syx");
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                                  [this] (const FileChooser& fc)
            {
                if (fc.getResults().isEmpty()) return;
                const auto msg = proc.importPresetDataFiles (fc.getResults());
                refreshAll();
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Preset voices", msg);
            });
        }
        else if (r == 38) insertCardDialog();
        else if (r == 39) { proc.ejectVoiceCard(); refreshAll();
                            AccessibilityHandler::postAnnouncement ("Voice card ejected", AccessibilityHandler::AnnouncementPriority::medium); }
        else if (r >= 60 && r < 70)
        {
            const auto recent = proc.recentVoiceCards();
            if (r - 60 < recent.size())
            {
                const auto msg = proc.insertVoiceCard (File (recent[r - 60]));
                refreshAll();
                AccessibilityHandler::postAnnouncement (msg, AccessibilityHandler::AnnouncementPriority::medium);
            }
        }
        else if (r == 37) { proc.forgetPresetDumps(); refreshAll();
                            AccessibilityHandler::postAnnouncement ("Presets: Evenkeel's stand-ins again", AccessibilityHandler::AnnouncementPriority::medium); }
        else if (r == 32)
        {
            auto open = [this] { String err; if (proc.loadInternalBank (err)) refreshAll();
                                 else AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't open the internal bank", err); };
            if (proc.hasUnsavedEdits() || proc.hasUnsavedSequence())
                AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Open the internal bank?",
                                              "The open disk or song has unsaved changes. Save disk or Save session keeps them.",
                                              "Open the bank", "Cancel", this, ModalCallbackFunction::create ([open] (int ok) { if (ok != 0) open(); }));
            else open();
        }
       #if JucePlugin_Build_Standalone
        else if (r == 12) { if (auto* h = StandalonePluginHolder::getInstance()) h->showAudioSettingsDialog(); }
       #endif
        else if (r == 7)
        {
            String report;
            proc.setWaveFolder (File(), report);
            refreshAll();
            AccessibilityHandler::postAnnouncement (proc.waveStatus(), AccessibilityHandler::AnnouncementPriority::medium);
        }
        else if (r == 20 || r == 21)
        {
            proc.setUseRom (r == 20);
            refreshAll();
            AccessibilityHandler::postAnnouncement (proc.waveStatus(), AccessibilityHandler::AnnouncementPriority::medium);
        }
        else if (r == 22)
        {
            proc.buildRom();
            AccessibilityHandler::postAnnouncement ("Rebuilding Evenkeel's wave ROM", AccessibilityHandler::AnnouncementPriority::medium);
        }
        else if (r == 23) EvenkeelProcessor::romFolder().revealToUser();
        else if (r >= 100 && r - 100 < files.size()) openFile (File (files[r - 100]));
    });
}

void EvenkeelEditor::exportSysEx (bool allVoices)
{
    const auto* d = allVoices ? proc.getDisk() : proc.getEditDisk();
    if (d == nullptr) return;
    const int k = allVoices ? proc.getVoiceIndex() : proc.getEditIndex();
    if (! allVoices && k < 0) return;
    String name = allVoices ? proc.getDiskFile().getFileNameWithoutExtension() + " all voices"
                            : String (k + 1).paddedLeft ('0', 2) + " " + String (d->voices[(size_t) k].name).trim();
    name = File::createLegalFileName (name) + ".syx";
    chooser = std::make_unique<FileChooser> (allVoices ? "Export every voice as SysEx" : "Export this voice as SysEx",
                                             proc.getDiskFile().getSiblingFile (name), "*.syx");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this, allVoices, k] (const FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == File()) return;
            if (! f.hasFileExtension ("syx")) f = f.withFileExtension ("syx");
            const auto* disk = allVoices ? proc.getDisk() : proc.getEditDisk();
            if (disk == nullptr) return;
            std::vector<uint8_t> bytes;
            String what;
            if (allVoices)
            {
                int written = 0, skipped = 0;
                bytes = evk::allVoicesSysEx (*disk, written, skipped);
                what = String (written) + " voices";
            }
            else
            {
                std::string why;
                if (! evk::voiceToSysEx (*disk, k, false, bytes, why))
                {
                    AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't export", "This voice can't be exported: " + String (why));
                    return;
                }
                what = "voice " + String (k + 1);
            }
            if (! f.replaceWithData (bytes.data(), bytes.size()))
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't export", "Couldn't write " + f.getFullPathName());
                return;
            }
            AccessibilityHandler::postAnnouncement ("Exported " + what, AccessibilityHandler::AnnouncementPriority::high);
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Exported " + what,
                "Saved " + f.getFileName() + ". Send it to the hardware synth with a SysEx app (for example SysEx Librarian on the Mac) "
                "with the synth's MIDI receive and memory protect settings allowing bulk dumps. Each voice goes to its own internal "
                "slot (I01-I64), so the synth's voices in those slots are replaced: save them to a card or disk first.");
        });
}

// ---------------------------------------------------------------- audio files
static File audioFolder (EvenkeelProcessor& proc)
{
    auto f = proc.getDiskFile().getParentDirectory();
    if (! f.isDirectory() || proc.isInternalBankLoaded()) f = File::getSpecialLocation (File::userMusicDirectory);
    if (! f.isDirectory()) f = File::getSpecialLocation (File::userDocumentsDirectory);
    return f;
}

static String audioBaseName (EvenkeelProcessor& proc)
{
    const auto* d = proc.getDisk();
    String n = proc.isInternalBankLoaded() ? String ("Evenkeel") : proc.getDiskFile().getFileNameWithoutExtension();
    if (d != nullptr && String (d->title).trim().isNotEmpty() && ! proc.isInternalBankLoaded()) n << " " << String (d->title).trim();
    return File::createLegalFileName (n);
}

// The bounce runs on its own thread with a progress bar and Cancel; the copy it plays is made first, here.
class BounceWindow : public ThreadWithProgressWindow
{
public:
    BounceWindow (std::unique_ptr<EvenkeelProcessor> c, File to, double rate, Component* parent)
        : ThreadWithProgressWindow ("Bouncing to " + to.getFileName(), true, true, 10000, "Cancel", parent),
          copy (std::move (c)), file (std::move (to)), sr (rate) {}
    void run() override
    {
        std::thread watch;
        std::atomic<bool> finished { false };
        watch = std::thread ([this, &finished]
        {
            while (! finished.load())
            {
                setProgress (progress.load());
                if (threadShouldExit()) cancel.store (true);
                Thread::sleep (50);
            }
        });
        result = copy->bounceTo (file, sr, progress, cancel);
        finished.store (true);
        watch.join();
    }
    void threadComplete (bool userPressedCancel) override
    {
        copy.reset();
        if (userPressedCancel || result == "Cancelled.")
            AccessibilityHandler::postAnnouncement ("Bounce cancelled", AccessibilityHandler::AnnouncementPriority::high);
        else if (result.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't bounce", result);
        else
        {
            AccessibilityHandler::postAnnouncement ("Bounced to " + file.getFileName(), AccessibilityHandler::AnnouncementPriority::high);
            const auto f = file;
            AlertWindow::showOkCancelBox (MessageBoxIconType::InfoIcon, "Bounced", "Saved " + f.getFullPathName() + ".", "Show the file", "OK", nullptr,
                                          ModalCallbackFunction::create ([f] (int show) { if (show != 0) f.revealToUser(); }));
        }
        delete this;
    }
private:
    std::unique_ptr<EvenkeelProcessor> copy;
    File file;
    double sr;
    std::atomic<float> progress { 0 };
    std::atomic<bool> cancel { false };
    String result;
};

// Every song in a folder of disks, one after another, with the overall progress and Cancel.
class FolderBounceWindow : public ThreadWithProgressWindow
{
public:
    FolderBounceWindow (File source, File dest, bool useFlac, double rate, Component* parent)
        : ThreadWithProgressWindow ("Bouncing the songs in " + source.getFileName(), true, true, 20000, "Cancel", parent),
          from (std::move (source)), to (std::move (dest)), flac (useFlac), sr (rate) {}
    void run() override
    {
        std::atomic<bool> stop { false };
        std::atomic<bool> finished { false };
        std::thread watch ([this, &stop, &finished] { while (! finished.load()) { if (threadShouldExit()) stop.store (true); Thread::sleep (50); } });
        report = EvenkeelProcessor::bounceFolder (from, to, flac, sr, [this] (int i, int n, const String& name, float within)
        {
            setProgress (n > 0 ? (i + within) / (double) n : 0.0);
            setStatusMessage ("Song " + String (i + 1) + " of " + String (n) + ": " + name);
        }, stop);
        finished.store (true);
        watch.join();
    }
    void threadComplete (bool userPressedCancel) override
    {
        AccessibilityHandler::postAnnouncement (userPressedCancel ? "Stopped. The songs done so far are saved." : "All the songs are bounced",
                                                AccessibilityHandler::AnnouncementPriority::high);
        const auto folder = to;
        const auto lines = StringArray::fromLines (report);
        String shortReport;                                  // the first lines; the whole report is in the folder
        for (int i = 0; i < lines.size() && i < 24; ++i) shortReport << lines[i] << "\n";
        if (lines.size() > 24) shortReport << "...\n";
        AlertWindow::showOkCancelBox (MessageBoxIconType::InfoIcon, userPressedCancel ? "Stopped" : "Done",
                                      shortReport + "\nThe whole report is \"Evenkeel report.txt\" in " + folder.getFullPathName() + ".",
                                      "Show the folder", "OK", nullptr,
                                      ModalCallbackFunction::create ([folder] (int show) { if (show != 0) folder.revealToUser(); }));
        delete this;
    }
private:
    File from, to;
    bool flac;
    double sr;
    String report;
};

void EvenkeelEditor::folderBounceDialog()
{
    auto start = proc.getDiskFile().getParentDirectory();
    if (! start.isDirectory()) start = File::getSpecialLocation (File::userDocumentsDirectory);
    chooser = std::make_unique<FileChooser> ("Choose the folder of disks to bounce (folders inside it are included)", start);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& fc)
    {
        const auto from = fc.getResult();
        if (! from.isDirectory()) return;
        const auto to = from.getChildFile ("Evenkeel audio");
        const auto scan = EvenkeelProcessor::scanFolder (from, to);
        if (scan.songs.isEmpty())
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "No songs found",
                "No disk in " + from.getFullPathName() + " (or the folders in it) has a song to bounce."
                + (scan.notes.isEmpty() ? String() : "\n\n" + scan.notes.joinIntoString ("\n")));
            return;
        }
        String msg = String (scan.songs.size()) + (scan.songs.size() == 1 ? " disk has a song" : " disks have songs") + " to bounce, each as its disk plays here. "
                     "They'll be saved in " + to.getFullPathName() + ", in the same folders as the disks (a file of the same name is replaced).";
        if (! scan.notes.isEmpty()) msg << "\n\n" << scan.notes.size() << (scan.notes.size() == 1 ? " file looks like" : " files look like")
                                        << " an SY77 disk but won't be rendered; the report will list them and why.";
        msg << "\n\nWAV (24-bit) or FLAC (smaller, loses nothing)?";
        const double sr = proc.currentSampleRate() > 0 ? proc.currentSampleRate() : 48000.0;
        AlertWindow::showYesNoCancelBox (MessageBoxIconType::QuestionIcon, "Bounce a folder of disks", msg, "WAV", "FLAC", "Cancel", this,
            ModalCallbackFunction::create ([this, from, to, sr] (int r)
            {
                if (r == 0) return;                          // Cancel
                (new FolderBounceWindow (from, to, r == 2, sr, this))->launchThread();
            }));
    });
}

void EvenkeelEditor::bounceDialog()
{
    const bool pattern = proc.getPatternMode() > 0 || proc.getClipMode() >= 0;
    auto suggestion = audioFolder (proc).getChildFile (audioBaseName (proc) + (pattern ? " pattern" : "") + ".wav");
    for (int n = 2; suggestion.existsAsFile() && n < 100; ++n)
        suggestion = suggestion.getSiblingFile (audioBaseName (proc) + (pattern ? " pattern " : " ") + String (n) + ".wav");
    chooser = std::make_unique<FileChooser> (String ("Bounce the ") + (pattern ? "pattern" : "song") + " to a WAV file (24-bit), or name it .flac for FLAC",
                                             suggestion, "*.wav;*.flac");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this] (const FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == File()) return;
            if (! f.hasFileExtension ("wav;flac")) f = f.withFileExtension ("wav");
            String why;
            auto copy = proc.makeBounceCopy (why);
            if (copy == nullptr) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't bounce", why); return; }
            const double sr = proc.currentSampleRate() > 0 ? proc.currentSampleRate() : 48000.0;
            (new BounceWindow (std::move (copy), f, sr, this))->launchThread();
        });
}

void EvenkeelEditor::recordToFileDialog()
{
    auto suggestion = audioFolder (proc).getChildFile (audioBaseName (proc) + " take.wav");
    for (int n = 2; suggestion.existsAsFile() && n < 1000; ++n)
        suggestion = suggestion.getSiblingFile (audioBaseName (proc) + " take " + String (n) + ".wav");
    chooser = std::make_unique<FileChooser> ("Record everything you hear to a WAV file (24-bit), or name it .flac for FLAC", suggestion, "*.wav;*.flac");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this] (const FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == File()) return;
            if (! f.hasFileExtension ("wav;flac")) f = f.withFileExtension ("wav");
            String why;
            if (! proc.startFileRecording (f, why)) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't record", why); return; }
            refreshDiskLabel();
            AccessibilityHandler::postAnnouncement ("Recording to " + f.getFileName() + ". Choose File, Stop recording to the file, when you're done.",
                                                    AccessibilityHandler::AnnouncementPriority::high);
        });
}

void EvenkeelEditor::saveToLibraryDialog()
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    if (d == nullptr || k < 0) return;
    const auto folder = EvenkeelProcessor::libraryFolder();
    folder.createDirectory();
    const auto name = File::createLegalFileName (String (d->voices[(size_t) k].name).trim().isEmpty() ? String ("Voice") : String (d->voices[(size_t) k].name).trim());
    auto suggestion = folder.getChildFile (name + ".syx");
    for (int n = 2; suggestion.existsAsFile() && n < 100; ++n) suggestion = folder.getChildFile (name + " " + String (n) + ".syx");
    chooser = std::make_unique<FileChooser> ("Save this voice to My voices (make a folder for it if you like)", suggestion, "*.syx");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this] (const FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == File()) return;
            if (! f.hasFileExtension ("syx")) f = f.withFileExtension ("syx");
            String why;
            if (! proc.saveToLibrary (f, why))
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't save the voice", why);
                return;
            }
            const bool inside = f.isAChildOf (EvenkeelProcessor::libraryFolder());
            AccessibilityHandler::postAnnouncement ("Saved " + f.getFileNameWithoutExtension() + (inside ? " to My voices" : ""), AccessibilityHandler::AnnouncementPriority::high);
            if (! inside)
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Saved",
                    "Saved " + f.getFileName() + ". It's outside the My voices folder, so it won't be in the My voices bank: "
                    "files there (and in folders inside it) are listed.");
            refreshAll();
        });
}

void EvenkeelEditor::chooseWaveFolder()
{
    chooser = std::make_unique<FileChooser> ("Choose a folder of WAV files named by wave number, e.g. \"026 Strings C3.wav\"",
                                             proc.getWaveFolder(), "*");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& fc)
    {
        const auto dir = fc.getResult();
        if (! dir.isDirectory()) return;
        String report;
        const bool ok = proc.setWaveFolder (dir, report);
        refreshAll();
        AlertWindow::showMessageBoxAsync (ok ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon,
                                          ok ? "Sample folder" : "No samples loaded",
                                          (ok ? proc.waveStatus() + ".\n\n" : String()) + report
                                          + "\n\nNaming: the wave number first (1-112, as in the manual), then anything. A note name such as C3 "
                                            "sets the root (middle C = C3); otherwise the file's own root note is used, or C3. Several files with "
                                            "the same number make a multi-sample. Loop points in the file are used. Card waves: c001, c002...");
    });
}

void EvenkeelEditor::doUndo (bool redoInstead)
{
    const String what = redoInstead ? proc.redo() : proc.undo();
    if (what.isEmpty()) return;
    AccessibilityHandler::postAnnouncement ((redoInstead ? "Redid " : "Undid ") + what, AccessibilityHandler::AnnouncementPriority::medium);
    refreshAll();
}

void EvenkeelEditor::updateFileButtons()
{
    const auto* d = proc.getEditDisk();
    revertButton.setEnabled (d != nullptr && proc.getEditIndex() >= 0 && d->voiceEdited (proc.getEditIndex()));
    const bool bankVoice = proc.getEditBank() != EvenkeelProcessor::BankInternal;
    revertButton.setTitle (bankVoice ? "Revert to original" : "Revert voice");      // (the button says Revert: the rail is narrow)
    revertButton.setTooltip (bankVoice ? "Put back the bank's own version of this voice (your edits of it are dropped; undo brings them back)"
                                       : "Put back this voice as it was when the disk was loaded or saved");
    undoButton.setEnabled (proc.canUndo());
    redoButton.setEnabled (proc.canRedo());
    undoButton.setTitle (proc.canUndo() ? "Undo " + proc.undoName() : String ("Undo"));
    undoButton.setTooltip (proc.canUndo() ? "Undo " + proc.undoName() + " (Cmd+Z)" : String ("Nothing to undo"));
    redoButton.setTitle (proc.canRedo() ? "Redo " + proc.redoName() : String ("Redo"));
    redoButton.setTooltip (proc.canRedo() ? "Redo " + proc.redoName() + " (Cmd+Shift+Z)" : String ("Nothing to redo"));
}

static String slotLabel (int row);

void EvenkeelEditor::refreshAll()
{
    const auto* disk = proc.getDisk();
    refreshDiskLabel();
    refreshBankRail();
    if (disk != shownDisk)
    {
        shownDisk = disk;
        songView.rebuild();
        multiView.rebuild();
    }
    songView.refresh();
    multiView.refresh();

    signalStrip.elementTabs.clear();
    const bool empty = disk == nullptr || proc.getVoiceIndex() < 0;
    if (welcome.isVisible() != empty)
    {
        welcome.setVisible (empty);
        mainTabs.setVisible (! empty);
    }
    if (empty) welcome.refresh();
    voicesHeading.setText (empty ? "NO DISK OPEN" : proc.isInternalBankLoaded() ? "INTERNAL BANK" : "VOICES ON DISK", dontSendNotification);
    bankBox.changeItemText (1, proc.isInternalBankLoaded() ? "Internal" : "Internal (the disk)");
    bankBox.changeItemText (4, proc.getVoiceCard() != nullptr ? "Card: " + File (proc.voiceCardName()).getFileNameWithoutExtension() : String ("Card"));
    updateFileButtons();
    editView.refresh();
    if (empty)
    {
        panel.lcd.set ("No disk loaded", "Choose Open disk and open a .T01 ... .T05 file");
        showElement (-1);
        resized();
        return;
    }
    const auto* ed = proc.getEditDisk();
    const auto& v = ed != nullptr && proc.getEditIndex() >= 0 ? ed->voices[(size_t) proc.getEditIndex()] : disk->voices[(size_t) proc.getVoiceIndex()];
    int fm = 0, smp = 0;
    String algs;
    for (auto& e : v.elements)
    {
        if (e.type == evk::Element::Type::FM) { ++fm; algs << (algs.isEmpty() ? "" : "/") << e.fm.algNum; }
        else ++smp;
    }
    panel.lcd.set (lcdLine1(),
                   "MODE " + String (v.modeName) + "   FM " + String (fm) + "   SAMPLE " + String (smp) + (algs.isNotEmpty() ? "   ALG " + algs : String()));
    if (const int a = proc.getAuditionIndex(); a >= 0)       // a voice from another bank: say which on the LCD
        panel.lcd.set (EvenkeelProcessor::bankName (proc.getAuditionBank()).replace ("Preset ", "P") + " " + slotLabel (a) + "  "
                           + proc.bankVoiceName (proc.getAuditionBank(), a) + (ed != nullptr && ed->voiceEdited (proc.getEditIndex()) ? "  *edited" : ""),
                       "MODE " + String (v.modeName) + "   FM " + String (fm) + "   SAMPLE " + String (smp) + (algs.isNotEmpty() ? "   ALG " + algs : String()));
    int firstFm = -1;
    for (size_t i = 0; i < v.elements.size(); ++i)
    {
        const auto& e = v.elements[i];
        const bool isFm = e.type == evk::Element::Type::FM;
        auto* b = signalStrip.elementTabs.add (new TextButton ("El " + String ((int) i + 1) + (isFm ? String::fromUTF8 (" \xc2\xb7 FM") : String::fromUTF8 (" \xc2\xb7 Sample"))));
        b->setTitle ("Element " + String ((int) i + 1) + (isFm ? ", FM" : ", sample"));
        b->setClickingTogglesState (true);
        b->setRadioGroupId (77);
        b->setHasFocusOutline (true);
        const int idx = (int) i;
        b->onClick = [this, idx] {
            proc.setEditElement (idx);               // the controls (and the Edit tab) edit this element
            showElement (idx);
            panel.refreshControls();
            editView.refresh();
            layoutVoicePanel();
        };
        signalStrip.addAndMakeVisible (b);
        if (firstFm < 0 && isFm) firstFm = (int) i;
    }
    showElement (v.isDrumSet ? -1 : jmax (0, proc.getEditElement()));
    panel.refreshControls();
    resized();
}

void EvenkeelEditor::showElement (int index)
{
    elementIndex = index;
    const auto* disk = proc.getEditDisk();
    const evk::Voice* v = (disk && proc.getEditIndex() >= 0) ? &disk->voices[(size_t) proc.getEditIndex()] : nullptr;
    const evk::Element* e = (v && index >= 0 && index < (int) v->elements.size()) ? &v->elements[(size_t) index] : nullptr;
    for (int i = 0; i < signalStrip.elementTabs.size(); ++i) signalStrip.elementTabs[i]->setToggleState (i == index, dontSendNotification);

    const bool isFm = e && e->type == evk::Element::Type::FM;
    signalStrip.setFm (isFm);
    signalStrip.flow.setElement (isFm ? e : nullptr);
    String shortNote, longNote;                  // one short line on the strip, the rest behind its info button
    auto waveText = [this] (int source, int wave)
    {
        String t = evk::WaveBank::waveLabel (source, wave);
        if (source == 1) t << " " << evk::WaveBank::cardName (wave);
        return t;
    };
    auto waveFrom = [this] (int source, int wave)
    {
        const auto* ws = source == 0 ? proc.getWaveBank().preset (wave) : source == 1 ? proc.getWaveBank().card (wave) : nullptr;
        return ws == nullptr ? String() : ws->standIn ? String ("a quick stand-in")
             : File (ws->file).isAChildOf (EvenkeelProcessor::romFolder()) ? String ("Evenkeel's wave ROM") : String ("your sample");
    };
    if (v && v->isDrumSet)
    {
        int used = 0;
        int card = 0;
        for (auto& k : v->drumKeys) { used += (k.out1 || k.out2); card += (k.out1 || k.out2) && k.source == 1; }
        shortNote = "Drum set: " + String (used) + " of 61 keys";
        longNote = "Each key from C1 to C6 plays one wave. "
                   + (card > 0 ? String (card) + " keys use the Drums 1 card's waves (Evenkeel's wave ROM has its own versions; your own card samples "
                                 "go in your sample folder as c001 ... c012). " : String())
                   + proc.waveStatus() + ". Edit the keys in the Edit tab, job Drum keys.";
    }
    else if (e && ! isFm)
    {
        shortNote = "Sample element " + String (index + 1) + ": " + waveText (e->wm.source, e->wm.wave);
        const auto from = waveFrom (e->wm.source, e->wm.wave);
        longNote = "Plays " + waveText (e->wm.source, e->wm.wave) + (from.isNotEmpty() ? " from " + from : String()) + ". "
                   "The wave goes through the element's filters to its pan and the effects. Envelope, pitch, LFO and filters: Edit tab, sample jobs.";
    }
    else if (isFm)
    {
        shortNote = "Algorithm " + String (e->fm.algNum);
        longNote = evk_ui::describeRouting (e->fm);
    }
    signalStrip.note.setText (shortNote, dontSendNotification);
    signalStrip.info.setInfo (longNote, shortNote);

    panel.showModulation (isFm ? &e->fm : nullptr, v);
    panel.showOutput (v, disk);
    const auto routing = isFm ? evk::analyseRouting (e->fm) : evk::Routing {};
    for (int i = 0; i < 6; ++i)
    {
        panel.cards[(size_t) i].setVisible (isFm);
        if (isFm)
        {
            const auto& o = e->fm.ops[i];
            const bool car = std::find (routing.carriers.begin(), routing.carriers.end(), o.op) != routing.carriers.end();
            panel.cards[(size_t) i].set (&o, car);
        }
    }
    signalStrip.resized();
    if (auto* p = signalStrip.getParentComponent()) p->resized();
    panel.repaint();
}

void EvenkeelEditor::showEditElement()
{
    const auto* disk = proc.getEditDisk();
    if (disk == nullptr || proc.getEditIndex() < 0) return;
    const bool drums = disk->voices[(size_t) proc.getEditIndex()].isDrumSet;
    showElement (drums ? -1 : proc.getEditElement());
    panel.refreshControls();
    layoutVoicePanel();
}

// ---------------------------------------------------------------- voice list (one bank at a time)
static String slotLabel (int row) { return row < 64 ? String (evk::slotName (row)) : String (row + 1); }

void EvenkeelEditor::layoutVoiceRail()
{
    auto rr = voiceRail.getLocalBounds();
    auto head = rr.removeFromTop (30).reduced (8, 4);
    revertButton.setBounds (head.removeFromRight (64));
    const bool hasDisk = proc.getDisk() != nullptr;
    voicesHeading.setVisible (! hasDisk);
    bankBox.setVisible (hasDisk);
    voicesHeading.setBounds (head);
    bankBox.setBounds (head.removeFromLeft (jmin (head.getWidth() - 4, 150)));
    if (auditionNote.isVisible())
    {
        auto foot = rr.removeFromBottom (92).reduced (8, 4);
        copyToInternal.setBounds (foot.removeFromBottom (26).removeFromLeft (170));
        auditionNote.setBounds (foot);
    }
    else if (copyToInternal.isVisible())
        copyToInternal.setBounds (rr.removeFromBottom (34).reduced (8, 4).removeFromLeft (170));
    voiceList.setBounds (rr.reduced (4, 4));
    bankNote.setBounds (rr.reduced (12, 40).withHeight (80));
    insertCard.setBounds (bankNote.getBounds().getCentreX() - 80, bankNote.getBottom() + 6, 160, 28);
}

void EvenkeelEditor::refreshBankRail()
{
    const int bank = proc.getBrowseBank();
    if (bankBox.getSelectedId() != bank + 1) bankBox.setSelectedId (bank + 1, dontSendNotification);
    const bool empty = proc.bankSize (bank) == 0;
    bankNote.setText (bank == EvenkeelProcessor::BankCard ? "No voice card inserted."
                      : bank == EvenkeelProcessor::BankLibrary ? "No voices in My voices yet. Choose File > Save this voice to My voices, "
                                                                 "or put .syx voice files in the folder (File > Show the My voices folder)."
                      : "No voices here.", dontSendNotification);
    bankNote.setVisible (empty && proc.getDisk() != nullptr);
    insertCard.setVisible (bank == EvenkeelProcessor::BankCard && proc.getDisk() != nullptr);
    if (bank == EvenkeelProcessor::BankCard && ! empty) insertCard.setVisible (false);
    voiceList.setVisible (! empty || proc.getDisk() == nullptr);
    const int a = proc.getAuditionIndex();
    const bool auditioning = a >= 0 && proc.getAuditionBank() != EvenkeelProcessor::BankInternal;
    if (auditioning)
    {
        const int ab = proc.getAuditionBank();
        String t = "Playing " + EvenkeelProcessor::bankName (ab) + " " + slotLabel (a) + " " + proc.bankVoiceName (ab, a);
        if (proc.bankVoiceIsStandIn (ab, a))
            if (const auto* v = proc.bankVoice (ab, a)) t << " (Evenkeel's stand-in " << String (v->name).trim() << ")";
        if (ab == EvenkeelProcessor::BankLibrary)
            t << ". The Voice and Edit tabs edit it, and your changes are saved into its file in My voices"
              << (proc.bankVoiceEdited (ab, a) ? " (Revert to original puts it back as it was when you chose it)." : ".");
        else
        {
            t << ". The Voice and Edit tabs edit it here: your version is kept beside the bank";
            if (proc.bankVoiceIsStandIn (ab, a)) t << " (as the Evenkeel voice standing in for it)";
            t << (proc.bankVoiceEdited (ab, a) ? ", and the bank's own stays as the original (Revert to original)." : ", and the bank's own stays as the original.");
        }
        auditionNote.setText (t, dontSendNotification);
    }
    auditionNote.setVisible (auditioning);
    // copying works from any bank: another bank's voice into internal memory, or the internal voice being played into
    // another internal slot (it used to be offered only for other banks, so with the internal bank showing it was gone)
    const bool internalPlaying = ! auditioning && proc.getDisk() != nullptr && proc.getVoiceIndex() >= 0;
    copyToInternal.setButtonText (auditioning ? "Copy to internal..." : "Copy to another slot...");
    copyToInternal.setTooltip (auditioning ? "Copy the voice you're playing (with your edits) into an internal slot (one undo step)"
                                           : "Copy this internal voice into another internal slot (replaces the voice there; one undo step)");
    copyToInternal.setVisible (auditioning || internalPlaying);
    voiceList.setTitle (EvenkeelProcessor::bankName (bank) + " voices");
    voiceList.updateContent();
    const int sel = bank == EvenkeelProcessor::BankInternal ? (proc.getAuditionBank() == EvenkeelProcessor::BankInternal ? proc.getVoiceIndex() : -1)
                                                            : (proc.getAuditionBank() == bank ? a : -1);
    if (sel >= 0) voiceList.selectRow (sel, false, true); else voiceList.deselectAllRows();
    voiceList.repaint();
    layoutVoiceRail();
}

void EvenkeelEditor::insertCardDialog()
{
    chooser = std::make_unique<FileChooser> ("A voice card: a SysEx dump of its voices, or an SY77 disk file", File(), "*.syx;*.T01;*.T02;*.T03;*.T04;*.T05");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        if (fc.getResult() == File()) return;
        const auto msg = proc.insertVoiceCard (fc.getResult());
        if (proc.getVoiceCard() != nullptr) proc.setBrowseBank (EvenkeelProcessor::BankCard);
        refreshAll();
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Voice card", msg);
    });
}

void EvenkeelEditor::chooseCopySlot()
{
    const auto* d = proc.getDisk();
    if (d == nullptr) return;
    PopupMenu m;
    m.addSectionHeader ("Copy into internal slot (replaces the voice there)");
    const bool fromInternal = proc.getAuditionBank() == EvenkeelProcessor::BankInternal;
    PopupMenu sub[4];
    for (int k = 0; k < (int) d->voices.size() && k < 64; ++k)
        sub[k / 16].addItem (k + 1, slotLabel (k) + "  " + (d->voices[(size_t) k].name.empty() ? String ("(empty)") : String (d->voices[(size_t) k].name).trim()),
                             ! (fromInternal && k == proc.getVoiceIndex()));
    for (int b = 0; b < 4; ++b) m.addSubMenu ("Internal " + String::charToString ((juce_wchar) ('A' + b)), sub[b]);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&copyToInternal), [this] (int r)
    {
        if (r <= 0) return;
        String why;
        if (! proc.copyAuditionTo (r - 1, why))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Copy to internal", why.isEmpty() ? String ("That didn't work.") : why);
        else
            AccessibilityHandler::postAnnouncement ("Copied to internal " + slotLabel (r - 1), AccessibilityHandler::AnnouncementPriority::medium);
        refreshAll();
    });
}

int EvenkeelEditor::getNumRows()
{
    return proc.bankSize (proc.getBrowseBank());
}

String EvenkeelEditor::getNameForRow (int row)
{
    const int bank = proc.getBrowseBank();
    const auto* v = proc.bankVoice (bank, row);
    if (v == nullptr) return {};
    const String kind = v->isDrumSet ? "drum set" : v->hasFM() ? (v->hasSamples() ? "FM and sample voice" : "FM voice")
                                  : (v->decoded ? "sample voice" : "empty");
    const auto name = proc.bankVoiceName (bank, row);
    const auto* d = proc.getDisk();
    return slotLabel (row) + ", " + (name.isEmpty() ? String ("empty") : name) + ", " + kind
           + (proc.bankVoiceIsStandIn (bank, row) ? ", played by Evenkeel's stand-in " + String (v->name).trim() : String())
           + (bank == EvenkeelProcessor::BankInternal ? (d != nullptr && d->voiceEdited (row) ? ", edited" : "")
                                                       : (proc.bankVoiceEdited (bank, row) ? ", your edited version" : ""));
}

void EvenkeelEditor::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    const int bank = proc.getBrowseBank();
    const auto* d = proc.getDisk();
    const auto* vp = proc.bankVoice (bank, row);
    if (d == nullptr || vp == nullptr) return;
    const auto& v = *vp;
    const String name = proc.bankVoiceName (bank, row);
    const bool standIn = proc.bankVoiceIsStandIn (bank, row);
    if (selected)
    {
        g.setColour (ui::panel2);
        g.fillRoundedRectangle (2, 1, (float) w - 4, (float) h - 2, 6);
        g.setColour (ui::signal);
        g.fillRect (2, 3, 3, h - 6);
    }
    g.setColour (ui::muted);
    g.setFont (ui::mono (11.0f));
    g.drawText (slotLabel (row), 10, 0, 28, h, Justification::centredLeft);
    g.setColour (name.isEmpty() ? ui::muted : ui::ink);
    g.setFont (ui::mono (13.0f));
    g.drawText ((name.isEmpty() ? String ("(empty)") : name) + (standIn ? " *" : ""), 38, 0, w - 108, h, Justification::centredLeft, true);
    if (bank == EvenkeelProcessor::BankInternal ? d->voiceEdited (row) : proc.bankVoiceEdited (bank, row))   // edited (internal: not yet saved)
    {
        g.setColour (ui::signal);
        g.fillEllipse ((float) w - 78, (float) h * 0.5f - 3, 6, 6);
    }
    const String tag = v.isDrumSet ? "DRUMS" : v.hasFM() ? (v.hasSamples() ? "FM+S" : "FM") : (v.decoded ? "SAMPLE" : "-");
    const Colour c = v.decoded ? ui::signal : ui::muted;
    Rectangle<float> t ((float) w - 64, 5, 54, (float) h - 10);
    g.setColour (c.withAlpha (0.7f));
    g.drawRoundedRectangle (t, 4, 1);
    g.setColour (c);
    g.setFont (ui::sans (9.5f, true));
    g.drawText (tag, t, Justification::centred);
}

void EvenkeelEditor::selectedRowsChanged (int last)
{
    if (last < 0) return;
    const int bank = proc.getBrowseBank();
    if (bank == EvenkeelProcessor::BankInternal)
    {
        if (last != proc.getVoiceIndex() || proc.getAuditionBank() != EvenkeelProcessor::BankInternal) proc.selectVoice (last);
    }
    else if (proc.getAuditionBank() != bank || last != proc.getAuditionIndex())
        proc.auditionVoice (bank, last);
}

void EvenkeelEditor::changeListenerCallback (ChangeBroadcaster*)
{
    // the processor changed (voice, multi, or restored state)
    if (keysPlay.getToggleState() != proc.computerKeysPlay) keysPlay.setToggleState (proc.computerKeysPlay, dontSendNotification);
    mod1Wheel.setValue (proc.uiMod1.load(), dontSendNotification);     // (a new disk or song puts them back to 0)
    mod2Wheel.setValue (proc.uiMod2.load(), dontSendNotification);
    refreshAll();
}

void EvenkeelEditor::timerCallback()
{
    if (proc.isFileRecording() || wasFileRecording) { wasFileRecording = proc.isFileRecording(); refreshDiskLabel(); }
    if (const float target = proc.showKeyboard ? 1.0f : 0.0f; drawerPos != target)      // slide the drawer (~0.2 s)
    {
        drawerPos = proc.reduceMotion ? target : (target > drawerPos ? jmin (target, drawerPos + 0.18f) : jmax (target, drawerPos - 0.18f));
        resized();
    }
    if (proc.editSerial.load() != seenEditSerial) { seenEditSerial = proc.editSerial.load(); refreshAfterEdit(); }
    // every knob not managed by a ParamControl (FX, Perform, Mixer, Lanes, pop-ups...) follows "Show as sliders" and the
    // palette, including ones built since the last look (an FX slot's editor, a rebuilt mixer row)
    if (++knobPoll >= 3) { knobPoll = 0; ui::styleKnobs (*this, proc.slidersNotKnobs); }
    live::follow (*this, proc);                           // controls something's moving go along with it
    // the Undo and Redo buttons follow every change, including ones made where no full refresh runs (sequencer,
    // matrix and Perform edits, or with no voice selected)
    if (++undoPoll >= 6)
    {
        undoPoll = 0;
        const String sig = String ((int) proc.canUndo()) + proc.undoName() + "|" + String ((int) proc.canRedo()) + proc.redoName();
        if (sig != shownUndoState) { shownUndoState = sig; updateFileButtons(); }
    }
    if (proc.learnSerial.load() != seenLearnSerial) { seenLearnSerial = proc.learnSerial.load(); panel.refreshControls(); editView.refreshValues(); }
    if (proc.noteOnSerial.load() != seenNoteSerial)       // playing a key picks it in the Drum keys job (the SY77's key select)
    {
        seenNoteSerial = proc.noteOnSerial.load();
        if (mainTabs.getCurrentTabIndex() == tabEdit) editView.notePlayed (proc.lastNoteOn.load());
    }
    const bool still = proc.reduceMotion;
    std::array<float, 6> m {};
    if (! still)
        for (size_t i = 0; i < 6; ++i) m[i] = proc.opMeters[i].load();
    if (signalStrip.flow.isShowing()) signalStrip.flow.setMeters (m);
    if (elementIndex >= 0)
        for (int i = 0; i < 6; ++i) panel.cards[(size_t) i].setMeter (m[(size_t) (5 - i)]);   // cards are OP6..OP1
    if (! still) panel.scopeView.repaint();
    if (const int rp = proc.romProgress.load(); rp != shownRomProgress)
    {
        if (shownRomProgress < 0 && rp >= 0)
            AccessibilityHandler::postAnnouncement ("Building Evenkeel's wave ROM in the background", AccessibilityHandler::AnnouncementPriority::low);
        shownRomProgress = rp;
        refreshDiskLabel();
    }
    if (proc.silentPartSerial.load() != seenSilentSerial)         // a voice went onto a part at volume 0
    {
        seenSilentSerial = proc.silentPartSerial.load();
        const String msg = "Part " + String (proc.silentPart + 1) + " is at volume 0 in the multi, so its voice plays silent.";
        silentBar.text.setText (msg, dontSendNotification);
        silentBar.text.setColour (Label::textColourId, ui::ink);
        silentBar.fix.setTooltip ("Sets part " + String (proc.silentPart + 1) + "'s volume to 100 (Undo puts it back)");
        silentBar.setVisible (true);
        silentBar.toFront (false);
        silentBarUntil = Time::getMillisecondCounter() + 12000;
        resized();
        AccessibilityHandler::postAnnouncement (msg + " Turn it up in the Mixer, or with the Turn it up button.", AccessibilityHandler::AnnouncementPriority::high);
    }
    if (silentBar.isVisible() && Time::getMillisecondCounter() > silentBarUntil && ! silentBar.isMouseOverOrDragging (true)) silentBar.setVisible (false);
    if (proc.romSerial.load() != seenRomSerial)
    {
        seenRomSerial = proc.romSerial.load();
        refreshAll();
        AccessibilityHandler::postAnnouncement ("Evenkeel's wave ROM is ready: " + proc.waveStatus(), AccessibilityHandler::AnnouncementPriority::medium);
    }
    transport.tick();
    switch (mainTabs.getCurrentTabIndex())
    {
        case tabSong: songView.tick (still); break;
        case tabLanes: lanesView.tick (still); break;
        default: break;
    }

    // keep computer-key playing alive after clicks on non-focusable parts of the window
    if (isShowing() && getCurrentlyFocusedComponent() == nullptr && getPeer() != nullptr && getPeer()->isFocused())
        grabKeyboardFocus();
    const bool host = proc.hostProvidesTempo();
    if (tempo.isEnabled() == host)
    {
        tempo.setEnabled (! host);
        tempo.setTooltip (host ? "Following the host's tempo" : "Tempo for the song and arpeggiator");
    }
}

// ---------------------------------------------------------------- computer keyboard
// Plays from anywhere in the window. Keys we use (and, in the standalone app, any other plain key) are consumed,
// so macOS never plays its "unhandled key" alert. Keys with Cmd/Ctrl/Alt pass through for menus and shortcuts.
static int keyOffset (int keyCode)
{
    static const char* map = "awsedftgyhujkolp;'";
    const int c = CharacterFunctions::toLowerCase ((juce_wchar) keyCode);
    for (int i = 0; map[i]; ++i) if (map[i] == c) return i;
    return -1;
}

void EvenkeelEditor::shiftOctave (int delta)
{
    releaseComputerKeys();
    computerBaseNote = jlimit (24, 96, computerBaseNote + delta);
    keyboard.setLowestVisibleKey (jlimit (0, 96, computerBaseNote - 24));
    octaveLabel.setText (noteName (computerBaseNote) + "-" + noteName (computerBaseNote + 17), dontSendNotification);
    octaveLabel.setTitle ("Computer keys play " + noteName (computerBaseNote) + " to " + noteName (computerBaseNote + 17));
    if (delta != 0)
        AccessibilityHandler::postAnnouncement ("Keys start at " + noteName (computerBaseNote), AccessibilityHandler::AnnouncementPriority::low);
}

bool EvenkeelEditor::keyPressed (const KeyPress& key)
{
    const auto mods = key.getModifiers();
    if (mods.isCommandDown())
    {
        const int k = CharacterFunctions::toLowerCase ((juce_wchar) key.getKeyCode());
        if (k == 's') { if (mods.isShiftDown()) chooseSession (true); else chooseSave(); return true; }
        if (k == 'o') { if (mods.isShiftDown()) chooseSession (false); else chooseDisk(); return true; }
        if (k == 'z') { doUndo (mods.isShiftDown()); return true; }
        if (k == 'n') { newSong(); return true; }
        if (k == 'g') { showGenerator(); return true; }
    }
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        return false;
    const bool standalone = JUCEApplicationBase::isStandaloneApp();
    if (key.isKeyCode (KeyPress::spaceKey) && standalone)
    {
        transport.togglePlay();
        return true;
    }
    if (! proc.computerKeysPlay)
        return standalone && ! key.isKeyCode (KeyPress::tabKey) && ! key.isKeyCode (KeyPress::escapeKey);
    const int code = key.getKeyCode();
    const int lower = CharacterFunctions::toLowerCase ((juce_wchar) code);
    if (lower == 'z' || lower == 'x')
    {
        shiftOctave (lower == 'z' ? -12 : 12);
        return true;
    }
    const int off = keyOffset (code);
    if (off >= 0)
    {
        if (computerKeysDown.find (code) == computerKeysDown.end())
        {
            const int note = jlimit (0, 127, computerBaseNote + off);
            computerKeysDown[code] = note;
            proc.keyboardState.noteOn (1, note, (float) velocity.getValue() / 127.0f);
        }
        return true;
    }
    // unassigned key: play nothing. Swallow it in the standalone app so the system doesn't beep;
    // inside a DAW let the host have it (its own shortcuts).
    return standalone && ! key.isKeyCode (KeyPress::tabKey) && ! key.isKeyCode (KeyPress::escapeKey);
}

bool EvenkeelEditor::keyStateChanged (bool)
{
    bool any = false;
    for (auto it = computerKeysDown.begin(); it != computerKeysDown.end();)
    {
        if (! KeyPress::isKeyCurrentlyDown (it->first))
        {
            proc.keyboardState.noteOff (1, it->second, 0.0f);
            it = computerKeysDown.erase (it);
            any = true;
        }
        else ++it;
    }
    return any || ! computerKeysDown.empty();
}

void EvenkeelEditor::releaseComputerKeys()
{
    for (auto& [code, note] : computerKeysDown)
        proc.keyboardState.noteOff (1, note, 0.0f);
    computerKeysDown.clear();
}

void EvenkeelEditor::focusLost (FocusChangeType) { releaseComputerKeys(); }

// ---------------------------------------------------------------- editing: refresh, save, revert
String EvenkeelEditor::lcdLine1() const
{
    const auto* d = proc.getEditDisk();
    if (d == nullptr || proc.getEditIndex() < 0) return "No disk loaded";
    const auto& v = d->voices[(size_t) proc.getEditIndex()];
    return (v.name.empty() ? String ("(empty)") : String (v.name)) + (d->voiceEdited (proc.getEditIndex()) ? "  *edited" : "");
}

void EvenkeelEditor::refreshAfterEdit()
{
    const auto* d = proc.getDisk();
    if (d == nullptr || proc.getVoiceIndex() < 0) return;
    showElement (elementIndex);                  // re-reads the edited data into the diagram and cards
    panel.lcd.set (lcdLine1(), panel.lcd.secondLine());
    panel.refreshControls();
    editView.refreshValues();
    if (mainTabs.getCurrentTabIndex() == tabMulti) multiView.refresh();   // multi part / effect edits
    voiceList.repaint();
    updateFileButtons();
    layoutVoicePanel();
}

void EvenkeelEditor::chooseSave()
{
    const auto* d = proc.getDisk();
    if (d == nullptr) return;
    const auto current = proc.getDiskFile();
    // default: a new file next to the original, so the original stays untouched
    auto suggestion = current.getSiblingFile (current.getFileNameWithoutExtension() + " edited" + current.getFileExtension());
    if (proc.isInternalBankLoaded())            // the bank lives in Evenkeel's settings folder: suggest your own folder instead
    {
        auto folder = File::getSpecialLocation (File::userDocumentsDirectory);
        if (auto recent = proc.recentFiles(); ! recent.isEmpty()) folder = File (recent[0]).getParentDirectory();
        suggestion = folder.getChildFile ("My voices" + current.getFileExtension());
    }
    const auto base = suggestion;
    for (int n = 2; suggestion.existsAsFile() && n < 100; ++n)
        suggestion = base.getSiblingFile (base.getFileNameWithoutExtension() + " " + String (n) + base.getFileExtension());
    chooser = std::make_unique<FileChooser> ("Save the disk with your edits", suggestion, "*" + current.getFileExtension());
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this] (const FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f == File()) return;
            const bool replacing = f.existsAsFile();     // the system has already asked "Replace?"
            String err;
            if (! proc.saveDisk (f, replacing, err))
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't save", err);
                return;
            }
            const String msg = "Saved " + f.getFileName() + (replacing ? ". The previous version was kept as " + f.getFileName() + ".bak." : ".");
            AccessibilityHandler::postAnnouncement (msg, AccessibilityHandler::AnnouncementPriority::high);
            diskLabel.setText (f.getFileName() + "   " + String (proc.getDisk()->title), dontSendNotification);
            diskLabel.setTooltip (msg);
            refreshAfterEdit();
        });
}

void EvenkeelEditor::confirmRevert()
{
    const auto* d = proc.getEditDisk();
    if (d == nullptr || proc.getEditIndex() < 0) return;
    const String name = String (d->voices[(size_t) proc.getEditIndex()].name).trim();
    const bool bankVoice = proc.getEditBank() != EvenkeelProcessor::BankInternal;
    AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, (bankVoice ? "Revert " + name + " to the original?" : "Revert " + name + "?"),
                                  bankVoice ? "Your version of " + name + " is dropped and the bank's own plays again (Undo brings yours back)."
                                            : "Your changes to " + name + " since the disk was loaded or saved will be lost.",
                                  "Revert", "Keep my changes", this,
                                  ModalCallbackFunction::create ([this] (int ok)
                                  {
                                      if (ok == 0) return;
                                      proc.revertVoice();
                                      AccessibilityHandler::postAnnouncement ("Voice reverted", AccessibilityHandler::AnnouncementPriority::medium);
                                  }));
}
