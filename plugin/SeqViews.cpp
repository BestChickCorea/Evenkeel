// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SeqViews.h"
#include "SongGen.h"
#include "LiveControls.h"
#include "HumanizePanel.h"
#include "../core/EvenkeelBank.h"
#include "../core/MatrixPresets.h"
#include "../core/VoiceParams.h"
#include <set>

using namespace juce;

// ---------------------------------------------------------------- helpers
namespace sequi
{
// bar, beat and clock of a position: in bars of bpb/unit, or (bpb 0) in the song's own bars, time signature changes and all
void barBeatClock (const evk::Sequence& s, uint32_t tick, int bpb, int unit, int& bar, int& beat, int& clock)
{
    uint32_t start, beatLen;
    if (bpb <= 0)
    {
        bar = s.barAt (tick);
        start = s.barStart (bar);
        int b, u; s.meterAt (bar, b, u);
        beatLen = (uint32_t) (evk::Sequence::ppq * 4 / jmax (1, u));
    }
    else
    {
        const uint32_t len = evk::Sequence::ticksPerBar (bpb, unit);
        bar = (int) (tick / len) + 1;
        start = (uint32_t) (bar - 1) * len;
        beatLen = (uint32_t) (evk::Sequence::ppq * 4 / jmax (1, unit));
    }
    beat = (int) ((tick - start) / beatLen) + 1;
    clock = (int) ((tick - start) % beatLen);
}

String shortPosition (const evk::Sequence& s, uint32_t tick, int bpb, int unit)
{
    int bar, beat, clock; barBeatClock (s, tick, bpb, unit, bar, beat, clock);
    return String (bar).paddedLeft ('0', 3) + ":" + String (beat) + ":" + String (clock).paddedLeft ('0', 3);
}

String positionText (const evk::Sequence& s, uint32_t tick, int bpb, int unit)
{
    int bar, beat, clock; barBeatClock (s, tick, bpb, unit, bar, beat, clock);
    String t = "Bar " + String (bar) + " beat " + String (beat);
    if (clock != 0) t << " clock " << clock;
    return t;
}

String eventText (const evk::TrackEvent& e)
{
    switch (e.kind)
    {
        case evk::TrackEvent::Note:
            return "Note " + String (evk::noteName (e.a)) + ", velocity " + String (e.b) + ", gate " + String (e.gate)
                 + (e.chance < 100 ? ", plays " + String (e.chance) + "% of the time" : String())
                 + (e.ratchet > 1 ? ", ratchet x" + String (e.ratchet) : String())
                 + (e.cond != evk::TrackEvent::Always ? ", plays " + String (evk::condName (e.cond, e.condA, e.condB)).toLowerCase() : String())
                 + (evk::anyLocks (e.locks) ? ", locks: " + sequi::locksText (e.locks) : String());
        case evk::TrackEvent::Control:    return "Controller " + String (e.a) + " = " + String (e.b);
        case evk::TrackEvent::Bend:       return "Pitch bend " + String (((e.b << 7) | e.a) - 8192);
        case evk::TrackEvent::Aftertouch: return "Aftertouch " + String (e.a);
        case evk::TrackEvent::Tempo:      return "Tempo " + String (e.a * 2) + "%";
    }
    return {};
}

int flow (std::vector<Field>& fields, Rectangle<int> area, int rowHeight)
{
    int x = area.getX(), y = area.getY();
    for (auto& f : fields)
    {
        if (f.width < 0) { if (x > area.getX()) { x = area.getX(); y += rowHeight; } continue; }
        if (f.control == nullptr || ! f.control->isVisible()) continue;
        if (x + f.width > area.getRight() && x > area.getX()) { x = area.getX(); y += rowHeight; }
        if (f.label != nullptr)
        {
            f.label->setBounds (x, y, f.width, 18);
            f.control->setBounds (x, y + 18, f.width, rowHeight - 22);
        }
        else f.control->setBounds (x, y + 18, f.width, rowHeight - 22);
        x += f.width + 10;
    }
    return y + rowHeight - area.getY();
}

void number (Slider& s, const String& title, double lo, double hi, double value)
{
    s.setSliderStyle (Slider::IncDecButtons);
    s.setIncDecButtonsMode (Slider::incDecButtonsNotDraggable);
    s.setTextBoxStyle (Slider::TextBoxLeft, false, 52, 24);
    s.setRange (lo, hi, 1.0);
    s.setValue (value, dontSendNotification);
    s.setTitle (title);
    s.setWantsKeyboardFocus (true);
}
}

namespace sequi
{
void fillConditions (ComboBox& box)
{
    box.clear (dontSendNotification);
    box.addItem ("Always", 1);
    for (int b : { 2, 3, 4, 8 })
    {
        box.addSectionHeading ("Every " + String (b) + " times through");
        for (int a = 1; a <= b; ++a) box.addItem (String (a) + ":" + String (b) + (a == 1 ? "  (the 1st of every " + String (b) + ")" : String()), 100 + b * 10 + a);
    }
    box.addSectionHeading ("Depending");
    box.addItem ("First time only", 2);
    box.addItem ("Not the first time", 3);
    box.addItem ("If the previous conditional step played", 4);
    box.addItem ("If the previous conditional step was skipped", 5);
}

int conditionId (const evk::TrackEvent& e)
{
    switch (e.cond)
    {
        case evk::TrackEvent::Every: return 100 + e.condB * 10 + e.condA;
        case evk::TrackEvent::First: return 2;
        case evk::TrackEvent::NotFirst: return 3;
        case evk::TrackEvent::Pre: return 4;
        case evk::TrackEvent::NotPre: return 5;
        default: return 1;
    }
}

void applyCondition (int id, evk::TrackEvent& e)
{
    if (id >= 100) { e.cond = evk::TrackEvent::Every; e.condB = (uint8_t) ((id - 100) / 10); e.condA = (uint8_t) ((id - 100) % 10); }
    else e.cond = (uint8_t) (id == 2 ? evk::TrackEvent::First : id == 3 ? evk::TrackEvent::NotFirst : id == 4 ? evk::TrackEvent::Pre
                             : id == 5 ? evk::TrackEvent::NotPre : evk::TrackEvent::Always);
}

// The choices a part's voice menu offers: 1 the multi's own choice; 100 + n the disk's voice n; 2000 + n Evenkeel's
// voice n (its own bank, which also stands in for the SY77's factory presets)
static void partVoiceItems (const EvenkeelProcessor& proc, int part, const std::function<void (const String&, int)>& item,
                            const std::function<void (const String&)>& header)
{
    const auto* disk = proc.getDisk();
    if (disk == nullptr) return;
    part = jlimit (0, 15, part);
    const auto& mp = disk->multis[(size_t) proc.getMultiIndex()].parts[(size_t) part];
    String multiChoice = "Multi: ";
    if (mp.memory == evk::MultiPart::Internal && mp.voiceNumber >= 1 && mp.voiceNumber <= (int) disk->voices.size())
        multiChoice << String (disk->voices[(size_t) (mp.voiceNumber - 1)].name);
    else if (mp.memory == evk::MultiPart::Card)
    {
        const int n = mp.voiceNumber - 1;
        multiChoice << "card " << String::charToString ((juce_wchar) ('A' + jmax (0, n) / 16)) << (jmax (0, n) % 16 + 1);
        if (const auto* cd = proc.getVoiceCard(); cd != nullptr && n >= 0 && n < (int) cd->voices.size())
            multiChoice << " " << String (cd->voices[(size_t) n].name).trim() << " (from the card " << proc.voiceCardName() << ")";
        else multiChoice << " (no voice card inserted: silent)";
    }
    else
    {
        const int bank = mp.memory == evk::MultiPart::Preset1 ? 1 : 2, n = mp.voiceNumber - 1;
        multiChoice << "preset P" << bank << "-" << String::charToString ((juce_wchar) ('A' + n / 16)) << (n % 16 + 1) << " "
                    << evk::bank::factoryPresetName (bank, mp.voiceNumber);
        if (proc.getPresetBank (bank) != nullptr) multiChoice << " (the synth's own, from your dump)";
        else if (const auto* sb = proc.getStandInBank())
            if (const int k = evk::PartRack::standInFor (*sb, bank, mp.voiceNumber); k >= 0) multiChoice << " (stand-in: " << String (sb->voices[(size_t) k].name).trim() << ")";
    }
    item (multiChoice, 1);
    auto kindOf = [] (const evk::Voice& v) { return v.isDrumSet ? "drums" : v.hasFM() ? (v.hasSamples() ? "FM + sample" : "FM") : "sample"; };
    header ("This disk's voices");
    for (int i = 0; i < (int) disk->voices.size(); ++i)
    {
        const auto& v = disk->voices[(size_t) i];
        item (String (i + 1).paddedLeft ('0', 2) + "  " + String (v.name.empty() ? "(empty)" : v.name) + "  (" + kindOf (v) + ")", 100 + i);
    }
    if (const auto* sb = proc.getStandInBank())
    {
        header ("Evenkeel's own voices");
        for (int i = 0; i < (int) sb->voices.size(); ++i)
        {
            const auto& v = sb->voices[(size_t) i];
            item ("E" + String (i + 1).paddedLeft ('0', 2) + "  " + String (v.name).trim() + "  (" + kindOf (v) + ")", 2000 + i);
        }
    }
    if (const auto* cd = proc.getVoiceCard())
    {
        header ("The voice card (" + proc.voiceCardName() + ")");
        for (int i = 0; i < 64 && i < (int) cd->voices.size(); ++i)
        {
            const auto& v = cd->voices[(size_t) i];
            if (! v.decoded) continue;
            item ("C" + String::charToString ((juce_wchar) ('A' + i / 16)) + String (i % 16 + 1) + "  " + String (v.name).trim() + "  (" + kindOf (v) + ")", 2300 + i);
        }
    }
    if (const int nLib = proc.bankSize (EvenkeelProcessor::BankLibrary); nLib > 0)   // your own voices, played from their files
    {
        header ("My voices");
        for (int i = 0; i < nLib && i < 4096; ++i)
            if (const auto* v = proc.bankVoice (EvenkeelProcessor::BankLibrary, i))
                item ("M  " + proc.bankVoiceName (EvenkeelProcessor::BankLibrary, i) + "  (" + kindOf (*v) + ")", 2400 + i);
    }
    for (int b = 1; b <= 2; ++b)
        if (const auto* pb = proc.getPresetBank (b))
        {
            header ("The synth's preset bank P" + String (b) + " (your dump)");
            for (int i = 0; i < 64 && i < (int) pb->voices.size(); ++i)
            {
                const auto& v = pb->voices[(size_t) i];
                item ("P" + String (b) + "-" + String::charToString ((juce_wchar) ('A' + i / 16)) + String (i % 16 + 1) + "  " + String (v.name).trim()
                      + "  (" + kindOf (v) + ")", 2000 + 100 * b + i);
            }
        }
}

void partVoiceList (const EvenkeelProcessor& proc, int part, const std::function<void (const String&, int)>& item,
                    const std::function<void (const String&)>& header)
{
    partVoiceItems (proc, part, item, header);
}

int voiceForId (int id) { return id >= 2000 ? 1000 + (id - 2000) : id >= 100 ? id - 100 : -1; }
int idForVoice (int v) { return v >= 1000 ? 2000 + (v - 1000) : v >= 0 ? 100 + v : 1; }

void fillPartVoices (ComboBox& box, const EvenkeelProcessor& proc, int part)
{
    box.clear (dontSendNotification);
    partVoiceItems (proc, part, [&] (const String& t, int id) { box.addItem (t, id); }, [&] (const String& h) { box.addSeparator(); box.addSectionHeading (h); });
    box.setSelectedId (idForVoice (proc.getPartOverride (jlimit (0, 15, part))), dontSendNotification);
}

void partVoiceMenu (PopupMenu& m, const EvenkeelProcessor& proc, int part)
{
    const int cur = idForVoice (proc.getPartOverride (jlimit (0, 15, part)));
    PopupMenu disk, own, p1, p2, cardMenu, mine;
    partVoiceItems (proc, part, [&] (const String& t, int id)
                    { (id >= 2400 ? mine : id >= 2300 ? cardMenu : id >= 2200 ? p2 : id >= 2100 ? p1 : id >= 2000 ? own : id >= 100 ? disk : m).addItem (id, t, true, id == cur); },
                    [&] (const String&) {});
    m.addSubMenu ("This disk's voices", disk);
    m.addSubMenu ("Evenkeel's own voices", own);
    if (p1.getNumItems() > 0) m.addSubMenu ("Preset bank P1 (the synth's own)", p1);
    if (p2.getNumItems() > 0) m.addSubMenu ("Preset bank P2 (the synth's own)", p2);
    if (cardMenu.getNumItems() > 0) m.addSubMenu ("The voice card", cardMenu);
    if (mine.getNumItems() > 0) m.addSubMenu ("My voices", mine);
}

String partStatus (const EvenkeelProcessor& proc, int part, bool& plays)
{
    plays = false;
    switch (proc.getPart (jlimit (0, 15, part)).status)
    {
        case evk::PartRack::Status::Playable:   plays = true;
            return String (proc.getPart (jlimit (0, 15, part)).reason).startsWith ("stand-in") ? "Plays a stand-in: " + String (proc.getPart (jlimit (0, 15, part)).reason) : String ("Plays");
        case evk::PartRack::Status::SampleOnly: return "Silent: no waves loaded";
        case evk::PartRack::Status::NotOnDisk:  return String (proc.getPart (jlimit (0, 15, part)).reason).contains ("no voice card") ? "Silent: no voice card inserted (File > Cards)" : "Silent: voice isn't on this disk";
        case evk::PartRack::Status::Unassigned: return "Silent: no voice";
    }
    return {};
}

String locksText (const evk::NoteLocks& l)
{
    String s;
    for (const auto& x : l)
        if (x.dest != 0 && x.amount != 0)
            s << (s.isEmpty() ? "" : ", ") << evk::modDestName (x.dest) << " " << (x.amount > 0 ? "+" : "") << (int) x.amount << "%";
    return s.isEmpty() ? String ("none") : s;
}
}

static void styleLabel (Label& l)
{
    l.setFont (ui::sans (11.5f, true));
    l.setColour (Label::textColourId, ui::muted);
    l.setMinimumHorizontalScale (1.0f);
}

