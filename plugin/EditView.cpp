// SPDX-License-Identifier: AGPL-3.0-or-later
#include "EditView.h"
#include "../core/FmAlgorithms.h"
#include "../core/VoiceJobs.h"
#include "VoiceViews.h"

using namespace juce;

static const char* const kModeJob = "Voice mode and elements";
static const char* const kMatrixJob = "Mod matrix";
static const char* const kTempoJob = "Tempo LFOs";
static const char* const kLanesJob = "Step lanes";
static bool isHeading (const std::string& j) { return ! j.empty() && j[0] == '#'; }
static bool isMatrixJob (const std::string& j) { return j == kMatrixJob || j == kTempoJob || j == kLanesJob; }
static bool isFmPage (const std::string& j) { return ! j.empty() && j[0] >= '1' && j[0] <= '9'; }
static bool isSamplePage (const std::string& j) { return j.rfind ("Sample ", 0) == 0; }
// what the list and the header show for a job (the keys stay as the parameter tables name them)
static String displayName (const std::string& j)
{
    if (isHeading (j)) return String (j.substr (1));
    if (j == "Voice mode and elements") return "Mode and elements";
    if (j == "Element level and key range") return "Element levels and key ranges";
    if (j == "Voice pitch, portamento, volume") return "Pitch, portamento, volume";
    if (j == "Voice controllers") return "Controllers";
    if (isSamplePage (j)) return String (j.substr (7));       // "Sample 2 Envelope" -> "2 Envelope", under "Sample element"
    return String (j);
}

// Asked before a voice in A1-C16 gets four elements (the disk format keeps those in D1-D16 only): go ahead here (all
// four are kept; saving the disk cuts it to two), or copy it into a D slot instead, or cancel.
class BeyondHardwareDialog : public Component
{
public:
    std::function<void (int choice, int dSlot, bool dontAsk)> onDone;   // choice 0 cancel, 1 continue here, 2 copy to dSlot
    BeyondHardwareDialog (const evk::DiskImage& d, int voice, const String& what)
    {
        setTitle ("Beyond the disk format");
        text.setText (what + " goes beyond what the disk format can store: it keeps four-element voices in D1-D16 only. "
                      "Evenkeel will keep all four elements here and in saved sessions, but saving the disk "
                      "(or sending the voice as SysEx) keeps only two of them. To keep the disk complete, copy the voice into "
                      "a D slot instead.", dontSendNotification);
        text.setFont (ui::sans (14.0f));
        text.setColour (Label::textColourId, ui::ink);
        text.setJustificationType (Justification::topLeft);
        text.setAccessible (true);
        addAndMakeVisible (text);
        slotLabel.setFont (ui::sans (12.0f, true));
        slotLabel.setColour (Label::textColourId, ui::muted);
        addAndMakeVisible (slotLabel);
        slots.setTitle ("D slot to copy into");
        for (int k = 48; k < 64 && k < (int) d.voices.size(); ++k)
            slots.addItem (String (evk::slotName (k)) + "   " + String (d.voices[(size_t) k].name), k + 1);
        slots.setSelectedId (49, dontSendNotification);
        addAndMakeVisible (slots);
        for (auto* b : { &copyThere, &here, &cancel }) { b->setHasFocusOutline (true); addAndMakeVisible (b); }
        copyThere.setTooltip ("Copy this voice into the chosen D slot (replacing the voice there) and make the change there");
        here.setTooltip ("Keep the voice where it is, with four elements (beyond the disk format)");
        dontAsk.setHasFocusOutline (true);
        addAndMakeVisible (dontAsk);
        copyThere.onClick = [this] { finish (2); };
        here.onClick = [this] { finish (1); };
        cancel.onClick = [this] { finish (0); };
        (void) voice;
        setSize (520, 232);
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (18, 14);
        text.setBounds (r.removeFromTop (84));
        r.removeFromTop (6);
        auto row = r.removeFromTop (30);
        slotLabel.setBounds (row.removeFromLeft (100));
        slots.setBounds (row.removeFromLeft (230).reduced (2, 0));
        copyThere.setBounds (row.removeFromLeft (150).reduced (4, 0));
        r.removeFromTop (12);
        row = r.removeFromTop (30);
        here.setBounds (row.removeFromLeft (150).reduced (2, 0));
        cancel.setBounds (row.removeFromLeft (100).reduced (4, 0));
        r.removeFromTop (8);
        dontAsk.setBounds (r.removeFromTop (26));
    }
private:
    void finish (int choice)
    {
        auto cb = onDone;
        const int slot = slots.getSelectedId() - 1;
        const bool ask = dontAsk.getToggleState();
        if (auto* w = findParentComponentOfClass<DialogWindow>()) w->exitModalState (0);
        if (cb) cb (choice, slot, ask);
    }
    Label text, slotLabel { {}, "Or copy it to" };
    ComboBox slots;
    TextButton copyThere { "Copy there instead" }, here { "Continue here" }, cancel { "Cancel" };
    ToggleButton dontAsk { "Don't ask again this session" };
};

static void askBeyondHardware (Component* parent, const evk::DiskImage& d, int voice, const String& what,
                           std::function<void (int, int, bool)> done)
{
    auto* content = new BeyondHardwareDialog (d, voice, what);
    content->onDone = std::move (done);
    DialogWindow::LaunchOptions o;
    o.content.setOwned (content);
    o.dialogTitle = "Beyond the disk format";
    o.dialogBackgroundColour = ui::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = false;
    o.componentToCentreAround = parent;
    o.launchAsync();
}

