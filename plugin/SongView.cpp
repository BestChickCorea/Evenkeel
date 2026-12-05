// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SongView.h"

using namespace juce;


// ---------------------------------------------------------------- LED
void ActivityLed::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().withSizeKeepingCentre (10, 10);
    g.setColour (ui::line);
    g.drawEllipse (r, 1.0f);
    g.setColour (ui::signal.withAlpha (jlimit (0.0f, 1.0f, level)));
    g.fillEllipse (r.reduced (1.5f));
}

// ---------------------------------------------------------------- one track
TrackRow::TrackRow (EvenkeelProcessor& p, int trackNumber, std::function<void (int)> onEdit) : track (trackNumber), proc (p)
{
    const String nm = track == 15 ? String ("Pattern track") : "Track " + String (track + 1);
    name.setText (track == 15 ? String ("Patterns") : nm, dontSendNotification);
    name.setFont (ui::sans (13.0f, true));
    addAndMakeVisible (name);
    notes.setFont (ui::sans (12.0f));
    notes.setColour (Label::textColourId, ui::muted);
    addAndMakeVisible (notes);
    status.setFont (ui::sans (12.0f));
    addAndMakeVisible (status);

    voice.setTitle (nm + " voice");
    voice.setTooltip ("Which voice plays this track. \"Multi\" uses the voice the selected multi assigns.");
    voice.onChange = [this]
    {
        const int id = voice.getSelectedId();
        proc.setPartVoice (part(), sequi::voiceForId (id));
    };
    addAndMakeVisible (voice);

    mute.setTitle ("Mute " + nm);
    solo.setTitle ("Solo " + nm);
    mute.setToggleState (proc.trackMute[(size_t) track].load(), dontSendNotification);
    solo.setToggleState (proc.trackSolo[(size_t) track].load(), dontSendNotification);
    mute.onClick = [this] { proc.trackMute[(size_t) track].store (mute.getToggleState()); };
    solo.onClick = [this] { proc.trackSolo[(size_t) track].store (solo.getToggleState()); };
    edit.setTitle (track == 15 ? String ("Edit the patterns and the pattern track") : "Edit " + nm + "'s events");
    edit.onClick = [this, onEdit] { if (onEdit) onEdit (track); };
    addAndMakeVisible (mute);
    addAndMakeVisible (solo);
    addAndMakeVisible (edit);
    addAndMakeVisible (led);
    setTitle (nm);
    refresh();
}

void TrackRow::refresh()
{
    const auto* disk = proc.getDisk();
    if (disk == nullptr) return;
    sequi::fillPartVoices (voice, proc, part());

    const auto& sq = proc.getSequence();
    int n = 0;
    if (track < 15) { for (auto& e : sq.tracks[(size_t) track]) n += e.kind == evk::TrackEvent::Note; }
    int blocks = 0;                                   // blocks on this track's part (they play along with its notes)
    if (track < 15)
        for (const auto& b : sq.blocks)
            if (b.clip >= 0 && b.clip < (int) sq.clips.size() && sq.clips[(size_t) b.clip].part == part()) ++blocks;
    String count = track == 15 ? (sq.chain.empty() ? String ("no steps") : String ((int) sq.chain.size()) + " steps")
                                     + ", ch " + String (part() + 1)
                               : (n == 0 ? (blocks > 0 ? String() : String ("empty")) : String (n) + " notes");
    if (blocks > 0) count << (count.isEmpty() ? "" : ", ") << blocks << (blocks == 1 ? " block" : " blocks");
    notes.setText (count, dontSendNotification);

    bool plays = false;
    String st = sequi::partStatus (proc, part(), plays);
    if (track == 15 && part() < 15) st << " (shares part " << (part() + 1) << " with track " << (part() + 1) << ")";
    status.setText (st, dontSendNotification);
    status.setColour (Label::textColourId, plays ? ui::signal : ui::muted);
    status.setTooltip (String (proc.getPart (part()).reason));
    setDescription (count + ". " + st);
}

void TrackRow::resized()
{
    auto r = getLocalBounds().reduced (8, 4);
    led.setBounds (r.removeFromLeft (16));
    r.removeFromLeft (4);
    name.setBounds (r.removeFromLeft (76));
    notes.setBounds (r.removeFromLeft (80));
    edit.setBounds (r.removeFromRight (56).reduced (0, 2));
    r.removeFromRight (6);
    solo.setBounds (r.removeFromRight (64));
    mute.setBounds (r.removeFromRight (70));
    r.removeFromRight (8);
    const int vw = jmin (300, r.getWidth() / 2 + 40);
    voice.setBounds (r.removeFromLeft (vw));
    r.removeFromLeft (10);
    status.setBounds (r);
}

void TrackRow::paint (Graphics& g)
{
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0, 1), 6.0f);
}

// ---------------------------------------------------------------- multi parts
PartRow::PartRow (EvenkeelProcessor& p, int c) : proc (p), part (c)
{
    setTitle ("Part " + String (c + 1));
    name.setFont (ui::sans (12.5f, true));
    name.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (name);
    for (const char* f : { "Vol", "Tune", "Shift", "Pan", "Out" })
    {
        const int i = evk::findParam ("m" + std::to_string (c + 1) + f);
        if (i < 0) continue;
        controls.push_back (std::make_unique<ParamControl> (proc, i, 92));
        addAndMakeVisible (*controls.back());
    }
    refresh();
}

void PartRow::refresh()
{
    String t = String (part + 1) + "  ";
    if (const auto* d = proc.getDisk(); d && proc.getMultiIndex() >= 0 && proc.getMultiIndex() < (int) d->multis.size())
    {
        const auto& mp = d->multis[(size_t) proc.getMultiIndex()].parts[part];
        static const char* where[] = { "", "Card ", "Preset 1-", "Preset 2-" };
        if (mp.memory == evk::MultiPart::Internal && mp.voiceNumber >= 1 && mp.voiceNumber <= (int) d->voices.size())
            t << String (d->voices[(size_t) mp.voiceNumber - 1].name).trim();
        else
            t << where[mp.memory & 3] << mp.voiceNumber << " (not on disk)";
    }
    name.setText (t, dontSendNotification);
    name.setTitle ("Part " + t);
    for (auto& c : controls) c->refreshFromVoice();
}

void PartRow::setStyle (bool s) { for (auto& c : controls) c->setStyle (s); resized(); }

void PartRow::resized()
{
    auto r = getLocalBounds().reduced (8, 2);
    name.setBounds (r.removeFromLeft (jmin (200, r.getWidth() / 4)));
    const int w = controls.empty() ? 0 : r.getWidth() / (int) controls.size();
    for (auto& c : controls)
    {
        auto cell = r.removeFromLeft (w);
        c->setBounds (cell.removeFromLeft (jmin (cell.getWidth(), c->wantsWide() ? 150 : 120)));
    }
}

void PartRow::paint (Graphics& g)
{
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0, 2), 6.0f);
}

// ---------------------------------------------------------------- transport
TransportBar::TransportBar (EvenkeelProcessor& p) : proc (p), meter (p, false)
{
    setTitle ("Transport");
    rewindButton.setTitle ("Rewind to the start");
    rewindButton.setTooltip ("Back to the start (Home)");
    rewindButton.onClick = [this] { proc.songRewind(); };
    playButton.setTitle ("Play");
    playButton.setTooltip ("Play or stop the song (space bar in the standalone app). A pattern or clip playing on its own stops, "
                           "and the song goes on from where it was");
    playButton.setColour (TextButton::buttonOnColourId, Colour (0xff27ae60));      // green while the song plays
    playButton.setColour (TextButton::textColourOnId, Colours::white);
    playButton.onClick = [this] { togglePlay(); };
    recordButton.setTitle ("Record");
    recordButton.setTooltip ("Record into the track and mode set in the Song tab (or, in pattern mode, the pattern)");
    recordButton.setColour (TextButton::buttonOnColourId, Colour (0xffc0392b));
    recordButton.onClick = [this] { toggleRecord(); };
    loop.setTitle ("Loop");
    loop.onClick = [this] { proc.setSongLoop (loop.getToggleState()); };
    original.setTitle ("Original only");
    original.setTooltip ("Hear only what the original synth would play: Evenkeel's additions (the mod matrix and step locks, "
                         "the FX buses, scale lock and the arpeggiator) are set aside while this is on. Nothing is changed or lost; "
                         "turn it off to have them back.");
    original.setColour (ToggleButton::tickColourId, ui::acc);
    originalA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "originalOnly", original);
    addAndMakeVisible (original);
    position.setFont (ui::mono (13.0f));
    position.setTitle ("Position");
    position.setColour (Label::textColourId, ui::lcdInk);
    target.setFont (ui::sans (11.0f, true));
    target.setColour (Label::textColourId, ui::muted);
    target.setTitle ("Records into");
    for (auto* c : std::initializer_list<Component*> { &rewindButton, &playButton, &recordButton, &loop, &position, &target, &meter })
        addAndMakeVisible (c);
}

void TransportBar::togglePlay()
{
    if (proc.isRecording()) { toggleRecord(); return; }
    if (proc.getPatternMode() > 0 || proc.getClipMode() >= 0)          // a pattern or clip on its own: it stops, the song plays
    {
        proc.setPatternMode (-1);
        proc.songPlay();
        return;
    }
    if (proc.isSongPlaying()) proc.songStop(); else proc.songPlay();
}

void TransportBar::toggleRecord()
{
    if (proc.getDisk() == nullptr) return;
    if (proc.isRecording() || proc.stepRecording)
    {
        const int n = proc.takeNoteCount();
        const bool step = proc.stepRecording;
        proc.stopRecording();
        AccessibilityHandler::postAnnouncement (step ? String ("Step recording off") : "Recording stopped, " + String (n) + " notes kept",
                                                AccessibilityHandler::AnnouncementPriority::high);
    }
    else if (proc.startRecording())
    {
        if (proc.rec.mode == EvenkeelProcessor::RecMode::Step)
        {
            int bpb = 0, unit = 0;
            if (const int pm = proc.getPatternMode(); pm >= 1) { bpb = proc.getSequence().patterns[(size_t) pm - 1].beatsPerBar; unit = proc.getSequence().patterns[(size_t) pm - 1].beatUnit; }
            AccessibilityHandler::postAnnouncement ("Step recording at " + sequi::positionText (proc.getSequence(), proc.stepCursor, bpb, unit)
                                                    + ". Play a note or chord; it goes in when you let go.", AccessibilityHandler::AnnouncementPriority::high);
        }
        else AccessibilityHandler::postAnnouncement ("Recording", AccessibilityHandler::AnnouncementPriority::high);
    }
    if (onRecordStateChanged) onRecordStateChanged();
}