static const int kDivisions[] = { 4, 6, 8, 12, 16, 24, 32 };
static const char* kDivisionNames[] = { "1/4", "1/4 triplet", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" };

// ---------------------------------------------------------------- record bar
RecordBar::RecordBar (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Record settings");
    for (int t = 1; t <= 15; ++t) target.addItem ("Track " + String (t), t);
    target.setTitle ("Record into track");
    target.onChange = [this] { proc.rec.track = target.getSelectedId() - 1; };
    mode.addItemList ({ "Realtime", "Punch in and out", "Step (one note or chord at a time)" }, 1);
    mode.setTitle ("Recording mode");
    mode.onChange = [this]
    {
        if (proc.isRecording() || proc.stepRecording) proc.stopRecording();
        proc.rec.mode = (EvenkeelProcessor::RecMode) (mode.getSelectedId() - 1);
        refresh();
        if (auto* par = getParentComponent()) par->resized();
    };
    how.addItemList ({ "Keep (overdub)", "Replace" }, 1);
    how.setTitle ("Existing notes while recording");
    how.setTooltip ("Overdub adds to what's there. Replace erases the recorded span (or the punch bars) first.");
    how.onChange = [this] { proc.rec.replace = how.getSelectedId() == 2; };
    quantize.addItem ("Off", 1);
    for (int i = 0; i < 7; ++i) quantize.addItem (kDivisionNames[i], 10 + kDivisions[i]);
    quantize.setTitle ("Quantize notes as they are recorded");
    quantize.onChange = [this] { proc.rec.quantize = quantize.getSelectedId() == 1 ? 0 : quantize.getSelectedId() - 10; };
    click.addItemList ({ "Off", "When recording", "When playing", "Always (also lanes)" }, 1);
    click.setTitle ("Click");
    click.onChange = [this] { proc.clickMode.store (click.getSelectedId() - 1); };
    sequi::number (punchFrom, "Punch in at bar", 1, 999, proc.rec.punchFrom);
    sequi::number (punchTo, "Punch out after bar", 1, 999, proc.rec.punchTo);
    punchFrom.onValueChange = [this] { proc.rec.punchFrom = (int) punchFrom.getValue(); if (punchTo.getValue() < punchFrom.getValue()) punchTo.setValue (punchFrom.getValue()); };
    punchTo.onValueChange = [this] { proc.rec.punchTo = (int) punchTo.getValue(); if (punchFrom.getValue() > punchTo.getValue()) punchFrom.setValue (punchTo.getValue()); };
    for (int i = 0; i < 7; ++i) stepLength.addItem (kDivisionNames[i], 10 + kDivisions[i]);
    stepLength.setTitle ("Step length");
    stepLength.onChange = [this] { proc.stepDivision = stepLength.getSelectedId() - 10; };
    sequi::number (stepVelocity, "Step velocity", 1, 127, proc.stepVelocity);
    stepVelocity.onValueChange = [this] { proc.stepVelocity = (int) stepVelocity.getValue(); };
    rest.setTitle ("Rest: move the step cursor on without a note");
    rest.onClick = [this] { proc.stepRest(); refresh(); };
    back.setTitle ("Back: erase the previous step and move back to it");
    back.onClick = [this] { proc.stepBack(); refresh(); };
    cursor.setFont (ui::mono (13.0f));
    cursor.setTitle ("Step cursor");
    for (auto* l : { &targetL, &modeL, &howL, &quantizeL, &clickL, &fromL, &toL, &stepLengthL, &stepVelocityL }) { styleLabel (*l); addAndMakeVisible (l); }
    for (Component* c : std::initializer_list<Component*> { &target, &mode, &how, &quantize, &click, &punchFrom, &punchTo, &stepLength, &stepVelocity, &rest, &back, &cursor })
        addAndMakeVisible (c);
    refresh();
}

std::vector<sequi::Field> RecordBar::fields()
{
    return { { &targetL, &target, 110 }, { &modeL, &mode, 200 }, { &howL, &how, 140 }, { &quantizeL, &quantize, 130 },
             { &fromL, &punchFrom, 110 }, { &toL, &punchTo, 110 }, { &stepLengthL, &stepLength, 120 }, { &stepVelocityL, &stepVelocity, 110 },
             { nullptr, &rest, 64 }, { nullptr, &back, 64 }, { nullptr, &cursor, 240 }, { &clickL, &click, 160 } };
}

void RecordBar::refresh()
{
    const int clip = proc.getClipMode();
    const bool pattern = proc.getPatternMode() >= 1 || clip >= 0;
    target.setVisible (! pattern);
    targetL.setText (clip >= 0 ? "Recording into the looping clip" : pattern ? "Recording into pattern " + String (proc.getPatternMode()) : "Record into", dontSendNotification);
    target.setSelectedId (proc.rec.track + 1, dontSendNotification);
    mode.setSelectedId ((int) proc.rec.mode + 1, dontSendNotification);
    how.setSelectedId (proc.rec.replace ? 2 : 1, dontSendNotification);
    quantize.setSelectedId (proc.rec.quantize == 0 ? 1 : proc.rec.quantize + 10, dontSendNotification);
    click.setSelectedId (proc.clickMode.load() + 1, dontSendNotification);
    stepLength.setSelectedId (proc.stepDivision + 10, dontSendNotification);
    punchFrom.setValue (proc.rec.punchFrom, dontSendNotification);
    punchTo.setValue (proc.rec.punchTo, dontSendNotification);
    stepVelocity.setValue (proc.stepVelocity, dontSendNotification);
    const bool step = proc.rec.mode == EvenkeelProcessor::RecMode::Step;
    const bool punch = proc.rec.mode == EvenkeelProcessor::RecMode::Punch && ! pattern;
    for (Component* c : std::initializer_list<Component*> { &punchFrom, &punchTo, &fromL, &toL }) c->setVisible (punch);
    for (Component* c : std::initializer_list<Component*> { &stepLength, &stepVelocity, &rest, &back, &cursor, &stepLengthL, &stepVelocityL }) c->setVisible (step);
    for (Component* c : std::initializer_list<Component*> { &how, &howL, &quantize, &quantizeL }) c->setVisible (! step);
    rest.setEnabled (proc.stepRecording); back.setEnabled (proc.stepRecording);
    const auto& s = proc.getSequence();
    int bpb = 0, unit = 0;
    if (pattern)
        if (const auto* pp = s.patternAt (clip >= 0 ? 1000 + clip : proc.getPatternMode())) { bpb = pp->beatsPerBar; unit = pp->beatUnit; }
    const String c = proc.stepRecording ? "Next step: " + sequi::positionText (s, proc.stepCursor, bpb, unit)
                                        : String ("Press Record, then play notes");
    cursor.setText (c, dontSendNotification);
    cursor.setTitle (c);
    targetL.setVisible (true);
}

int RecordBar::heightFor (int width)
{
    auto f = fields();
    return sequi::flow (f, Rectangle<int> (8, 6, width - 16, 1000)) + 12;
}

void RecordBar::resized()
{
    auto f = fields();
    sequi::flow (f, getLocalBounds().reduced (8, 6));
}

void RecordBar::paint (Graphics& g)
{
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
}

// ---------------------------------------------------------------- piano roll
static bool isBlackKey (int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

PianoRoll::PianoRoll (TrackEditView& o) : owner (o)
{
    setTitle ("Piano roll");
    setHelpText ("Arrow keys move the cursor (Shift+Up or Down: an octave; Ctrl or Cmd+Left or Right: a bar). Return adds a note at the cursor, "
                 "or selects the note there. Alt+arrows move the selected notes; Shift+Left or Right make them shorter or longer; "
                 "Delete deletes them. Ctrl or Cmd+A selects all, Escape selects none. Space plays and stops.");
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (true);
    for (auto* b : { &hbar, &vbar }) { b->addListener (this); b->setAutoHide (false); addAndMakeVisible (b); }
}

PianoRoll::~PianoRoll() { if (auditionNote >= 0) owner.proc.keyboardState.noteOff (1, auditionNote, 0.0f); }

Rectangle<int> PianoRoll::grid() const
{
    return { keysW, rulerH, jmax (10, getWidth() - keysW - barW), jmax (10, getHeight() - rulerH - velH - barW - 4) };
}
Rectangle<int> PianoRoll::velArea() const { auto g = grid(); return { g.getX(), g.getBottom() + 4, g.getWidth(), velH }; }
double PianoRoll::xToTick (int x) const { return viewTick + (x - grid().getX()) / pxPerTick; }
int PianoRoll::tickToX (double t) const { return grid().getX() + (int) std::lround ((t - viewTick) * pxPerTick); }
int PianoRoll::yToNote (int y) const { return (int) std::floor (viewTop - (y - grid().getY()) / (double) rowH) ; }
int PianoRoll::noteToY (int n) const { return grid().getY() + (int) std::lround ((viewTop - n) * rowH); }
uint32_t PianoRoll::snapDown (double t) const { return (uint32_t) (jmax (0.0, std::floor (t / snap)) * snap); }
uint32_t PianoRoll::barTicks() const { int b, u; owner.timeSignature (b, u); return evk::Sequence::ticksPerBar (b, u); }
uint32_t PianoRoll::totalTicks() const { return owner.barStartTick (owner.lengthBars() + 9); }

Rectangle<int> PianoRoll::noteRect (const evk::TrackEvent& e) const
{
    const int x0 = tickToX (e.tick), x1 = tickToX (e.tick + jmax (1u, e.gate));
    return { x0, noteToY (e.a) - rowH + 1, jmax (3, x1 - x0), rowH - 1 };
}

void PianoRoll::setSnap (int division) { snap = division > 0 ? evk::quantizeTicks (division) : 1; repaint(); }

void PianoRoll::setZoom (double pxPerBeat)
{
    const double centre = viewTick + grid().getWidth() / 2.0 / pxPerTick;
    pxPerTick = jlimit (4.0, 400.0, pxPerBeat) / evk::Sequence::ppq;
    viewTick = jmax (0.0, centre - grid().getWidth() / 2.0 / pxPerTick);
    updateScrollBars();
    repaint();
}

void PianoRoll::updateScrollBars()
{
    const auto g = grid();
    const double visTicks = g.getWidth() / pxPerTick, visRows = g.getHeight() / (double) rowH;
    hbar.setRangeLimits (0.0, jmax ((double) totalTicks(), viewTick + visTicks), dontSendNotification);
    hbar.setCurrentRange (viewTick, visTicks, dontSendNotification);
    hbar.setSingleStepSize (snap > 1 ? snap : 24);
    vbar.setRangeLimits (0.0, 128.0, dontSendNotification);
    vbar.setCurrentRange (127.0 - viewTop, visRows, dontSendNotification);   // top of the bar = highest notes
    vbar.setSingleStepSize (1.0);
}

void PianoRoll::scrollBarMoved (ScrollBar* b, double start)
{
    if (b == &hbar) viewTick = jmax (0.0, start);
    else viewTop = 127.0 - start;
    repaint();
}

void PianoRoll::resized()
{
    const auto g = grid();
    hbar.setBounds (g.getX(), getHeight() - barW, g.getWidth(), barW);
    vbar.setBounds (getWidth() - barW, g.getY(), barW, g.getHeight());
    updateScrollBars();
}

void PianoRoll::refresh()
{
    // drop selected keys whose notes are gone
    const auto* ev = owner.events();
    std::set<std::pair<uint32_t, int>> still;
    if (ev != nullptr) for (auto& e : *ev) if (e.kind == evk::TrackEvent::Note && isSelected (e)) still.insert ({ e.tick, (int) e.a });
    sel.swap (still);
    updateScrollBars();
    repaint();
}

void PianoRoll::scrollToFirstNote()
{
    const auto* ev = owner.events();
    int lo = 127, hi = 0;
    uint32_t first = 0; bool any = false;
    if (ev != nullptr)
        for (auto& e : *ev) if (e.kind == evk::TrackEvent::Note) { lo = jmin (lo, (int) e.a); hi = jmax (hi, (int) e.a); if (! any) first = e.tick; any = true; }
    const double rows = grid().getHeight() / (double) rowH;
    viewTop = any ? jmin (127.0, (lo + hi) / 2.0 + rows / 2.0) : 84.0;
    viewTick = any ? (double) owner.barStartTick (owner.barOfTick (first)) : 0.0;
    curTick = any ? first : 0;
    curNote = any ? (lo + hi) / 2 : 60;
    updateScrollBars();
    repaint();
}

void PianoRoll::setPlayTick (double t, bool isPlaying)
{
    if (std::abs (t - playTick) < 0.25 && isPlaying == playing) return;
    const int oldX = tickToX (playTick);
    playTick = t;
    playing = isPlaying;
    if (follow && playing && t >= 0)
    {
        const double visTicks = grid().getWidth() / pxPerTick;
        if (t < viewTick || t > viewTick + visTicks * 0.92) { viewTick = (double) owner.barStartTick (owner.barOfTick ((uint32_t) jmax (0.0, t))); updateScrollBars(); repaint(); return; }
    }
    // only the strips the line left and entered
    const int x = tickToX (playTick);
    repaint (oldX - 7, 0, 14, getHeight());
    repaint (x - 7, 0, 14, getHeight());
}

int PianoRoll::hit (Point<int> p, bool& onEdge) const
{
    onEdge = false;
    const auto* ev = owner.events();
    if (ev == nullptr) return -1;
    for (int i = (int) ev->size() - 1; i >= 0; --i)
    {
        const auto& e = (*ev)[(size_t) i];
        if (e.kind != evk::TrackEvent::Note) continue;
        const auto r = noteRect (e);
        if (r.expanded (0, 0).contains (p)) { onEdge = p.x >= r.getRight() - jmin (6, r.getWidth() / 3); return i; }
    }
    return -1;
}

void PianoRoll::paint (Graphics& g)
{
    const auto gr = grid();
    const auto* ev = owner.events();
    const uint32_t bar = barTicks();
    int bpb, unit; owner.timeSignature (bpb, unit);
    const uint32_t beat = (uint32_t) (evk::Sequence::ppq * 4 / unit);
    g.fillAll (ui::panel);

    // ---- grid ----
    {
        Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (gr);
        for (int n = 127; n >= 0; --n)
        {
            const int y = noteToY (n) - rowH;
            if (y > gr.getBottom() || y + rowH < gr.getY()) continue;
            g.setColour (isBlackKey (n) ? ui::chassis : ui::panel2);
            g.fillRect (gr.getX(), y, gr.getWidth(), rowH);
            if (n % 12 == 0) { g.setColour (ui::line); g.drawHorizontalLine (y + rowH - 1, (float) gr.getX(), (float) gr.getRight()); }
        }
        const double t0 = xToTick (gr.getX()), t1 = xToTick (gr.getRight());
        (void) bar; (void) beat;
        for (int b = owner.barOfTick ((uint32_t) jmax (0.0, t0)); ; ++b)      // bar by bar: bars can differ in length
        {
            const uint32_t bs = owner.barStartTick (b), be = owner.barStartTick (b + 1), bt = owner.beatTicksAt (b);
            if (bs > t1) break;
            const uint32_t lineStep = snap > 1 && snap * pxPerTick >= 6 ? snap : bt;
            for (uint32_t t = bs; t < be; t += lineStep)
            {
                g.setColour (t == bs ? ui::muted.withAlpha (0.8f) : (t - bs) % bt == 0 ? ui::line : ui::line.withAlpha (0.45f));
                g.drawVerticalLine (tickToX (t), (float) gr.getY(), (float) gr.getBottom());
            }
        }
        // song or pattern end
        const int endX = tickToX ((double) owner.barStartTick (owner.lengthBars() + 1));
        g.setColour (ui::muted.withAlpha (0.12f));
        if (endX < gr.getRight()) g.fillRect (endX, gr.getY(), gr.getRight() - endX, gr.getHeight());

        // ---- notes ----
        if (ev != nullptr)
            for (auto& e : *ev)
            {
                if (e.kind != evk::TrackEvent::Note) continue;
                auto r = noteRect (e);
                const bool s = isSelected (e);
                if (s && (drag == Drag::Move || drag == Drag::Resize))
                {
                    g.setColour (ui::muted.withAlpha (0.35f));
                    g.drawRect (r);
                    r = r.translated ((int) std::lround (dTick * pxPerTick), -dNote * rowH);
                    r.setWidth (jmax (3, r.getWidth() + (int) std::lround (dLen * pxPerTick)));
                }
                if (r.getRight() < gr.getX() || r.getX() > gr.getRight()) continue;
                const float v = (0.45f + 0.55f * (e.b / 127.0f)) * (e.chance < 100 ? 0.35f + 0.65f * e.chance / 100.f : 1.f);
                g.setColour ((s ? ui::acc : ui::signal).withAlpha (v));
                g.fillRoundedRectangle (r.toFloat(), 2.5f);
                g.setColour (s ? ui::ink : ui::chassis);
                if (e.chance < 100)
                {
                    const float dash[] = { 3.f, 2.f };
                    Path p; p.addRoundedRectangle (r.toFloat(), 2.5f);
                    PathStrokeType (s ? 1.6f : 1.0f).createDashedStroke (p, p, dash, 2);
                    g.fillPath (p);
                }
                else g.drawRoundedRectangle (r.toFloat(), 2.5f, s ? 1.6f : 0.8f);
                if (e.cond != evk::TrackEvent::Always && r.getWidth() >= 6)          // a play condition: a corner cut
                {
                    Path tri; const float cx = (float) r.getX(), cy = (float) r.getY(), k = (float) jmin (6, r.getHeight());
                    tri.addTriangle (cx, cy, cx + k, cy, cx, cy + k);
                    g.setColour (s ? ui::chassis : ui::ink); g.fillPath (tri);
                }
                if (evk::anyLocks (e.locks) && r.getWidth() >= 8)                    // parameter locks: a dot
                {
                    g.setColour (s ? ui::chassis : ui::ink);
                    g.fillEllipse ((float) r.getRight() - 5, (float) r.getCentreY() - 1.5f, 3.f, 3.f);
                }
                for (int k = 1; k < e.ratchet; ++k)        // ratchets: the note split into its hits
                {
                    const int x = r.getX() + r.getWidth() * k / e.ratchet;
                    g.drawVerticalLine (x, (float) r.getY() + 1, (float) r.getBottom() - 1);
                }
                if (r.getWidth() > 34 && rowH >= 12)
                {
                    g.setColour (ui::chassis);
                    g.setFont (ui::mono (10.0f));
                    g.drawText (evk::noteName (e.a), r.reduced (3, 0), Justification::centredLeft, false);
                }
            }
        // ---- keyboard cursor ----
        if (hasKeyboardFocus (false))
        {
            const int x0 = tickToX (curTick), x1 = tickToX (curTick + snap);
            g.setColour (ui::focus);
            g.drawRect (Rectangle<int> (x0, noteToY (curNote) - rowH, jmax (4, x1 - x0), rowH), 2);
        }
        if (drag == Drag::Band) { g.setColour (ui::focus.withAlpha (0.15f)); g.fillRect (band); g.setColour (ui::focus); g.drawRect (band); }

    }

    // ---- ruler ----
    {
        Rectangle<int> rr (gr.getX(), 0, gr.getWidth(), rulerH);
        g.setColour (ui::chassis);
        g.fillRect (rr);
        Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (rr);
        g.setFont (ui::mono (11.0f));
        const double t0 = xToTick (gr.getX()), t1 = xToTick (gr.getRight());
        const int every = bar * pxPerTick < 40 ? 4 : 1;
        for (int n = owner.barOfTick ((uint32_t) jmax (0.0, t0)); owner.barStartTick (n) <= t1; ++n)
        {
            const int x = tickToX (owner.barStartTick (n));
            g.setColour (ui::line);
            g.drawVerticalLine (x, (float) rulerH / 2, (float) rulerH);
            if ((n - 1) % every == 0) { g.setColour (ui::muted); g.drawText (String (n), x + 3, 0, 40, rulerH, Justification::centredLeft); }
        }
    }

    // ---- keys ----
    {
        Rectangle<int> kr (0, gr.getY(), keysW, gr.getHeight());
        Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (kr);
        for (int n = 127; n >= 0; --n)
        {
            const int y = noteToY (n) - rowH;
            if (y > kr.getBottom() || y + rowH < kr.getY()) continue;
            const bool black = isBlackKey (n);
            g.setColour (black ? Colour (0xff1b1d22) : Colour (0xffe9e6df));
            g.fillRect (0, y, black ? keysW * 2 / 3 : keysW, rowH);
            if (black) { g.setColour (Colour (0xffe9e6df)); g.fillRect (keysW * 2 / 3, y, keysW / 3, rowH); }
            g.setColour (Colour (0xff8a8a8a));
            g.drawHorizontalLine (y + rowH - 1, 0.0f, (float) keysW);
            if (n == curNote && hasKeyboardFocus (false)) { g.setColour (ui::focus.withAlpha (0.5f)); g.fillRect (0, y, keysW, rowH); }
            if (n % 12 == 0 && rowH >= 9)
            {
                g.setColour (Colour (0xff202226));
                g.setFont (ui::mono (9.5f));
                g.drawText (evk::noteName (n), 2, y, keysW - 4, rowH, Justification::centredRight);
            }
        }
    }

    // ---- velocity strip ----
    {
        const auto va = velArea();
        g.setColour (ui::chassis);
        g.fillRect (va);
        g.setColour (ui::muted);
        g.setFont (ui::sans (10.0f, true));
        g.drawText ("VEL", 0, va.getY(), keysW - 6, 16, Justification::centredRight);
        Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (va);
        if (ev != nullptr)
            for (auto& e : *ev)
            {
                if (e.kind != evk::TrackEvent::Note) continue;
                const int x = tickToX (e.tick);
                if (x < va.getX() - 4 || x > va.getRight()) continue;
                int v = e.b;
                if (auto it = velEdits.find ({ e.tick, (int) e.a }); it != velEdits.end()) v = it->second;
                const int h = (int) std::lround ((va.getHeight() - 4) * v / 127.0);
                g.setColour ((isSelected (e) ? ui::acc : ui::signal).withAlpha (0.85f));
                g.fillRect (x, va.getBottom() - h, 3, h);
                g.fillEllipse ((float) x - 2.0f, (float) (va.getBottom() - h) - 3.0f, 7.0f, 7.0f);
            }
    }
    g.setColour (ui::line);
    g.drawRect (gr.expanded (1));

    // ---- the playhead: through the ruler, the notes and the velocity strip; bright while playing ----
    if (playTick >= 0)
    {
        const int x = tickToX (playTick);
        if (x >= gr.getX() && x <= gr.getRight())
        {
            const float top = 2.0f, bottom = (float) velArea().getBottom();
            if (playing)
            {
                g.setColour (ui::acc.withAlpha (0.25f));
                g.fillRect ((float) x - 3.0f, top, 6.0f, bottom - top);          // a soft glow so it's easy to follow
                g.setColour (ui::acc);
                g.fillRect ((float) x - 1.0f, top, 2.0f, bottom - top);
            }
            else
            {
                g.setColour (ui::ink.withAlpha (0.7f));
                const float dash[] = { 5.0f, 4.0f };
                g.drawDashedLine (Line<float> ((float) x, top, (float) x, bottom), dash, 2, 1.5f);
            }
            Path p; p.addTriangle ((float) x - 6, 2, (float) x + 6, 2, (float) x, rulerH - 3.0f);
            g.setColour (playing ? ui::acc : ui::ink);
            g.fillPath (p);
        }
    }
}

void PianoRoll::mouseMove (const MouseEvent& e)
{
    bool edge = false;
    const bool inGrid = grid().contains (e.getPosition());
    const int i = inGrid ? hit (e.getPosition(), edge) : -1;
    const bool head = (e.y < rulerH && e.x >= keysW) || (i < 0 && inGrid && playTick >= 0 && std::abs (e.x - tickToX (playTick)) <= 4);
    setMouseCursor (i >= 0 ? (edge ? MouseCursor::LeftRightResizeCursor : MouseCursor::DraggingHandCursor)
                           : head ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
}

void PianoRoll::mouseDown (const MouseEvent& e)
{
    const auto p = e.getPosition();
    downPos = p;
    dTick = dNote = dLen = 0;
    drag = Drag::None;
    const auto* ev = owner.events();
    bool overNote = false;
    if (grid().contains (p) && ev != nullptr) { bool edge = false; overNote = hit (p, edge) >= 0; }
    const bool onLine = playTick >= 0 && ! overNote && ! e.mods.isPopupMenu() && grid().contains (p) && std::abs (p.x - tickToX (playTick)) <= 4;
    if ((p.y < rulerH && p.x >= keysW) || onLine)              // ruler, or the playhead's line: move the song there
    {
        drag = Drag::Seek;
        const bool pattern = owner.getTarget() >= 100;
        if (! pattern || owner.proc.getPatternMode() == owner.getTarget() - 100 || owner.proc.getClipMode() == owner.getTarget() - 1000)
            owner.proc.songSeek (snapDown (xToTick (p.x)));
        return;
    }
    if (p.x < keysW && grid().contains (Point<int> (keysW, p.y)))  // keys: hear the note
    {
        auditionNote = jlimit (0, 127, yToNote (p.y));
        owner.proc.keyboardState.noteOn (1, auditionNote, newVelocity / 127.0f);
        return;
    }
    if (velArea().contains (p)) { drag = Drag::Velocity; mouseDrag (e); return; }
    if (! grid().contains (p) || ev == nullptr) return;
    bool edge = false;
    const int i = hit (p, edge);
    if (i >= 0)
    {
        const auto& n = (*ev)[(size_t) i];
        const std::pair<uint32_t, int> key { n.tick, (int) n.a };
        if (e.mods.isPopupMenu()) { sel = { key }; deleteSelected(); return; }
        if (e.mods.isShiftDown()) { if (sel.count (key)) sel.erase (key); else sel.insert (key); }
        else if (! sel.count (key)) sel = { key };
        curTick = n.tick; curNote = n.a;
        drag = edge ? Drag::Resize : Drag::Move;
        auditionNote = n.a;
        owner.proc.keyboardState.noteOn (1, auditionNote, n.b / 127.0f);
    }
    else
    {
        if (! e.mods.isShiftDown()) sel.clear();
        drag = Drag::Pending;
    }
    repaint();
}

void PianoRoll::mouseDrag (const MouseEvent& e)
{
    const auto p = e.getPosition();
    const auto* ev = owner.events();
    switch (drag)
    {
        case Drag::Move:
        {
            const double dt = (p.x - downPos.x) / pxPerTick;
            dTick = snap > 1 ? (int) (std::lround (dt / snap) * (long) snap) : (int) std::lround (dt);
            dNote = (int) std::lround ((downPos.y - p.y) / (double) rowH);
            break;
        }
        case Drag::Resize:
        {
            const double dt = (p.x - downPos.x) / pxPerTick;
            dLen = snap > 1 ? (int) (std::lround (dt / snap) * (long) snap) : (int) std::lround (dt);
            break;
        }
        case Drag::Pending:
            if (p.getDistanceFrom (downPos) > 4) drag = Drag::Band;
            [[fallthrough]];
        case Drag::Band:
            if (drag == Drag::Band) band = Rectangle<int> (downPos, p).getIntersection (grid());
            break;
        case Drag::Velocity:
        {
            if (ev == nullptr) break;
            const auto va = velArea();
            const int v = jlimit (1, 127, (int) std::lround ((va.getBottom() - p.y) * 127.0 / (va.getHeight() - 4)));
            const int lo = jmin (p.x, e.getMouseDownX()) - 3, hi = jmax (p.x, e.getMouseDownX()) + 3;
            for (auto& n : *ev)                     // the notes under the mouse's path (only the selected ones, if any)
            {
                if (n.kind != evk::TrackEvent::Note || (! sel.empty() && ! isSelected (n))) continue;
                const int x = tickToX (n.tick);
                if (x >= lo && x <= hi) velEdits[{ n.tick, (int) n.a }] = v;
            }
            break;
        }
        case Drag::Seek:
            if (owner.getTarget() < 100 || owner.proc.getPatternMode() == owner.getTarget() - 100 || owner.proc.getClipMode() == owner.getTarget() - 1000) owner.proc.songSeek (snapDown (xToTick (p.x)));
            break;
        case Drag::None: break;
    }
    repaint();
}

void PianoRoll::mouseUp (const MouseEvent& e)
{
    if (auditionNote >= 0) { owner.proc.keyboardState.noteOff (1, auditionNote, 0.0f); auditionNote = -1; }
    const auto mode = drag;
    drag = Drag::None;
    const auto* ev = owner.events();
    if (mode == Drag::Move && (dTick != 0 || dNote != 0)) transformSelected (dTick, dNote, 0, "Move notes");
    else if (mode == Drag::Resize && dLen != 0) transformSelected (0, 0, dLen, "Note length");
    else if (mode == Drag::Pending)
    {
        const auto p = e.getPosition();
        addNote (snapDown (xToTick (p.x)), jlimit (0, 127, yToNote (p.y)));
    }
    else if (mode == Drag::Band && ev != nullptr)
    {
        for (auto& n : *ev) if (n.kind == evk::TrackEvent::Note && band.intersects (noteRect (n))) sel.insert ({ n.tick, (int) n.a });
        announce (String ((int) sel.size()) + " notes selected");
    }
    else if (mode == Drag::Velocity && ! velEdits.empty())
    {
        auto edits = velEdits;
        owner.change ([edits] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
        {
            for (auto& n : t) if (n.kind == evk::TrackEvent::Note)
                if (auto it = edits.find ({ n.tick, (int) n.a }); it != edits.end()) n.b = (uint8_t) it->second;
        }, "Velocity");
        announce ("Velocity " + String (edits.begin()->second) + (edits.size() > 1 ? " for " + String ((int) edits.size()) + " notes" : String()));
    }
    velEdits.clear();
    dTick = dNote = dLen = 0;
    repaint();
}

void PianoRoll::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        setZoom (getZoom() * (w.deltaY > 0 ? 1.25 : 0.8));
        return;
    }
    if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
        viewTick = jmax (0.0, viewTick - d * 600.0 / pxPerTick * 0.25);
    }
    else viewTop = jlimit (10.0, 127.0, viewTop + w.deltaY * 12.0);
    updateScrollBars();
    repaint();
}