static String jobDescription (const std::string& job)
{
    static const std::map<std::string, const char*> d {
        { kModeJob, "What the voice is made of. The Mode sets how many FM and sample elements it has (up to four), or makes it a drum set, Changing it keeps the elements that still have a place, in order, and adds fresh ones (an FM element with one sine operator, a sample element playing wave 1) for you to shape. In the original disk format, four-element voices only fit in D1-D16; any voice can have four here (it asks first, and offers to copy the voice into a D slot instead), but saving the disk keeps two elements of such a voice outside D. Copy an element in from another voice with \"Element from\" below. Initialize sets one element back to a fresh one, keeping its key range, level and pan. Every change here is one undo step." },
        { kMatrixJob, "Up to eight routes, each letting a source move a destination by an amount. Sources: the element's LFOs and envelopes, velocity, the key played, the wheels, aftertouch, breath, foot and expression controllers, pitch bend, a random value per note, the Perform tab's macros and XY pad, the Tempo LFOs and the step lanes. Destinations: pitch, an operator's level, the filter's cutoff or resonance, the element's level or pan, the LFO's speed, vibrato or tremolo depth, and feedback. Routes add to what the voice already does; each has a curve and an optional lag. A route can reach every element or one, and for pitch and operator level every operator or one. Each change is one undo step. The matrix is kept in sessions and in a small .evkmod file saved beside the disk." },
        { kTempoJob, "Two LFOs for the whole voice that follow the tempo: one cycle per division (4 bars down to 1/32, dotted and triplet values), locked to the song while it plays or to your DAW's beat, and otherwise running on at the tempo. They move nothing by themselves: use them as sources in the Mod matrix (\"Tempo LFO 1\" and \"2\"). Each element also has its own free-running LFOs (FM page 6, sample page 5)." },
        { kLanesJob, "Two lanes of up to 16 steps, each step a value from -100% to +100%, stepped through in time with the song or your DAW at the division you choose, optionally gliding from step to step. Like the Tempo LFOs, they move nothing by themselves: use them as sources in the Mod matrix (\"Step lane A\" and \"B\"). Drag across the bars to draw; with the keyboard, Left and Right pick a step, Up and Down change it." },
        { "Element level and key range", "Each element's level and tuning, and which notes and velocities play it. Shared by the whole voice: a row per element." },
        { "Voice controllers", "Which controller does what for this voice: the pitch wheel range, aftertouch bend, and which wheel, pedal, breath controller or MIDI CC adds vibrato, tremolo, filter movement, pan, brightness, envelope bias or volume." },
        { "Voice pitch, portamento, volume", "Settings for the whole voice: micro tuning table, random pitch, portamento (glide) and the voice's own volume." },
        { "Effects", "The four effect units after the output groups: two modulation effects (chorus, flanger, ensemble, tremolo) and two reverb-type effects (40 types: reverbs, delays, early reflections, tone controls, distortion). The mode says how they're connected; balance sets processed against unprocessed sound. Each type uses its own parameters, so the labels below change with the type. Stereo mix adds the dry sound back in. A multi has its own effect settings, used when a song or multi plays." },
        { "1 Algorithm and inputs", "How the six operators feed each other. Each operator has two inputs, each taken from somewhere (the operator above it, a register, a feedback path, the accumulator or noise) at a level from 1 to 7 (0 = not connected). Its output can be stored for other operators and added to the accumulator. Choosing an algorithm sets up its wiring; the inputs and feedback paths below can then be changed one by one. Evenkeel plays the wiring itself." },
        { "2 Oscillator", "Each operator's frequency: a ratio of the played note (Coarse x Fine), or fixed in Hz, plus detune, one of 16 waveforms, and where in its cycle it starts (phase sync on) or whether it runs free (off)." },
        { "3 Envelope", "How each operator's level moves over time: an optional delay, then four rates and levels while the key is held and two after it is released. Higher rates are faster; levels go from 0 (silent) to 63. With a loop point the envelope repeats from that segment while the key is held." },
        { "4 Output level and scaling", "Each operator's level, and how it changes across the keyboard: four break points (notes) with a level offset at each, joined by straight lines." },
        { "5 Sensitivity", "How hard you play changes each operator's level (velocity) and attack speed (rate velocity), how much the LFO moves its level (AMod) and pitch (PMod), and whether the pitch envelope bends it." },
        { "6 LFO", "This element's two low-frequency oscillators, free-running at their own speed. The main LFO moves pitch, level and the filters; the sub LFO adds vibrato with its own delay or decay. For LFOs that follow the tempo: Modulation > Tempo LFOs." },
        { "7 Pitch envelope", "Bends the pitch of the whole element over time. Levels are above or below the played note; the range sets how far the largest level reaches." },
        { "Sample 1 Wave", "Which waveform this sample element plays: one of the 112 preset waves (Evenkeel's stand-in, or your own sample if you've chosen a sample folder), a card wave, or the voice's FM element. Normally it follows the keyboard; fixed mode plays it at one pitch on every key." },
        { "Sample 2 Envelope", "How the element's level moves. Attack mode rises from silence at rate 1; hold mode starts at full level and holds it (rate 1's value is then the hold time, 0 = longest), which keeps a sample's natural attack. Then rate 2 to level 2, rate 3 to level 3, and rate 4 down to silence (rate 4 = 0 sustains at level 3). The release rate applies when you let go." },
        { "Sample 3 Output scaling", "The element's level across the keyboard: four break points (notes), each with an offset added to the element level." },
        { "Sample 4 Sensitivity", "How hard you play changes the level (velocity) and the attack (rate velocity), how much the LFO moves the level (AMod) and pitch (PMod). A negative AMod lets the EG bias controller fade this element the other way, for crossfades between elements." },
        { "Sample 5 LFO", "The sample element's own LFO, free-running at its own speed: vibrato (pitch), tremolo (level) and filter movement. For LFOs that follow the tempo: Modulation > Tempo LFOs." },
        { "Sample 6 Pitch envelope", "Bends the element's pitch over time, from level 0 through levels 1 to 3, then to the release level when you let go. Range is half an octave to two octaves." },
        { "Sample 7 Filters", "The same two filters as an FM element, after the wave." },
        { "Drum keys", "Each of the 61 keys (C1 to C6) plays one waveform as a one-shot: its level, pitch (note shift and fine), position (static pan) and output groups. Keys set to alternate stop each other, like open and closed hi-hats. Choose the key above, or play it." },
        { "8 Filters", "Two filters after the operators (12 dB per octave each). Each cutoff is moved by its own envelope, by the LFO, or by the envelope scaled by velocity, and scaled across the keyboard. Resonance and sensitivities are shared." },
    };
    auto it = d.find (job);
    return it != d.end() ? String (it->second) : String();
}