void TransportBar::tick()
{
    meter.tick();
    const bool has = proc.getDisk() != nullptr;
    for (auto* c : std::initializer_list<Component*> { &rewindButton, &playButton, &recordButton, &loop }) c->setEnabled (has);
    const bool songMode = proc.getPatternMode() < 1 && proc.getClipMode() < 0;
    const bool playing = proc.isSongPlaying() && songMode;           // (a pattern playing on its own has its own button)
    if (playing != wasPlaying)
    {
        wasPlaying = playing;
        playButton.setButtonText (playing ? "Stop" : "Play");
        playButton.setTitle (playing ? "Stop the song" : "Play the song");
        playButton.setToggleState (playing, dontSendNotification);
        AccessibilityHandler::postAnnouncement (playing ? "Playing" : "Stopped", AccessibilityHandler::AnnouncementPriority::medium);
    }
    const bool recording = proc.isRecording() || proc.stepRecording;
    if (recording != wasRecording)
    {
        wasRecording = recording;
        recordButton.setToggleState (recording, dontSendNotification);
        recordButton.setButtonText (recording ? "Stop rec" : "Record");
        recordButton.setTitle (recording ? "Stop recording" : "Record");
        if (onRecordStateChanged) onRecordStateChanged();
    }
    loop.setToggleState (proc.getSongLoop(), dontSendNotification);
    String text, tgt;
    if (has)
    {
        const auto& sq = proc.getSequence();
        const int pm = proc.getPatternMode();
        int bpb = sq.beatsPerBar, unit = sq.beatUnit, bars = sq.lengthBars();
        if (pm >= 1) { const auto& pt = sq.patterns[(size_t) pm - 1]; bpb = pt.beatsPerBar; unit = pt.beatUnit; bars = pt.bars; }
        const double ticks = proc.getSongPosition();
        int bar, beat, clock;
        sequi::barBeatClock (sq, (uint32_t) jmax (0.0, ticks), pm >= 1 ? bpb : 0, pm >= 1 ? unit : 0, bar, beat, clock);
        const double secs = ticks / evk::Sequence::ppq * 60.0 / jmax (1.0, proc.currentTempo());
        text = (pm >= 1 ? "PAT " + String (pm).paddedLeft ('0', 2) : String ("SONG")) + "  " + String (bar).paddedLeft (' ', 3) + "." + String (beat)
             + " / " + String (jmax (1, bars)) + "  " + String ((int) secs / 60) + ":" + String ((int) secs % 60).paddedLeft ('0', 2)
             + "  " + String (proc.currentTempo(), 0) + " BPM";
        if (proc.isRecording()) text << "  REC " << proc.takeNoteCount();
        static const char* modes[] = { "realtime", "punch", "step" };
        tgt = "Rec: " + (pm >= 1 ? "pattern " + String (pm) : "track " + String (proc.rec.track + 1)) + ", " + modes[(int) proc.rec.mode];
        if (proc.stepRecording) tgt << " at " << sequi::shortPosition (sq, proc.stepCursor);
    }
    if (text != lastPosition) { lastPosition = text; position.setText (text, dontSendNotification); position.setTitle ("Position: " + text); }
    if (tgt != lastTarget) { lastTarget = tgt; target.setText (tgt, dontSendNotification); target.setTitle (tgt); }
}

void TransportBar::resized()
{
    auto r = getLocalBounds();
    rewindButton.setBounds (r.removeFromLeft (70)); r.removeFromLeft (4);
    playButton.setBounds (r.removeFromLeft (64));   r.removeFromLeft (4);
    recordButton.setBounds (r.removeFromLeft (76)); r.removeFromLeft (6);
    loop.setBounds (r.removeFromLeft (62));         r.removeFromLeft (4);
    const bool roomy = r.getWidth() >= 112 + 120;
    original.setButtonText (roomy ? "Original only" : "Original");
    original.setBounds (r.removeFromLeft (jmin (roomy ? 112 : 84, r.getWidth()))); r.removeFromLeft (6);
    meter.setBounds (r.removeFromRight (jmin (110, r.getWidth() / 4)).reduced (0, 6));
    r.removeFromRight (6);
    auto lcd = r.removeFromLeft (jmin (330, r.getWidth()));
    position.setBounds (lcd.withTrimmedBottom (lcd.getHeight() / 2 - 2).withTrimmedLeft (6));
    target.setBounds (lcd.withTrimmedTop (lcd.getHeight() / 2).withTrimmedLeft (6));
}

void TransportBar::paint (Graphics& g)
{
    auto lcd = position.getBounds().getUnion (target.getBounds()).toFloat().expanded (2, 1);
    g.setColour (ui::lcdBg.withAlpha (0.35f));
    g.fillRoundedRectangle (lcd, 4.0f);
}

// ---------------------------------------------------------------- multi view
MultiView::MultiView (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Multi");
    multi.setTitle ("Multi");
    multi.setTooltip ("A multi says which voice plays on each channel. The disk doesn't say which one the song used; multi 1 is the first guess.");
    multi.onChange = [this] { if (multi.getSelectedId() > 0) proc.setMulti (multi.getSelectedId() - 1); };
    midiMode.addItemList ({ "Plays the selected voice", "Plays the multi (channel n = part n)" }, 1);
    midiMode.setTitle ("Incoming MIDI");
    midiMode.setTooltip ("What notes from a MIDI keyboard or your DAW play. The on-screen keyboard always plays the selected voice.");
    midiModeAttach = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "midiMode", midiMode);
    for (auto* l : { &multiLabel, &midiLabel }) { l->setFont (ui::sans (11.0f, true)); addAndMakeVisible (*l); }
    revertMulti.setTitle ("Revert the multi to the way it is on disk");
    revertMulti.onClick = [this] {
        if (proc.revertMulti())
            AccessibilityHandler::postAnnouncement ("Multi reverted", AccessibilityHandler::AnnouncementPriority::medium);
    };
    info.setFont (ui::sans (12.5f));
    info.setMinimumHorizontalScale (1.0f);
    empty.setFont (ui::sans (14.0f));
    empty.setJustificationType (Justification::centred);
    empty.setText ("Load a disk to see its multis.", dontSendNotification);
    for (Component* c : std::initializer_list<Component*> { &multi, &midiMode, &revertMulti, &info, &about, &view, &empty }) addAndMakeVisible (c);
    for (auto* h : { &partsHeading, &fxHeading })
    {
        h->setFont (ui::sans (14.0f, true));
        h->setColour (Label::textColourId, ui::ink);
        holder.addAndMakeVisible (h);
    }
    for (int c = 0; c < 16; ++c) holder.addAndMakeVisible (partRows.add (new PartRow (proc, c)));
    std::string last;
    const auto& defs = evk::allParams();
    for (int i = 0; i < (int) defs.size(); ++i)
    {
        if (defs[(size_t) i].job != "Multi effects") continue;
        if (defs[(size_t) i].section != last)
        {
            last = defs[(size_t) i].section;
            auto* h = fxHeadings.add (new Label ({}, String (last)));
            h->setFont (ui::sans (12.5f, true));
            h->setColour (Label::textColourId, ui::ink);
            holder.addAndMakeVisible (h);
            fxSections.push_back ({ h, {} });
        }
        fxControls.push_back (std::make_unique<ParamControl> (proc, i, 104));
        holder.addAndMakeVisible (*fxControls.back());
        fxSections.back().second.push_back (fxControls.back().get());
    }
    holder.setTitle ("Parts and effects");
    view.setViewedComponent (&holder, false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (10);
    rebuild();
}

MultiView::~MultiView() { holder.removeAllChildren(); }

void MultiView::rebuild()
{
    const auto* disk = proc.getDisk();
    multi.clear (dontSendNotification);
    for (Component* c : std::initializer_list<Component*> { &multi, &midiMode, &revertMulti, &info, &about, &view, &multiLabel, &midiLabel }) c->setVisible (disk != nullptr);
    empty.setVisible (disk == nullptr);
    if (disk != nullptr)
        for (const auto& m : disk->multis)
            multi.addItem (String (m.number) + ": " + (m.name.empty() ? String ("(no name)") : String (m.name).trim()), m.number);
    refresh();
    resized();
}

void MultiView::refresh()
{
    multi.setSelectedId (proc.getMultiIndex() + 1, dontSendNotification);
    String fxText;
    if (const auto* d = proc.getDisk(); d != nullptr && proc.getMultiIndex() >= 0 && proc.getMultiIndex() < (int) d->multis.size())
    {
        const auto& fx = d->multis[(size_t) proc.getMultiIndex()].effects;
        fxText = fx.mode == 0 ? String ("Effects off")
                              : "Effects mode " + String (fx.mode) + String::fromUTF8 (" \xc2\xb7 ") + evk::fxTypeName (false, fx.mod[0].type) + ", "
                                + evk::fxTypeName (false, fx.mod[1].type) + ", " + evk::fxTypeName (true, fx.rev[0].type) + ", "
                                + evk::fxTypeName (true, fx.rev[1].type);
        const size_t at = 0x1000 + 170 * (size_t) jmax (0, proc.getMultiIndex());
        revertMulti.setEnabled (at + 170 <= d->raw.size() && ! std::equal (d->raw.begin() + (long) at, d->raw.begin() + (long) at + 170, d->original.begin() + (long) at));
    }
    info.setText (fxText, dontSendNotification);
    about.setInfo ("Part n plays channel n: the song's track n, or channel n from a MIDI keyboard or your DAW when Incoming MIDI plays the multi.", "the multi's parts");
    for (auto* r : partRows) r->refresh();
    for (auto& c : fxControls) c->refreshFromVoice();
}

void MultiView::setControlStyle (bool s)
{
    sliders = s;
    for (auto* r : partRows) r->setStyle (s);
    for (auto& c : fxControls) c->setStyle (s);
    resized();
}

int MultiView::layoutHolder (int width)
{
    int y = 6;
    partsHeading.setBounds (8, y, width - 16, 24);
    y += 28;
    const int partH = sliders ? 52 : ParamControl::preferredHeight + 6;
    for (auto* r : partRows) { r->setBounds (0, y, width, partH); y += partH; }
    y += 14;
    fxHeading.setBounds (8, y, width - 16, 24);
    y += 30;
    const int cw = 112, ch = sliders ? 46 : ParamControl::preferredHeight;
    const int cols = jmax (1, (width - 16) / cw);
    for (auto& [h, list] : fxSections)
    {
        h->setBounds (8, y, width - 16, 24);
        y += 26;
        int col = 0, row = 0;
        for (auto* c : list)
        {
            const int span = (c->wantsWide() && cols >= 2) ? 2 : 1;
            if (col + span > cols) { col = 0; ++row; }
            c->setBounds (8 + col * cw, y + row * ch, span * cw - 8, ch);
            col += span;
        }
        y += (list.empty() ? 0 : (row + 1) * ch) + 14;
    }
    return y;
}

void MultiView::resized()
{
    auto r = getLocalBounds().reduced (16, 12);
    empty.setBounds (r);
    auto row = r.removeFromTop (28);
    multiLabel.setBounds (row.removeFromLeft (44));
    multi.setBounds (row.removeFromLeft (jmin (260, row.getWidth() / 3)));
    row.removeFromLeft (16);
    midiLabel.setBounds (row.removeFromLeft (100));
    midiMode.setBounds (row.removeFromLeft (jmin (280, jmax (120, row.getWidth() - 140))));
    revertMulti.setBounds (row.removeFromRight (120));
    row.removeFromLeft (8);
    about.setBounds (row.removeFromLeft (ui::InfoButton::size).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
    r.removeFromTop (6);
    info.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);
    view.setBounds (r);
    const int w = view.getWidth() - view.getScrollBarThickness();
    if (w > 0) holder.setSize (w, layoutHolder (w));
}

void MultiView::paint (Graphics& g) { g.fillAll (ui::panel); }

// ---------------------------------------------------------------- the song as blocks
namespace {
// what's already on a part's row makes room for a block placed over it (blocks are cut, or go)
void makeRoom (evk::Sequence& q, int part, int start, int bars, int except)
{
    std::vector<evk::Block> keep;
    const int end = start + bars;
    for (int i = 0; i < (int) q.blocks.size(); ++i)
    {
        const auto b = q.blocks[(size_t) i];
        const bool mine = b.clip >= 0 && b.clip < (int) q.clips.size() && q.clips[(size_t) b.clip].part == part;
        const int be = b.startBar + b.bars;
        if (i == except || ! mine || be <= start || b.startBar >= end) { keep.push_back (b); continue; }
        if (b.startBar < start) keep.push_back ({ b.clip, b.startBar, start - b.startBar });
        if (be > end) keep.push_back ({ b.clip, end, be - end });
    }
    q.blocks = keep;
}
int clipUses (const evk::Sequence& q, int clip) { int n = 0; for (auto& b : q.blocks) n += b.clip == clip; return n; }
}