void PianoRoll::addNote (uint32_t tick, int note)
{
    const uint32_t len = snap > 1 ? snap : 24u;          // one snap step long
    const int v = newVelocity;
    owner.change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        evk::TrackEvent n; n.tick = tick; n.a = (uint8_t) note; n.b = (uint8_t) v; n.gate = len;
        t.push_back (n);
        evk::sortEvents (t);
    }, "Add note " + String (evk::noteName (note)));
    sel = { { tick, note } };
    curTick = tick; curNote = note;
    owner.proc.keyboardState.noteOn (1, note, v / 127.0f);
    owner.proc.keyboardState.noteOff (1, note, 0.0f);
    announce ("Added " + String (evk::noteName (note)) + " at " + sequi::positionText (owner.proc.getSequence(), tick, 0, 0));
}

void PianoRoll::deleteSelected()
{
    if (sel.empty()) return;
    const auto keys = sel;
    owner.change ([keys] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        t.erase (std::remove_if (t.begin(), t.end(), [&] (const evk::TrackEvent& n)
                 { return n.kind == evk::TrackEvent::Note && keys.count ({ n.tick, (int) n.a }) > 0; }), t.end());
    }, keys.size() == 1 ? "Delete note" : "Delete notes");
    announce ("Deleted " + String ((int) keys.size()) + (keys.size() == 1 ? " note" : " notes"));
    sel.clear();
}

void PianoRoll::transformSelected (int ticks, int notes, int lenDelta, const String& what)
{
    if (sel.empty()) return;
    const auto keys = sel;
    std::set<std::pair<uint32_t, int>> moved;
    for (auto& k : keys)
        moved.insert ({ (uint32_t) jmax (0, (int) k.first + ticks), jlimit (0, 127, k.second + notes) });
    owner.change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        for (auto& n : t)
        {
            if (n.kind != evk::TrackEvent::Note || ! keys.count ({ n.tick, (int) n.a })) continue;
            n.tick = (uint32_t) jmax (0, (int) n.tick + ticks);
            n.a = (uint8_t) jlimit (0, 127, (int) n.a + notes);
            n.gate = (uint32_t) jlimit (1, 8188, (int) n.gate + lenDelta);
        }
        evk::sortEvents (t);
    }, what);
    sel = moved;
    if (notes != 0 || ticks != 0) { curTick = (uint32_t) jmax (0, (int) curTick + ticks); curNote = jlimit (0, 127, curNote + notes); }
    String s = what;
    if (const auto* ev = owner.events(); ev != nullptr && sel.size() == 1)
        for (auto& n : *ev) if (n.kind == evk::TrackEvent::Note && isSelected (n))
            s = String (evk::noteName (n.a)) + " at " + sequi::positionText (owner.proc.getSequence(), n.tick, 0, 0) + ", length " + String (n.gate) + " clocks";
    announce (s);
}

void PianoRoll::setSelectedExtras (int chance, int ratchet)
{
    if (sel.empty()) return;
    const auto keys = sel;
    owner.change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        for (auto& n : t)
            if (n.kind == evk::TrackEvent::Note && keys.count ({ n.tick, (int) n.a }))
            {
                if (chance > 0) n.chance = (uint8_t) jlimit (1, 100, chance);
                if (ratchet > 0) n.ratchet = (uint8_t) jlimit (1, 4, ratchet);
            }
    }, chance > 0 ? "Note chance " + String (chance) + "%" : "Ratchet x" + String (ratchet));
    repaint();
}

void PianoRoll::setSelectedCondition (int id)
{
    if (sel.empty()) return;
    const auto keys = sel;
    owner.change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        for (auto& n : t)
            if (n.kind == evk::TrackEvent::Note && keys.count ({ n.tick, (int) n.a })) sequi::applyCondition (id, n);
    }, "Note condition");
    repaint();
}

bool PianoRoll::selectedCondition (int& id) const
{
    if (const auto* ev = owner.events())
        for (auto& n : *ev)
            if (n.kind == evk::TrackEvent::Note && isSelected (n)) { id = sequi::conditionId (n); return true; }
    return false;
}

bool PianoRoll::selectedExtras (int& chance, int& ratchet) const
{
    if (const auto* ev = owner.events())
        for (auto& n : *ev)
            if (n.kind == evk::TrackEvent::Note && isSelected (n)) { chance = n.chance; ratchet = n.ratchet; return true; }
    return false;
}

void PianoRoll::selectAll()
{
    sel.clear();
    if (const auto* ev = owner.events()) for (auto& n : *ev) if (n.kind == evk::TrackEvent::Note) sel.insert ({ n.tick, (int) n.a });
    announce (String ((int) sel.size()) + " notes selected");
    repaint();
}

void PianoRoll::ensureVisible (uint32_t tick, int note)
{
    const auto g = grid();
    const double visTicks = g.getWidth() / pxPerTick, rows = g.getHeight() / (double) rowH;
    if (tick < viewTick) viewTick = tick;
    else if (tick + snap > viewTick + visTicks) viewTick = tick + snap - visTicks * 0.8;
    if (note > viewTop - 1) viewTop = note + 2;
    else if (note < viewTop - rows + 1) viewTop = note + rows - 2;
    viewTick = jmax (0.0, viewTick);
    updateScrollBars();
}

void PianoRoll::announce (const String& s)
{
    setDescription (s);
    AccessibilityHandler::postAnnouncement (s, AccessibilityHandler::AnnouncementPriority::medium);
}

void PianoRoll::announceCursor()
{
    int bpb, unit; owner.positionArgs (bpb, unit);
    String s = String (evk::noteName (curNote)) + ", " + sequi::positionText (owner.proc.getSequence(), curTick, bpb, unit);
    if (const auto* ev = owner.events())
        for (auto& n : *ev)
            if (n.kind == evk::TrackEvent::Note && n.a == curNote && n.tick >= curTick && n.tick < curTick + snap)
            {
                s << ": note, velocity " << (int) n.b << ", " << (int) n.gate << " clocks" << (isSelected (n) ? ", selected" : "");
                break;
            }
    announce (s);
}

void PianoRoll::moveCursor (int dt, int dn)
{
    curTick = (uint32_t) jmax (0, (int) curTick + dt);
    curNote = jlimit (0, 127, curNote + dn);
    ensureVisible (curTick, curNote);
    announceCursor();
    repaint();
}

void PianoRoll::focusGained (FocusChangeType)
{
    curTick = snapDown (jmax ((double) curTick, 0.0));
    announceCursor();
    repaint();
}

bool PianoRoll::keyPressed (const KeyPress& k)
{
    const auto m = k.getModifiers();
    const int step = (int) (snap > 1 ? snap : 24);
    const bool left = k.isKeyCode (KeyPress::leftKey), right = k.isKeyCode (KeyPress::rightKey);
    const bool up = k.isKeyCode (KeyPress::upKey), down = k.isKeyCode (KeyPress::downKey);
    if (left || right || up || down)
    {
        const int dir = (right || up) ? 1 : -1;
        if (m.isAltDown() && ! sel.empty())
        {
            if (left || right) transformSelected (dir * step, 0, 0, "Move notes");
            else transformSelected (0, dir * (m.isShiftDown() ? 12 : 1), 0, "Transpose notes");
            ensureVisible (curTick, curNote);
            return true;
        }
        if (m.isShiftDown() && (left || right) && ! sel.empty()) { transformSelected (0, 0, dir * step, dir > 0 ? "Longer" : "Shorter"); return true; }
        if (left || right) moveCursor (dir * ((m.isCommandDown() || m.isCtrlDown()) ? (int) owner.barStartTick (owner.barOfTick (curTick) + 1) - (int) owner.barStartTick (owner.barOfTick (curTick)) : step), 0);
        else moveCursor (0, dir * (m.isShiftDown() ? 12 : 1));
        return true;
    }
    if (k.isKeyCode (KeyPress::returnKey))
    {
        if (const auto* ev = owner.events())
            for (auto& n : *ev)
                if (n.kind == evk::TrackEvent::Note && n.a == curNote && n.tick >= curTick && n.tick < curTick + (uint32_t) step)
                {
                    const std::pair<uint32_t, int> key { n.tick, (int) n.a };
                    if (m.isShiftDown()) { if (sel.count (key)) sel.erase (key); else sel.insert (key); }
                    else sel = { key };
                    announce (String (isSelected (n) ? "Selected " : "Unselected ") + evk::noteName (n.a));
                    repaint();
                    return true;
                }
        addNote (curTick, curNote);
        return true;
    }
    if (k.isKeyCode (KeyPress::deleteKey) || k.isKeyCode (KeyPress::backspaceKey)) { deleteSelected(); return true; }
    if (k.isKeyCode (KeyPress::escapeKey)) { if (sel.empty()) return false; sel.clear(); announce ("Nothing selected"); repaint(); return true; }
    if ((m.isCommandDown() || m.isCtrlDown()) && (k.getKeyCode() == 'A' || k.getKeyCode() == 'a')) { selectAll(); return true; }
    if (k.isKeyCode (KeyPress::homeKey)) { curTick = 0; moveCursor (0, 0); return true; }
    if (k.isKeyCode (KeyPress::endKey)) { curTick = owner.barStartTick (owner.lengthBars()); moveCursor (0, 0); return true; }
    return false;
}