EditView::EditView (EvenkeelProcessor& p) : proc (p), allJobs (evk::editJobs()), jobs (evk::editJobs())
{
    setTitle ("Edit");
    jobList.setRowHeight (30);
    jobList.setTitle ("Edit jobs");
    jobList.setHelpText ("Up and down arrows choose a job. Tab moves to its settings.");
    jobList.setHasFocusOutline (true);
    addAndMakeVisible (jobList);

    jobTitle.setFont (ui::sans (17.0f, true));
    jobTitle.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (jobTitle);
    jobHelp.setFont (ui::sans (13.0f));
    jobHelp.setColour (Label::textColourId, ui::muted);
    jobHelp.setJustificationType (Justification::topLeft);
    jobHelp.setMinimumHorizontalScale (1.0f);
    addChildComponent (jobHelp);                     // (kept for its text; the info button shows it)
    addChildComponent (jobInfo);
    crossLink.setHasFocusOutline (true);
    crossLink.onClick = [this] { if (! crossTarget.empty()) showJobNamed (String (crossTarget)); };
    addChildComponent (crossLink);

    for (auto* l : { &elementLabel, &opLabel })
    {
        l->setFont (ui::sans (11.5f, true));
        l->setJustificationType (Justification::centredRight);
        l->setColour (Label::textColourId, ui::muted);
        addAndMakeVisible (*l);
    }
    algLabel.setFont (ui::sans (11.5f, true));
    algLabel.setJustificationType (Justification::centredRight);
    algLabel.setColour (Label::textColourId, ui::muted);
    algSummary.setFont (ui::mono (12.0f));
    algSummary.setColour (Label::textColourId, ui::muted);
    algBox.setTitle ("Algorithm");
    algBox.setHasFocusOutline (true);
    for (int n = 1; n <= 45; ++n)
        algBox.addItem (String (n) + (evk::algorithmKnown (n) ? "   " + String (evk::algorithmSummary (n)) : String ("   (wiring not known yet)")), n);
    for (int n = 1; n <= 45; ++n) algBox.setItemEnabled (n, evk::algorithmKnown (n));
    algBox.onChange = [this] {
        const int n = algBox.getSelectedId();
        if (n <= 0) return;
        if (proc.setAlgorithm (n))
        {
            refresh();
            AccessibilityHandler::postAnnouncement ("Algorithm " + String (n) + ". " + algSummary.getText(), AccessibilityHandler::AnnouncementPriority::medium);
        }
    };
    for (auto* c : std::initializer_list<Component*> { &algLabel, &algSummary, &algBox }) addChildComponent (c);
    filterNote.setFont (ui::sans (13.0f));
    filterNote.setColour (Label::textColourId, ui::signal);
    filterNote.setJustificationType (Justification::topLeft);
    filterNote.setMinimumHorizontalScale (1.0f);
    filterFix.setTooltip ("Sets filter 1 of this element to low-pass with its cutoff at 100 (about 5.8 kHz), so cutoff, resonance, "
                          "the filter envelope and the mod matrix's filter routes are heard. One undo step each; Undo puts it back.");
    filterFix.onClick = [this]
    {
        const bool sample = currentJob == "Sample 7 Filters";
        setVoiceParam (sample ? "sf1Type" : "f1Type", 1);
        setVoiceParam (sample ? "sf1Cutoff" : "f1Cutoff", 100);
        refreshValues();
        refreshFilterNote();
        resized();
        AccessibilityHandler::postAnnouncement ("Filter 1 is now a low-pass at cutoff 100", AccessibilityHandler::AnnouncementPriority::medium);
    };
    addChildComponent (filterNote);
    addChildComponent (filterFix);

    // ---- voice mode and elements ----
    for (auto* l : { &modeLabel, &initLabel, &copyLabel })
    {
        l->setFont (ui::sans (11.5f, true));
        l->setJustificationType (Justification::centredRight);
        l->setColour (Label::textColourId, ui::muted);
        addChildComponent (*l);
    }
    modeSummary.setFont (ui::sans (12.5f));
    modeSummary.setColour (Label::textColourId, ui::muted);
    addChildComponent (modeSummary);
    modeBox.setTitle ("Voice mode");
    modeBox.setHasFocusOutline (true);
    modeBox.onChange = [this] {
        const int m = modeBox.getSelectedId() - 1;
        const auto* d = proc.getEditDisk();
        const int k = proc.getEditIndex();
        if (m < 0 || d == nullptr || k < 0 || d->voices[(size_t) k].mode == m) return;
        auto apply = [this, m] (bool beyond) {
            String why;
            if (proc.setVoiceMode (m, why, beyond))
            {
                initSig = "?";
                refresh();
                AccessibilityHandler::postAnnouncement ("Mode " + String (evk::voiceModeName (m)) + ". " + modeSummary.getText(), AccessibilityHandler::AnnouncementPriority::medium);
            }
            else
            {
                refreshModeRows();
                modeSummary.setText (why, dontSendNotification);
                AccessibilityHandler::postAnnouncement (why, AccessibilityHandler::AnnouncementPriority::high);
            }
        };
        if (evk::voiceModeFits (m, d->layoutSlot (k)) || ! proc.warnBeyondHardware) { apply (true); return; }
        askBeyondHardware (this, *d, k, "Four elements in " + String (evk::slotName (k)),
                       [this, m, apply] (int choice, int dSlot, bool dontAsk) {
            if (dontAsk && choice != 0) proc.warnBeyondHardware = false;
            if (choice == 1) apply (true);
            else if (choice == 2)
            {
                String why;
                if (proc.copyVoiceTo (dSlot, why)) apply (false);   // now in D: the mode fits
                else refreshModeRows();
            }
            else refreshModeRows();                                  // cancel: back to the voice's mode
        });
    };
    addChildComponent (modeBox);
    slotBox.setTitle ("Copy this voice to");
    slotBox.setHasFocusOutline (true);
    addChildComponent (slotBox);
    copyButton.setTitle ("Copy the voice to the chosen slot");
    copyButton.setTooltip ("Copy this voice to the chosen slot, replacing the voice there (undo puts it back)");
    copyButton.setHasFocusOutline (true);
    copyButton.onClick = [this] {
        const int slot = slotBox.getSelectedId() - 1;
        const auto* d = proc.getEditDisk();
        const int k = proc.getEditIndex();
        if (slot < 0 || d == nullptr || k < 0) return;
        auto copy = [this] (int to, bool beyond) {
            String why;
            if (proc.copyVoiceTo (to, why, beyond))
            {
                refresh();
                AccessibilityHandler::postAnnouncement ("Copied to " + String (evk::slotName (to)) + ", now selected", AccessibilityHandler::AnnouncementPriority::medium);
            }
            else if (why.isNotEmpty())
            {
                modeSummary.setText (why, dontSendNotification);
                AccessibilityHandler::postAnnouncement (why, AccessibilityHandler::AnnouncementPriority::high);
            }
        };
        if (evk::voiceModeFits (d->voices[(size_t) k].mode, slot) || ! proc.warnBeyondHardware) { copy (slot, true); return; }
        askBeyondHardware (this, *d, k, "A four-element voice in " + String (evk::slotName (slot)),
                       [this, slot, copy] (int choice, int dSlot, bool dontAsk) {
            if (dontAsk && choice != 0) proc.warnBeyondHardware = false;
            if (choice == 1) copy (slot, true);
            else if (choice == 2) copy (dSlot, false);
        });
    };
    addChildComponent (copyButton);
    // ---- copy an element from another voice ----
    for (auto* l : { &elFromLabel, &elIntoLabel })
    {
        l->setFont (ui::sans (11.5f, true));
        l->setJustificationType (Justification::centredRight);
        l->setColour (Label::textColourId, ui::muted);
        addChildComponent (*l);
    }
    elFromVoice.setTitle ("Copy an element from voice");
    elFromElement.setTitle ("Which of its elements");
    elInto.setTitle ("Into this voice's element");
    for (auto* c : { &elFromVoice, &elFromElement, &elInto }) { c->setHasFocusOutline (true); addChildComponent (*c); }
    elFromVoice.onChange = [this] { refreshElementCopy(); };
    elFromElement.onChange = [this] { refreshElementCopy(); };
    elInto.onChange = [this] { refreshElementCopy(); };
    elWithSwitches.setToggleState (true, dontSendNotification);
    elWithSwitches.setHasFocusOutline (true);
    elWithSwitches.setTooltip ("Also bring the element's level, key and velocity range, detune and pan");
    addChildComponent (elWithSwitches);
    elCopyButton.setHasFocusOutline (true);
    elCopyButton.setTooltip ("Replace the chosen element of this voice with the chosen element of the other voice (undo puts it back)");
    elCopyButton.onClick = [this] {
        const int sv = elFromVoice.getSelectedId() - 1, se = elFromElement.getSelectedId() - 1, de = elInto.getSelectedId() - 1;
        if (sv < 0 || se < 0 || de < 0) return;
        String why;
        if (proc.copyElementFrom (sv, se, de, elWithSwitches.getToggleState(), why))
        {
            AccessibilityHandler::postAnnouncement ("Element " + String (de + 1) + " is now element " + String (se + 1) + " of " + String (evk::slotName (sv)),
                                                    AccessibilityHandler::AnnouncementPriority::medium);
            Component::SafePointer<EditView> safe (this);   // (outside the capture: Visual Studio takes `this` there for the enclosing lambda)
            MessageManager::callAsync ([safe] { if (safe != nullptr) safe->refresh(); });
        }
        else
        {
            modeSummary.setText (why, dontSendNotification);
            AccessibilityHandler::postAnnouncement (why, AccessibilityHandler::AnnouncementPriority::high);
        }
    };
    addChildComponent (elCopyButton);
    matrixView.setViewedComponent (&matrixPanel, false);
    matrixView.setScrollBarsShown (true, false);
    matrixView.setScrollBarThickness (10);
    matrixView.setTitle ("Mod matrix routes");
    addChildComponent (matrixView);
    elementBox.setTitle ("Element to edit");
    elementBox.setHasFocusOutline (true);
    elementBox.onChange = [this] {
        const int e = elementBox.getSelectedId() - 1;
        if (e >= 0 && e != proc.getEditElement()) proc.setEditElement (e);
        refresh();                                   // an element of another kind has other jobs
        if (onElementChanged) onElementChanged();
    };
    addAndMakeVisible (elementBox);
    for (int i = 0; i <= 6; ++i)
    {
        auto* b = opButtons.add (new TextButton (i == 0 ? String ("All") : String (i)));
        b->setTitle (i == 0 ? String ("All six operators") : "Operator " + String (i));
        b->setTooltip (i == 0 ? String ("Show all six operators, one section each") : "Show operator " + String (i));
        b->setClickingTogglesState (true);
        b->setRadioGroupId (4242);
        b->setHasFocusOutline (true);
        b->onClick = [this, i] { if (op != i) { op = i; rebuildControls(); } };
        addAndMakeVisible (b);
    }
    opButtons[1]->setToggleState (true, dontSendNotification);

    notice.setFont (ui::sans (14.0f));
    notice.setColour (Label::textColourId, ui::muted);
    notice.setJustificationType (Justification::centred);
    addChildComponent (notice);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (10);
    viewport.setTitle ("Settings");
    addAndMakeVisible (viewport);
    content.setTitle ("Settings");

    jobList.updateContent();
    jobList.selectRow (0);
}