void SongGrid::refresh()
{
    const auto& sq = proc.getSequence();
    boxes.clear();
    sections.clear();
    bars = jmax (8, sq.lengthBars());
    if (selBlock >= (int) sq.blocks.size()) selBlock = -1;
    if (selSection >= (int) sq.sections.size()) selSection = -1;
    // the pattern track's chain as boxes (row 0)
    {
        int bar = 1;
        std::vector<int> order;                          // the chain unrolled: pattern numbers in the order they play
        std::vector<size_t> starts;
        size_t i = 0;
        std::vector<int> count (sq.chain.size(), 0);
        int guard = 0;
        while (i < sq.chain.size() && guard++ < 4000)
        {
            const auto& c = sq.chain[i];
            if (c.kind == evk::ChainStep::Play) { order.push_back (c.value); ++i; }
            else if (c.kind == evk::ChainStep::RepeatBegin) { starts.push_back (i + 1); ++i; }
            else
            {
                const size_t back = starts.empty() ? 0 : starts.back();
                if (++count[i] < jmax (2, c.value)) i = back;
                else { count[i] = 0; if (! starts.empty()) starts.pop_back(); ++i; }
            }
        }
        for (int pn : order)
        {
            if (pn < 1 || pn > 99) continue;
            const auto& pt = sq.patterns[(size_t) pn - 1];
            const int len = jmax (1, pt.bars);
            if (! boxes.empty() && boxes.back().row == 0 && boxes.back().colour == -pn && boxes.back().from + boxes.back().bars == bar)
                boxes.back().bars += len;
            else
                boxes.push_back ({ 0, bar, len, pt.name.empty() ? "Pattern " + String (pn) : String (pt.name), -pn, false, -1 });
            bar += len;
        }
    }
    for (int part = 0; part < 16; ++part)
    {
        const int row = part + 1;
        for (int t = 0; t < 15; ++t)
        {
            if ((sq.channel[(size_t) t] & 15) != part || sq.tracks[(size_t) t].empty()) continue;
            int from = -1, last = -1;
            for (const auto& e : sq.tracks[(size_t) t])
            {
                if (e.kind != evk::TrackEvent::Note) continue;
                const int b0 = sq.barAt (e.tick), b1 = sq.barAt (e.tick + jmax<uint32_t> (1, e.gate) - 1);
                if (from < 0) { from = b0; last = b1; }
                else if (b0 <= last + 1) last = jmax (last, b1);
                else { boxes.push_back ({ row, from, last - from + 1, "Track " + String (t + 1) + " (recorded)", 0, true, -1, t }); from = b0; last = b1; }
            }
            if (from > 0) boxes.push_back ({ row, from, last - from + 1, "Track " + String (t + 1) + " (recorded)", 0, true, -1, t });
        }
    }
    for (int i = 0; i < (int) sq.blocks.size(); ++i)
    {
        const auto& b = sq.blocks[(size_t) i];
        if (b.clip < 0 || b.clip >= (int) sq.clips.size()) continue;
        boxes.push_back ({ sq.clips[(size_t) b.clip].part + 1, b.startBar, b.bars, String (sq.clips[(size_t) b.clip].pattern.name), b.clip + 1, false, i });
    }
    for (const auto& c : sq.sections) sections.push_back ({ String (c.name), { c.startBar, c.bars } });
    String d = "Song blocks. ";
    for (const auto& c : sections) d << c.first << " bars " << c.second.first << " to " << (c.second.first + c.second.second - 1) << ". ";
    d << (int) sq.blocks.size() << " blocks. Tab picks a block; arrows move it, Shift and arrows change its length, Delete removes it.";
    setDescription (d);
    repaint();
}

int SongGrid::widthFor (int w) const { return kHeadW + jmax (8, bars + 4) * w; }

void SongGrid::tick()
{
    const auto& sq = proc.getSequence();
    const double pos = jmax (0.0, proc.getSongPosition());
    const int b = sq.barAt ((uint32_t) pos);
    const float frac = (float) ((pos - sq.barStart (b)) / jmax<uint32_t> (1, sq.barLength (b)));
    const float bar = (float) b + frac;
    if (std::abs (bar - lastHead) > 0.02f) { lastHead = bar; repaint(); }
}

double SongGrid::tickAt (int x, bool exact) const
{
    const auto& sq = proc.getSequence();
    const double fb = jmax (1.0, 1.0 + (double) (x - kHeadW) / (double) jmax (1, barW));
    const int b = (int) std::floor (fb);
    const double t = (double) sq.barStart (b) + (fb - b) * (double) sq.barLength (b);
    return exact ? t : std::round (t / evk::Sequence::ppq) * evk::Sequence::ppq;     // to the beat (Shift: exactly)
}

bool SongGrid::onHead (Point<int> p) const
{
    if (lastHead < 1 || p.x < kHeadW) return false;
    const float hx = (float) kHeadW + (lastHead - 1) * (float) barW;
    return (p.y >= 20 && p.y < kTop) || (p.y >= kTop - 8 && std::abs ((float) p.x - hx) <= 5.0f);
}

int SongGrid::boxAt (Point<int> p) const
{
    const int row = rowAt (p.y), bar = barAt (p.x);
    if (p.y < kTop || p.x < kHeadW) return -1;
    for (int i = (int) boxes.size() - 1; i >= 0; --i)
        if (boxes[(size_t) i].row == row && bar >= boxes[(size_t) i].from && bar < boxes[(size_t) i].from + boxes[(size_t) i].bars) return i;
    return -1;
}

int SongGrid::sectionAt (Point<int> p) const
{
    if (p.y >= 20 || p.x < kHeadW) return -1;
    const int bar = barAt (p.x);
    for (int i = 0; i < (int) sections.size(); ++i)
        if (bar >= sections[(size_t) i].second.first && bar < sections[(size_t) i].second.first + sections[(size_t) i].second.second) return i;
    return -1;
}

void SongGrid::edit (const std::function<void (evk::Sequence&)>& change, const String& what)
{
    proc.editSequence (change, what);
    refresh();
}

void SongGrid::announce (const String& s) { AccessibilityHandler::postAnnouncement (s, AccessibilityHandler::AnnouncementPriority::medium); }

String SongGrid::describe (int block) const
{
    const auto& sq = proc.getSequence();
    if (block < 0 || block >= (int) sq.blocks.size()) return {};
    const auto& b = sq.blocks[(size_t) block];
    const auto& c = sq.clips[(size_t) b.clip];
    const int uses = clipUses (sq, b.clip);
    return String (c.pattern.name) + " on part " + String (c.part + 1) + ", bars " + String (b.startBar) + " to " + String (b.startBar + b.bars - 1)
           + (uses > 1 ? ", one of " + String (uses) + " linked copies" : String());
}

void SongGrid::mouseMove (const MouseEvent& e)
{
    if (onHead (e.getPosition()) || (e.y >= 20 && e.y < kTop && e.x >= kHeadW))
    {
        setMouseCursor (MouseCursor::LeftRightResizeCursor);
        setTooltip ("Drag to move the song here (to the beat; Shift: exactly)");
        return;
    }
    const int i = boxAt (e.getPosition());
    const bool edge = i >= 0 && boxes[(size_t) i].block >= 0
                      && e.x > kHeadW + (boxes[(size_t) i].from + boxes[(size_t) i].bars - 1) * barW - 5;
    setMouseCursor (edge ? MouseCursor::LeftRightResizeCursor : i >= 0 && boxes[(size_t) i].block >= 0 ? MouseCursor::DraggingHandCursor
                                                                                                       : MouseCursor::NormalCursor);
    if (e.x < kHeadW && rowAt (e.y) >= 1 && rowAt (e.y) <= 16 && e.y >= kTop)
    {
        const auto& pt = proc.getPart (rowAt (e.y) - 1);
        setTooltip ("Part " + String (rowAt (e.y)) + ": " + (pt.voice != nullptr ? String (pt.voice->name).trim() : String ("no voice"))
                    + (pt.reason.empty() ? String() : " (" + String (pt.reason) + ")") + ". Click to choose its voice.");
        return;
    }
    if (i >= 0) setTooltip (boxes[(size_t) i].block >= 0 ? describe (boxes[(size_t) i].block)
                                                         : boxes[(size_t) i].row == 0 ? boxes[(size_t) i].name + " (the pattern track: right-click to turn it into blocks)"
                                                                                      : boxes[(size_t) i].name + ": notes not in blocks yet. Click to make them blocks you can move and edit");
    else setTooltip ({});
}

void SongGrid::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    downAt = e.getPosition();
    dBars = dRows = 0;
    drag = Drag::None;
    if (! e.mods.isPopupMenu() && e.x >= kHeadW && (onHead (e.getPosition()) || (e.y >= 20 && e.y < kTop)))
    {
        drag = Drag::Seek;                            // the playhead: by the bar numbers, or grabbed by its line
        proc.songSeek (tickAt (e.x, e.mods.isShiftDown()));
        tick();
        return;
    }
    if (const int s = sectionAt (e.getPosition()); s >= 0 || e.y < 20)
    {
        selSection = s;
        repaint();
        if (e.mods.isPopupMenu()) sectionMenu (s, barAt (e.x));
        return;
    }
    if (e.x < kHeadW && e.y >= kTop)                  // a part's name: its voice
    {
        const int row = rowAt (e.y);
        if (row >= 1 && row <= 16)
        {
            const int part = row - 1;
            PopupMenu m;
            m.addSectionHeader ("Part " + String (part + 1) + " plays");
            sequi::partVoiceMenu (m, proc, part);
            SafePointer<SongGrid> safe (this);
            m.showMenuAsync (PopupMenu::Options(), [safe, part] (int r) {
                if (safe == nullptr || r <= 0) return;
                safe->proc.setPartVoice (part, sequi::voiceForId (r));
                const auto& pt = safe->proc.getPart (part);
                safe->announce ("Part " + String (part + 1) + ": " + (pt.voice != nullptr ? String (pt.voice->name).trim() : String ("no voice")));
                safe->refresh();
            });
        }
        return;
    }
    const int i = boxAt (e.getPosition());
    if (i < 0)
    {
        selBlock = -1;
        repaint();
        const int row = rowAt (e.y);
        if (e.mods.isPopupMenu())
        {
            if (row >= 1 && row <= 16) placeBlock (row - 1, barAt (e.x));
            else if (row == 0) blockMenu (-1);
        }
        return;
    }
    const auto& bx = boxes[(size_t) i];
    if (bx.block < 0)
    {
        if (e.mods.isPopupMenu() && bx.row == 0) blockMenu (-1);
        else if (bx.tape && bx.track >= 0)
        {
            // notes still on a track (from an older session, a print or Put pattern): they become blocks, then they move
            const int t = bx.track, at = barAt (e.x), row = bx.row;
            edit ([t] (evk::Sequence& q) { evk::tapeToBlocks (q, t, "Track " + std::to_string (t + 1), 4); }, "Track " + String (t + 1) + " to blocks");
            selBlock = -1;
            for (const auto& nb : boxes)
                if (nb.block >= 0 && nb.row == row && at >= nb.from && at < nb.from + nb.bars) selBlock = nb.block;
            announce ("Track " + String (t + 1) + "'s notes are blocks now: drag them, or double-click one to edit it");
            repaint();
        }
        return;
    }
    selBlock = bx.block;
    announce (describe (selBlock));
    repaint();
    if (e.mods.isPopupMenu()) { blockMenu (selBlock); return; }
    const bool edge = e.x > kHeadW + (bx.from + bx.bars - 1) * barW + barW - 6;
    drag = edge ? Drag::Stretch : e.mods.isAltDown() ? Drag::Copy : Drag::Move;
}

void SongGrid::mouseDrag (const MouseEvent& e)
{
    if (drag == Drag::None) return;
    if (drag == Drag::Seek) { proc.songSeek (tickAt (jmax (kHeadW, e.x), e.mods.isShiftDown())); tick(); return; }
    dBars = roundToInt ((float) (e.x - downAt.x) / (float) jmax (1, barW));
    dRows = drag == Drag::Stretch ? 0 : roundToInt ((float) (e.y - downAt.y) / (float) kRowH);
    repaint();
}

void SongGrid::mouseUp (const MouseEvent&)
{
    const auto d = drag;
    drag = Drag::None;
    if (d == Drag::Seek) { announce ("Song at " + sequi::positionText (proc.getSequence(), (uint32_t) jmax (0.0, proc.getSongPosition()), 0, 0)); return; }
    if (d == Drag::None || selBlock < 0 || (dBars == 0 && dRows == 0)) { repaint(); return; }
    const int blk = selBlock, db = dBars, dr = dRows;
    dBars = dRows = 0;
    const auto& sq = proc.getSequence();
    const auto b = sq.blocks[(size_t) blk];
    const int part = jlimit (0, 15, sq.clips[(size_t) b.clip].part + dr);
    if (d == Drag::Stretch)
    {
        const int len = jmax (1, b.bars + db);
        edit ([=] (evk::Sequence& q) { makeRoom (q, part, b.startBar, len, blk); q.blocks[(size_t) blk].bars = len; }, "Stretch block");
        announce ("Block now " + String (len) + " bars");
        return;
    }
    const int start = jmax (1, b.startBar + db);
    const bool copy = d == Drag::Copy;
    edit ([=] (evk::Sequence& q) {
        int clip = b.clip;
        if (q.clips[(size_t) clip].part != part)          // to another part: its own clip there (or this one, if it's the only copy)
        {
            if (copy || clipUses (q, clip) > 1) { auto c = q.clips[(size_t) clip]; c.part = part; q.clips.push_back (c); clip = (int) q.clips.size() - 1; }
            else q.clips[(size_t) clip].part = part;
        }
        if (copy) { makeRoom (q, part, start, b.bars, -1); q.blocks.push_back ({ clip, start, b.bars }); }
        else { makeRoom (q, part, start, b.bars, blk); q.blocks[(size_t) blk] = { clip, start, b.bars }; }
    }, copy ? "Copy block" : "Move block");
    if (copy) selBlock = (int) proc.getSequence().blocks.size() - 1;
    selBlock = jmin (selBlock, (int) proc.getSequence().blocks.size() - 1);
    announce ((copy ? "Copied to bar " : "Moved to bar ") + String (start) + ", part " + String (part + 1));
}