// ---------------------------------------------------------------- track editor
TrackEditView::TrackEditView (EvenkeelProcessor& p) : proc (p), roll (*this)
{
    setTitle ("Track");
    for (int t = 1; t <= 15; ++t) targetBox.addItem ("Track " + String (t), t);
    targetBox.addSeparator();
    for (int n = 1; n <= 99; ++n) targetBox.addItem ("Pattern " + String (n), 100 + n);
    targetBox.setTitle ("Track or pattern to edit");
    targetBox.onChange = [this] { const int id = targetBox.getSelectedId(); showTarget (id >= 100 ? id : id - 1); };
    snapBox.addItem ("Off", 1);
    for (int i = 0; i < 7; ++i) snapBox.addItem (kDivisionNames[i], 10 + kDivisions[i]);
    snapBox.setSelectedId (10 + 16, dontSendNotification);
    snapBox.setTitle ("Snap to");
    snapBox.onChange = [this] { roll.setSnap (snapBox.getSelectedId() == 1 ? 0 : snapBox.getSelectedId() - 10); };
    sequi::number (vel, "Velocity of new notes", 1, 127, 100);
    sequi::number (selChance, "Chance of the selected notes (percent of the times through)", 1, 100, 100);
    selChance.getProperties().set ("bigStep", 5); selChance.sendLookAndFeelChange();      // 5% a click, Shift-click 1%
    selChance.textFromValueFunction = [] (double v) { return String ((int) v) + "%"; };
    selChance.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
    selChance.updateText();
    selChance.onValueChange = [this] { if (! loadingEvent) roll.setSelectedExtras ((int) selChance.getValue(), 0); };
    sequi::number (selRatchet, "Ratchet of the selected notes (1 to 4 quick repeats)", 1, 4, 1);
    selRatchet.textFromValueFunction = [] (double v) { return "x" + String ((int) v); };
    selRatchet.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
    selRatchet.updateText();
    selRatchet.onValueChange = [this] { if (! loadingEvent) roll.setSelectedExtras (0, (int) selRatchet.getValue()); };
    selChance.setTooltip ("Select notes, then set how often they play: each time through the song or pattern, a 50% note plays about half the time");
    sequi::fillConditions (selCond);
    selCond.setTitle ("Condition of the selected notes: when they play");
    selCond.setTooltip ("Select notes, then set when they play: always, on one pass of every 2, 3, 4 or 8, only the first time, or depending on the previous conditional note");
    selCond.onChange = [this] { if (! loadingEvent && selCond.getSelectedId() > 0) roll.setSelectedCondition (selCond.getSelectedId()); };
    addAndMakeVisible (selCond);
    styleLabel (condL); addAndMakeVisible (condL);
    selRatchet.setTooltip ("Select notes, then split each into 2-4 quick repeats over its length");
    vel.onValueChange = [this] { roll.newVelocity = (int) vel.getValue(); };
    zoomOut.setTitle ("Zoom out");
    zoomIn.setTitle ("Zoom in");
    zoomOut.onClick = [this] { roll.setZoom (roll.getZoom() * 0.8); };
    zoomIn.onClick = [this] { roll.setZoom (roll.getZoom() * 1.25); };
    follow.setToggleState (true, dontSendNotification);
    follow.setTitle ("Follow playback");
    follow.onClick = [this] { roll.follow = follow.getToggleState(); };
    for (auto* b : { &showRoll, &showList })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (616);
    }
    showRoll.setTitle ("Show the piano roll");
    showList.setTitle ("Show the event list (every event as text; good with a screen reader)");
    showRoll.onClick = [this] { setListMode (false); };
    showList.onClick = [this] { setListMode (true); };
    jobsButton.setTitle ("Edit jobs: quantize, transpose, copy measures and the rest of the song jobs");
    jobsButton.onClick = [this] { openJobs(); };
    for (auto* l : { &targetL, &snapL, &velL, &zoomL, &chanceL, &ratchetL }) { styleLabel (*l); addAndMakeVisible (l); }
    addAndMakeVisible (selChance);
    addAndMakeVisible (selRatchet);
    summary.setFont (ui::sans (12.5f));
    for (Component* c : std::initializer_list<Component*> { &targetBox, &snapBox, &vel, &zoomOut, &zoomIn, &follow, &showRoll, &showList, &jobsButton, &summary, &roll })
        addAndMakeVisible (c);

    // event list
    list.setModel (this);
    list.setTitle ("Events");
    list.setRowHeight (24);
    list.setMultipleSelectionEnabled (false);
    addChildComponent (list);
    sequi::number (eBar, "Event bar", 1, 999, 1);
    sequi::number (eBeat, "Event beat", 1, 16, 1);
    sequi::number (eClock, "Event clock", 0, 383, 0);
    sequi::number (eNote, "Event note", 0, 127, 60);
    eNote.textFromValueFunction = [] (double v) { return String (evk::noteName ((int) v)); };
    eNote.valueFromTextFunction = [] (const String& t) { for (int n = 0; n < 128; ++n) if (t.trim().equalsIgnoreCase (String (evk::noteName (n)))) return (double) n; return t.getDoubleValue(); };
    eNote.updateText();
    sequi::number (eVel, "Event velocity or value", 0, 127, 100);
    sequi::number (eGate, "Event gate in clocks", 1, 8188, 90);
    sequi::number (eChance, "Event chance (percent of the times through)", 1, 100, 100);
    eChance.getProperties().set ("bigStep", 5); eChance.sendLookAndFeelChange();      // 5% a click, Shift-click 1%
    sequi::number (eRatchet, "Event ratchet (1 to 4 quick repeats)", 1, 4, 1);
    sequi::fillConditions (eCond);
    eCond.setTitle ("Event condition: when the note plays");
    eCond.onChange = [this] { applyEventEdit(); };
    addChildComponent (eCond);
    styleLabel (eCondL); addChildComponent (eCondL);
    eLocks.setTitle ("Parameter locks of this note");
    eLocks.onClick = [this]
    {
        const auto* ev = events();
        const int row = list.getSelectedRow();
        if (ev == nullptr || row < 0 || row >= (int) rowsToEvents.size()) return;
        const int idx = rowsToEvents[(size_t) row];
        if ((*ev)[(size_t) idx].kind != evk::TrackEvent::Note) return;
        SafePointer<TrackEditView> safe (this);
        CallOutBox::launchAsynchronously (std::make_unique<LocksPanel> ((*ev)[(size_t) idx].locks, [safe, idx] (const evk::NoteLocks& l)
        {
            if (safe != nullptr)
                safe->change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&) { if (idx < (int) t.size()) t[(size_t) idx].locks = l; }, "Note parameter locks");
        }), getTopLevelComponent()->getLocalArea (nullptr, eLocks.getScreenBounds()), getTopLevelComponent());
    };
    addChildComponent (eLocks);
    for (auto* s : { &eBar, &eBeat, &eClock, &eNote, &eVel, &eGate, &eChance, &eRatchet }) { s->onValueChange = [this] { applyEventEdit(); }; addChildComponent (s); }
    for (auto* l : { &eBarL, &eBeatL, &eClockL, &eNoteL, &eVelL, &eGateL, &eChanceL, &eRatchetL }) { styleLabel (*l); addChildComponent (l); }
    insert.setTitle ("Insert a note at the bar, beat and clock shown");
    insert.onClick = [this]
    {
        const uint32_t at = fieldsTick();
        const int n = (int) eNote.getValue(), v = jmax (1, (int) eVel.getValue());
        const uint32_t g = (uint32_t) eGate.getValue();
        change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
        {
            evk::TrackEvent e; e.tick = at; e.a = (uint8_t) n; e.b = (uint8_t) v; e.gate = g;
            t.push_back (e);
            evk::sortEvents (t);
        }, "Insert note " + String (evk::noteName (n)));
        if (const auto* ev = events())
            for (int r = 0; r < (int) rowsToEvents.size(); ++r)
            {
                const auto& e = (*ev)[(size_t) rowsToEvents[(size_t) r]];
                if (e.tick == at && e.a == n && e.kind == evk::TrackEvent::Note) { list.selectRow (r); break; }
            }
    };
    remove.setTitle ("Delete the selected event");
    remove.onClick = [this] { deleteKeyPressed (list.getSelectedRow()); };
    addChildComponent (insert);
    addChildComponent (remove);
    setListMode (false);
    showTarget (0);
}

TrackEditView::~TrackEditView() { list.setModel (nullptr); }

String TrackEditView::targetName() const
{
    if (target >= 1000)
    {
        const auto& q = proc.getSequence();
        const int c = target - 1000;
        return c < (int) q.clips.size() ? "Clip " + String (q.clips[(size_t) c].pattern.name).quoted() : String ("Clip");
    }
    return target >= 100 ? "Pattern " + String (target - 100) : "Track " + String (target + 1);
}

// the pattern a pattern or clip target edits (1-99 a pattern, 1000 + n clip n)
static int patIdOf (int target) { return target >= 1000 ? target : target - 100; }
static const evk::Pattern& patOf (const evk::Sequence& s, int target)
{
    static const evk::Pattern none;
    const auto* p = s.patternAt (patIdOf (target));
    return p != nullptr ? *p : none;
}

void TrackEditView::change (const std::function<void (std::vector<evk::TrackEvent>&, evk::Sequence&)>& f, const String& what)
{
    const int tg = target;
    proc.editSequence ([&] (evk::Sequence& s)
    {
        if (tg >= 100)
        {
            auto* pp = s.patternAt (patIdOf (tg));
            if (pp == nullptr) return;
            auto& p = *pp;
            if (p.bars == 0) { p.bars = jlimit (1, 32, proc.newPatternBars); p.beatsPerBar = s.beatsPerBar; p.beatUnit = s.beatUnit; }
            f (p.events, s);
        }
        else f (s.tracks[(size_t) jlimit (0, 14, tg)], s);
    }, what + " (" + targetName().toLowerCase() + ")");
    refresh();
}

void TrackEditView::showTarget (int t)
{
    target = t;
    targetBox.setSelectedId (t >= 1000 ? 0 : t >= 100 ? t : t + 1, dontSendNotification);
    lastSerial = -1;
    refresh();
    roll.scrollToFirstNote();
}

void TrackEditView::refresh()
{
    if (lastSerial == proc.seqSerial.load()) return;
    lastSerial = proc.seqSerial.load();
    const auto* ev = events();
    rowsToEvents.clear();
    int notes = 0;
    if (ev != nullptr)
        for (int i = 0; i < (int) ev->size(); ++i) { rowsToEvents.push_back (i); notes += (*ev)[(size_t) i].kind == evk::TrackEvent::Note; }
    String s = targetName() + ": " + String (notes) + " notes";
    if (const int other = (int) rowsToEvents.size() - notes; other > 0) s << ", " << other << " other events";
    int bpb, unit; timeSignature (bpb, unit);
    if (target >= 100)
    {
        const auto& p = patOf (proc.getSequence(), target);
        s << (p.empty() ? String (", empty (adding notes makes it " + String (proc.newPatternBars) + " bars)")
                        : ", " + String (p.bars) + " bars of " + String (bpb) + "/" + String (unit));
    }
    else
    {
        s << ", " << bpb << "/" << unit;
        const auto& mc = proc.getSequence().meterChanges;
        if (! mc.empty())
        {
            String c;
            for (const auto& m : mc) c << (c.isEmpty() ? "" : ", ") << "bar " << m.bar << " " << m.beats << "/" << m.unit;
            s << " (time signature changes: " << c << ")";
        }
    }
    if (const int pm = proc.getPatternMode(); target >= 100 && target < 1000 && pm != target - 100) s << ". Play it from the Patterns tab to hear it on a loop.";
    if (target >= 1000 && proc.getClipMode() != target - 1000) s << ". Loop it (above) to hear it while you edit.";
    summary.setText (s, dontSendNotification);
    const int sel = list.getSelectedRow();
    list.updateContent();
    if (sel >= (int) rowsToEvents.size()) list.selectRow ((int) rowsToEvents.size() - 1);
    list.repaint();
    eBeat.setRange (1, bpb, 1);
    eClock.setRange (0, evk::Sequence::ppq * 4 / unit - 1, 1);
    loadSelected();
    roll.refresh();
}

void TrackEditView::tick()
{
    refresh();
    // the selection's chance and ratchet, for the controls that set them
    int c = 100, r = 1;
    const bool any = roll.selectedExtras (c, r);
    selChance.setEnabled (any); selRatchet.setEnabled (any);
    chanceL.setEnabled (any); ratchetL.setEnabled (any);
    int cid = 1;
    const bool anyCond = roll.selectedCondition (cid);
    selCond.setEnabled (anyCond); condL.setEnabled (anyCond);
    if (anyCond && ! selCond.isPopupActive() && selCond.getSelectedId() != cid) { const ScopedValueSetter<bool> svs (loadingEvent, true); selCond.setSelectedId (cid, dontSendNotification); }
    if (any && ! selChance.isMouseButtonDown() && ! selRatchet.isMouseButtonDown() && ! selChance.hasKeyboardFocus (true) && ! selRatchet.hasKeyboardFocus (true))
    {
        const ScopedValueSetter<bool> svs (loadingEvent, true);
        selChance.setValue (c, dontSendNotification);
        selRatchet.setValue (r, dontSendNotification);
    }
}

void TrackEditView::updatePlayhead()
{
    // the song's position, shown on the track (song mode) or on the pattern that's playing (pattern mode)
    double t = proc.getSongPosition();
    if (target >= 1000) { if (proc.getClipMode() != target - 1000) t = -1.0; }
    else if (target >= 100 && proc.getPatternMode() != target - 100) t = -1.0;
    if (target < 100 && (proc.getPatternMode() >= 1 || proc.getClipMode() >= 0)) t = -1.0;
    roll.setPlayTick (t, proc.isSongPlaying());
}

void TrackEditView::setListMode (bool on)
{
    listMode = on;
    showRoll.setToggleState (! on, dontSendNotification);
    showList.setToggleState (on, dontSendNotification);
    roll.setVisible (! on);
    for (Component* c : std::initializer_list<Component*> { &list, &eBar, &eBeat, &eClock, &eNote, &eVel, &eGate, &eChance, &eRatchet, &eBarL, &eBeatL,
                                                            &eClockL, &eNoteL, &eVelL, &eGateL, &eChanceL, &eRatchetL, &insert, &remove, &eCond, &eCondL, &eLocks })
        c->setVisible (on);
    for (Component* c : std::initializer_list<Component*> { &snapBox, &snapL, &vel, &velL, &zoomIn, &zoomOut, &zoomL, &follow, &selChance, &selRatchet, &chanceL, &ratchetL, &selCond, &condL })
        c->setVisible (! on);
    resized();
}

void TrackEditView::openJobs()
{
    DialogWindow::LaunchOptions o;
    auto* panel = new JobsPanel (*this);
    panel->setSize (720, 300);
    o.content.setOwned (panel);
    o.dialogTitle = "Edit jobs: " + targetName();
    o.dialogBackgroundColour = ui::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void TrackEditView::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    std::vector<sequi::Field> bar { { &targetL, &targetBox, 130 }, { nullptr, &showRoll, 96 }, { nullptr, &showList, 96 },
                                    { &snapL, &snapBox, 116 }, { &velL, &vel, 110 }, { &zoomL, &zoomOut, 44 }, { nullptr, &zoomIn, 40 },
                                    { nullptr, &follow, 140 }, { nullptr, &jobsButton, 110 }, { &chanceL, &selChance, 100 }, { &ratchetL, &selRatchet, 90 },
                                    { &condL, &selCond, 170 } };
    const int h = sequi::flow (bar, r);
    r.removeFromTop (h);
    summary.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);
    if (listMode)
    {
        std::vector<sequi::Field> f { { &eBarL, &eBar, 110 }, { &eBeatL, &eBeat, 100 }, { &eClockL, &eClock, 110 }, { &eNoteL, &eNote, 110 },
                                      { &eVelL, &eVel, 110 }, { &eGateL, &eGate, 120 }, { &eChanceL, &eChance, 100 }, { &eRatchetL, &eRatchet, 90 },
                                      { &eCondL, &eCond, 170 }, { nullptr, &eLocks, 104 }, { nullptr, &insert, 110 }, { nullptr, &remove, 120 } };
        sequi::flow (f, r.removeFromBottom (100).withTrimmedTop (6));
        list.setBounds (r);
    }
    else roll.setBounds (r);
}

void TrackEditView::paint (Graphics& g) { g.fillAll (ui::panel); }

const std::vector<evk::TrackEvent>* TrackEditView::events() const
{
    const auto& s = proc.getSequence();
    if (target >= 100) { const auto* p = s.patternAt (patIdOf (target)); return p != nullptr ? &p->events : nullptr; }
    return &s.tracks[(size_t) jlimit (0, 14, target)];
}

void TrackEditView::timeSignature (int& beats, int& unit) const
{
    const auto& s = proc.getSequence();
    if (target >= 100) { const auto& p = patOf (s, target); beats = p.beatsPerBar; unit = p.beatUnit; }
    else { beats = s.beatsPerBar; unit = s.beatUnit; }
}

uint32_t TrackEditView::barStartTick (int bar) const
{
    if (target >= 100) { int b, u; timeSignature (b, u); return (uint32_t) (jmax (1, bar) - 1) * evk::Sequence::ticksPerBar (b, u); }
    return proc.getSequence().barStart (bar);
}

int TrackEditView::barOfTick (uint32_t tick) const
{
    if (target >= 100) { int b, u; timeSignature (b, u); return (int) (tick / evk::Sequence::ticksPerBar (b, u)) + 1; }
    return proc.getSequence().barAt (tick);
}

uint32_t TrackEditView::beatTicksAt (int bar) const
{
    int b, u;
    if (target >= 100) timeSignature (b, u); else proc.getSequence().meterAt (bar, b, u);
    return (uint32_t) (evk::Sequence::ppq * 4 / jmax (1, u));
}

void TrackEditView::positionArgs (int& beats, int& unit) const
{
    if (target >= 100) timeSignature (beats, unit); else beats = unit = 0;
}

int TrackEditView::lengthBars() const
{
    const auto& s = proc.getSequence();
    if (target >= 100) return jmax (1, patOf (s, target).bars);
    return jmax (1, s.lengthBars());
}

int TrackEditView::getNumRows() { return (int) rowsToEvents.size(); }

String TrackEditView::getNameForRow (int row)
{
    const auto* ev = events();
    if (ev == nullptr || row < 0 || row >= (int) rowsToEvents.size()) return {};
    const auto& e = (*ev)[(size_t) rowsToEvents[(size_t) row]];
    int bpb, unit; positionArgs (bpb, unit);
    return sequi::positionText (proc.getSequence(), e.tick, bpb, unit) + ": " + sequi::eventText (e);
}

void TrackEditView::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    const auto* ev = events();
    if (ev == nullptr || row < 0 || row >= (int) rowsToEvents.size()) return;
    const auto& e = (*ev)[(size_t) rowsToEvents[(size_t) row]];
    if (selected) { g.setColour (ui::signal.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }
    int bpb, unit; positionArgs (bpb, unit);
    g.setColour (ui::muted);
    g.setFont (ui::mono (13.0f));
    g.drawText (sequi::shortPosition (proc.getSequence(), e.tick, bpb, unit), 8, 0, 90, h, Justification::centredLeft);
    g.setColour (ui::ink);
    g.drawText (sequi::eventText (e), 104, 0, w - 110, h, Justification::centredLeft);
}

void TrackEditView::selectedRowsChanged (int) { loadSelected(); }

void TrackEditView::loadSelected()
{
    const auto* ev = events();
    const int row = list.getSelectedRow();
    const bool has = ev != nullptr && row >= 0 && row < (int) rowsToEvents.size();
    remove.setEnabled (has);
    if (! has) return;
    const auto& e = (*ev)[(size_t) rowsToEvents[(size_t) row]];
    int bpb, unit; positionArgs (bpb, unit);
    int pbar, pbeat, pclock; sequi::barBeatClock (proc.getSequence(), e.tick, bpb, unit, pbar, pbeat, pclock);
    const ScopedValueSetter<bool> svs (loadingEvent, true);
    eBar.setValue (pbar, dontSendNotification);
    eBeat.setValue (pbeat, dontSendNotification);
    eClock.setValue (pclock, dontSendNotification);
    const bool note = e.kind == evk::TrackEvent::Note;
    eNote.setEnabled (note || e.kind == evk::TrackEvent::Control);
    eGate.setEnabled (note);
    eChance.setEnabled (note);
    eRatchet.setEnabled (note);
    eChance.setValue (note ? e.chance : 100, dontSendNotification);
    eRatchet.setValue (note ? e.ratchet : 1, dontSendNotification);
    eCond.setEnabled (note); eCondL.setEnabled (note); eLocks.setEnabled (note);
    eCond.setSelectedId (note ? sequi::conditionId (e) : 1, dontSendNotification);
    eLocks.setButtonText (note && evk::anyLocks (e.locks) ? "Locks (on)..." : "Locks...");
    eNote.setValue (e.a, dontSendNotification);
    eVel.setValue (e.kind == evk::TrackEvent::Aftertouch ? e.a : e.b, dontSendNotification);
    eNoteL.setText (note ? "Note" : e.kind == evk::TrackEvent::Control ? "Controller" : "Note", dontSendNotification);
    eVelL.setText (note ? "Velocity" : "Value", dontSendNotification);
    if (note) eGate.setValue (jmax (1u, e.gate), dontSendNotification);
}