int EditView::getNumRows() { return (int) jobs.size(); }

String EditView::getNameForRow (int row)
{
    if (row < 0 || row >= (int) jobs.size()) return {};
    const auto& j = jobs[(size_t) row];
    return isHeading (j) ? displayName (j) + " pages" : displayName (j);
}

void EditView::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    if (row < 0 || row >= (int) jobs.size()) return;
    if (isHeading (jobs[(size_t) row]))
    {
        g.setColour (ui::muted);
        g.setFont (ui::sans (11.0f, true));
        g.drawText (displayName (jobs[(size_t) row]).toUpperCase(), 8, 0, w - 12, h - 2, Justification::bottomLeft);
        g.setColour (ui::line);
        g.drawHorizontalLine (h - 1, 8.0f, (float) w - 6);
        return;
    }
    if (selected)
    {
        g.setColour (ui::panel2);
        g.fillRoundedRectangle (2, 1, (float) w - 4, (float) h - 2, 6);
        g.setColour (ui::signal);
        g.fillRect (2, 4, 3, h - 8);
    }
    // numbered pages (the element's) show their number in the margin
    const String name = displayName (jobs[(size_t) row]);
    const String first = name.upToFirstOccurrenceOf (" ", false, false);
    const bool numbered = first.containsOnly ("0123456789") && first.isNotEmpty();
    g.setColour (ui::muted);
    g.setFont (ui::mono (11.0f));
    if (numbered) g.drawText (first, 12, 0, 22, h, Justification::centredLeft);
    g.setColour (ui::ink);
    g.setFont (ui::sans (13.0f, selected));
    g.drawText (numbered ? name.fromFirstOccurrenceOf (" ", false, false) : name, numbered ? 34 : 14, 0, w - 38, h, Justification::centredLeft, true);
}

void EditView::selectedRowsChanged (int last)
{
    if (last < 0 || last >= (int) jobs.size()) return;
    if (isHeading (jobs[(size_t) last]))
    {
        // headings aren't pages: move on in the direction the selection came from
        const int dir = last < job ? -1 : 1;
        int n = last + dir;
        if (n < 0 || n >= (int) jobs.size() || isHeading (jobs[(size_t) n])) n = last - dir;
        if (n >= 0 && n < (int) jobs.size() && ! isHeading (jobs[(size_t) n])) jobList.selectRow (n);
        return;
    }
    showJob (last);
}

void EditView::showJob (int index)
{
    if (index < 0 || index >= (int) jobs.size() || isHeading (jobs[(size_t) index])) return;
    if (index == job && currentJob == jobs[(size_t) index] && ! controls.empty()) return;
    job = index;
    if (jobList.getSelectedRow() != index) jobList.selectRow (index);
    rebuildControls();
}

void EditView::showJobNamed (const juce::String& name)
{
    for (size_t i = 0; i < jobs.size(); ++i)
        if (name == juce::String (jobs[i])) { showJob ((int) i); return; }
}

bool EditView::applies (const evk::ParamDef& d) const
{
    if (d.multi()) return false;                  // multis are edited in the Song tab
    const auto* disk = proc.getEditDisk();
    int v = 0;
    return disk != nullptr && proc.getEditIndex() >= 0 && evk::getParam (*disk, proc.getEditIndex(), proc.getEditElement(), d, v);
}

void EditView::rebuildControls()
{
    if (jobs.empty()) { controls.clear(); sections.clear(); headings.clear(); refreshValues(); resized(); return; }
    job = jlimit (0, (int) jobs.size() - 1, job);
    while (job < (int) jobs.size() - 1 && isHeading (jobs[(size_t) job])) ++job;
    const std::string& j = jobs[(size_t) job];
    currentJob = j;
    const auto& defs = evk::allParams();
    jobIsPerOperator = false;
    jobNeedsFm = false;
    for (const auto& d : defs)
        if (d.job == j && applies (d))
        {
            jobIsPerOperator |= d.perOperator();
            jobNeedsFm |= d.scope != evk::ParamDef::Scope::Common;
        }

    updateHeader();
    refreshAlgBox();
    refreshFilterNote();
    refreshModeRows();

    controls.clear();
    sections.clear();
    headings.clear();
    std::string lastSection = "\x01";
    for (int i = 0; i < (int) defs.size(); ++i)
    {
        const auto& d = defs[(size_t) i];
        if (d.job != j || ! applies (d)) continue;     // e.g. drum sets keep only some voice settings
        if (d.perOperator() && op != 0 && d.op != op) continue;
        if (d.section != lastSection)
        {
            lastSection = d.section;
            auto* h = headings.add (new Label ({}, String (d.section)));
            h->setFont (ui::sans (12.5f, true));
            h->setColour (Label::textColourId, ui::ink);
            h->setAccessible (true);
            h->setTitle (String (d.section));
            content.addAndMakeVisible (h);
            sections.push_back ({ h, {} });
        }
        controls.push_back (std::make_unique<ParamControl> (proc, i, 104));
        controls.back()->setStyle (sliders);
        content.addAndMakeVisible (*controls.back());
        sections.back().second.push_back (controls.back().get());
    }
    for (auto* b : opButtons) b->setVisible (jobIsPerOperator);
    opLabel.setVisible (jobIsPerOperator);
    refreshElementBox();
    refreshValues();
    resized();
}