void SongGrid::mouseDoubleClick (const MouseEvent& e)
{
    if (const int s = sectionAt (e.getPosition()); s >= 0) { sectionMenu (s, barAt (e.x)); return; }
    const int i = boxAt (e.getPosition());
    if (i >= 0 && boxes[(size_t) i].block >= 0 && onOpenClip)
    {
        const auto& sq = proc.getSequence();
        const int b = boxes[(size_t) i].block;
        if (b < (int) sq.blocks.size()) { onOpenClip (sq.blocks[(size_t) b].clip); return; }
    }
    const int row = rowAt (e.y);
    if (i < 0 && row >= 1 && row <= 16) placeBlock (row - 1, barAt (e.x));
}

void SongGrid::placeBlock (int part, int bar)
{
    const auto& sq = proc.getSequence();
    PopupMenu m, mine, pats;
    m.addSectionHeader ("Part " + String (part + 1) + ", bar " + String (bar));
    for (int c = 0; c < (int) sq.clips.size(); ++c)
        if (sq.clips[(size_t) c].part == part)
            mine.addItem (1000 + c, String (sq.clips[(size_t) c].pattern.name) + "  (" + String (sq.clips[(size_t) c].pattern.bars) + " bars)");
    m.addSubMenu ("Place a copy of this part's clip", mine, mine.getNumItems() > 0);
    for (int p = 0; p < 99; ++p)
        if (! sq.patterns[(size_t) p].empty())
            pats.addItem (2000 + p, "Pattern " + String (p + 1) + (sq.patterns[(size_t) p].name.empty() ? String() : ": " + String (sq.patterns[(size_t) p].name)));
    m.addSubMenu ("A new clip from a pattern", pats, pats.getNumItems() > 0);
    PopupMenu empt;
    for (int n : { 1, 2, 4, 8 }) empt.addItem (3000 + n, String (n) + (n == 1 ? " bar" : " bars"));
    m.addSubMenu ("A new empty clip", empt);
    SafePointer<SongGrid> safe (this);
    m.showMenuAsync (PopupMenu::Options(), [safe, part, bar] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        const auto& q0 = safe->proc.getSequence();
        if (r >= 3000)
        {
            const int n = r - 3000;
            int k = 1; for (auto& c : q0.clips) k += c.part == part;
            safe->edit ([=] (evk::Sequence& q) {
                evk::Clip c; c.part = part; c.pattern.bars = n; c.pattern.name = "Part " + std::to_string (part + 1) + " clip " + std::to_string (k);
                q.clips.push_back (c);
                makeRoom (q, part, bar, n, -1);
                q.blocks.push_back ({ (int) q.clips.size() - 1, bar, n });
            }, "New block");
        }
        else if (r >= 2000)
        {
            const int p = r - 2000;
            safe->edit ([=] (evk::Sequence& q) {
                evk::Clip c; c.part = part; c.pattern = q.patterns[(size_t) p];
                if (c.pattern.name.empty()) c.pattern.name = "Pattern " + std::to_string (p + 1);
                q.clips.push_back (c);
                makeRoom (q, part, bar, c.pattern.bars, -1);
                q.blocks.push_back ({ (int) q.clips.size() - 1, bar, c.pattern.bars });
            }, "New block from pattern " + String (p + 1));
        }
        else
        {
            const int clip = r - 1000;
            const int len = q0.clips[(size_t) clip].pattern.bars;
            safe->edit ([=] (evk::Sequence& q) { makeRoom (q, part, bar, len, -1); q.blocks.push_back ({ clip, bar, len }); }, "Place block");
        }
        safe->selBlock = (int) safe->proc.getSequence().blocks.size() - 1;
        safe->announce ("Placed: " + safe->describe (safe->selBlock));
    });
}

void SongGrid::blockMenu (int block)
{
    PopupMenu m;
    const auto& sq = proc.getSequence();
    if (block < 0)
    {
        m.addItem (1, "Turn the pattern track into blocks", ! sq.chain.empty());
        SafePointer<SongGrid> safe (this);
        m.showMenuAsync (PopupMenu::Options(), [safe] (int r) {
            if (safe == nullptr || r != 1) return;
            safe->edit ([] (evk::Sequence& q) { evk::chainToBlocks (q); }, "Pattern track to blocks");
            safe->announce ("The pattern track is now blocks on its part's row");
        });
        return;
    }
    const auto b = sq.blocks[(size_t) block];
    const bool linked = clipUses (sq, b.clip) > 1;
    m.addSectionHeader (describe (block));
    m.addItem (10, "Edit its clip  (double-click, Return)");
    m.addItem (1, "Duplicate after it  (D)");
    m.addItem (2, "Make its clip unique  (U)", linked);
    m.addItem (3, "Rename the clip...");
    m.addItem (4, "Fit to the section it's in");
    m.addSeparator();
    m.addItem (9, "Delete  (Delete)");
    SafePointer<SongGrid> safe (this);
    m.showMenuAsync (PopupMenu::Options(), [safe, block] (int r) {
        if (safe == nullptr || r <= 0) return;
        if (r == 10) { if (safe->onOpenClip) safe->onOpenClip (safe->proc.getSequence().blocks[(size_t) block].clip); }
        else if (r == 1) safe->keyPressed (KeyPress ('d'));
        else if (r == 2) safe->keyPressed (KeyPress ('u'));
        else if (r == 9) safe->keyPressed (KeyPress (KeyPress::deleteKey));
        else if (r == 4)
        {
            const auto& q0 = safe->proc.getSequence();
            const auto bb = q0.blocks[(size_t) block];
            for (const auto& c : q0.sections)
                if (bb.startBar >= c.startBar && bb.startBar < c.startBar + c.bars)
                {
                    const int part = q0.clips[(size_t) bb.clip].part;
                    safe->edit ([=] (evk::Sequence& q) { makeRoom (q, part, c.startBar, c.bars, block); q.blocks[(size_t) block].startBar = c.startBar; q.blocks[(size_t) block].bars = c.bars; },
                                "Fit block to section");
                    break;
                }
        }
        else if (r == 3)
        {
            const int clip = safe->proc.getSequence().blocks[(size_t) block].clip;
            auto* w = new AlertWindow ("Rename clip", "Every copy of the clip shows the new name.", MessageBoxIconType::NoIcon);
            w->addTextEditor ("name", String (safe->proc.getSequence().clips[(size_t) clip].pattern.name));
            w->addButton ("Rename", 1, KeyPress (KeyPress::returnKey));
            w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
            w->enterModalState (true, ModalCallbackFunction::create ([safe, w, clip] (int ok) {
                if (safe != nullptr && ok == 1)
                {
                    const auto n = w->getTextEditorContents ("name").trim().substring (0, 24).toStdString();
                    safe->edit ([=] (evk::Sequence& q) { q.clips[(size_t) clip].pattern.name = n; }, "Rename clip");
                }
            }), true);
        }
    });
}

void SongGrid::sectionMenu (int s, int bar)
{
    const auto& sq = proc.getSequence();
    PopupMenu m;
    if (s >= 0)
    {
        const auto& c = sq.sections[(size_t) s];
        m.addSectionHeader (String (c.name) + ", bars " + String (c.startBar) + " to " + String (c.startBar + c.bars - 1));
        m.addItem (1, "Rename...");
        m.addItem (2, "Duplicate (a copy right after it)");
        m.addItem (3, "Move earlier", s > 0);
        m.addItem (4, "Move later", s + 1 < (int) sq.sections.size());
        m.addSeparator();
        m.addItem (9, "Delete it, with its bars and everything in them");
    }
    else
    {
        // a new section from here to the next one (or 8 bars)
        int len = 8;
        for (const auto& c : sq.sections) if (c.startBar > bar) { len = jmin (len, c.startBar - bar); break; }
        m.addItem (5, "New section here (bars " + String (bar) + " to " + String (bar + len - 1) + ")");
        m.addItem (6, "Turn the pattern track into blocks", ! sq.chain.empty());
        SafePointer<SongGrid> safe (this);
        m.showMenuAsync (PopupMenu::Options(), [safe, bar, len] (int r) {
            if (safe == nullptr) return;
            if (r == 5)
                safe->edit ([=] (evk::Sequence& q) {
                    q.sections.push_back ({ "Section", bar, len });
                    std::stable_sort (q.sections.begin(), q.sections.end(), [] (const evk::SongSection& a, const evk::SongSection& b) { return a.startBar < b.startBar; });
                }, "New section");
            else if (r == 6) safe->edit ([] (evk::Sequence& q) { evk::chainToBlocks (q); }, "Pattern track to blocks");
        });
        return;
    }
    SafePointer<SongGrid> safe (this);
    m.showMenuAsync (PopupMenu::Options(), [safe, s] (int r) {
        if (safe == nullptr || r <= 0) return;
        const String name = safe->proc.getSequence().sections[(size_t) s].name;
        if (r == 2) { safe->edit ([s] (evk::Sequence& q) { evk::sectionDuplicate (q, s); }, "Duplicate " + name); safe->announce (name + " duplicated"); }
        else if (r == 3 || r == 4)
        {
            const int dir = r == 3 ? -1 : 1;
            bool ok = false;
            safe->edit ([s, dir, &ok] (evk::Sequence& q) { ok = evk::sectionMove (q, s, dir); }, "Move " + name);
            safe->selSection = ok ? s + dir : s;
            safe->announce (ok ? name + (dir < 0 ? " moved earlier" : " moved later") : "Only sections side by side can swap");
        }
        else if (r == 9) { safe->edit ([s] (evk::Sequence& q) { evk::sectionDelete (q, s); }, "Delete " + name); safe->selSection = -1; safe->announce (name + " deleted"); }
        else if (r == 1)
        {
            auto* w = new AlertWindow ("Rename section", {}, MessageBoxIconType::NoIcon);
            w->addTextEditor ("name", name);
            w->addButton ("Rename", 1, KeyPress (KeyPress::returnKey));
            w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
            w->enterModalState (true, ModalCallbackFunction::create ([safe, w, s] (int ok) {
                if (safe != nullptr && ok == 1)
                {
                    const auto n = w->getTextEditorContents ("name").trim().substring (0, 24).toStdString();
                    safe->edit ([=] (evk::Sequence& q) { if (s < (int) q.sections.size()) q.sections[(size_t) s].name = n; }, "Rename section");
                }
            }), true);
        }
    });
}