uint32_t TrackEditView::fieldsTick() const
{
    const int bar = (int) eBar.getValue();
    return barStartTick (bar) + (uint32_t) (eBeat.getValue() - 1) * beatTicksAt (bar) + (uint32_t) eClock.getValue();
}

void TrackEditView::applyEventEdit()
{
    if (loadingEvent) return;
    const auto* ev = events();
    const int row = list.getSelectedRow();
    if (ev == nullptr || row < 0 || row >= (int) rowsToEvents.size()) return;
    const int idx = rowsToEvents[(size_t) row];
    const evk::TrackEvent old = (*ev)[(size_t) idx];
    evk::TrackEvent e = old;
    e.tick = fieldsTick();
    if (e.kind == evk::TrackEvent::Note)
    {
        e.a = (uint8_t) eNote.getValue(); e.b = (uint8_t) jmax (1, (int) eVel.getValue()); e.gate = (uint32_t) eGate.getValue();
        e.chance = (uint8_t) eChance.getValue(); e.ratchet = (uint8_t) eRatchet.getValue();
        if (eCond.getSelectedId() > 0) sequi::applyCondition (eCond.getSelectedId(), e);
    }
    else if (e.kind == evk::TrackEvent::Control) { e.a = (uint8_t) eNote.getValue(); e.b = (uint8_t) eVel.getValue(); }
    else if (e.kind == evk::TrackEvent::Aftertouch) e.a = (uint8_t) eVel.getValue();
    change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&)
    {
        if (idx < (int) t.size()) { t[(size_t) idx] = e; std::stable_sort (t.begin(), t.end(), [] (const evk::TrackEvent& a, const evk::TrackEvent& b) { return a.tick < b.tick; }); }
    }, "Edit event");
    // keep the edited event selected (it may have moved)
    if (const auto* now = events())
        for (int r = 0; r < (int) rowsToEvents.size(); ++r)
        {
            const auto& x = (*now)[(size_t) rowsToEvents[(size_t) r]];
            if (x.tick == e.tick && x.kind == e.kind && x.a == e.a && x.b == e.b) { list.selectRow (r, false, true); break; }
        }
}

void TrackEditView::deleteKeyPressed (int row)
{
    const auto* ev = events();
    if (ev == nullptr || row < 0 || row >= (int) rowsToEvents.size()) return;
    const int idx = rowsToEvents[(size_t) row];
    const String what = sequi::eventText ((*ev)[(size_t) idx]);
    change ([=] (std::vector<evk::TrackEvent>& t, evk::Sequence&) { if (idx < (int) t.size()) t.erase (t.begin() + idx); }, "Delete event");
    list.selectRow (jmin (row, (int) rowsToEvents.size() - 1));
    AccessibilityHandler::postAnnouncement ("Deleted " + what, AccessibilityHandler::AnnouncementPriority::medium);
}

// ---------------------------------------------------------------- edit jobs
JobsPanel::JobsPanel (TrackEditView& o) : owner (o)
{
    setTitle ("Edit jobs");
    heading.setText ("Jobs on " + owner.targetName().toLowerCase(), dontSendNotification);
    heading.setFont (ui::sans (12.5f, true));
    addAndMakeVisible (heading);
    addChildComponent (jobInfo);
    const char* jobs[] = { "1 Quantize", "2 Modify gate time", "3 Modify velocity", "4 Crescendo", "5 Transpose", "6 Thin out",
                           "7 Erase events", "8 Note shift", "9 Move clock", "10 Copy measures", "11 Erase measures", "12 Delete measures",
                           "13 Create measures", "14 Mix track", "15 Erase track", "16 Clear song",
                           "Pattern 1 Copy pattern", "Pattern 2 Get pattern", "Pattern 3 Put pattern", "Time signature" };
    for (int i = 0; i < 20; ++i) job.addItem (jobs[i], i + 1);
    job.setSelectedId (1, dontSendNotification);
    job.setTitle ("Edit job");
    job.onChange = [this] { configure(); };
    sequi::number (from, "From bar", 1, 999, 1);
    sequi::number (to, "To bar", 1, 999, 999);
    for (auto* s : { &p1, &p2, &p3 }) sequi::number (*s, {}, 0, 100, 0);
    for (auto* l : { &jobL, &fromL, &toL, &p1L, &p2L, &p3L, &choiceL }) { styleLabel (*l); addChildComponent (l); }
    for (Component* c : std::initializer_list<Component*> { &job, &from, &to, &p1, &p2, &p3, &choice, &t1, &t2, &t3, &apply, &close }) addChildComponent (c);
    jobHelp.setFont (ui::sans (12.5f));
    jobHelp.setMinimumHorizontalScale (1.0f);
    addChildComponent (jobHelp);
    apply.setTitle ("Apply the job");
    apply.onClick = [this] { run(); };
    close.onClick = [this] { if (auto* w = findParentComponentOfClass<DialogWindow>()) w->exitModalState (0); };
    configure();
}

void JobsPanel::configure()
{
    const int j = job.getSelectedId();
    const int target = owner.getTarget();
    for (Component* c : std::initializer_list<Component*> { &p1, &p2, &p3, &p1L, &p2L, &p3L, &t1, &t2, &t3, &choice, &choiceL }) c->setVisible (false);
    auto num = [] (Slider& s, Label& l, const String& name, double lo, double hi, double v)
    {
        l.setText (name, dontSendNotification);
        s.setTitle (name);
        s.setRange (lo, hi, 1);
        s.setValue (v, dontSendNotification);
        s.textFromValueFunction = nullptr; s.valueFromTextFunction = nullptr;
        s.updateText();
        s.setVisible (true); l.setVisible (true);
    };
    auto tog = [] (ToggleButton& t, const String& name, bool v) { t.setButtonText (name); t.setTitle (name); t.setToggleState (v, dontSendNotification); t.setVisible (true); };
    auto destTracks = [this] (const String& name, int def)
    {
        choice.clear (dontSendNotification);
        for (int t = 1; t <= 15; ++t) choice.addItem ("Track " + String (t), t);
        choice.setSelectedId (def, dontSendNotification);
        choiceL.setText (name, dontSendNotification);
        choice.setTitle (name);
        choice.setVisible (true); choiceL.setVisible (true);
    };
    String help;
    const bool rangeShown = j <= 14 || j == 18 || j == 20;
    from.setVisible (rangeShown && true); to.setVisible (rangeShown && true);
    fromL.setVisible (rangeShown && true); toL.setVisible (rangeShown && true);
    switch (j)
    {
        case 1:
            choice.clear (dontSendNotification);
            for (int i = 0; i < 7; ++i) choice.addItem (kDivisionNames[i], 10 + kDivisions[i]);
            choice.setSelectedId (10 + 16, dontSendNotification);
            choiceL.setText ("Quantize to", dontSendNotification); choice.setTitle ("Quantize to");
            choice.setVisible (true); choiceL.setVisible (true);
            tog (t1, "Gate times too", false);
            help = "Moves each note to the nearest step.";
            break;
        case 2: num (p1, p1L, "Rate %", 0, 200, 100); num (p2, p2L, "Offset (clocks)", -9999, 9999, 0); help = "Gate = gate x rate / 100 + offset."; break;
        case 3: num (p1, p1L, "Rate %", 0, 200, 100); num (p2, p2L, "Offset", -99, 99, 0); help = "Velocity = velocity x rate / 100 + offset."; break;
        case 4: num (p1, p1L, "Range", -99, 99, 20); help = "Velocities ramp by the range across the bars: positive gets louder, negative softer."; break;
        case 5: num (p1, p1L, "Semitones", -127, 127, 12); help = "Transposes every note."; break;
        case 6: case 7:
            tog (t1, "Aftertouch", true); tog (t2, "Pitch bend", true); tog (t3, "Controllers", true);
            help = j == 6 ? "Thins out the chosen continuous events (removes every other one)." : "Erases the chosen kinds of event.";
            break;
        case 8:
        {
            num (p1, p1L, "From note", 0, 127, 36); num (p2, p2L, "To note", 0, 127, 38);
            for (auto* s : { &p1, &p2 }) { s->textFromValueFunction = [] (double v) { return String (evk::noteName ((int) v)); }; s->updateText(); }
            help = "Every note of one key becomes another key (handy for drum parts).";
            break;
        }
        case 9: num (p1, p1L, "Clocks", -9999, 9999, 0); help = "Shifts events earlier (negative) or later in clocks (96 per quarter note)."; break;
        case 10: destTracks ("Copy to", target >= 100 ? 1 : target + 1); num (p1, p1L, "At bar", 1, 999, 1); num (p2, p2L, "Times", 1, 99, 1); help = "Copies the bars to the destination, adding to what's there."; break;
        case 11: help = "Erases the events in the bars, leaving them empty."; break;
        case 12: help = "Deletes the bars from every track; later bars move up."; break;
        case 13: num (p1, p1L, "At bar", 1, 999, 1); num (p2, p2L, "How many bars", 1, 99, 1); help = "Inserts empty bars into every track; later bars move down.";
                 from.setVisible (false); to.setVisible (false); fromL.setVisible (false); toL.setVisible (false); break;
        case 14: destTracks ("Mix into", target >= 100 ? 1 : (target + 1) % 15 + 1); help = "Adds this track's events in the bars to the destination track."; break;
        case 15: help = "Erases everything on this track."; break;
        case 16: help = "Erases every track, pattern and the pattern track. Undo brings it back."; break;
        case 17: num (p1, p1L, "To pattern", 1, 99, target >= 100 ? jmin (99, target - 99) : 2); help = "Copies the pattern being edited to another pattern."; break;
        case 18: num (p1, p1L, "Into pattern", 1, 99, 1); help = "Copies bars of this track into a pattern."; break;
        case 19: num (p1, p1L, "From pattern", 1, 99, target >= 100 ? target - 100 : 1); num (p2, p2L, "At bar", 1, 999, 1);
                 help = "Places a pattern's events into this track at a bar."; break;
        case 20:
        {
            const auto& sq = owner.proc.getSequence();
            int b, u; sq.meterAt ((int) from.getValue(), b, u);
            num (p1, p1L, "Beats", 1, 16, b);
            choice.clear (dontSendNotification);
            for (int v : { 2, 4, 8, 16 }) choice.addItem ("1/" + String (v), v);
            choice.setSelectedId (u, dontSendNotification);
            choiceL.setText ("Beat", dontSendNotification); choice.setTitle ("Beat");
            choice.setVisible (true); choiceL.setVisible (true);
            String now = String (sq.beatsPerBar) + "/" + String (sq.beatUnit);
            if (! sq.meterChanges.empty())
            {
                now = {};
                for (const auto& c : sq.meterChanges) now << (now.isEmpty() ? "" : ", ") << "from bar " << c.bar << " " << c.beats << "/" << c.unit;
                if (sq.meterChanges.front().bar > 1) now = "bar 1 " + String (sq.beatsPerBar) + "/" + String (sq.beatUnit) + ", " + now;
            }
            help = "Sets the time signature of these bars (To bar 999: to the end); the bar after keeps its own. Notes stay where they are. Now: "
                 + now + ".";
            break;
        }
        default: break;
    }
    const bool patternTarget = target >= 100;
    bool ok = true;
    if (patternTarget && (j == 10 || j == 12 || j == 13 || j == 14 || j == 16 || j == 18 || j == 19)) ok = false;
    if (! patternTarget && j == 17) ok = false;
    if (target >= 1000 && (j == 17 || j == 19)) ok = false;
    if (patternTarget && j == 20) { ok = false; help = "A pattern's time signature is set beside its length (Patterns tab). " + help; }
    apply.setEnabled (ok);
    if (! ok) help = (patternTarget ? "This job works on song tracks. " : "This job works on a pattern: choose a pattern to edit. ") + help;
    jobHelp.setText (help, dontSendNotification);
    jobInfo.setInfo (help + " Song jobs 12, 13 and 16 work on the whole song. Each job is one undo step.", job.getText());
    for (Component* c : std::initializer_list<Component*> { &job, &jobL, &apply }) c->setVisible (true);
    jobHelp.setVisible (false);
    resized();
}

void JobsPanel::run()
{
    const int j = job.getSelectedId();
    const evk::BarRange r { (int) from.getValue(), (int) jmax (from.getValue(), to.getValue()) };
    const int a = (int) p1.getValue(), b = (int) p2.getValue();
    const bool x1 = t1.getToggleState(), x2 = t2.getToggleState(), x3 = t3.getToggleState();
    const int div = choice.getSelectedId() - 10, dest = choice.getSelectedId() - 1;
    const int tg = owner.getTarget();
    auto& proc = owner.proc;
    const String name = job.getText().fromFirstOccurrenceOf (" ", false, false);
    if (j == 20)
    {
        const int beats = (int) p1.getValue(), unit = jmax (1, choice.getSelectedId());
        proc.editSequence ([=] (evk::Sequence& s) { s.setMeter (r.from, r.to, beats, unit); },
                           "Time signature " + String (beats) + "/" + String (unit) + " from bar " + String (r.from));
        configure();
        return;
    }
    if (j >= 12 && j <= 19 && j != 14 && j != 15)
    {
        proc.editSequence ([&] (evk::Sequence& s)
        {
            switch (j)
            {
                case 12: evk::jobDeleteMeasures (s, r); break;
                case 13: evk::jobCreateMeasures (s, a, b); break;
                case 16: evk::jobClearSong (s); break;
                case 17: evk::jobCopyPattern (s, tg - 100, a); break;
                case 18: evk::jobGetPattern (s, tg + 1, r, a); break;
                case 19: evk::jobPutPattern (s, a, tg + 1, b); evk::tapeToBlocks (s, tg, "Pattern " + std::to_string (a), 4); break;   // as blocks, to move
                default: break;
            }
        }, name);
    }
    else if (j == 10 || j == 14)
    {
        proc.editSequence ([&] (evk::Sequence& s)
        {
            const auto src = s.tracks[(size_t) jlimit (0, 14, tg)];
            auto& dst = s.tracks[(size_t) jlimit (0, 14, dest)];
            if (j == 10) evk::jobCopyMeasures (src, dst, s, r, a, b);
            else evk::jobMixTrack (src, dst, s, r);
        }, name);
    }
    else
    {
        owner.change ([&] (std::vector<evk::TrackEvent>& t, evk::Sequence& s)
        {
            evk::Sequence ctx;                       // bars measured in the target's own time signature
            int bpb, unit; owner.timeSignature (bpb, unit);
            ctx.beatsPerBar = bpb; ctx.beatUnit = unit;
            const evk::Sequence& q = tg >= 100 ? ctx : s;
            switch (j)
            {
                case 1: evk::jobQuantize (t, q, r, div, x1); break;
                case 2: evk::jobModifyGate (t, q, r, a, b); break;
                case 3: evk::jobModifyVelocity (t, q, r, a, b); break;
                case 4: evk::jobCrescendo (t, q, r, a); break;
                case 5: evk::jobTranspose (t, q, r, a); break;
                case 6: evk::jobThinOut (t, q, r, x1, x2, x3); break;
                case 7: evk::jobEraseEvents (t, q, r, x1, x2, x3); break;
                case 8: evk::jobNoteShift (t, q, r, a, b); break;
                case 9: evk::jobMoveClock (t, q, r, a); break;
                case 11: evk::jobEraseMeasures (t, q, r); break;
                case 15: evk::jobEraseTrack (t); break;
                default: break;
            }
        }, name);
    }
    owner.refresh();
    AccessibilityHandler::postAnnouncement (name + " done", AccessibilityHandler::AnnouncementPriority::medium);
}