void EditView::updateHeader()
{
    if (jobs.empty()) { jobTitle.setText ({}, dontSendNotification); jobHelp.setText ({}, dontSendNotification); jobInfo.setInfo ({}); return; }
    const std::string& j = jobs[(size_t) jlimit (0, (int) jobs.size() - 1, job)];
    String title = displayName (j);
    if (isFmPage (j)) title = "FM element: " + title;
    else if (isSamplePage (j)) title = "Sample element: " + title;
    jobTitle.setText (title, dontSendNotification);          // (the operator buttons beside it show which operator)
    if (jobIsPerOperator) title << (op == 0 ? String (", all operators") : ", operator " + String (op));
    jobTitle.setTitle (title);
    String help = jobDescription (j);
    jobHelp.setText (help, dontSendNotification);
    jobInfo.setInfo (help, title);
    // a link between the two kinds of LFO
    crossTarget.clear();
    String link;
    if (j == "6 LFO" || j == "Sample 5 LFO") { crossTarget = kTempoJob; link = "Tempo LFOs"; }
    else if (j == kTempoJob)
        for (const auto& k : jobs)
            if (k == "6 LFO" || k == "Sample 5 LFO") { crossTarget = k; link = "This element's LFOs"; }
    if (j == kLanesJob || (j == kTempoJob && crossTarget.empty())) { crossTarget = kMatrixJob; link = "Mod matrix"; }
    crossLink.setButtonText (link + " >");
    crossLink.setTitle ("Go to " + link);
    crossLink.setVisible (! crossTarget.empty());

}

void EditView::notePlayed (int note)
{
    const auto* d = proc.getEditDisk();
    if (d == nullptr || proc.getEditIndex() < 0 || jobs.empty() || jobs[(size_t) job] != "Drum keys") return;
    const auto& v = d->voices[(size_t) proc.getEditIndex()];
    const int key = note - 36;
    if (! v.isDrumSet || key < 0 || key >= (int) v.drumKeys.size() || key == proc.getEditElement()) return;
    proc.setEditElement (key);
    refresh();
    AccessibilityHandler::postAnnouncement ("Key " + String (evk::noteName (note)) + ", " + elementBox.getText(),
                                            AccessibilityHandler::AnnouncementPriority::medium);
}

void EditView::refreshElementBox()
{
    // element (or, for drum sets, key) choices
    elementBox.clear (dontSendNotification);
    const auto* d = proc.getEditDisk();
    const evk::Voice* v = (d && proc.getEditIndex() >= 0) ? &d->voices[(size_t) proc.getEditIndex()] : nullptr;
    int count = 0;
    if (v && v->isDrumSet)
    {
        for (size_t i = 0; i < v->drumKeys.size(); ++i)
        {
            const auto& k = v->drumKeys[i];
            const String wave = k.source == 1 ? "Card " + String (k.wave + 1) + " " + String (evk::WaveBank::cardName (k.wave)) : String (evk::WaveBank::presetName (k.wave));
            elementBox.addItem (String (evk::noteName (36 + (int) i)) + "  " + wave + ((k.out1 || k.out2) ? String() : String ("  (off)")), (int) i + 1);
            ++count;
        }
    }
    else if (v)
        for (size_t i = 0; i < v->elements.size(); ++i)
        {
            const auto& e = v->elements[i];
            elementBox.addItem ("Element " + String ((int) i + 1) + (e.type == evk::Element::Type::FM ? String (" (FM)")
                                : " (sample: " + evk::WaveBank::waveLabel (e.wm.source, e.wm.wave) + ")"), (int) i + 1);
            ++count;
        }
    const bool drums = v && v->isDrumSet;
    elementLabel.setText (drums ? "Key" : "Element", dontSendNotification);
    elementBox.setTitle (drums ? "Drum key to edit" : "Element to edit");
    elementBox.setSelectedId (proc.getEditElement() + 1, dontSendNotification);
    elementBox.setEnabled (count > 1);
    elementBox.setVisible (jobNeedsFm);
    elementLabel.setVisible (jobNeedsFm);
}

void EditView::refresh()
{
    // Which jobs apply depends on the voice and the kind of element (FM, sample, drum key): rebuild when that changes.
    const auto* d = proc.getEditDisk();
    const evk::Voice* v = (d && proc.getEditIndex() >= 0) ? &d->voices[(size_t) proc.getEditIndex()] : nullptr;
    const int e = proc.getEditElement();
    String shape;
    if (v) shape << proc.getEditBank() << "/" << proc.getEditIndex() << (v->isDrumSet ? "D" : (e >= 0 && e < (int) v->elements.size() && v->elements[(size_t) e].type == evk::Element::Type::WM) ? "S" : "F")
                 << (int) v->elements.size() << "m" << v->mode;
    if (shape != lastShape)
    {
        lastShape = shape;
        std::vector<std::string> visible;
        if (v)
        {
            auto used = [this] (const std::string& j) {
                for (auto& p : evk::allParams()) if (p.job == j && applies (p)) return true;
                return false;
            };
            // Voice: the pages for the whole voice
            visible.push_back ("#Voice");
            visible.push_back (kModeJob);
            for (const char* j : { "Element level and key range", "Voice pitch, portamento, volume", "Voice controllers", "Effects" })
                if (used (j)) visible.push_back (j);
            // the selected element's pages (FM or sample), or the drum keys
            std::vector<std::string> fm, smp, drum;
            for (auto& j : allJobs)
                if (used (j))
                {
                    if (isFmPage (j)) fm.push_back (j);
                    else if (isSamplePage (j)) smp.push_back (j);
                    else if (j == "Drum keys") drum.push_back (j);
                }
            std::sort (fm.begin(), fm.end());           // "1 Algorithm" ... "8 Filters"
            std::sort (smp.begin(), smp.end());
            if (! fm.empty()) { visible.push_back ("#FM element"); visible.insert (visible.end(), fm.begin(), fm.end()); }
            if (! smp.empty()) { visible.push_back ("#Sample element"); visible.insert (visible.end(), smp.begin(), smp.end()); }
            if (! drum.empty()) { visible.push_back ("#Drum set"); visible.insert (visible.end(), drum.begin(), drum.end()); }
            // Modulation: the routes and what feeds them
            if (! v->isDrumSet)
                for (const char* j : { "#Modulation", kMatrixJob, kTempoJob, kLanesJob }) visible.push_back (j);
        }
        jobs = visible;
        int keep = jobs.size() > 1 ? 1 : 0;              // (row 0 is a heading)
        for (size_t i = 0; i < jobs.size(); ++i) if (jobs[i] == currentJob) keep = (int) i;
        job = keep;
        jobList.updateContent();
        if (! jobs.empty()) jobList.selectRow (job, false, true);
        rebuildControls();
    }
    updateHeader();
    refreshElementBox();
    refreshAlgBox();
    refreshFilterNote();
    refreshModeRows();
    const bool usable = v != nullptr && ! jobs.empty();
    if (v == nullptr) notice.setText ("Open a disk to edit its voices.", dontSendNotification);
    else if (! usable) notice.setText ("This voice has no data to edit.", dontSendNotification);
    notice.setVisible (! usable);
    viewport.setVisible (usable);
    refreshValues();
    resized();
    repaint();
}