bool SongGrid::keyPressed (const KeyPress& k)
{
    const auto& sq = proc.getSequence();
    if (k == KeyPress::tabKey || k == KeyPress (KeyPress::tabKey, ModifierKeys::shiftModifier, 0))
    {
        if (sq.blocks.empty()) return false;
        // in song order: by bar, then part
        std::vector<int> order ((size_t) sq.blocks.size());
        for (int i = 0; i < (int) order.size(); ++i) order[(size_t) i] = i;
        std::stable_sort (order.begin(), order.end(), [&] (int a, int b) {
            const auto& x = sq.blocks[(size_t) a]; const auto& y = sq.blocks[(size_t) b];
            return x.startBar != y.startBar ? x.startBar < y.startBar : sq.clips[(size_t) x.clip].part < sq.clips[(size_t) y.clip].part; });
        int at = 0;
        for (int i = 0; i < (int) order.size(); ++i) if (order[(size_t) i] == selBlock) at = i + (k.getModifiers().isShiftDown() ? -1 : 1);
        if (selBlock < 0) at = 0;
        if (at < 0 || at >= (int) order.size()) return false;    // off the end: on to the next control
        selBlock = order[(size_t) at];
        announce (describe (selBlock));
        repaint();
        return true;
    }
    if (selBlock < 0 || selBlock >= (int) sq.blocks.size()) return false;
    const int blk = selBlock;
    const auto b = sq.blocks[(size_t) blk];
    const int part = sq.clips[(size_t) b.clip].part;
    const int code = k.getKeyCode();
    const bool shift = k.getModifiers().isShiftDown();
    if (code == KeyPress::leftKey || code == KeyPress::rightKey)
    {
        const int d = code == KeyPress::leftKey ? -1 : 1;
        if (shift)
        {
            const int len = jmax (1, b.bars + d);
            edit ([=] (evk::Sequence& q) { makeRoom (q, part, b.startBar, len, blk); q.blocks[(size_t) blk].bars = len; }, "Block length");
        }
        else
        {
            const int start = jmax (1, b.startBar + d);
            edit ([=] (evk::Sequence& q) { makeRoom (q, part, start, b.bars, blk); q.blocks[(size_t) blk].startBar = start; }, "Move block");
        }
        announce (describe (jmin (selBlock, (int) proc.getSequence().blocks.size() - 1)));
        return true;
    }
    if (code == KeyPress::upKey || code == KeyPress::downKey)
    {
        const int np = jlimit (0, 15, part + (code == KeyPress::upKey ? -1 : 1));
        if (np == part) return true;
        edit ([=] (evk::Sequence& q) {
            int clip = b.clip;
            if (clipUses (q, clip) > 1) { auto c = q.clips[(size_t) clip]; c.part = np; q.clips.push_back (c); clip = (int) q.clips.size() - 1; }
            else q.clips[(size_t) clip].part = np;
            makeRoom (q, np, b.startBar, b.bars, blk);
            q.blocks[(size_t) blk].clip = clip;
        }, "Move block to part " + String (np + 1));
        announce (describe (jmin (selBlock, (int) proc.getSequence().blocks.size() - 1)));
        return true;
    }
    if (code == KeyPress::returnKey) { if (onOpenClip) onOpenClip (b.clip); return true; }
    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey)
    {
        edit ([=] (evk::Sequence& q) { q.blocks.erase (q.blocks.begin() + blk); }, "Delete block");
        selBlock = -1;
        announce ("Block deleted");
        return true;
    }
    const auto ch = CharacterFunctions::toLowerCase (k.getTextCharacter());
    if (ch == 'd')
    {
        const int start = b.startBar + b.bars;
        edit ([=] (evk::Sequence& q) { makeRoom (q, part, start, b.bars, -1); q.blocks.push_back ({ b.clip, start, b.bars }); }, "Duplicate block");
        selBlock = (int) proc.getSequence().blocks.size() - 1;
        announce ("Duplicated: " + describe (selBlock));
        return true;
    }
    if (ch == 'u')
    {
        if (clipUses (sq, b.clip) < 2) { announce ("Its clip is already unique"); return true; }
        edit ([=] (evk::Sequence& q) {
            auto c = q.clips[(size_t) b.clip];
            c.pattern.name = (c.pattern.name.substr (0, 20) + " (2)");
            q.clips.push_back (c);
            q.blocks[(size_t) blk].clip = (int) q.clips.size() - 1;
        }, "Make clip unique");
        announce ("Unique: " + describe (blk));
        return true;
    }
    return false;
}

void SongGrid::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    barW = jmax (6, (getWidth() - kHeadW) / jmax (8, bars + 4));
    auto x = [&] (int bar) { return kHeadW + (bar - 1) * barW; };
    g.setFont (ui::mono (10.0f));
    for (int b = 1; b <= bars + 4; ++b)
    {
        g.setColour (ui::line.withAlpha (b % 4 == 1 ? 0.7f : 0.25f));
        g.drawVerticalLine (x (b), (float) kTop - 8, (float) getHeight());
        if (b % 4 == 1) { g.setColour (ui::muted); g.drawText (String (b), x (b) + 2, kTop - 17, 30, 12, Justification::left); }
    }
    g.setColour (ui::muted);
    g.setFont (ui::sans (11.0f));
    g.drawText (sections.empty() ? "Sections (right-click to add)" : "Sections", 4, 2, kHeadW - 6, 16, Justification::centredLeft);
    for (int i = 0; i < (int) sections.size(); ++i)
    {
        const auto& s = sections[(size_t) i];
        auto r = Rectangle<int> (x (s.second.first), 2, s.second.second * barW, 18).reduced (1, 0);
        g.setColour (ui::acc.withAlpha (i == selSection ? 0.45f : 0.18f));
        g.fillRoundedRectangle (r.toFloat(), 3);
        g.setColour (ui::ink);
        g.setFont (ui::sans (11.5f, true));
        g.drawText (s.first, r.reduced (4, 0), Justification::centredLeft, true);
    }
    const auto& sq = proc.getSequence();
    g.setFont (ui::sans (11.5f));
    for (int row = 0; row < 17; ++row)
    {
        const int y = kTop + row * kRowH;
        g.setColour (row % 2 ? ui::panel2.withAlpha (0.5f) : ui::panel2);
        g.fillRect (0, y, getWidth(), kRowH);
        g.setColour (ui::muted);
        String n;
        if (row == 0) n = "Pattern track (" + String ((sq.channel[15] & 15) + 1) + ")";
        else
        {
            const auto& pt = proc.getPart (row - 1);
            n = String (row) + "  " + (pt.voice != nullptr ? String (pt.voice->name).trim() : String ("(no voice)"));
            g.setColour (pt.status == evk::PartRack::Status::Playable ? ui::ink : ui::muted);
            if ((pt.voiceIndex >= 1000 && pt.voiceIndex < 1100) || String (pt.reason).startsWith ("stand-in")) n << " *";   // (not the synth's own presets)
        }
        g.drawText (n, 4, y, kHeadW - 6, kRowH, Justification::centredLeft, true);
    }
    for (const auto& b : boxes)
    {
        int from = b.from, row = b.row, len = b.bars;
        const bool sel = b.block >= 0 && b.block == selBlock;
        auto r = Rectangle<int> (x (from), kTop + row * kRowH, len * barW, kRowH).reduced (1, 2);
        const Colour c = b.tape ? ui::muted : b.colour < 0 ? Colour::fromHSV (std::fmod (-b.colour * 0.137f + 0.5f, 1.0f), 0.3f, 0.65f, 1.0f)
                                                           : Colour::fromHSV (std::fmod (b.colour * 0.137f, 1.0f), 0.45f, 0.78f, 1.0f);
        g.setColour (c.withAlpha (b.tape ? 0.45f : 0.88f));
        g.fillRoundedRectangle (r.toFloat(), 3);
        if (sel) { g.setColour (hasKeyboardFocus (false) ? ui::focus : ui::ink); g.drawRoundedRectangle (r.toFloat().expanded (0.5f), 3, 2.0f); }
        g.setColour (Colours::black.withAlpha (0.78f));
        g.setFont (ui::sans (10.5f));
        if (r.getWidth() > 24) g.drawText (b.name, r.reduced (3, 0), Justification::centredLeft, true);
        // where a drag would put it
        if (sel && drag != Drag::None && (dBars != 0 || dRows != 0))
        {
            if (drag == Drag::Stretch) len = jmax (1, len + dBars);
            else { from = jmax (1, from + dBars); row = jlimit (1, 16, row + dRows); }
            auto gr = Rectangle<int> (x (from), kTop + row * kRowH, len * barW, kRowH).reduced (1, 2);
            g.setColour (ui::focus.withAlpha (0.35f));
            g.fillRoundedRectangle (gr.toFloat(), 3);
            g.setColour (ui::focus);
            g.drawRoundedRectangle (gr.toFloat(), 3, 1.5f);
        }
    }
    if (lastHead >= 1)
    {
        g.setColour (ui::signal);
        g.fillRect ((float) x (1) + (lastHead - 1) * (float) barW, (float) kTop - 8, 2.0f, (float) getHeight());
    }
    if (hasKeyboardFocus (false) && selBlock < 0) { g.setColour (ui::focus); g.drawRect (getLocalBounds(), 2); }
}

// ---------------------------------------------------------------- automation
String AutomationView::laneName (const EvenkeelProcessor& p, const std::string& t)
{
    int a = 0, b = 0, c = 0;
    if (std::sscanf (t.c_str(), "cc:%d:%d", &a, &b) == 2)
    {
        const String what = b == 7 ? "Volume" : b == 11 ? "Expression" : b == 1 ? "Mod wheel" : b == 2 ? "Breath" : b == 4 ? "Foot" : "Controller " + String (b);
        const auto& pt = p.getPart (jlimit (0, 15, a));
        return "Part " + String (a + 1) + (pt.voice != nullptr ? " " + String (pt.voice->name).trim() : String()) + ": " + what;
    }
    if (std::sscanf (t.c_str(), "macro%d", &a) == 1)
        return "Macro " + String (a) + (a >= 1 && a <= 4 && p.macroNames[(size_t) a - 1].isNotEmpty() ? ": " + p.macroNames[(size_t) a - 1] : String());
    if (t == "padX") return "Pad X";
    if (t == "padY") return "Pad Y";
    if (std::sscanf (t.c_str(), "fx%ds%dmix", &a, &b) == 2) return "FX " + String (a) + " slot " + String (b) + " " + evk::fxTypeName (p.fxSlotType (a - 1, jlimit (0, 2, b - 1))) + " mix";
    if (std::sscanf (t.c_str(), "fx%ds%dv%d", &a, &b, &c) == 3)
    {
        const auto& d = evk::fxParams (p.fxSlotType (a - 1, jlimit (0, 2, b - 1)));
        return "FX " + String (a) + " slot " + String (b) + " " + (c >= 0 && c < (int) d.size() ? String (d[(size_t) c].name) : "control " + String (c + 1));
    }
    if (t.find ("sendKbd") != std::string::npos && std::sscanf (t.c_str(), "fx%d", &a) == 1) return "FX " + String (a) + " send from the keyboard";
    if (std::sscanf (t.c_str(), "fx%dsend%d", &a, &b) == 2) return "FX " + String (a) + " send from part " + String (b);
    if (t.find ("ret") != std::string::npos && std::sscanf (t.c_str(), "fx%d", &a) == 1) return "FX " + String (a) + " return";
    if (t.rfind ("piece:", 0) == 0)
    {
        const int id = std::atoi (t.c_str() + 6);
        const auto colon = t.find (':', 6);
        const std::string f = colon == std::string::npos ? std::string() : t.substr (colon + 1);
        const auto* pc = p.getRig().find (id);
        return "Panel: " + (pc != nullptr ? String (pc->name) : String ("a piece that's gone")) + (f == "y" ? " (Y)" : f == "depth" ? ": depth" : f == "rate" ? ": speed" : String());
    }
    if (t == "tempo") return "Tempo";
    if (EvenkeelProcessor::isClockTarget (t))
        if (auto* rp = const_cast<EvenkeelProcessor&> (p).params.getParameter (String (t))) return "Clockwork: " + rp->getName (80);
    return String (t);
}

void AutomationView::refresh()
{
    bars = jmax (8, proc.getSequence().lengthBars());
    if (selLane >= (int) proc.getSequence().automation.size()) { selLane = -1; selPoint = -1; }
    String d = "Automation: " + String ((int) proc.getSequence().automation.size()) + " lanes. ";
    for (int i = 0; i < (int) proc.getSequence().automation.size(); ++i) d << describe (i) << ". ";
    setDescription (d);
    repaint();
}

int AutomationView::heightFor() const { return kTop + jmax (1, (int) proc.getSequence().automation.size()) * kLaneH + 10; }

void AutomationView::tick()
{
    const auto& sq = proc.getSequence();
    const double pos = jmax (0.0, proc.getSongPosition());
    const int b = sq.barAt ((uint32_t) pos);
    const float bar = (float) b + (float) ((pos - sq.barStart (b)) / jmax<uint32_t> (1, sq.barLength (b)));
    if (std::abs (bar - lastHead) > 0.02f) { lastHead = bar; repaint(); }
}