void JobsPanel::resized()
{
    auto r = getLocalBounds().reduced (14, 10);
    {
        auto hr = r.removeFromTop (22);
        heading.setBounds (hr.removeFromLeft ((int) GlyphArrangement::getStringWidth (heading.getFont(), heading.getText()) + 18));
        jobInfo.setBounds (hr.removeFromLeft (ui::InfoButton::size).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
    }
    r.removeFromTop (4);
    close.setBounds (r.removeFromBottom (28).removeFromRight (90));
    std::vector<sequi::Field> f { { &jobL, &job, 220 }, { &fromL, &from, 110 }, { &toL, &to, 110 }, { nullptr, nullptr, -1 }, { &choiceL, &choice, 140 },
                                  { &p1L, &p1, 130 }, { &p2L, &p2, 130 }, { &p3L, &p3, 130 },
                                  { nullptr, &t1, 130 }, { nullptr, &t2, 120 }, { nullptr, &t3, 120 }, { nullptr, nullptr, -1 }, { nullptr, &apply, 110 } };
    const int h = sequi::flow (f, r);
    r.removeFromTop (h + 6);
    jobHelp.setBounds ({});
}

void JobsPanel::paint (Graphics& g) { g.fillAll (ui::panel); }

// ---------------------------------------------------------------- patterns
PatternsView::PatternsView (EvenkeelProcessor& p, std::function<void (int)> editTarget) : proc (p), openEditor (std::move (editTarget)), grid (p)
{
    setTitle ("Patterns");
    startTimerHz (8);
    heading.setText ("Patterns", dontSendNotification);
    chainHeading.setText ("Pattern track", dontSendNotification);
    for (int c = 1; c <= 16; ++c) patChannel.addItem (String (c), c);
    patChannel.setTitle ("Channel the patterns play on");
    patChannel.setTooltip ("The MIDI channel the pattern track (and pattern mode) plays on: the multi's part with that number plays it. "
                           "16 is the pattern track's own; a lower number shares that part, and its voice, with the song's track of that number.");
    patChannel.onChange = [this]
    {
        if (loading) return;
        const int c = patChannel.getSelectedId() - 1;
        if (c < 0 || c == proc.getSequence().channel[15]) return;
        proc.editSequence ([c] (evk::Sequence& s) { s.channel[15] = c; }, "Pattern track channel " + String (c + 1));
    };
    patVoice.setTitle ("Voice the patterns play");
    patVoice.setTooltip ("Which voice plays the patterns: the multi part on the pattern track's channel. \"Multi\" uses the voice the "
                         "selected multi gives that part. The same choice as on the Song tab; the disk itself isn't changed.");
    patVoice.onChange = [this]
    {
        if (loading) return;
        const int id = patVoice.getSelectedId();
        if (id > 0) proc.setPartVoice (proc.getSequence().channel[15] & 15, sequi::voiceForId (id));
    };
    patStatus.setFont (ui::sans (12.0f));
    for (auto* l : { &patChannelL, &patVoiceL }) styleLabel (*l);
    for (Component* c : std::initializer_list<Component*> { &patChannel, &patVoice, &patChannelL, &patVoiceL, &patStatus }) addAndMakeVisible (c);
    for (auto* l : { &heading, &chainHeading, &patTitle }) { l->setFont (ui::sans (14.0f, true)); l->setColour (Label::textColourId, ui::ink); addAndMakeVisible (l); }
    patTitle.setFont (ui::sans (16.0f, true));
    for (auto* l : { &lenH, &copyH, &getH, &putH }) { l->setFont (ui::sans (12.5f, true)); l->setColour (Label::textColourId, ui::ink); addAndMakeVisible (l); }
    for (auto* l : { &modeLine, &chainSummary, &stepInfo }) { l->setFont (ui::sans (12.5f)); l->setColour (Label::textColourId, ui::muted); addAndMakeVisible (l); }
    modeLine.setFont (ui::sans (13.0f));
    modeLine.setColour (Label::textColourId, ui::ink);
    chainEmpty.setText ("No steps yet. Patterns added here play one after another in song mode, on their own MIDI channel, "
                        "alongside the song's tracks. Pick a pattern on the left, then \"Add pattern\".", dontSendNotification);
    chainEmpty.setFont (ui::sans (12.5f));
    chainEmpty.setColour (Label::textColourId, ui::muted);
    chainEmpty.setJustificationType (Justification::topLeft);
    chainEmpty.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (chainEmpty);
    about.setInfo ("A pattern is a loop of up to 32 bars. Play one on its own (pattern mode: it loops, and recording records into it), "
                   "or list patterns in the pattern track, which plays them in order with the song. Build a pattern on the step grid, "
                   "in the piano roll, by recording, or by getting bars from a song track.", "Patterns");
    addAndMakeVisible (about);

    patterns.setModel (this);
    patterns.setTitle ("Patterns");
    patterns.setRowHeight (26);
    addAndMakeVisible (patterns);
    inUseOnly.setTooltip ("List only patterns that have notes or a length");
    inUseOnly.onClick = [this] { const int n = selected(); rebuildShown(); selectPattern (n); };
    addAndMakeVisible (inUseOnly);
    chainModel.v = this;
    chain.setModel (&chainModel);
    chain.setTitle ("Pattern track steps");
    chain.setRowHeight (24);
    addAndMakeVisible (chain);

    // the pattern: name, play, edit
    name.setTitle ("Pattern name");
    name.setTextToShowWhenEmpty ("Name it (Verse, Fill ...)", ui::muted);
    name.setInputRestrictions (24);
    name.setFont (ui::sans (14.0f));
    auto commitName = [this]
    {
        const int n = selected();
        const String t = name.getText().trim();
        if (n < 1 || t.toStdString() == (*proc.getSequence().patternAt (n)).name) return;
        proc.editSequence ([=] (evk::Sequence& s) { (*s.patternAt (n)).name = t.toStdString(); }, "Name pattern " + String (n));
    };
    name.onReturnKey = commitName;
    name.onFocusLost = commitName;
    addAndMakeVisible (name);
    styleLabel (nameL); addAndMakeVisible (nameL);

    // the step grid and its tools
    gridView.setViewedComponent (&grid, false);
    gridView.setScrollBarsShown (true, true);
    gridView.setScrollBarThickness (10);
    gridView.setTitle ("Step grid");
    addAndMakeVisible (gridView);
    grid.onSelectionChanged = [this] { loadStep(); };
    struct Div { const char* name; int ticks; };
    static const Div divs[] = { { "1/8", 48 }, { "1/8 triplet", 32 }, { "1/16", 24 }, { "1/16 triplet", 16 }, { "1/32", 12 } };
    for (int i = 0; i < 5; ++i) stepSize.addItem (divs[i].name, divs[i].ticks);
    stepSize.setSelectedId (24, dontSendNotification);
    stepSize.setTitle ("Step size");
    stepSize.onChange = [this] { grid.setStepTicks (stepSize.getSelectedId()); loadStep(); };
    addRowBox.setTitle ("Add a row (a note or drum sound)");
    addRowBox.setTextWhenNothingSelected ("Choose...");
    addRowBox.onChange = [this] { if (addRowBox.getSelectedId() > 0) { grid.addRow (addRowBox.getSelectedId() - 1); addRowBox.setSelectedId (0, dontSendNotification); } };
    removeRow.setTitle ("Remove the selected row, and its notes");
    removeRow.onClick = [this] { if (grid.selNote >= 0) grid.removeRow (grid.selNote); };
    sequi::number (stepVel, "Velocity of the selected step (or of new steps)", 1, 127, 100);
    sequi::number (stepChance, "Chance of the selected step", 1, 100, 100);
    stepChance.getProperties().set ("bigStep", 5); stepChance.sendLookAndFeelChange();      // 5% a click, Shift-click 1%
    stepChance.textFromValueFunction = [] (double v) { return String ((int) v) + "%"; };
    stepChance.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
    stepChance.updateText();
    sequi::number (stepRatchet, "Ratchet of the selected step", 1, 4, 1);
    stepRatchet.textFromValueFunction = [] (double v) { return "x" + String ((int) v); };
    stepRatchet.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
    stepRatchet.updateText();
    stepVel.onValueChange = [this]
    {
        if (loading) return;
        grid.newVelocity = (int) stepVel.getValue();
        const int v = (int) stepVel.getValue();
        editStep ([v] (evk::TrackEvent& e) { e.b = (uint8_t) v; }, "Step velocity");
    };
    stepChance.onValueChange = [this] { if (! loading) { const int v = (int) stepChance.getValue(); editStep ([v] (evk::TrackEvent& e) { e.chance = (uint8_t) v; }, "Step chance"); } };
    stepRatchet.onValueChange = [this] { if (! loading) { const int v = (int) stepRatchet.getValue(); editStep ([v] (evk::TrackEvent& e) { e.ratchet = (uint8_t) v; }, "Step ratchet"); } };
    sequi::fillConditions (stepCond);
    stepCond.setTitle ("Condition of the selected step: when it plays");
    stepCond.setTooltip ("When the selected step plays: always, on one pass of every 2, 3, 4 or 8, only the first time, or depending on "
                         "whether the previous conditional step played");
    stepCond.onChange = [this] { if (! loading) { const int id = stepCond.getSelectedId(); editStep ([id] (evk::TrackEvent& e) { sequi::applyCondition (id, e); }, "Step condition"); } };
    stepLocks.setTitle ("Parameter locks of the selected step");
    stepLocks.setTooltip ("Give the selected step its own sound settings: up to four destinations (cutoff, pitch, pan ...), each moved by an amount, "
                          "for that note only");
    stepLocks.onClick = [this]
    {
        const auto& pat = (*proc.getSequence().patternAt (selected()));
        const int st = grid.getStepTicks();
        const int idx = grid.selNote < 0 ? -1 : evk::findStepNote (pat, grid.selNote, (uint32_t) (grid.selStep * st), (uint32_t) st);
        if (idx < 0) return;
        SafePointer<PatternsView> safe (this);
        CallOutBox::launchAsynchronously (std::make_unique<LocksPanel> (pat.events[(size_t) idx].locks, [safe] (const evk::NoteLocks& l)
        {
            if (safe != nullptr) safe->editStep ([l] (evk::TrackEvent& e) { e.locks = l; }, "Step parameter locks");
        }), getTopLevelComponent()->getLocalArea (nullptr, stepLocks.getScreenBounds()), getTopLevelComponent());
    };
    for (auto* l : { &stepSizeL, &addRowL, &stepVelL, &stepChanceL, &stepRatchetL, &stepCondL }) { styleLabel (*l); addAndMakeVisible (l); }
    for (Component* c : std::initializer_list<Component*> { &stepSize, &addRowBox, &removeRow, &stepVel, &stepChance, &stepRatchet, &stepCond, &stepLocks })
        addAndMakeVisible (c);

    // length, copy, from / into the song
    sequi::number (bars, "Pattern length in bars", 1, 32, 2);
    sequi::number (beats, "Beats per bar", 1, 16, 4);
    unit.addItemList ({ "2", "4", "8", "16" }, 1);
    unit.setSelectedId (2, dontSendNotification);
    unit.setTitle ("Beat (note value)");
    sequi::number (copyTo, "Copy to pattern", 1, 99, 2);
    sequi::number (getTrack, "Get bars from track", 1, 15, 1);
    sequi::number (getFrom, "Get from bar", 1, 999, 1);
    sequi::number (getTo, "Get to bar", 1, 999, 2);
    sequi::number (putTrack, "Put into track", 1, 15, 1);
    sequi::number (putBar, "Put at bar", 1, 999, 1);
    sequi::number (times, "Times a repeat plays", 2, 99, 2);
    times.textFromValueFunction = [] (double v) { return "x" + String ((int) v); };
    times.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
    times.updateText();
    for (auto* l : { &barsL, &beatsL, &unitL, &copyToL, &getTrackL, &getFromL, &getToL, &putTrackL, &putBarL, &timesL }) { styleLabel (*l); addAndMakeVisible (l); }
    for (Component* c : std::initializer_list<Component*> { &bars, &beats, &unit, &copyTo, &getTrack, &getFrom, &getTo, &putTrack, &putBar, &times,
                                                             &play, &edit, &copy, &get, &put, &clear, &starter, &setLength, &addPlay, &addBegin, &addEnd, &removeStep, &up, &down, &songMode })
        addAndMakeVisible (c);
    setLength.setTitle ("Set the pattern's length and time signature");
    setLength.onClick = [this]
    {
        const int n = selected(), nb = (int) bars.getValue(), bt = (int) beats.getValue(), un = unit.getText().getIntValue();
        proc.editSequence ([=] (evk::Sequence& s)
        {
            auto& pt = (*s.patternAt (n));
            pt.bars = nb; pt.beatsPerBar = bt; pt.beatUnit = un;
            const uint32_t len = (uint32_t) nb * evk::Sequence::ticksPerBar (bt, un);
            pt.events.erase (std::remove_if (pt.events.begin(), pt.events.end(), [&] (const evk::TrackEvent& e) { return e.tick >= len; }), pt.events.end());
        }, "Pattern " + String (n) + " length");
    };
    play.setTitle ("Play this pattern on a loop, on its own (the main Play goes back to the song); recording then records into it");
    play.setColour (TextButton::buttonOnColourId, Colour (0xff27ae60));
    play.setColour (TextButton::textColourOnId, Colours::white);
    play.onClick = [this]
    {
        const int n = selected();
        const bool mine = proc.getPatternMode() == n || (n >= 1000 && proc.getClipMode() == n - 1000);
        if (mine && proc.isSongPlaying()) { proc.songStop(); proc.setPatternMode (-1); }    // stop: back to the song (where it was)
        else { proc.setPatternMode (n); proc.songRewind(); proc.songPlay(); }
        refresh();
    };
    songMode.setTitle ("Back to song mode");
    songMode.onClick = [this] { proc.setPatternMode (-1); refresh(); };
    edit.setTitle ("Open this pattern in the piano roll");
    edit.onClick = [this] { if (openEditor) openEditor (100 + selected()); };
    copy.setTitle ("Copy this pattern to the pattern number shown");
    copy.onClick = [this] { const int a = selected(), b = (int) copyTo.getValue(); proc.editSequence ([=] (evk::Sequence& s) { evk::jobCopyPattern (s, a, b); }, "Copy pattern " + String (a) + " to " + String (b)); };
    get.setTitle ("Get bars of a song track into this pattern");
    get.onClick = [this]
    {
        const int n = selected(), t = (int) getTrack.getValue();
        const evk::BarRange r { (int) getFrom.getValue(), (int) jmax (getFrom.getValue(), getTo.getValue()) };
        proc.editSequence ([=] (evk::Sequence& s) { evk::jobGetPattern (s, t, r, n); }, "Get pattern " + String (n));
    };
    put.setTitle ("Put this pattern into a song track at a bar");
    put.onClick = [this]
    {
        const int n = selected(), t = (int) putTrack.getValue(), at = (int) putBar.getValue();
        proc.editSequence ([=] (evk::Sequence& s) { evk::jobPutPattern (s, n, t, at); evk::tapeToBlocks (s, t - 1, "Pattern " + std::to_string (n), 4); }, "Put pattern " + String (n));
    };
    starter.setTitle ("Fill this pattern with a ready-made groove or line (replaces its notes; undo puts them back)");
    starter.setTooltip (starter.getTitle());
    starter.onClick = [this]
    {
        const auto& all = evk::starterPatterns();
        PopupMenu m;
        std::vector<std::string> sections;                    // in the order they first appear, each a submenu
        for (const auto& sp : all) if (std::find (sections.begin(), sections.end(), sp.category) == sections.end()) sections.push_back (sp.category);
        const auto* v = grid.patternVoice();
        m.addSectionHeader (v != nullptr && v->isDrumSet ? "This pattern plays a drum set: try Drums" : "This pattern plays a voice: try Lines");
        for (const auto& sec : sections)
        {
            PopupMenu sub;
            for (int i = 0; i < (int) all.size(); ++i)
                if (all[(size_t) i].category == sec) sub.addItem (i + 1, all[(size_t) i].name);
            m.addSubMenu (sec, sub);
        }
        SafePointer<PatternsView> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&starter), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            const auto& sp = evk::starterPatterns()[(size_t) (r - 1)];
            const int n = safe->selected();
            evk::Pattern fresh = sp.pattern;
            if (sp.drums)                         // the kit's own keys for kick, snare, hi-hats ... (kits aren't all laid out alike)
                for (auto& e : fresh.events) e.a = (uint8_t) safe->grid.kitKeyFor (e.a);
            safe->proc.editSequence ([n, fresh] (evk::Sequence& s)
            {
                auto& pat = (*s.patternAt (n));
                const std::string keepName = pat.name;
                pat = fresh;
                if (! keepName.empty()) pat.name = keepName;
            }, "Starter pattern " + String (sp.name) + " into pattern " + String (n));
            AccessibilityHandler::postAnnouncement ("Pattern " + String (n) + ": " + String (sp.name) + ". " + String (sp.description),
                                                    AccessibilityHandler::AnnouncementPriority::medium);
        });
    };
    randomize.setTitle ("Randomize this pattern: a new random groove or line, or change the one that's there");
    randomize.setTooltip (randomize.getTitle() + " (one undo step; try again for another)");
    randomize.onClick = [this] { randomizeMenu(); };
    addAndMakeVisible (randomize);
    humanize.setTitle ("Humanize this pattern: loosen its timing, velocity and lengths as a player would");
    humanize.setTooltip (humanize.getTitle() + " (as it plays; Apply writes it into the notes)");
    humanize.onClick = [this]
    {
        const int n = selected();
        if (proc.getSequence().patternAt (n) == nullptr) return;
        HumanizePanel::Hooks h;
        h.get = [this, n] { const auto* p = proc.getSequence().patternAt (n); return p != nullptr ? p->humanize : evk::Humanize {}; };
        h.set = [this, n] (const evk::Humanize& x) { proc.editSequence ([n, x] (evk::Sequence& s) { if (auto* p = s.patternAt (n)) p->humanize = x; }, "Humanize", -7100); };
        h.apply = [this, n] { return proc.applyHumanize (n); };
        CallOutBox::launchAsynchronously (std::make_unique<HumanizePanel> (n >= 1000 ? String ("this clip") : "pattern " + String (n), h),
                                          humanize.getScreenBounds(), nullptr);
    };
    addAndMakeVisible (humanize);
    clear.setTitle ("Clear this pattern (its notes, length and name)");
    clear.onClick = [this] {
        const int n = selected();
        if (n >= 1000) proc.editSequence ([=] (evk::Sequence& s) { if (auto* pp = s.patternAt (n)) pp->events.clear(); }, "Clear clip");   // a clip keeps its length
        else proc.editSequence ([=] (evk::Sequence& s) { (*s.patternAt (n)) = {}; }, "Clear pattern " + String (n));
    };

    addPlay.onClick = [this] { const int v = selected(); editChain ([v] (auto& c, int& at) { c.insert (c.begin() + at, { evk::ChainStep::Play, v }); }, "Add pattern to the pattern track"); };
    addBegin.setTitle ("Add a repeat start mark");
    addBegin.onClick = [this] { editChain ([] (auto& c, int& at) { c.insert (c.begin() + at, { evk::ChainStep::RepeatBegin, 0 }); }, "Add repeat start"); };
    addEnd.setTitle ("Add a repeat end mark (repeats the steps since the repeat start the number of times shown)");
    addEnd.onClick = [this] { const int v = jmax (2, (int) times.getValue()); editChain ([v] (auto& c, int& at) { c.insert (c.begin() + at, { evk::ChainStep::RepeatEnd, v }); }, "Add repeat end"); };
    removeStep.setTitle ("Remove the selected pattern track step");
    removeStep.onClick = [this] { editChain ([] (auto& c, int& at) { if (at > 0 && at <= (int) c.size()) { c.erase (c.begin() + at - 1); --at; } }, "Remove pattern track step"); };
    up.setTitle ("Move the selected step earlier");
    up.onClick = [this] { editChain ([] (auto& c, int& at) { if (at >= 2 && at <= (int) c.size()) { std::swap (c[(size_t) at - 1], c[(size_t) at - 2]); --at; } }, "Move step earlier"); };
    down.setTitle ("Move the selected step later");
    down.onClick = [this] { editChain ([] (auto& c, int& at) { if (at >= 1 && at < (int) c.size()) { std::swap (c[(size_t) at - 1], c[(size_t) at]); ++at; } }, "Move step later"); };
    rebuildShown();
    selectPattern (1);
}

void PatternsView::editChain (const std::function<void (std::vector<evk::ChainStep>&, int&)>& f, const String& what)
{
    int at = chain.getSelectedRow() + 1;              // insert after the selection; for remove/move: the selected step (1-based)
    if (at <= 0) at = (int) proc.getSequence().chain.size();
    int result = at;
    proc.editSequence ([&] (evk::Sequence& s) { f (s.chain, result); }, what);
    refresh();
    chain.selectRow (jlimit (0, jmax (0, (int) proc.getSequence().chain.size() - 1), what.startsWith ("Add") ? result : result - 1));
}

int PatternsView::selected() const
{
    if (clipId >= 1000) return clipId;
    const int row = patterns.getSelectedRow();
    return row >= 0 && row < (int) shown.size() ? shown[(size_t) row] : grid.getPattern();
}

void PatternsView::selectPattern (int n)
{
    for (size_t i = 0; i < shown.size(); ++i)
        if (shown[i] == n) { patterns.selectRow ((int) i); patterns.scrollToEnsureRowIsOnscreen ((int) i); return; }
    if (! shown.empty()) patterns.selectRow (0);
    else { grid.setPattern (n); loadPattern(); }
}

void PatternsView::rebuildShown()
{
    shown.clear();
    const auto& s = proc.getSequence();
    for (int n = 1; n <= 99; ++n)
        if (! inUseOnly.getToggleState() || ! (*s.patternAt (n)).empty() || n == grid.getPattern()) shown.push_back (n);
    patterns.updateContent();
    patterns.repaint();
}