void EditView::refreshElementCopy()
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    if (d == nullptr || k < 0) return;
    const auto& v = d->voices[(size_t) k];
    const int sv = elFromVoice.getSelectedId() - 1, into = elInto.getSelectedId() - 1;
    const bool intoFm = into >= 0 && into < (int) v.elements.size() && v.elements[(size_t) into].type == evk::Element::Type::FM;
    const int keep = elFromElement.getSelectedId();
    elFromElement.clear (dontSendNotification);
    int firstOk = 0;
    const auto* in = proc.getDisk();                          // element sources: the internal voices
    if (in != nullptr && sv >= 0 && sv < (int) in->voices.size())
    {
        const auto& s = in->voices[(size_t) sv];
        for (size_t i = 0; i < s.elements.size(); ++i)
        {
            const bool fm = s.elements[i].type == evk::Element::Type::FM;
            elFromElement.addItem ("Element " + String ((int) i + 1) + (fm ? String (" (FM)") : " (sample: " + evk::WaveBank::waveLabel (s.elements[i].wm.source, s.elements[i].wm.wave) + ")"), (int) i + 1);
            const bool ok = into < 0 || fm == intoFm;              // an FM element replaces an FM element, a sample a sample
            elFromElement.setItemEnabled ((int) i + 1, ok);
            if (ok && firstOk == 0) firstOk = (int) i + 1;
        }
    }
    elFromElement.setSelectedId (keep > 0 && elFromElement.indexOfItemId (keep) >= 0 && elFromElement.isItemEnabled (keep) ? keep : firstOk, dontSendNotification);
    elFromElement.setTextWhenNothingSelected (sv < 0 ? "then an element" : "no element of that kind");
    elCopyButton.setEnabled (elFromElement.getSelectedId() > 0 && into >= 0);
}

void EditView::refreshModeRows()
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    const evk::Voice* v = (d && k >= 0) ? &d->voices[(size_t) k] : nullptr;
    showMode = v != nullptr && currentJob == kModeJob;
    showMatrix = v != nullptr && ! v->isDrumSet && isMatrixJob (currentJob);
    matrixPanel.setSection (currentJob == kTempoJob ? MatrixPanel::Section::TempoLfos
                          : currentJob == kLanesJob ? MatrixPanel::Section::StepLanes : MatrixPanel::Section::Routes);
    matrixView.setVisible (showMatrix);
    if (showMatrix) matrixPanel.refresh();
    for (auto* c : std::initializer_list<Component*> { &modeLabel, &modeBox, &modeSummary, &initLabel, &copyLabel, &slotBox, &copyButton,
                                                       &elFromLabel, &elFromVoice, &elFromElement, &elIntoLabel, &elInto, &elWithSwitches, &elCopyButton })
        c->setVisible (showMode);
    for (auto* b : initButtons) b->setVisible (false);
    if (! showMode) return;
    static const char* what[evk::kVoiceModes] = {
        "1 FM element, one note at a time", "2 FM elements, one note at a time", "4 FM elements, one note at a time",
        "1 FM element, 16 notes", "2 FM elements, 8 notes", "1 sample element, 16 notes", "2 sample elements, 8 notes",
        "4 sample elements, 4 notes", "1 FM + 1 sample element, 16 notes", "2 FM + 2 sample elements, 8 notes",
        "61 keys, one wave each, 16 notes" };
    modeBox.clear (dontSendNotification);
    for (int m = 0; m < evk::kVoiceModes; ++m)
    {
        const bool fits = evk::voiceModeFits (m, k);           // as the disk format would store it in this slot
        modeBox.addItem (String (evk::voiceModeName (m)) + "   " + what[m] + (fits ? String() : String ("   (beyond the disk format here)")), m + 1);
    }
    modeBox.setSelectedId (v->mode + 1, dontSendNotification);
    String sum = String (evk::slotName (k)) + " " + String (v->name) + ": ";
    if (v->isDrumSet) sum << "a drum set, 61 keys.";
    else
    {
        int fm = 0, smp = 0;
        for (auto& e : v->elements) (e.type == evk::Element::Type::FM ? fm : smp)++;
        StringArray parts;
        if (fm > 0) parts.add (String (fm) + " FM element" + (fm == 1 ? "" : "s"));
        if (smp > 0) parts.add (String (smp) + " sample element" + (smp == 1 ? "" : "s"));
        sum << parts.joinIntoString (" and ");
        if (d->isWide (k) && fm + smp > 2) sum << ". Beyond the disk format (four elements fit in D1-D16 there): saving the disk keeps two";
        sum << ".";
    }
    modeSummary.setText (sum, dontSendNotification);
    // one Initialize button per element (rebuilt only when the elements change, so focus stays put)
    String sig;
    if (! v->isDrumSet) for (auto& e : v->elements) sig << (e.type == evk::Element::Type::FM ? "F" : "W");
    if (sig != initSig)
    {
    initSig = sig;
    initButtons.clear();
    if (! v->isDrumSet)
        for (size_t i = 0; i < v->elements.size(); ++i)
        {
            const bool fm = v->elements[i].type == evk::Element::Type::FM;
            auto* b = initButtons.add (new TextButton (String::fromUTF8 ("El ") + String ((int) i + 1) + String::fromUTF8 (" \xc2\xb7 ") + (fm ? "FM" : "Sample")));
            b->setTitle ("Initialize element " + String ((int) i + 1));
            b->setTooltip ("Set element " + String ((int) i + 1) + " back to a fresh " + (fm ? "FM element (one sine operator)" : "sample element (wave 1)")
                           + ", keeping its key range, level and pan. Undo puts it back.");
            b->setHasFocusOutline (true);
            const int el = (int) i;
            b->onClick = [this, el] {
                if (proc.initElement (el))
                {
                    AccessibilityHandler::postAnnouncement ("Element " + String (el + 1) + " initialized", AccessibilityHandler::AnnouncementPriority::medium);
                    Component::SafePointer<EditView> safe (this);   // (outside the capture: Visual Studio takes `this` there for the enclosing lambda)
                    MessageManager::callAsync ([safe] { if (safe != nullptr) safe->refresh(); });
                }
            };
            addChildComponent (b);
        }
    resized();
    }
    for (auto* b : initButtons) b->setVisible (true);
    initLabel.setVisible (! initButtons.isEmpty());
    // copy targets: every other slot, with what's there now
    const int keep = slotBox.getSelectedId();
    slotBox.clear (dontSendNotification);
    const auto* in = proc.getDisk();                          // copies go into the internal bank
    const int ik = proc.getEditBank() == EvenkeelProcessor::BankInternal ? k : -1;
    for (int s = 0; in != nullptr && s < (int) in->voices.size(); ++s)
    {
        slotBox.addItem ((ik < 0 ? "Internal " : "") + String (evk::slotName (s)) + "   " + String (in->voices[(size_t) s].name) + (s == ik ? "   (this voice)" : String()), s + 1);
        slotBox.setItemEnabled (s + 1, s != ik);
    }
    slotBox.setSelectedId (keep > 0 && keep != ik + 1 ? keep : 0, dontSendNotification);
    if (slotBox.getSelectedId() == 0) slotBox.setTextWhenNothingSelected ("Choose a slot");
    // element copy: source voices (every voice with elements), this voice's elements as targets
    const int keepV = elFromVoice.getSelectedId();
    elFromVoice.clear (dontSendNotification);
    for (int s2 = 0; in != nullptr && s2 < (int) in->voices.size(); ++s2)
    {
        const auto& sv = in->voices[(size_t) s2];
        elFromVoice.addItem ((ik < 0 ? "Internal " : "") + String (evk::slotName (s2)) + "   " + String (sv.name) + (s2 == ik ? "   (this voice)" : String()), s2 + 1);
        elFromVoice.setItemEnabled (s2 + 1, sv.decoded && ! sv.isDrumSet && ! sv.elements.empty());
    }
    elFromVoice.setSelectedId (keepV > 0 ? keepV : 0, dontSendNotification);
    elFromVoice.setTextWhenNothingSelected ("Choose a voice");
    const int keepInto = elInto.getSelectedId();
    elInto.clear (dontSendNotification);
    if (! v->isDrumSet)
        for (size_t i = 0; i < v->elements.size(); ++i)
            elInto.addItem ("Element " + String ((int) i + 1) + (v->elements[i].type == evk::Element::Type::FM ? String (" (FM)") : String (" (sample)")), (int) i + 1);
    elInto.setSelectedId (keepInto > 0 && keepInto <= (int) v->elements.size() ? keepInto : (int) jmin<size_t> (1, v->elements.size()), dontSendNotification);
    refreshElementCopy();
    const bool canCopy = ! v->isDrumSet;
    for (auto* c : std::initializer_list<Component*> { &elFromLabel, &elFromVoice, &elFromElement, &elIntoLabel, &elInto, &elWithSwitches, &elCopyButton })
        c->setVisible (canCopy);
}