int AutomationView::xOf (double tick) const
{
    const auto& sq = proc.getSequence();
    const int b = sq.barAt ((uint32_t) jmax (0.0, tick));
    const double frac = (tick - sq.barStart (b)) / jmax<uint32_t> (1, sq.barLength (b));
    return kHeadW + roundToInt (((b - 1) + frac) * barW);
}

double AutomationView::tickAt (int x) const
{
    const auto& sq = proc.getSequence();
    const double barPos = jmax (0.0, (double) (x - kHeadW) / jmax (1, barW));
    const int b = 1 + (int) barPos;
    return sq.barStart (b) + (barPos - (b - 1)) * sq.barLength (b);
}

int AutomationView::yOf (int lane, float v) const { return kTop + lane * kLaneH + 6 + roundToInt ((1.0f - v) * (kLaneH - 14)); }
float AutomationView::valueAt (int lane, int y) const { return jlimit (0.0f, 1.0f, 1.0f - (float) (y - (kTop + lane * kLaneH + 6)) / (float) (kLaneH - 14)); }

int AutomationView::pointAt (int lane, Point<int> p) const
{
    const auto& au = proc.getSequence().automation;
    if (lane < 0 || lane >= (int) au.size()) return -1;
    const auto& pts = au[(size_t) lane].points;
    for (int i = 0; i < (int) pts.size(); ++i)
        if (std::abs (xOf (pts[(size_t) i].tick) - p.x) <= 5 && std::abs (yOf (lane, pts[(size_t) i].value) - p.y) <= 6) return i;
    return -1;
}

void AutomationView::announce (const String& s) { AccessibilityHandler::postAnnouncement (s, AccessibilityHandler::AnnouncementPriority::medium); }

String AutomationView::describe (int lane) const
{
    const auto& au = proc.getSequence().automation;
    if (lane < 0 || lane >= (int) au.size()) return {};
    const auto& l = au[(size_t) lane];
    String d = laneName (proc, l.target) + ": " + String ((int) l.points.size()) + " points";
    if (! l.points.empty())
        d << ", from " << roundToInt (l.points.front().value * 100) << "% at " << sequi::positionText (proc.getSequence(), l.points.front().tick, 0, 0)
          << " to " << roundToInt (l.points.back().value * 100) << "% at " << sequi::positionText (proc.getSequence(), l.points.back().tick, 0, 0);
    return d;
}

void AutomationView::commit (int lane, std::vector<evk::AutoPoint> pts, const String& what)
{
    std::stable_sort (pts.begin(), pts.end(), [] (const evk::AutoPoint& a, const evk::AutoPoint& b) { return a.tick < b.tick; });
    proc.editSequence ([lane, pts] (evk::Sequence& q) { if (lane < (int) q.automation.size()) q.automation[(size_t) lane].points = pts; }, what);
    refresh();
}

bool AutomationView::onHead (Point<int> p) const
{
    if (p.x < kHeadW) return false;
    if (p.y < kTop) return true;                       // the bar numbers
    const float hx = (float) xOf (jmax (0.0, proc.getSongPosition()));
    return std::abs ((float) p.x - hx) <= 4.0f && pointAt (laneAt (p.y), p) < 0;
}

void AutomationView::mouseMove (const MouseEvent& e)
{
    if (onHead (e.getPosition()))
    {
        setMouseCursor (MouseCursor::LeftRightResizeCursor);
        setTooltip ("Drag to move the song here (to the 1/16; Shift: exactly)");
        return;
    }
    setMouseCursor (MouseCursor::NormalCursor);
    const int lane = laneAt (e.y);
    if (e.x < kHeadW && lane >= 0 && lane < (int) proc.getSequence().automation.size())
        setTooltip (describe (lane) + ". Click the name for its menu.");
    else if (lane >= 0 && lane < (int) proc.getSequence().automation.size())
        setTooltip (pointAt (lane, e.getPosition()) >= 0 ? "Drag to move; double-click to remove"
                                                       : String (roundToInt (valueAt (lane, e.y) * 100)) + "% at " + sequi::positionText (proc.getSequence(), (uint32_t) tickAt (e.x), 0, 0) + ": click to add a point");
    else setTooltip ({});
}

void AutomationView::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    const auto& au = proc.getSequence().automation;
    if (! e.mods.isPopupMenu() && onHead (e.getPosition()))
    {
        seeking = true;
        double tk = jmax (0.0, tickAt (e.x));
        if (! e.mods.isShiftDown()) tk = std::round (tk / 24.0) * 24.0;
        proc.songSeek (tk);
        return;
    }
    const int lane = laneAt (e.y);
    if (lane < 0 || lane >= (int) au.size()) { if (e.mods.isPopupMenu() || e.y >= kTop) addLaneMenu (this); return; }
    selLane = lane;
    if (e.x < kHeadW || (e.mods.isPopupMenu() && pointAt (lane, e.getPosition()) < 0))
    {
        PopupMenu m;
        m.addSectionHeader (laneName (proc, au[(size_t) lane].target));
        m.addItem (1, "Remove this lane");
        m.addItem (2, "Clear its points");
        SafePointer<AutomationView> safe (this);
        m.showMenuAsync (PopupMenu::Options(), [safe, lane] (int r) {
            if (safe == nullptr || r <= 0) return;
            if (r == 1) safe->proc.editSequence ([lane] (evk::Sequence& q) { if (lane < (int) q.automation.size()) q.automation.erase (q.automation.begin() + lane); }, "Remove automation lane");
            else safe->proc.editSequence ([lane] (evk::Sequence& q) { if (lane < (int) q.automation.size()) q.automation[(size_t) lane].points.clear(); }, "Clear automation lane");
            safe->selLane = -1; safe->selPoint = -1;
            safe->refresh();
        });
        return;
    }
    int pt = pointAt (lane, e.getPosition());
    if (e.mods.isPopupMenu())
    {
        if (pt >= 0) { auto pts = au[(size_t) lane].points; pts.erase (pts.begin() + pt); selPoint = -1; commit (lane, pts, "Remove automation point"); }
        return;
    }
    dragPts = au[(size_t) lane].points;
    if (pt < 0)                                      // a new point: at the 1/16 under the mouse (Shift: exactly there)
    {
        uint32_t tk = (uint32_t) jmax (0.0, tickAt (e.x));
        if (! e.mods.isShiftDown()) tk = (tk + 12) / 24 * 24;
        dragPts.push_back ({ tk, valueAt (lane, e.y) });
        std::stable_sort (dragPts.begin(), dragPts.end(), [] (const evk::AutoPoint& a, const evk::AutoPoint& b) { return a.tick < b.tick; });
        for (int i = 0; i < (int) dragPts.size(); ++i) if (dragPts[(size_t) i].tick == tk) pt = i;
    }
    selPoint = pt;
    dragging = true;
    repaint();
}

void AutomationView::mouseDrag (const MouseEvent& e)
{
    if (seeking)
    {
        double tk = jmax (0.0, tickAt (jmax (kHeadW, e.x)));
        if (! e.mods.isShiftDown()) tk = std::round (tk / 24.0) * 24.0;
        proc.songSeek (tk);
        return;
    }
    if (! dragging || selLane < 0 || selPoint < 0 || selPoint >= (int) dragPts.size()) return;
    uint32_t tk = (uint32_t) jmax (0.0, tickAt (e.x));
    if (! e.mods.isShiftDown()) tk = (tk + 12) / 24 * 24;
    dragPts[(size_t) selPoint] = { tk, valueAt (selLane, e.y) };
    repaint();
}

void AutomationView::mouseUp (const MouseEvent&)
{
    if (seeking) { seeking = false; return; }
    if (! dragging) return;
    dragging = false;
    if (selLane < 0 || selPoint < 0 || selPoint >= (int) dragPts.size()) return;
    const auto moved = dragPts[(size_t) selPoint];
    commit (selLane, dragPts, "Automation point");
    const auto& pts = proc.getSequence().automation[(size_t) selLane].points;
    for (int i = 0; i < (int) pts.size(); ++i) if (pts[(size_t) i].tick == moved.tick) selPoint = i;
    announce (String (roundToInt (moved.value * 100)) + "% at " + sequi::positionText (proc.getSequence(), moved.tick, 0, 0));
}

void AutomationView::mouseDoubleClick (const MouseEvent& e)
{
    const int lane = laneAt (e.y);
    const auto& au = proc.getSequence().automation;
    if (lane < 0 || lane >= (int) au.size()) return;
    if (const int pt = pointAt (lane, e.getPosition()); pt >= 0)
    {
        auto pts = au[(size_t) lane].points;
        pts.erase (pts.begin() + pt);
        selPoint = -1;
        commit (lane, pts, "Remove automation point");
    }
}

bool AutomationView::keyPressed (const KeyPress& k)
{
    const auto& au = proc.getSequence().automation;
    if (k == KeyPress::tabKey || k == KeyPress (KeyPress::tabKey, ModifierKeys::shiftModifier, 0))
    {
        const int n = selLane + (k.getModifiers().isShiftDown() ? -1 : 1);
        if (n < 0 || n >= (int) au.size()) return false;
        selLane = n; selPoint = -1;
        announce (describe (n));
        repaint();
        return true;
    }
    if (selLane < 0 || selLane >= (int) au.size()) return false;
    auto pts = au[(size_t) selLane].points;
    const auto ch = k.getTextCharacter();
    if (ch == '[' || ch == ']')
    {
        if (pts.empty()) return true;
        selPoint = jlimit (0, (int) pts.size() - 1, selPoint < 0 ? 0 : selPoint + (ch == ']' ? 1 : -1));
        const auto& p = pts[(size_t) selPoint];
        announce ("Point " + String (selPoint + 1) + ": " + String (roundToInt (p.value * 100)) + "% at " + sequi::positionText (proc.getSequence(), p.tick, 0, 0));
        repaint();
        return true;
    }
    if (ch == 'a' || ch == 'A')
    {
        const uint32_t tk = (uint32_t) jmax (0.0, proc.getSongPosition()) / 24 * 24;
        const float v = au[(size_t) selLane].points.empty() ? 0.5f : au[(size_t) selLane].valueAt (tk);
        pts.push_back ({ tk, v });
        commit (selLane, pts, "Automation point");
        announce ("Point added at " + sequi::positionText (proc.getSequence(), tk, 0, 0));
        return true;
    }
    if (selPoint < 0 || selPoint >= (int) pts.size()) return false;
    auto& p = pts[(size_t) selPoint];
    const int code = k.getKeyCode();
    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey) { pts.erase (pts.begin() + selPoint); selPoint = -1; commit (selLane, pts, "Remove automation point"); announce ("Point removed"); return true; }
    if (code == KeyPress::upKey || code == KeyPress::downKey) p.value = jlimit (0.0f, 1.0f, p.value + (code == KeyPress::upKey ? 0.05f : -0.05f));
    else if (code == KeyPress::leftKey || code == KeyPress::rightKey) p.tick = code == KeyPress::leftKey ? (p.tick >= 24 ? p.tick - 24 : 0) : p.tick + 24;
    else return false;
    const auto moved = p;
    commit (selLane, pts, "Automation point");
    const auto& now = proc.getSequence().automation[(size_t) selLane].points;
    for (int i = 0; i < (int) now.size(); ++i) if (now[(size_t) i].tick == moved.tick) selPoint = i;
    announce (String (roundToInt (moved.value * 100)) + "% at " + sequi::positionText (proc.getSequence(), moved.tick, 0, 0));
    return true;
}