String PatternsView::patternLine (int n, bool withNumber) const
{
    const auto& p = (*proc.getSequence().patternAt (n));
    String t = withNumber ? String (n).paddedLeft ('0', 2) + "  " : String();
    if (! p.name.empty()) t << String (p.name) << "  ";
    if (p.empty()) return t + "(empty)";
    int notes = 0;
    for (auto& e : p.events) notes += e.kind == evk::TrackEvent::Note;
    return t + String (p.bars) + (p.bars == 1 ? " bar, " : " bars, ") + String (p.beatsPerBar) + "/" + String (p.beatUnit) + ", " + String (notes) + " notes"
             + (proc.getPatternMode() == n ? "  (playing)" : "");
}

String PatternsView::getNameForRow (int row)
{
    return row >= 0 && row < (int) shown.size() ? "Pattern " + String (shown[(size_t) row]) + ": " + patternLine (shown[(size_t) row], false) : String();
}

void PatternsView::paintListBoxItem (int row, Graphics& g, int w, int h, bool sel)
{
    if (row < 0 || row >= (int) shown.size()) return;
    const int n = shown[(size_t) row];
    const auto& p = (*proc.getSequence().patternAt (n));
    if (sel) { g.setColour (ui::signal.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }
    if (! p.empty()) { g.setColour (proc.getPatternMode() == n ? ui::acc : ui::signal); g.fillRect (2, 5, 3, h - 10); }
    g.setColour (p.empty() ? ui::muted : ui::ink);
    g.setFont (ui::mono (11.5f));
    g.drawText (String (n).paddedLeft ('0', 2), 10, 0, 22, h, Justification::centredLeft);
    g.setFont (ui::sans (12.5f, ! p.empty()));
    g.drawText (patternLine (n, false), 36, 0, w - 40, h, Justification::centredLeft, true);
}

void PatternsView::showPlayState()
{
    const int n = selected();
    if (n < 1) return;
    const bool mine = proc.getPatternMode() == n || (n >= 1000 && proc.getClipMode() == n - 1000);
    const bool on = mine && proc.isSongPlaying();
    const String what = n >= 1000 ? String ("clip") : String ("pattern");
    const String text = on ? "Stop " + what : "Play " + what;
    if (play.getButtonText() != text || play.getToggleState() != on)
    {
        play.setButtonText (text);
        play.setToggleState (on, dontSendNotification);
        play.setTitle (on ? "The " + what + " is playing on a loop, on its own; press to stop it (the song goes back to where it was)"
                          : "Play the " + what + " on a loop, on its own; recording then records into it. The main Play goes back to the song");
    }
}

void PatternsView::timerCallback() { if (isShowing()) showPlayState(); }

void PatternsView::selectedRowsChanged (int) { grid.setPattern (selected()); loadPattern(); }
void PatternsView::listBoxItemDoubleClicked (int, const MouseEvent&) { if (openEditor) openEditor (100 + selected()); }
void PatternsView::returnKeyPressed (int) { if (openEditor) openEditor (100 + selected()); }

void PatternsView::loadPattern()
{
    const int n = selected();
    if (n < 1) return;
    const auto& p = (*proc.getSequence().patternAt (n));
    patTitle.setText (n >= 1000 ? String ("Clip") : "Pattern " + String (n), dontSendNotification);
    humanize.setButtonText (p.humanize.any() ? "Humanize: on" : "Humanize...");
    if (! name.hasKeyboardFocus (true)) name.setText (String (p.name), dontSendNotification);
    bars.setValue (p.empty() ? proc.newPatternBars : p.bars, dontSendNotification);
    beats.setValue (p.beatsPerBar, dontSendNotification);
    unit.setSelectedId (p.beatUnit == 2 ? 1 : p.beatUnit == 8 ? 3 : p.beatUnit == 16 ? 4 : 2, dontSendNotification);
    copyTo.setValue (jmin (99, n + 1), dontSendNotification);
    showPlayState();
    for (auto* b : { &copy, &put, &clear }) b->setEnabled (! p.empty());
    for (Component* c : std::initializer_list<Component*> { &copy, &put, &get, &copyTo, &copyToL, &getTrack, &getTrackL, &getFrom, &getFromL, &getTo, &getToL,
                                                             &putTrack, &putTrackL, &putBar, &putBarL, &copyH, &getH, &putH })
        c->setVisible (n < 1000);
    addPlay.setButtonText ("Add pattern " + String (n));
    addPlay.setTitle ("Add pattern " + String (n) + " to the pattern track, after the selected step");
    // the rows a note can be added as: every note, named by the drum sound on a drum voice
    addRowBox.clear (dontSendNotification);
    const auto have = grid.rows();
    for (int note = 96; note >= 24; --note)
        if (std::find (have.begin(), have.end(), note) == have.end()) addRowBox.addItem (grid.rowName (note), note + 1);
    grid.refresh();
    loadStep();
}

void PatternsView::loadStep()
{
    const ScopedValueSetter<bool> svs (loading, true);
    const auto& p = (*proc.getSequence().patternAt (selected()));
    const int st = grid.getStepTicks();
    const int idx = grid.selNote < 0 ? -1 : evk::findStepNote (p, grid.selNote, (uint32_t) (grid.selStep * st), (uint32_t) st);
    removeRow.setEnabled (grid.selNote >= 0);
    if (idx >= 0)
    {
        const auto& e = p.events[(size_t) idx];
        stepVel.setValue (e.b, dontSendNotification);
        stepChance.setValue (e.chance, dontSendNotification);
        stepRatchet.setValue (e.ratchet, dontSendNotification);
        stepCond.setSelectedId (sequi::conditionId (e), dontSendNotification);
        String info = "Step " + String (grid.selStep + 1) + ", " + grid.rowName (grid.selNote) + ": on";
        if (e.cond != evk::TrackEvent::Always) info << ", plays " << String (evk::condName (e.cond, e.condA, e.condB)).toLowerCase();
        if (evk::anyLocks (e.locks)) info << ", locks: " << sequi::locksText (e.locks);
        stepInfo.setText (info, dontSendNotification);
        stepLocks.setButtonText (evk::anyLocks (e.locks) ? "Locks (on)..." : "Locks...");
    }
    else
    {
        stepVel.setValue (grid.newVelocity, dontSendNotification);
        stepChance.setValue (100, dontSendNotification);
        stepRatchet.setValue (1, dontSendNotification);
        stepCond.setSelectedId (1, dontSendNotification);
        stepLocks.setButtonText ("Locks...");
        stepInfo.setText (grid.selNote < 0 ? String() : "Step " + String (grid.selStep + 1) + ", " + grid.rowName (grid.selNote)
                          + ": off (velocity sets new steps)", dontSendNotification);
    }
    stepChance.setEnabled (idx >= 0);
    stepRatchet.setEnabled (idx >= 0);
    stepChanceL.setEnabled (idx >= 0);
    stepRatchetL.setEnabled (idx >= 0);
    stepCond.setEnabled (idx >= 0);
    stepCondL.setEnabled (idx >= 0);
    stepLocks.setEnabled (idx >= 0);
}

void PatternsView::editStep (const std::function<void (evk::TrackEvent&)>& f, const String& what)
{
    const int n = selected(), st = grid.getStepTicks(), note = grid.selNote, step = grid.selStep;
    if (note < 0 || evk::findStepNote ((*proc.getSequence().patternAt (n)), note, (uint32_t) (step * st), (uint32_t) st) < 0) return;
    proc.editSequence ([=] (evk::Sequence& s)
    {
        auto& p = (*s.patternAt (n));
        const int i = evk::findStepNote (p, note, (uint32_t) (step * st), (uint32_t) st);
        if (i >= 0) f (p.events[(size_t) i]);
    }, what + " (pattern " + String (n) + ")");
    grid.repaint();
}

String PatternsView::chainLine (int row) const
{
    const auto& s = proc.getSequence();
    const auto& c = s.chain;
    if (row < 0 || row >= (int) c.size()) return {};
    const auto& st = c[(size_t) row];
    String t = String (row + 1) + ".  ";
    if (st.kind == evk::ChainStep::Play)
    {
        const auto& p = s.patterns[(size_t) jlimit (1, 99, st.value) - 1];
        return t + "Pattern " + String (st.value) + (p.name.empty() ? String() : "  " + String (p.name)) + (p.empty() ? " (empty)" : "");
    }
    if (st.kind == evk::ChainStep::RepeatBegin) return t + "Repeat start";
    return t + "Repeat end: " + String (st.value) + " times";
}

int PatternsView::ChainModel::getNumRows() { return (int) v->proc.getSequence().chain.size(); }
String PatternsView::ChainModel::getNameForRow (int row)
{
    const auto& c = v->proc.getSequence().chain;
    int depth = 0;
    for (int i = 0; i < row && i < (int) c.size(); ++i) depth += c[(size_t) i].kind == evk::ChainStep::RepeatBegin ? 1 : c[(size_t) i].kind == evk::ChainStep::RepeatEnd ? -1 : 0;
    const bool inside = depth > 0 && row < (int) c.size() && c[(size_t) row].kind == evk::ChainStep::Play;
    return v->chainLine (row) + (inside ? ", inside a repeat" : "");
}
void PatternsView::ChainModel::selectedRowsChanged (int row)
{
    const auto& c = v->proc.getSequence().chain;
    if (row >= 0 && row < (int) c.size())
    {
        if (c[(size_t) row].kind == evk::ChainStep::RepeatEnd) v->times.setValue (c[(size_t) row].value, dontSendNotification);
        if (c[(size_t) row].kind == evk::ChainStep::Play) v->selectPattern (c[(size_t) row].value);
    }
}
void PatternsView::ChainModel::paintListBoxItem (int row, Graphics& g, int w, int h, bool sel)
{
    if (sel) { g.setColour (ui::signal.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }
    const auto& c = v->proc.getSequence().chain;
    const bool mark = row >= 0 && row < (int) c.size() && c[(size_t) row].kind != evk::ChainStep::Play;
    int depth = 0;                                   // steps inside a repeat are indented, with a rule down the left
    for (int i = 0; i < row && i < (int) c.size(); ++i) depth += c[(size_t) i].kind == evk::ChainStep::RepeatBegin ? 1 : c[(size_t) i].kind == evk::ChainStep::RepeatEnd ? -1 : 0;
    if (row < (int) c.size() && c[(size_t) row].kind == evk::ChainStep::RepeatEnd) --depth;
    depth = jlimit (0, 6, depth);
    g.setColour (ui::line);
    for (int d = 0; d < depth; ++d) g.drawVerticalLine (14 + d * 16, 0.0f, (float) h);
    g.setColour (mark ? ui::muted : ui::ink);
    g.setFont (ui::sans (12.5f, ! mark));
    g.drawText (v->chainLine (row), 8 + depth * 16, 0, w - 12 - depth * 16, h, Justification::centredLeft);
}

void PatternsView::randomizeMenu()
{
    const int n = selected();
    const auto& cur = (*proc.getSequence().patternAt (n));
    const auto* v = grid.patternVoice();
    const bool kit = v != nullptr && v->isDrumSet;
    const int nBars = cur.empty() ? (kit ? 1 : 2) : jlimit (1, 8, cur.bars);
    PopupMenu m, lines, change;
    m.addSectionHeader ("A new " + String (nBars) + "-bar pattern" + (kit ? " (drums: this pattern plays a drum set)" : ""));
    m.addItem (1, "Drums: steady");
    m.addItem (2, "Drums: busy");
    m.addItem (3, "Drums: broken (chance, ratchets, conditions)");
    const auto& scales = evk::randomScaleNames();
    const char* styles[] = { "Bassline", "Melody", "Arpeggio", "Chords" };
    // in the song's key (the generator's, or worked out from its notes); C when there's nothing to tell
    String how;
    const int songKey = proc.keyForLines (how);
    const int root = songKey % 12;
    const bool minor = songKey >= 12;
    const String rootName (evk::genKeyName (root));
    int ownScale = -1;
    for (int k = 0; k < (int) scales.size(); ++k) if (String (scales[(size_t) k]) == (minor ? "Natural minor" : "Major")) ownScale = k;
    for (int st = 0; st < 4; ++st)
    {
        PopupMenu sub;
        if (how.isNotEmpty() && ownScale >= 0)
        {
            sub.addItem (100 + st * 20 + ownScale, "In the song's key: " + rootName + (minor ? " minor" : " major") + " (" + how + ")");
            sub.addSeparator();
        }
        for (int k = 0; k < (int) scales.size(); ++k) sub.addItem (100 + st * 20 + k, String (scales[(size_t) k]) + " on " + rootName);
        m.addSubMenu (String ("Line: ") + styles[st], sub);
    }
    m.addSectionHeader ("Change the notes that are there");
    m.addItem (10, "Mutate a little (about 15% of the notes)", ! cur.empty() && ! cur.events.empty());
    m.addItem (11, "Mutate a lot (about 50%)", ! cur.empty() && ! cur.events.empty());
    m.addItem (12, "Sprinkle chance, ratchets and conditions", ! cur.empty() && ! cur.events.empty());
    SafePointer<PatternsView> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&randomize), [safe, n, nBars, kit, root, rootName] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        const uint32_t seed = (uint32_t) Random::getSystemRandom().nextInt();
        String what;
        std::function<void (evk::Pattern&)> f;
        if (r >= 1 && r <= 3)
        {
            evk::Pattern fresh = evk::randomDrums (seed, nBars, r - 1);
            for (auto& e : fresh.events) e.a = (uint8_t) safe->grid.kitKeyFor (e.a);
            what = String (fresh.name);
            f = [fresh] (evk::Pattern& p) { const auto keep = p.name; p = fresh; if (! keep.empty()) p.name = keep; };
        }
        else if (r >= 100)
        {
            const int st = (r - 100) / 20, sc = (r - 100) % 20;
            const evk::Pattern fresh = evk::randomLine (seed, nBars, root, sc, st);
            what = String (fresh.name) + " in " + String (evk::randomScaleNames()[(size_t) sc]) + " on " + rootName;
            f = [fresh] (evk::Pattern& p) { const auto keep = p.name; p = fresh; if (! keep.empty()) p.name = keep; };
        }
        else if (r == 10 || r == 11)
        {
            const int pct = r == 10 ? 15 : 50;
            what = r == 10 ? "Mutated a little" : "Mutated a lot";
            f = [seed, pct] (evk::Pattern& p) { evk::mutatePattern (p, seed, pct); };
        }
        else if (r == 12)
        {
            what = "Chance, ratchets and conditions sprinkled";
            f = [seed] (evk::Pattern& p) { evk::sprinklePattern (p, seed); };
        }
        if (! f) return;
        ignoreUnused (kit);
        safe->proc.editSequence ([n, f] (evk::Sequence& s) { f ((*s.patternAt (n))); }, "Randomize pattern " + String (n) + ": " + what);
        AccessibilityHandler::postAnnouncement ("Pattern " + String (n) + ": " + what, AccessibilityHandler::AnnouncementPriority::medium);
    });
}

void PatternsView::tick()
{
    refresh();
    const int n = selected();
    const bool looping = n >= 1000 ? proc.getClipMode() == n - 1000 : proc.getPatternMode() == n;
    grid.setPlayTick (looping && proc.isSongPlaying() ? proc.getSongPosition() : -1.0);
}

void PatternsView::showClip (int clip)
{
    clipId = clip >= 0 ? 1000 + clip : -1;
    lastSerial = -1;
    if (clipId >= 1000 && proc.getSequence().patternAt (clipId) == nullptr) clipId = -1;
    if (clipId >= 1000) { grid.setPattern (clipId); loadPattern(); }
    for (Component* c : std::initializer_list<Component*> { &patterns, &heading, &inUseOnly, &chainHeading, &patChannelL, &patChannel, &patVoiceL,
                                                             &patVoice, &patStatus, &chainSummary, &chain, &chainEmpty, &addPlay, &addBegin, &addEnd,
                                                             &times, &removeStep, &up, &down, &songMode, &modeLine, &about })
        c->setVisible (clipId < 1000);
    refresh();
    resized();
}

void PatternsView::refresh()
{
    // the voice playing the patterns decides the rows' names (drum sounds): follow it
    if (clipId >= 1000 && proc.getSequence().patternAt (clipId) == nullptr) clipId = -1;   // its clip went
    const int pc = clipId >= 1000 ? proc.getSequence().clips[(size_t) clipId - 1000].part & 15 : proc.getSequence().channel[15] & 15;
    const int vk = ((proc.getMultiIndex() * 16 + pc) * 4 + (int) proc.getPart (pc).status) * 100000
                 + (proc.getPart (pc).voiceIndex + 1) * 1000 + proc.getVoiceIndex() + 1;
    if (lastSerial == proc.seqSerial.load() && vk == lastVoiceKey && proc.getDisk() == lastDisk) return;
    lastSerial = proc.seqSerial.load();
    if (proc.getDisk() != lastDisk) { lastDisk = proc.getDisk(); grid.reset(); }
    else if (vk != lastVoiceKey) grid.voiceChanged();
    lastVoiceKey = vk;
    const int keep = selected();
    rebuildShown();
    if (clipId >= 1000) { if (grid.getPattern() != clipId) grid.setPattern (clipId); }
    else if (patterns.getSelectedRow() < 0 || selected() != keep) selectPattern (keep);
    chain.updateContent(); chain.repaint();
    loadPattern();
    const int pm = proc.getPatternMode();
    songMode.setEnabled (pm >= 1);
    const auto& s = proc.getSequence();
    uint32_t len = 0;
    s.expandChain (&len);
    modeLine.setText (pm >= 1 ? "Pattern mode: pattern " + String (pm) + " plays on a loop, and recording records into it."
                              : String ("Song mode: the pattern track plays along with the song."), dontSendNotification);
    chainSummary.setText (s.chain.empty() ? String ("No steps yet")
                                          : String ((int) s.chain.size()) + " steps, " + String ((int) std::ceil (len / (double) s.ticksPerBar())) + " bars",
                          dontSendNotification);
    chainEmpty.setVisible (s.chain.empty());
    {
        const ScopedValueSetter<bool> quiet (loading, true);
        patChannel.setSelectedId ((s.channel[15] & 15) + 1, dontSendNotification);
        sequi::fillPartVoices (patVoice, proc, s.channel[15] & 15);
        bool plays = false;
        String st = sequi::partStatus (proc, s.channel[15] & 15, plays);
        st << (plays ? "." : ", so the patterns are silent. Pick a voice above.");
        if ((s.channel[15] & 15) < 15) st << " Shares part " << ((s.channel[15] & 15) + 1) << " with track " << ((s.channel[15] & 15) + 1) << ".";
        patStatus.setText (st, dontSendNotification);
        patStatus.setColour (Label::textColourId, plays ? ui::muted : ui::signal);
    }
    resized();
}