void EditView::refreshAlgBox()
{
    const auto* d = proc.getEditDisk();
    const evk::Voice* v = (d && proc.getEditIndex() >= 0) ? &d->voices[(size_t) proc.getEditIndex()] : nullptr;
    const int e = proc.getEditElement();
    const evk::Element* el = (v && ! v->isDrumSet && e >= 0 && e < (int) v->elements.size()) ? &v->elements[(size_t) e] : nullptr;
    showAlg = el != nullptr && el->type == evk::Element::Type::FM && currentJob == "1 Algorithm and inputs";
    for (auto* c : std::initializer_list<Component*> { &algLabel, &algSummary, &algBox }) c->setVisible (showAlg);
    if (! showAlg) return;
    // an algorithm only rewires the operators; their levels stay. Mark the ones that would leave this element silent
    // (every carrier at output level 0), so a silent choice explains itself.
    int silentCount = 0;
    auto silentOps = [&] (const std::vector<int>& car) {
        String s;
        silentCount = 0;
        for (int c : car) if (el->fm.byNumber (c).tl == 0) { s << (s.isEmpty() ? "" : ", ") << c; ++silentCount; }
        return s;
    };
    for (int n = 1; n <= 45; ++n)
    {
        const auto car = evk::algorithmCarriers (n);
        const String off = silentOps (car);
        String item = String (n) + "   " + String (evk::algorithmSummary (n));
        if (! car.empty() && silentCount == (int) car.size())
            item << "   (silent here: carrier" << (car.size() > 1 ? "s " : " ") << off << " at level 0)";
        algBox.changeItemText (n, item);
    }
    algBox.setSelectedId (el->fm.algNum, dontSendNotification);
    const auto r = evk::analyseRouting (el->fm);
    String t;
    for (auto& ed : r.edges) if (ed.kind == evk::Edge::Thru || ed.kind == evk::Edge::Register || ed.kind == evk::Edge::Accumulator)
        t << (t.isEmpty() ? "" : ", ") << ed.from << ">" << ed.to;
    t << (t.isEmpty() ? "out" : "; out");
    for (int c : r.carriers) t << " " << c;
    const bool custom = evk::algorithmKnown (el->fm.algNum) && evk::algorithmSummary (el->fm.algNum) != t.toStdString();
    String note = custom ? String ("  (this voice's own variation)") : String();
    const String off = silentOps (r.carriers);
    if (off.isNotEmpty())
        note << ".  Carrier" << (silentCount > 1 ? "s " : " ") << off << " at output level 0"
             << (silentCount == (int) r.carriers.size() ? ", so the element is silent" : "") << " (raise it in job 4)";
    algSummary.setText ("Now: " + t + note, dontSendNotification);
}

void EditView::refreshValues()
{
    for (auto& c : controls) c->refreshFromVoice();
    if (jobNeedsFm && ! elementBox.isPopupActive()) refreshElementBox();   // element / key names follow wave edits
    const bool had = showFilterNote;
    const String before = filterNote.getText();
    refreshFilterNote();
    if (had != showFilterNote || before != filterNote.getText()) resized();
}

void EditView::setVoiceParam (const char* id, int value)
{
    for (const auto& d : evk::allParams())
        if (d.id == id)
            if (auto* p = proc.params.getParameter (EvenkeelProcessor::paramId (d)))
            {
                const bool isChoice = d.show == evk::ParamDef::Show::Choice;
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 ((float) (isChoice ? value - d.min : value)));
                p->endChangeGesture();
                return;
            }
}

void EditView::refreshFilterNote()
{
    const auto* d = proc.getEditDisk();
    const evk::Voice* v = (d && proc.getEditIndex() >= 0) ? &d->voices[(size_t) proc.getEditIndex()] : nullptr;
    const int e = proc.getEditElement();
    const evk::Element* el = (v && ! v->isDrumSet && e >= 0 && e < (int) v->elements.size()) ? &v->elements[(size_t) e] : nullptr;
    const bool fm = currentJob == "8 Filters", sample = currentJob == "Sample 7 Filters";
    String t;
    bool fix = false;
    if (el != nullptr && (fm || sample))
    {
        const auto* f = el->type == evk::Element::Type::FM ? el->fm.filter : el->wm.filter;
        const int res = el->type == evk::Element::Type::FM ? el->fm.resonance : el->wm.resonance;
        const bool on1 = f[0].mode != evk::FilterParams::Thru, on2 = f[1].mode != evk::FilterParams::Thru;
        const bool lp1 = f[0].mode == evk::FilterParams::LowPass;
        if (! on1 && ! on2)
        {
            t = "Both filters are Off on this element, so cutoff, resonance, the filter envelopes and the mod matrix's filter routes "
                "do nothing. That's how this voice was made; turn one on to use them.";
            fix = true;
        }
        else
        {
            auto open = [] (const evk::FilterParams& p)       // a low-pass near the top that its envelope doesn't pull down
            {
                bool down = p.control == evk::FilterParams::Lfo;
                for (int l : p.L) down = down || l < -4;
                for (int l : p.RL) down = down || l < -4;
                return p.mode == evk::FilterParams::LowPass && p.cutoff >= 118 && ! down;
            };
            if ((! on1 || open (f[0])) && (! on2 || open (f[1])) && (on1 ? lp1 : true))
                t = "The low-pass is wide open (cutoff " + String (on1 ? f[0].cutoff : f[1].cutoff) + ", above 15 kHz), so it barely changes the sound and "
                    "raising the cutoff (or a matrix route adding to it) can't open it further. Lower the cutoff to hear the filter"
                    + String (res > 0 ? " and its resonance." : ".");
            if (f[0].mode == evk::FilterParams::HighPass && res > 0)
                t << (t.isEmpty() ? "" : " ") << "Filter 1 is a high-pass, so resonance is off for this element (as on the original synth).";
        }
    }
    showFilterNote = t.isNotEmpty();
    filterNote.setText (t, dontSendNotification);
    filterNote.setVisible (showFilterNote);
    filterFix.setVisible (showFilterNote && fix);
}