void AutomationView::addLaneMenu (Component* near)
{
    PopupMenu m, perform, parts, fx;
    std::vector<std::string> targets;
    auto add = [&] (PopupMenu& menu, const String& label, const std::string& t) { targets.push_back (t); menu.addItem ((int) targets.size(), label); };
    for (int pt = 0; pt < 16; ++pt)
    {
        PopupMenu sub;
        for (auto [cc, n] : std::initializer_list<std::pair<int, const char*>> { { 7, "Volume" }, { 11, "Expression" }, { 1, "Mod wheel" }, { 2, "Breath" }, { 4, "Foot" } })
            add (sub, n, "cc:" + std::to_string (pt) + ":" + std::to_string (cc));
        const auto& part = proc.getPart (pt);
        parts.addSubMenu ("Part " + String (pt + 1) + (part.voice != nullptr ? "  " + String (part.voice->name).trim() : String()), sub);
    }
    for (int k = 1; k <= 4; ++k) add (perform, laneName (proc, "macro" + std::to_string (k)), "macro" + std::to_string (k));
    add (perform, "Pad X", "padX");
    add (perform, "Pad Y", "padY");
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        PopupMenu sub, sends;
        add (sub, "Return", "fx" + std::to_string (b + 1) + "ret");
        for (int pt = 0; pt < 16; ++pt) add (sends, "From part " + String (pt + 1), "fx" + std::to_string (b + 1) + "send" + std::to_string (pt + 1));
        add (sends, "From the keyboard", "fx" + std::to_string (b + 1) + "sendKbd");
        sub.addSubMenu ("Send", sends);
        for (int sl = 0; sl < evk::kFxSlots; ++sl)
        {
            const int type = proc.fxSlotType (b, sl);
            if (type == evk::FxNone) continue;
            PopupMenu slot;
            add (slot, "Mix", "fx" + std::to_string (b + 1) + "s" + std::to_string (sl + 1) + "mix");
            const auto main = evk::fxMainParams (type);
            for (int i : main)
                if (i >= 0) add (slot, evk::fxParams (type)[(size_t) i].name, "fx" + std::to_string (b + 1) + "s" + std::to_string (sl + 1) + "v" + std::to_string (i));
            sub.addSubMenu ("Slot " + String (sl + 1) + ": " + evk::fxTypeName (type), slot);
        }
        fx.addSubMenu ("FX " + String (b + 1), sub);
    }
    PopupMenu clock;
    {
        auto addId = [&] (PopupMenu& menu, const std::string& id) { if (EvenkeelProcessor::isClockTarget (id)) add (menu, laneName (proc, id).fromFirstOccurrenceOf ("Clockwork: ", false, false), id); };
        PopupMenu rhythm, turing, others, moves;
        for (int n = 1; n <= 8; ++n) addId (rhythm, "eu" + std::to_string (n) + "on");
        for (int n = 1; n <= 4; ++n) addId (turing, "tm" + std::to_string (n) + "on");
        for (const char* id : { "grOn", "bb1on", "bb2on", "phOn", "ca1on", "ca2on", "mk1on", "mk2on", "mmOn" }) addId (others, id);
        for (const char* id : { "grX", "grY", "grChaos", "tm1lock", "tm1dens", "tm2lock", "tm2dens", "phDrift", "mk1wild", "bb1bounce" }) addId (moves, id);
        clock.addSubMenu ("Rhythm lanes on and off", rhythm);
        clock.addSubMenu ("Turing machines on and off", turing);
        clock.addSubMenu ("The others on and off", others);
        clock.addSubMenu ("Controls", moves);
    }
    m.addSubMenu ("A part", parts);
    m.addSubMenu ("Perform (macros and pad)", perform);
    m.addSubMenu ("The FX buses", fx);
    m.addSubMenu ("Clockwork", clock);
    {
        PopupMenu panelMenu;
        for (const auto& pc : proc.getRig().pieces)
        {
            const std::string me = "piece:" + std::to_string (pc.id);
            if (evk::rig::isControl (pc.kind)) { add (panelMenu, String (pc.name), me); if (pc.kind == evk::rig::XY) add (panelMenu, String (pc.name) + " (Y)", me + ":y"); }
            if (evk::rig::isMover (pc.kind)) { add (panelMenu, String (pc.name) + ": depth", me + ":depth"); add (panelMenu, String (pc.name) + ": speed", me + ":rate"); }
        }
        m.addSubMenu ("The Perform panel", panelMenu, panelMenu.getNumItems() > 0);
    }
    SafePointer<AutomationView> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (near), [safe, targets] (int r)
    {
        if (safe == nullptr || r <= 0 || r > (int) targets.size()) return;
        const auto t = targets[(size_t) r - 1];
        auto& p = safe->proc;
        // it starts flat at the control's value now, over the whole song
        float v = 0.5f;
        int part = 0, cc = 0;
        if (std::sscanf (t.c_str(), "cc:%d:%d", &part, &cc) == 2) v = cc == 7 || cc == 11 ? 1.0f : 0.0f;
        else if (auto* prm = p.params.getParameter (t)) v = prm->getValue();
        const uint32_t end = jmax<uint32_t> (p.getSequence().barStart (2), p.getSequence().lengthTicks());
        p.editSequence ([t, v, end] (evk::Sequence& q) { evk::AutoLane l; l.target = t; l.points = { { 0, v }, { end, v } }; q.automation.push_back (l); },
                        "Add automation lane");
        safe->selLane = (int) p.getSequence().automation.size() - 1;
        safe->selPoint = -1;
        safe->refresh();
        safe->announce ("Lane added: " + safe->describe (safe->selLane) + ". Click in it to add points.");
        if (auto* vp = safe->findParentComponentOfClass<Viewport>()) vp->getParentComponent()->resized();
    });
}

void AutomationView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    barW = jmax (6, (getWidth() - kHeadW) / jmax (8, bars + 4));
    const auto& sq = proc.getSequence();
    g.setFont (ui::mono (10.0f));
    for (int b = 1; b <= bars + 4; ++b)
    {
        const int x = kHeadW + (b - 1) * barW;
        g.setColour (ui::line.withAlpha (b % 4 == 1 ? 0.7f : 0.25f));
        g.drawVerticalLine (x, (float) kTop - 8, (float) getHeight());
        if (b % 4 == 1) { g.setColour (ui::muted); g.drawText (String (b), x + 2, kTop - 17, 30, 12, Justification::left); }
    }
    for (const auto& c : sq.sections)
    {
        auto r = Rectangle<int> (kHeadW + (c.startBar - 1) * barW, 2, c.bars * barW, 18).reduced (1, 0);
        g.setColour (ui::acc.withAlpha (0.18f));
        g.fillRoundedRectangle (r.toFloat(), 3);
        g.setColour (ui::ink);
        g.setFont (ui::sans (11.5f, true));
        g.drawText (String (c.name), r.reduced (4, 0), Justification::centredLeft, true);
    }
    const auto& au = sq.automation;
    if (au.empty())
    {
        g.setColour (ui::muted);
        g.setFont (ui::sans (13.0f));
        g.drawText ("No lanes yet. Add lane... draws a part's volume, a macro, an FX return or send, or an effect's controls over the song.",
                    kHeadW, kTop + 10, getWidth() - kHeadW - 10, 40, Justification::centredLeft, true);
    }
    for (int i = 0; i < (int) au.size(); ++i)
    {
        const int y = kTop + i * kLaneH;
        g.setColour (i % 2 ? ui::panel2.withAlpha (0.5f) : ui::panel2);
        g.fillRect (0, y, getWidth(), kLaneH - 2);
        if (i == selLane) { g.setColour (hasKeyboardFocus (false) ? ui::focus : ui::line); g.drawRect (0, y, getWidth(), kLaneH - 2, 1); }
        g.setColour (ui::ink);
        g.setFont (ui::sans (11.5f, true));
        g.drawFittedText (laneName (proc, au[(size_t) i].target), 4, y + 4, kHeadW - 8, kLaneH - 10, Justification::topLeft, 3);
        const auto& pts = (dragging && i == selLane) ? dragPts : au[(size_t) i].points;
        if (pts.empty()) continue;
        Path path;
        path.startNewSubPath ((float) kHeadW, (float) yOf (i, pts.front().value));
        for (const auto& p : pts) path.lineTo ((float) xOf (p.tick), (float) yOf (i, p.value));
        path.lineTo ((float) getWidth(), (float) yOf (i, pts.back().value));
        Path fill (path);
        fill.lineTo ((float) getWidth(), (float) (y + kLaneH - 8)); fill.lineTo ((float) kHeadW, (float) (y + kLaneH - 8)); fill.closeSubPath();
        g.setColour (ui::acc.withAlpha (0.15f));
        g.fillPath (fill);
        g.setColour (ui::acc);
        g.strokePath (path, PathStrokeType (1.6f));
        for (int k = 0; k < (int) pts.size(); ++k)
        {
            const bool sel = i == selLane && k == selPoint;
            g.setColour (sel ? ui::focus : ui::ink);
            g.fillEllipse ((float) xOf (pts[(size_t) k].tick) - (sel ? 5.0f : 3.5f), (float) yOf (i, pts[(size_t) k].value) - (sel ? 5.0f : 3.5f), sel ? 10.0f : 7.0f, sel ? 10.0f : 7.0f);
        }
    }
    if (lastHead >= 1)
    {
        g.setColour (ui::signal);
        g.fillRect ((float) kHeadW + (lastHead - 1) * (float) barW, (float) kTop - 8, 2.0f, (float) getHeight());
    }
}

// ---------------------------------------------------------------- one part
PartView::PartView (EvenkeelProcessor& p)
    : proc (p), steps (p, [this] (int t) { showTarget (t); }), notes (p)
{
    partBox.setTitle ("Part");
    partBox.onChange = [this] { if (partBox.getSelectedId() > 0) showPart (partBox.getSelectedId() - 1); };
    voiceBox.setTitle ("The part's voice");
    voiceBox.setTooltip ("The voice this part plays: the multi's choice, one of this disk's, or one of Evenkeel's own");
    voiceBox.onChange = [this] { if (const int id = voiceBox.getSelectedId(); id > 0) proc.setPartVoice (part, sequi::voiceForId (id)); };
    clipBox.setTitle ("Clip");
    clipBox.onChange = [this] { if (clipBox.getSelectedId() > 0) showClip (clipBox.getSelectedId() - 1); };
    newClip.setTooltip ("A new clip for this part: empty, or a copy of the one open (not linked)");
    newClip.onClick = [this]
    {
        PopupMenu m;
        for (int n : { 1, 2, 4, 8 }) m.addItem (n, "Empty, " + String (n) + (n == 1 ? " bar" : " bars"));
        m.addItem (100, "A copy of this clip (its own, not linked)", clip >= 0);
        SafePointer<PartView> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&newClip), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            const int pt = safe->part, from = safe->clip;
            int k = 1; for (auto& c : safe->proc.getSequence().clips) k += c.part == pt;
            safe->proc.editSequence ([=] (evk::Sequence& q) {
                evk::Clip c;
                if (r == 100 && from >= 0 && from < (int) q.clips.size()) { c = q.clips[(size_t) from]; c.pattern.name = (c.pattern.name.substr (0, 20) + " (2)"); }
                else { c.part = pt; c.pattern.bars = r; c.pattern.beatsPerBar = q.beatsPerBar; c.pattern.beatUnit = q.beatUnit; c.pattern.name = "Part " + std::to_string (pt + 1) + " clip " + std::to_string (k); }
                q.clips.push_back (c);
            }, "New clip");
            safe->showClip ((int) safe->proc.getSequence().clips.size() - 1);
        });
    };
    stepsButton.setTooltip ("Edit the clip on the step grid: chance, ratchets, conditions, locks, starters and randomize");
    rollButton.setTooltip ("Edit the clip in the piano roll or the event list, with the edit jobs");
    stepsButton.setClickingTogglesState (false);
    stepsButton.onClick = [this] { setNotesMode (false); };
    rollButton.onClick = [this] { setNotesMode (true); };
    info.setFont (ui::sans (12.5f));
    info.setColour (Label::textColourId, ui::muted);
    for (auto* l : { &partL, &clipL }) { l->setFont (ui::sans (12.0f, true)); l->setColour (Label::textColourId, ui::muted); }
    for (Component* c : std::initializer_list<Component*> { &partL, &clipL, &partBox, &voiceBox, &clipBox, &newClip, &stepsButton, &rollButton, &info })
        addAndMakeVisible (c);
    addAndMakeVisible (steps);
    addChildComponent (notes);
    setNotesMode (false);
}

void PartView::setNotesMode (bool n)
{
    notesMode = n;
    stepsButton.setToggleState (! n, dontSendNotification);
    rollButton.setToggleState (n, dontSendNotification);
    steps.setVisible (! n && clip >= 0);
    notes.setVisible (n || clip < 0);
    if (n && clip >= 0) { notes.showChooser (false); notes.showTarget (1000 + clip); }
    resized();
}