void PatternsView::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    const bool clipMode = clipId >= 1000;           // editing a clip: just the middle (the grid and its tools)
    if (! clipMode)
    {
        auto top = r.removeFromTop (28);
        songMode.setBounds (top.removeFromRight (140).reduced (0, 2));
        about.setBounds (top.removeFromRight (ui::InfoButton::size + 8).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
        modeLine.setBounds (top);
    }
    if (! clipMode) r.removeFromTop (6);
    // left: the patterns
    auto left = clipMode ? Rectangle<int>() : r.removeFromLeft (jmin (250, r.getWidth() / 5 + 20));
    {
        auto h = left.removeFromTop (24);
        inUseOnly.setBounds (h.removeFromRight (110));
        heading.setBounds (h);
        patterns.setBounds (left.withTrimmedTop (4));
        if (patterns.getSelectedRow() >= 0) patterns.scrollToEnsureRowIsOnscreen (patterns.getSelectedRow());
    }
    if (! clipMode) r.removeFromLeft (14);
    // right: the pattern track
    auto right = clipMode ? Rectangle<int>() : r.removeFromRight (jmin (270, r.getWidth() / 4 + 20));
    {
        chainHeading.setBounds (right.removeFromTop (22));
        {
            auto labels = right.removeFromTop (16);
            auto boxes = right.removeFromTop (28);
            patChannelL.setBounds (labels.removeFromLeft (64));
            patChannel.setBounds (boxes.removeFromLeft (58).reduced (0, 2));
            labels.removeFromLeft (6); boxes.removeFromLeft (6);
            patVoiceL.setBounds (labels);
            patVoice.setBounds (boxes.reduced (0, 2));
        }
        {
            const int lines = (int) std::ceil (GlyphArrangement::getStringWidth (ui::sans (12.0f), patStatus.getText()) / jmax (40.0f, right.getWidth() - 12.0f));
            patStatus.setBounds (right.removeFromTop (6 + 16 * jlimit (1, 4, lines + (lines > 1 ? 1 : 0))));
        }
        chainSummary.setBounds (right.removeFromTop (20));
        auto buttons = right.removeFromBottom (3 * 32 + 6);
        right.removeFromBottom (6);
        chain.setBounds (right);
        chainEmpty.setBounds (right.reduced (10));
        chainEmpty.toFront (false);
        auto row1 = buttons.removeFromTop (32).reduced (0, 2);
        addPlay.setBounds (row1);
        auto row2 = buttons.removeFromTop (32).reduced (0, 2);
        const int third = row2.getWidth() / 3;
        addBegin.setBounds (row2.removeFromLeft (third + 10).withTrimmedRight (4));
        addEnd.setBounds (row2.removeFromLeft (third).withTrimmedRight (4));
        timesL.setBounds ({});
        times.setBounds (row2);
        auto row3 = buttons.removeFromTop (32).reduced (0, 2);
        removeStep.setBounds (row3.removeFromLeft (row3.getWidth() / 3).withTrimmedRight (4));
        up.setBounds (row3.removeFromLeft (row3.getWidth() / 2).withTrimmedRight (4));
        down.setBounds (row3);
    }
    if (! clipMode) r.removeFromRight (14);
    // middle: the selected pattern
    {
        auto head = r.removeFromTop (30);
        patTitle.setBounds (head.removeFromLeft (110));
        clear.setBounds (head.removeFromRight (70).reduced (0, 1));
        head.removeFromRight (6);
        head.removeFromRight (6);
        edit.setBounds (head.removeFromRight (140).reduced (0, 1));
        head.removeFromRight (6);
        play.setBounds (head.removeFromRight (110).reduced (0, 1));
        head.removeFromRight (10);
        nameL.setBounds ({});
        name.setBounds (head.reduced (0, 1));
        r.removeFromTop (6);
        std::vector<sequi::Field> tools { { &stepSizeL, &stepSize, 96 }, { &addRowL, &addRowBox, 128 }, { nullptr, &removeRow, 86 },
                                          { &stepVelL, &stepVel, 92 }, { &stepChanceL, &stepChance, 92 }, { &stepRatchetL, &stepRatchet, 84 },
                                          { &stepCondL, &stepCond, 170 }, { nullptr, &stepLocks, 104 },
                                          { nullptr, &starter, 96 }, { nullptr, &randomize, 112 }, { nullptr, &humanize, 120 } };
        r.removeFromTop (sequi::flow (tools, r));
        stepInfo.setBounds (r.removeFromTop (20));
        // the four sections under the grid, two to a line
        auto lower = r.removeFromBottom (clipMode ? 64 : 2 * 64);
        r.removeFromBottom (8);
        gridView.setBounds (r);
        grid.fitTo (gridView.getMaximumVisibleWidth(), gridView.getMaximumVisibleHeight());
        auto line = [] (Label& h, Rectangle<int> row, std::vector<sequi::Field> f)
        {
            h.setBounds (row.withHeight (16));                 // the section's name over its fields
            sequi::flow (f, row.withTrimmedTop (16));
        };
        if (clipMode) lower = lower.removeFromTop (64);
        auto a = lower.removeFromTop (64), b = lower.removeFromTop (64);
        const int split = jmax (380, a.getWidth() * 55 / 100);
        line (lenH, a.removeFromLeft (split), { { &barsL, &bars, 92 }, { &beatsL, &beats, 96 }, { &unitL, &unit, 64 }, { nullptr, &setLength, 90 } });
        line (copyH, a.withTrimmedLeft (12), { { &copyToL, &copyTo, 96 }, { nullptr, &copy, 70 } });
        line (getH, b.removeFromLeft (split), { { &getTrackL, &getTrack, 88 }, { &getFromL, &getFrom, 88 }, { &getToL, &getTo, 88 }, { nullptr, &get, 80 } });
        line (putH, b.withTrimmedLeft (12), { { &putTrackL, &putTrack, 88 }, { &putBarL, &putBar, 88 }, { nullptr, &put, 96 } });
    }
}

void PatternsView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    // quiet rules between the three columns
    if (clipId >= 1000) return;
    g.setColour (ui::line.withAlpha (0.6f));
    g.drawVerticalLine (patterns.getRight() + 7, (float) patterns.getY(), (float) patterns.getBottom());
    g.drawVerticalLine (chain.getX() - 7, (float) chainHeading.getY(), (float) down.getBottom());
}

// ---------------------------------------------------------------- Euclidean lanes
class LaneRing : public Component
{
public:
    LaneRing (EvenkeelProcessor& p, int n) : proc (p), lane (n) { setAccessible (true); setTitle ("Lane " + String (n + 1) + " pattern"); }
    void update (int stepNow)
    {
        const auto l = proc.laneSettings (lane);
        const auto hits = evk::euclid (l.steps, l.pulses, l.rotation);
        String text;
        for (bool h : hits) text << (h ? "x" : ".");
        if (text != shown || stepNow != current)
        {
            if (text != shown) setDescription ("Hits: " + text + " (" + String (l.pulses) + " of " + String (l.steps) + ")");
            shown = text; current = stepNow; on = l.on;
            repaint();
        }
    }
    void paint (Graphics& g) override
    {
        const int n = shown.length();
        if (n == 0) return;
        const float w = jmin (18.0f, (float) getWidth() / (float) n);
        for (int i = 0; i < n; ++i)
        {
            auto b = Rectangle<float> (i * w, 2.0f, w, (float) getHeight() - 4.0f).reduced (1.5f);
            const bool hit = shown[i] == 'x';
            g.setColour (hit ? (on ? ui::signal : ui::muted) : ui::panel);
            g.fillRoundedRectangle (b, 2.0f);
            g.setColour (i == current ? ui::acc : ui::line);
            g.drawRoundedRectangle (b, 2.0f, i == current ? 2.0f : 1.0f);
        }
    }
    EvenkeelProcessor& proc;
    int lane;
    String shown;
    int current = -1;
    bool on = false;
};

LanesView::LanesView (EvenkeelProcessor& p, bool inClockwork) : proc (p), embedded (inClockwork)
{
    setTitle ("Euclidean lanes");
    run.addItemList ({ "Off", "With the sequencer", "Free running" }, 1);
    run.setTitle ("Lanes play");
    runAttach = std::make_unique<CA> (proc.params, "euRun", run);
    styleLabel (runL);
    addAndMakeVisible (runL);
    addAndMakeVisible (run);
    info.setFont (ui::sans (12.5f));
    info.setMinimumHorizontalScale (1.0f);
    about.setInfo ("Each lane spreads its hits as evenly as possible over its steps (a Euclidean rhythm). "
                   "With Incoming MIDI set to the multi, a lane plays the part on its channel; otherwise it plays the selected voice. "
                   "Print writes the lanes into a pattern or track as ordinary notes.", "the lanes");
    addChildComponent (info);
    addAndMakeVisible (about);
    headers.setFont (ui::sans (11.5f, true));
    headers.setColour (Label::textColourId, ui::muted);
    headers.setAccessible (false);
    addAndMakeVisible (headers);
    static const char* f[] = { "steps", "pulses", "rot", "note", "vel", "acc", "gate", "ch" };
    for (int n = 0; n < EvenkeelProcessor::kLanes; ++n)
    {
        auto& L = lanes[(size_t) n];
        const String id = "eu" + String (n + 1), nm = "Lane " + String (n + 1) + " ";
        L.on.setButtonText ("Lane " + String (n + 1));
        L.on.setTitle (nm + "on");
        L.ba = std::make_unique<BA> (proc.params, id + "on", L.on);
        rows.addAndMakeVisible (L.on);
        Slider* sl[] = { &L.steps, &L.pulses, &L.rot, &L.note, &L.vel, &L.acc, &L.gate, &L.ch };
        const char* names[] = { "steps", "hits", "rotation", "note", "velocity", "accent", "gate %", "channel" };
        for (int k = 0; k < 8; ++k)
        {
            sequi::number (*sl[k], nm + names[k], 0, 127, 0);
            sl[k]->setTextBoxStyle (Slider::TextBoxLeft, false, 40, 24);
            L.sa.push_back (live::attach (proc.params, id + f[k], *sl[k]));
            rows.addAndMakeVisible (sl[k]);
        }
        L.note.textFromValueFunction = [] (double v) { return String (evk::noteName ((int) v)); };
        L.note.valueFromTextFunction = [] (const String& t) { for (int k = 0; k < 128; ++k) if (t.trim().equalsIgnoreCase (String (evk::noteName (k)))) return (double) k; return t.getDoubleValue(); };
        L.note.updateText();
        L.div.addItemList ({ "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" }, 1);
        L.div.setTitle (nm + "step length");
        L.ca = std::make_unique<CA> (proc.params, id + "div", L.div);
        rows.addAndMakeVisible (L.div);
        L.ring = std::make_unique<LaneRing> (proc, n);
        rows.addAndMakeVisible (*L.ring);
    }
    rows.setTitle ("Lanes");
    rowsView.setViewedComponent (&rows, false);
    rowsView.setScrollBarsShown (true, true);
    addAndMakeVisible (rowsView);

    sequi::number (printBars, "Bars to print", 1, 32, 2);
    sequi::number (printAt, "Print at bar", 1, 999, 1);
    for (int n = 1; n <= 99; ++n) printTo.addItem ("Pattern " + String (n), 100 + n);
    printTo.addSeparator();
    for (int t = 1; t <= 15; ++t) printTo.addItem ("Track " + String (t), t);
    printTo.setSelectedId (101, dontSendNotification);
    printTo.setTitle ("Print into");
    printTo.onChange = [this] { printAt.setEnabled (printTo.getSelectedId() < 100); };
    printAt.setEnabled (false);
    print.setTitle ("Print the lanes that are on");
    print.onClick = [this]
    {
        const int id = printTo.getSelectedId();
        proc.printLanes ((int) printBars.getValue(), id > 100 ? id - 100 : 0, id < 100 ? id : 0, (int) printAt.getValue());
        AccessibilityHandler::postAnnouncement ("Printed into " + printTo.getText(), AccessibilityHandler::AnnouncementPriority::medium);
    };
    for (auto* l : { &printBarsL, &printToL, &printAtL }) { styleLabel (*l); addAndMakeVisible (l); }
    for (Component* c : std::initializer_list<Component*> { &printBars, &printTo, &printAt, &print }) addAndMakeVisible (c);
    if (embedded)
        for (Component* c : std::initializer_list<Component*> { &printBars, &printTo, &printAt, &print, &printBarsL, &printToL, &printAtL, &runL, &run, &about })
            c->setVisible (false);
}

LanesView::~LanesView() { rows.removeAllChildren(); }

void LanesView::refresh() { for (auto& L : lanes) L.ring->update (L.ring->current); }

void LanesView::tick (bool reduceMotion)
{
    const double clock = proc.laneClock.load();
    for (int n = 0; n < EvenkeelProcessor::kLanes; ++n)
    {
        auto& L = lanes[(size_t) n];
        const auto l = proc.laneSettings (n);
        int now = -1;
        if (clock >= 0 && l.on && ! reduceMotion)
            now = (int) ((long long) std::floor (clock / evk::quantizeTicks (l.division)) % jmax (1, l.steps));
        L.ring->update (now);
    }
}

void LanesView::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    if (! embedded)
    {
        auto top = r.removeFromTop (46);
        std::vector<sequi::Field> f { { &runL, &run, 190 }, { &printBarsL, &printBars, 100 }, { &printToL, &printTo, 130 }, { &printAtL, &printAt, 110 }, { nullptr, &print, 80 } };
        sequi::flow (f, top);
        about.setBounds (top.getRight() - ui::InfoButton::size - 4, top.getY() + 18, ui::InfoButton::size, ui::InfoButton::size);
        r.removeFromTop (4);
    }
    headers.setBounds (r.removeFromTop (18));
    rowsView.setBounds (r);
    // per lane: on | steps hits rotation | step length | note velocity accent gate channel, and the pattern underneath
    const int widths[] = { 80, 86, 86, 86, 112, 86, 86, 86, 86, 86 };
    const char* heads[] = { "", "Steps", "Hits", "Rotation", "Step length", "Note", "Velocity", "Accent", "Gate %", "Channel" };
    int total = 0;
    for (int w : widths) total += w + 6;
    const int rowH = 66;
    rows.setSize (jmax (rowsView.getWidth() - 12, total), EvenkeelProcessor::kLanes * rowH + 4);
    for (int n = 0; n < EvenkeelProcessor::kLanes; ++n)
    {
        auto& L = lanes[(size_t) n];
        Component* cs[] = { &L.on, &L.steps, &L.pulses, &L.rot, &L.div, &L.note, &L.vel, &L.acc, &L.gate, &L.ch };
        int x = 0;
        for (int k = 0; k < 10; ++k) { cs[k]->setBounds (x, n * rowH + 4, widths[k], 28); x += widths[k] + 6; }
        L.ring->setBounds (widths[0] + 6, n * rowH + 34, jmin (32 * 18, rows.getWidth() - widths[0] - 6), 24);
    }
    headerX.clear();
    int x = rowsView.getX();
    for (int k = 0; k < 10; ++k) { headerX.push_back ({ x, heads[k] }); x += widths[k] + 6; }
    repaint();
}

void LanesView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    g.setColour (ui::muted);
    g.setFont (ui::sans (11.5f, true));
    const int y = headers.getY();
    const int scroll = rowsView.getViewPositionX();
    for (auto& [x, t] : headerX)
        if (x - scroll >= rowsView.getX()) g.drawText (t, x - scroll, y, 120, 18, Justification::centredLeft);
}

// ---------------------------------------------------------------- a step's parameter locks
LocksPanel::LocksPanel (const evk::NoteLocks& start, std::function<void (const evk::NoteLocks&)> changed)
    : locks (start), original (start), onChange (std::move (changed))
{
    setTitle ("Parameter locks");
    heading.setText ("Parameter locks for this step", dontSendNotification);
    heading.setFont (ui::sans (13.5f, true));
    help.setText ("This note only: each lock moves a destination by an amount, as a mod matrix route at full travel would "
                  "(100% = its whole range).", dontSendNotification);
    help.setFont (ui::sans (12.5f));
    help.setColour (Label::textColourId, ui::muted);
    help.setJustificationType (Justification::topLeft);
    for (Component* c : std::initializer_list<Component*> { &heading, &help, &clear }) addAndMakeVisible (c);
    for (int i = 0; i < evk::kNoteLocks; ++i)
    {
        dest[i].addItem ("(off)", 1);
        for (int d = 1; d < evk::ModSlot::NumDests; ++d) dest[i].addItem (evk::modDestName (d), d + 1);
        dest[i].setSelectedId (locks[(size_t) i].dest + 1, dontSendNotification);
        dest[i].setTitle ("Lock " + String (i + 1) + " destination");
        dest[i].onChange = [this] { send(); };
        amount[i].setSliderStyle (Slider::LinearHorizontal);
        amount[i].setTextBoxStyle (Slider::TextBoxRight, false, 56, 22);
        amount[i].setRange (-100, 100, 1);
        amount[i].setValue (locks[(size_t) i].amount, dontSendNotification);
        amount[i].setTextValueSuffix ("%");
        amount[i].setDoubleClickReturnValue (true, 0);
        amount[i].setTitle ("Lock " + String (i + 1) + " amount");
        amount[i].onValueChange = [this] { send(); };
        addAndMakeVisible (dest[i]);
        addAndMakeVisible (amount[i]);
    }
    clear.onClick = [this]
    {
        for (int i = 0; i < evk::kNoteLocks; ++i) { dest[i].setSelectedId (1, dontSendNotification); amount[i].setValue (0, dontSendNotification); }
        send();
    };
    setSize (460, 72 + evk::kNoteLocks * 34 + 44);
}

void LocksPanel::send()
{
    for (int i = 0; i < evk::kNoteLocks; ++i)
    {
        locks[(size_t) i].dest = (uint8_t) jmax (0, dest[i].getSelectedId() - 1);
        locks[(size_t) i].amount = (int8_t) amount[i].getValue();
        amount[i].setEnabled (locks[(size_t) i].dest != 0);
    }
}

LocksPanel::~LocksPanel()
{
    if (locks != original && onChange) onChange (locks);
}

void LocksPanel::resized()
{
    auto r = getLocalBounds().reduced (10);
    heading.setBounds (r.removeFromTop (22));
    help.setBounds (r.removeFromTop (36));
    for (int i = 0; i < evk::kNoteLocks; ++i)
    {
        auto row = r.removeFromTop (34).reduced (0, 3);
        dest[i].setBounds (row.removeFromLeft (170));
        row.removeFromLeft (8);
        amount[i].setBounds (row);
        amount[i].setEnabled (locks[(size_t) i].dest != 0);
    }
    r.removeFromTop (6);
    clear.setBounds (r.removeFromTop (28).withWidth (100));
}

void LocksPanel::paint (Graphics& g) { g.fillAll (ui::panel); }