void EditView::setControlStyle (bool s)
{
    sliders = s;
    for (auto& c : controls) c->setStyle (s);
    resized();
}

int EditView::layoutContent (int width)
{
    const int cw = 112, ch = sliders ? 46 : ParamControl::preferredHeight;
    const int cols = jmax (1, (width - 16) / cw);
    int y = 8;
    for (auto& [heading, list] : sections)
    {
        heading->setBounds (8, y, width - 16, 24);
        y += 26;
        int col = 0, row = 0;
        for (auto* c : list)
        {
            const int span = (c->wantsWide() && cols >= 2) ? 2 : 1;      // long menu choices get two cells
            if (col + span > cols) { col = 0; ++row; }
            c->setBounds (8 + col * cw, y + row * ch, span * cw - 8, ch);
            col += span;
        }
        y += (list.empty() ? 0 : (row + 1) * ch) + 14;
    }
    return y;
}

void EditView::resized()
{
    auto r = getLocalBounds();
    jobList.setBounds (r.removeFromLeft (jmin (230, getWidth() / 4 + 40)).reduced (4, 6));
    r.removeFromLeft (8);
    auto head = r.removeFromTop (34).reduced (0, 4);
    auto bar = head;
    if (jobIsPerOperator)
    {
        for (int i = 6; i >= 0; --i)
            opButtons[i]->setBounds (bar.removeFromRight (i == 0 ? 40 : 30).reduced (1, 0));
        opLabel.setBounds (bar.removeFromRight (66));
    }
    if (jobNeedsFm)
    {
        elementBox.setBounds (bar.removeFromRight (jmin (260, jmax (150, bar.getWidth() / 3))).reduced (4, 0));
        elementLabel.setBounds (bar.removeFromRight (58));
    }
    {
        const int tw = (int) GlyphArrangement::getStringWidth (jobTitle.getFont(), jobTitle.getText()) + 18;
        const int iw = jobInfo.isVisible() ? ui::InfoButton::size + 6 : 0;
        jobTitle.setBounds (bar.withWidth (jmin (tw, bar.getWidth() - iw)));
        jobInfo.setBounds (jobTitle.getRight(), bar.getCentreY() - ui::InfoButton::size / 2, ui::InfoButton::size, ui::InfoButton::size);
        const int lw = jmin (170, (int) GlyphArrangement::getStringWidth (ui::sans (13.0f), crossLink.getButtonText()) + 28);
        crossLink.setBounds (jobInfo.getRight() + 12, bar.getY() + 1, lw, bar.getHeight() - 2);
    }
    r.removeFromTop (4);
    if (showFilterNote)
    {
        auto row = r.removeFromTop (filterFix.isVisible() ? 44 : 38);
        if (filterFix.isVisible()) filterFix.setBounds (row.removeFromRight (210).withSizeKeepingCentre (210, 30));
        filterNote.setBounds (row.reduced (4, 0));
        r.removeFromTop (6);
    }
    if (showAlg)
    {
        auto row = r.removeFromTop (32).reduced (0, 2);
        algLabel.setBounds (row.removeFromLeft (70));
        algBox.setBounds (row.removeFromLeft (jmin (360, row.getWidth() / 2)).reduced (4, 0));
        algSummary.setBounds (row.reduced (6, 0));
        r.removeFromTop (6);
    }
    if (showMode)
    {
        auto row = r.removeFromTop (32).reduced (0, 2);
        modeLabel.setBounds (row.removeFromLeft (70));
        modeBox.setBounds (row.removeFromLeft (jmin (420, row.getWidth() * 2 / 3)).reduced (4, 0));
        r.removeFromTop (2);
        modeSummary.setBounds (r.removeFromTop (22).withTrimmedLeft (74));
        r.removeFromTop (6);
        if (! initButtons.isEmpty())
        {
            row = r.removeFromTop (32).reduced (0, 2);
            initLabel.setBounds (row.removeFromLeft (70));
            const int bw = jmin (130, row.getWidth() / 4);
            for (auto* b : initButtons) b->setBounds (row.removeFromLeft (bw).reduced (4, 0));
            r.removeFromTop (6);
        }
        row = r.removeFromTop (32).reduced (0, 2);
        copyLabel.setBounds (row.removeFromLeft (70));
        slotBox.setBounds (row.removeFromLeft (jmin (300, row.getWidth() / 2)).reduced (4, 0));
        copyButton.setBounds (row.removeFromLeft (80).reduced (4, 0));
        r.removeFromTop (10);
        if (elCopyButton.isVisible())
        {
            row = r.removeFromTop (32).reduced (0, 2);
            elFromLabel.setBounds (row.removeFromLeft (92));
            elFromVoice.setBounds (row.removeFromLeft (jmin (230, row.getWidth() / 3)).reduced (4, 0));
            elFromElement.setBounds (row.removeFromLeft (jmin (230, row.getWidth() / 2)).reduced (4, 0));
            row = r.removeFromTop (32).reduced (0, 2);
            elIntoLabel.setBounds (row.removeFromLeft (92));
            elInto.setBounds (row.removeFromLeft (jmin (230, row.getWidth() / 3)).reduced (4, 0));
            elWithSwitches.setBounds (row.removeFromLeft (230).reduced (4, 0));
            elCopyButton.setBounds (row.removeFromLeft (130).reduced (4, 0));
            r.removeFromTop (6);
        }
    }
    if (showMatrix)
    {
        matrixView.setBounds (r.withTrimmedRight (4));
        matrixPanel.setSize (jmax (300, matrixView.getWidth() - matrixView.getScrollBarThickness() - 4), matrixPanel.preferredHeight());
        r = r.withHeight (0);
    }
    notice.setBounds (r.reduced (20));
    viewport.setBounds (r);
    const int w = viewport.getWidth() - viewport.getScrollBarThickness();
    if (w > 0) content.setSize (w, jmax (layoutContent (w), viewport.getHeight()));
}

void EditView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    g.setColour (ui::line);
    g.drawVerticalLine (jobList.getRight() + 4, 6.0f, (float) getHeight() - 6.0f);
}