void PartView::fillClips()
{
    const auto& q = proc.getSequence();
    partBox.clear (dontSendNotification);
    for (int c = 0; c < 16; ++c)
    {
        const auto& pt = proc.getPart (c);
        int n = 0; for (auto& cl : q.clips) n += cl.part == c;
        partBox.addItem (String (c + 1) + "  " + (pt.voice != nullptr ? String (pt.voice->name).trim() : String ("(no voice)"))
                         + (n > 0 ? "  (" + String (n) + (n == 1 ? " clip)" : " clips)") : String()), c + 1);
    }
    partBox.setSelectedId (part + 1, dontSendNotification);
    if (! voiceBox.isPopupActive()) sequi::fillPartVoices (voiceBox, proc, part);
    clipBox.clear (dontSendNotification);
    for (int c = 0; c < (int) q.clips.size(); ++c)
    {
        if (q.clips[(size_t) c].part != part) continue;
        int uses = 0; for (auto& b : q.blocks) uses += b.clip == c;
        clipBox.addItem (String (q.clips[(size_t) c].pattern.name) + "  (" + String (q.clips[(size_t) c].pattern.bars) + " bars, "
                         + (uses == 0 ? String ("not in the song") : uses == 1 ? String ("1 block") : String (uses) + " blocks") + ")", c + 1);
    }
    if (clip >= 0) clipBox.setSelectedId (clip + 1, dontSendNotification);
    info.setText (clipBox.getNumItems() == 0 ? "This part has no clips yet: New clip, or place a block on its row in the Song view."
                                             : String(), dontSendNotification);
}

void PartView::showPart (int p)
{
    part = jlimit (0, 15, p);
    const auto& q = proc.getSequence();
    int first = -1;
    for (int c = 0; c < (int) q.clips.size() && first < 0; ++c) if (q.clips[(size_t) c].part == part) first = c;
    clip = -1;
    if (first >= 0) showClip (first);
    else { steps.showClip (-1); fillClips(); setNotesMode (notesMode); }
}

void PartView::showClip (int c)
{
    const auto& q = proc.getSequence();
    if (c < 0 || c >= (int) q.clips.size()) return;
    clip = c;
    part = q.clips[(size_t) c].part;
    steps.showClip (c);
    if (notesMode) notes.showTarget (1000 + c);
    fillClips();
    setNotesMode (notesMode);
    lastSerial = proc.seqSerial.load();
}

void PartView::showTarget (int t)
{
    if (t >= 1000) { notes.showChooser (false); showClip (t - 1000); setNotesMode (true); return; }
    notes.showChooser (true);                        // a pattern or a track: the Edit box picks among them
    notes.showTarget (t);
    notesMode = true;
    stepsButton.setToggleState (false, dontSendNotification);
    rollButton.setToggleState (true, dontSendNotification);
    steps.setVisible (false);
    notes.setVisible (true);
    resized();
}

void PartView::refresh()
{
    if (proc.seqSerial.load() == lastSerial) return;
    lastSerial = proc.seqSerial.load();
    const auto& q = proc.getSequence();
    if (clip >= (int) q.clips.size() || (clip >= 0 && q.clips[(size_t) clip].part != part)) { clip = -1; showPart (part); return; }
    fillClips();
    steps.refresh();
    notes.refresh();
}

void PartView::tick()
{
    refresh();
    if (steps.isVisible()) steps.tick();
    if (notes.isVisible()) notes.tick();
}

void PartView::paint (Graphics& g) { g.fillAll (ui::panel); }

void PartView::resized()
{
    auto r = getLocalBounds();
    {
        auto top = r.removeFromTop (30);
        partL.setBounds (top.removeFromLeft (36));
        partBox.setBounds (top.removeFromLeft (200).reduced (0, 2));
        top.removeFromLeft (6);
        voiceBox.setBounds (top.removeFromLeft (200).reduced (0, 2));
        top.removeFromLeft (12);
        clipL.setBounds (top.removeFromLeft (34));
        clipBox.setBounds (top.removeFromLeft (jmin (280, jmax (160, top.getWidth() - 330))).reduced (0, 2));
        top.removeFromLeft (8);
        newClip.setBounds (top.removeFromLeft (100).reduced (0, 2));
        rollButton.setBounds (top.removeFromRight (100).reduced (0, 2));
        stepsButton.setBounds (top.removeFromRight (100).reduced (0, 2));
        top.removeFromRight (8);
        info.setBounds (top);
    }
    r.removeFromTop (4);
    steps.setBounds (r);
    notes.setBounds (r);
}

// ---------------------------------------------------------------- song view
SongView::SongView (EvenkeelProcessor& p) : proc (p), recordBar (p)
{
    setTitle ("Song");
    heading.setFont (ui::sans (14.0f, true));
    heading.setColour (Label::textColourId, ui::ink);
    info.setFont (ui::sans (12.5f));
    info.setMinimumHorizontalScale (1.0f);
    info.setText ({}, dontSendNotification);
    empty.setFont (ui::sans (14.0f));
    empty.setJustificationType (Justification::centred);
    empty.setText ("Open a disk, or choose File > New song, to record or play a song.", dontSendNotification);
    rowsView.setViewedComponent (&rowsHolder, false);
    rowsView.setScrollBarsShown (true, false);
    rowsView.setScrollBarThickness (10);
    rowsHolder.setTitle ("Tracks");
    for (Component* c : std::initializer_list<Component*> { &recordBar, &heading, &about, &info, &empty, &rowsView }) addAndMakeVisible (c);
    generate.setTooltip ("A whole arranged song in a genre, with this disk's voices and the FX set up (Cmd+G)");
    generate.onClick = [this] { if (onGenerate) onGenerate(); };
    addAndMakeVisible (generate);
    showBlocks.setTooltip ("The song as blocks: each part's row with its blocks and recorded notes, the sections along the top");
    showTracks.setTooltip ("The tracks: voices, mute, solo, edit");
    showBlocks.setClickingTogglesState (false);
    showBlocks.onClick = [this] { setView (0); };
    showTracks.onClick = [this] { setView (1); };
    showAuto.onClick = [this] { setView (2); };
    showAuto.setTooltip ("Controls drawn over the song: a part's volume, the macros, the FX buses' returns, sends and controls");
    addLane.setTooltip ("A new automation lane");
    addLane.onClick = [this] { automation.addLaneMenu (&addLane); };
    for (auto* b : { &showBlocks, &showTracks, &showAuto }) addAndMakeVisible (*b);
    addChildComponent (addLane);
    autoView.setViewedComponent (&automation, false);
    autoView.setScrollBarsShown (true, true);
    addChildComponent (autoView);
    gridView.setViewedComponent (&grid, false);
    gridView.setScrollBarsShown (true, true);
    addChildComponent (gridView);
    addChildComponent (partView);
    grid.onOpenClip = [this] (int c) { showClip (c); };
    showBlocks.setTooltip ("The whole song: the sections and every part's blocks");
    showTracks.setTooltip ("Pattern: one part on its own, its clips (patterns) edited on the step grid or in the piano roll");
    showTracks.setTitle ("Pattern view");
    rebuild();
}

SongView::~SongView() { rowsHolder.removeAllChildren(); }

void SongView::rebuild()
{
    rowsHolder.removeAllChildren();
    rows.clear();
    const bool has = proc.getDisk() != nullptr;
    for (Component* c : std::initializer_list<Component*> { &recordBar, &heading, &about, &info, &rowsView, &showBlocks, &showTracks }) c->setVisible (has);
    rowsView.setVisible (false);                      // (the part list's jobs moved to the Mixer and the Pattern view)
    gridView.setVisible (has && viewMode == 0);
    partView.setVisible (has && viewMode == 1);
    autoView.setVisible (has && viewMode == 2);
    addLane.setVisible (has && viewMode == 2);
    showAuto.setVisible (has);
    showBlocks.setToggleState (blocksShown, dontSendNotification);
    showTracks.setToggleState (! blocksShown, dontSendNotification);
    empty.setVisible (! has);
    if (has)
        for (int t = 0; t < 16; ++t)
            rowsHolder.addAndMakeVisible (rows.add (new TrackRow (proc, t, [this] (int tr)
            {
                if (tr == 15) { if (onShowPatterns) onShowPatterns(); }
                else if (onEditTrack) onEditTrack (tr);
            })));
    lastSeqSerial = -1;
    refresh();
    resized();
}

void SongView::refresh()
{
    lastSeqSerial = proc.seqSerial.load();
    {
        const String t = "Track n plays part n of the multi (Multi tab). Choose a different voice for a track here. Edit opens the track in the Pattern view. "
                         "Tracks on card or preset voices (not on the disk) are silent until you give them one.";
        const bool synthAll = proc.getDisk() != nullptr && proc.getDisk()->synthAll;
        info.setText (synthAll ? "Synth All file: no song (record one, or open the matching .T file)" : String(), dontSendNotification);
        about.setInfo (t, "tracks");
    }
    for (auto* r : rows) r->refresh();
    recordBar.refresh();
}

void SongView::setShowBlocks (bool b) { setView (b ? 0 : 1); }

void SongView::setView (int mode)
{
    viewMode = mode;
    blocksShown = mode == 0;
    const bool has = proc.getDisk() != nullptr;
    showBlocks.setToggleState (mode == 0, dontSendNotification);
    showTracks.setToggleState (mode == 1, dontSendNotification);
    showAuto.setToggleState (mode == 2, dontSendNotification);
    gridView.setVisible (mode == 0 && has);
    partView.setVisible (mode == 1 && has);
    autoView.setVisible (mode == 2 && has);
    addLane.setVisible (mode == 2 && has);
    rowsView.setVisible (false);
    if (mode == 0) grid.refresh();
    else if (mode == 1) partView.refresh();
    else automation.refresh();
    resized();
}

void SongView::tick (bool reduceMotion)
{
    if (proc.seqSerial.load() != lastSeqSerial && viewMode == 0) grid.refresh();
    if (proc.seqSerial.load() != lastSeqSerial && viewMode == 2) { automation.refresh(); resized(); }
    if (viewMode == 0) grid.tick();
    else if (viewMode == 1) partView.tick();
    else automation.tick();
    if (proc.seqSerial.load() != lastSeqSerial) refresh();
    for (auto* r : rows)
    {
        r->reduceMotion = reduceMotion;
        r->setActivity (proc.trackActivity[(size_t) r->track].load());
    }
}

void SongView::resized()
{
    auto r = getLocalBounds().reduced (16, 12);
    empty.setBounds (r);
    recordBar.setBounds (r.removeFromTop (recordBar.heightFor (r.getWidth())));
    r.removeFromTop (8);
    {
        auto hr = r.removeFromTop (24);
        heading.setBounds (hr.removeFromLeft ((int) GlyphArrangement::getStringWidth (heading.getFont(), heading.getText()) + 18));
        about.setBounds (hr.removeFromLeft (ui::InfoButton::size).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
        generate.setBounds (hr.removeFromRight (150).expanded (0, 2));
        hr.removeFromRight (16);
        showAuto.setBounds (hr.removeFromRight (100).expanded (0, 2));
        showTracks.setBounds (hr.removeFromRight (78).expanded (0, 2));
        showBlocks.setBounds (hr.removeFromRight (70).expanded (0, 2));
        hr.removeFromRight (12);
        addLane.setBounds (hr.removeFromRight (110).expanded (0, 2));
    }
    info.setBounds (r.removeFromBottom (info.getText().isEmpty() ? 0 : 22));
    r.removeFromBottom (4);
    rowsView.setBounds (r);
    gridView.setBounds (r);
    partView.setBounds (r);
    autoView.setBounds (r);
    automation.refresh();
    automation.setSize (jmax (r.getWidth() - 12, grid.widthFor (14)), jmax (r.getHeight() - 12, automation.heightFor()));
    grid.refresh();
    grid.setSize (jmax (r.getWidth() - 12, grid.widthFor (14)), SongGrid::kTop + 17 * SongGrid::kRowH + 8);
    grid.setExplicitFocusOrder (1);
    const int rowH = 36, w = rowsView.getWidth() - rowsView.getScrollBarThickness();
    rowsHolder.setSize (w, rows.size() * rowH);
    for (int i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, i * rowH, w, rowH);
}

void SongView::paint (Graphics& g) { g.fillAll (ui::panel); }
