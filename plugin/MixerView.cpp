// SPDX-License-Identifier: AGPL-3.0-or-later
#include "MixerView.h"
#include "LiveControls.h"
#include "SeqViews.h"
#include "LiveControls.h"

using namespace juce;

namespace {
constexpr int kRowH = 34;
// column widths: number, voice, volume, pan, mute + solo, the six FX sends, meter
constexpr int kNum = 30, kVoice = 220, kVol = 160, kPan = 140, kMS = 74, kComp = 60, kSend = 46, kMeter = 70;
String chainOf (EvenkeelProcessor& p, int b)
{
    StringArray s;
    for (int sl = 0; sl < evk::kFxSlots; ++sl)
        if (const int t = p.fxSlotType (b, sl); t != evk::FxNone) s.add (evk::fxTypeName (t));
    return (s.isEmpty() ? String ("empty") : s.joinIntoString (" > "))
           + (p.fxIsInsert (b) ? "; insert: what's sent leaves the dry mix and plays only through it" : "");
}
void styleBar (Slider& s, const String& title, double dbl)
{
    s.setTitle (title);
    s.setTextBoxStyle (Slider::TextBoxRight, false, 52, 20);
    s.setDoubleClickReturnValue (true, dbl);
}
}

// ---------------------------------------------------------------- a part's channel compressor, in a call-out
ChannelCompPanel::ChannelCompPanel (EvenkeelProcessor& p, int part) : proc (p), part (part)
{
    const String id = "pc" + String (part + 1);
    const auto* pt = &proc.getPart (part);
    heading.setText ("Part " + String (part + 1) + (pt->voice != nullptr ? ": " + String (pt->voice->name).trim() : String()) + " compressor", dontSendNotification);
    heading.setFont (ui::sans (14.0f, true));
    on.setButtonText ("On");
    onA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, id + "On", on);
    keyL.setText ("Listens to", dontSendNotification);
    keyFL.setText ("Hears", dontSendNotification);
    for (auto* l : { &keyL, &keyFL }) { l->setFont (ui::sans (12.0f)); l->setColour (Label::textColourId, ui::muted); }
    if (auto* kp = dynamic_cast<AudioParameterChoice*> (proc.params.getParameter (id + "Key")))
        for (int i = 0; i < kp->choices.size(); ++i)
        {
            String n = kp->choices[i];
            if (i == 0) n = "Itself";
            else if (const auto* v = proc.getPart (i - 1).voice) n << ": " << String (v->name).trim();
            key.addItem (n, i + 1);
        }
    keyFilter.addItemList ({ "All of it", "Its lows (a kick)", "Its highs" }, 1);
    key.setTitle ("What it listens to: itself, or another part (a sidechain)");
    keyFilter.setTitle ("What it hears of what it listens to");
    keyA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, id + "Key", key);
    keyFA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, id + "KeyF", keyFilter);
    const char* names[5] = { "Threshold", "Ratio", "Attack", "Release", "Makeup" };
    const char* ids[5] = { "Thresh", "Ratio", "Attack", "Release", "Makeup" };
    for (int i = 0; i < 5; ++i)
    {
        auto& k = knobs[(size_t) i];
        k.s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        k.s.setTextBoxStyle (Slider::TextBoxBelow, false, 64, 16);
        k.s.setTitle (String (names[i]) + ", part " + String (part + 1) + " compressor");
        k.a = live::attach (proc.params, id + ids[i], k.s);
        k.l.setText (names[i], dontSendNotification);
        k.l.setFont (ui::sans (11.0f));
        k.l.setColour (Label::textColourId, ui::muted);
        k.l.setJustificationType (Justification::centred);
        addAndMakeVisible (k.s); addAndMakeVisible (k.l);
    }
    grL.setFont (ui::mono (11.0f));
    grL.setJustificationType (Justification::centredRight);
    note.setFont (ui::sans (11.5f));
    note.setColour (Label::textColourId, ui::muted);
    note.setText ("A sidechain: set Listens to the drums and Hears their lows, and this part ducks under every kick.", dontSendNotification);
    for (Component* c : std::initializer_list<Component*> { &heading, &on, &keyL, &key, &keyFL, &keyFilter, &grL, &note }) addAndMakeVisible (c);
    setSize (420, 250);
    startTimerHz (20);
}

void ChannelCompPanel::timerCallback()
{
    const float g = proc.channelCompReduction (part);
    gr = g > gr ? g : gr * 0.8f + g * 0.2f;
    grL.setText (on.getToggleState() ? "-" + String (gr, 1) + " dB" : String ("off"), dontSendNotification);
    repaint (grArea.expanded (2));
}

void ChannelCompPanel::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    g.setColour (ui::chassis);
    g.fillRect (grArea);
    if (on.getToggleState() && gr > 0.05f)
    {
        const float w = (float) grArea.getWidth() * jlimit (0.0f, 1.0f, gr / 20.0f);
        g.setColour (ui::acc);
        g.fillRect (Rectangle<float> ((float) grArea.getRight() - w, (float) grArea.getY(), w, (float) grArea.getHeight()));
    }
}

void ChannelCompPanel::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    auto top = r.removeFromTop (24);
    heading.setBounds (top.removeFromLeft (top.getWidth() - 60));
    on.setBounds (top);
    r.removeFromTop (6);
    { auto row = r.removeFromTop (24); keyL.setBounds (row.removeFromLeft (76)); key.setBounds (row.removeFromLeft (200)); row.removeFromLeft (6); keyFL.setBounds (row.removeFromLeft (44)); keyFilter.setBounds (row); }
    r.removeFromTop (8);
    { auto row = r.removeFromTop (14); grL.setBounds (row.removeFromRight (70)); grArea = row.reduced (0, 3); }
    r.removeFromTop (4);
    auto kn = r.removeFromTop (92);
    const int w = kn.getWidth() / 5;
    for (int i = 0; i < 5; ++i)
    {
        auto c = kn.removeFromLeft (w);
        knobs[(size_t) i].l.setBounds (c.removeFromTop (14));
        knobs[(size_t) i].s.setBounds (c.reduced (4, 0));
    }
    note.setBounds (r);
}

void ChannelCompPanel::show (EvenkeelProcessor& p, int part, Component* near)
{
    if (near == nullptr) return;
    auto* top = near->getTopLevelComponent();
    CallOutBox::launchAsynchronously (std::make_unique<ChannelCompPanel> (p, part), top->getLocalArea (near, near->getLocalBounds()), top);
}

void MixerView::Meter::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2, 9);
    g.setColour (ui::line);
    g.drawRoundedRectangle (r, 3, 1);
    const float v = jlimit (0.0f, 1.0f, std::sqrt (level * 1.6f));
    g.setColour (level > 0.9f ? Colour (0xffe06c5f) : ui::signal.withAlpha (0.85f));
    g.fillRoundedRectangle (r.withWidth (r.getWidth() * v).reduced (1.5f), 2);
}

MixerView::Row::Row (MixerView& o, int p) : mv (o), part (p)
{
    auto& pr = mv.proc;
    num.setText (part < 0 ? String ("Kbd") : String (part + 1), dontSendNotification);
    num.setFont (ui::mono (13.0f));
    num.setColour (Label::textColourId, ui::muted);
    num.setAccessible (false);
    addAndMakeVisible (num);
    const String who = part < 0 ? String ("the keyboard") : "part " + String (part + 1);
    if (part >= 0)
    {
        voice.setTitle ("Voice of " + who);
        voice.onChange = [this] {
            const int id = voice.getSelectedId();
            if (id > 0) mv.proc.setPartVoice (part, sequi::voiceForId (id));
        };
        addAndMakeVisible (voice);
        auto bind = [&] (Slider& s, const char* field, const String& t, double dbl) -> std::unique_ptr<SA> {
            const int i = evk::findParam ("m" + std::to_string (part + 1) + field);
            if (i < 0) return {};
            styleBar (s, t + ", " + who, dbl);
            addAndMakeVisible (s);
            return live::attach (pr.params, EvenkeelProcessor::paramId (evk::allParams()[(size_t) i]), s);
        };
        volA = bind (vol, "Vol", "Volume", 100);
        panA = bind (pan, "Pan", "Pan", 32);
        pan.setTooltip ("The part's static pan; at its far end, \"Voice\" leaves the voice's own pan");
        mute.setTitle ("Mute " + who); solo.setTitle ("Solo " + who);
        mute.setTooltip ("Mute this part (the song tracks playing it, and live MIDI on its channel)");
        solo.setTooltip ("Solo this part");
        auto toggle = [this] (bool isSolo) {
            auto& arr = isSolo ? mv.proc.trackSolo : mv.proc.trackMute;
            const bool on = (isSolo ? solo : mute).getToggleState();
            arr[(size_t) part].store (on);
            if (part != 15 && (mv.proc.getSequence().channel[15] & 15) == part) arr[15].store (on);   // the patterns, when they share it
        };
        mute.onClick = [toggle] { toggle (false); };
        solo.onClick = [toggle] { toggle (true); };
        addAndMakeVisible (mute);
        comp.setTitle ("Compressor, " + who);
        comp.setTooltip ("This part's own compressor, before its volume and sends: evens it out, or ducks it under another part (a sidechain)");
        comp.setClickingTogglesState (false);
        comp.setColour (TextButton::buttonOnColourId, ui::acc);
        comp.onClick = [this] { ChannelCompPanel::show (mv.proc, part, &comp); };
        addAndMakeVisible (comp);
        addAndMakeVisible (solo);
        addAndMakeVisible (meter);
    }
    else
    {
        note.setFont (ui::sans (12.5f));
        note.setColour (Label::textColourId, ui::ink);
        note.setMinimumHorizontalScale (0.8f);
        addAndMakeVisible (note);
    }
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        auto& sd = sends[(size_t) b];
        sd.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        sd.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        sd.setPopupDisplayEnabled (true, true, nullptr, 1500);
        sd.setTitle ("FX " + String (b + 1) + " send, " + who);
        sd.setDoubleClickReturnValue (true, 0.0);
        sd.setColour (Slider::rotarySliderFillColourId, ui::acc);
        sendA[(size_t) b] = live::attach (pr.params, EvenkeelProcessor::fxSendId (b, part), sd);
        sd.textFromValueFunction = [b] (double v) { return "FX " + String (b + 1) + ": " + String (roundToInt (v * 100)) + "%"; };
        addAndMakeVisible (sd);
    }
}

void MixerView::Row::refresh()
{
    auto& pr = mv.proc;
    if (part < 0)
    {
        const auto* d = pr.getDisk();
        const int k = pr.getVoiceIndex();
        const int a = pr.getAuditionIndex();
        note.setText (a >= 0 ? "Plays " + pr.bankVoiceName (pr.getAuditionBank(), a) + " (from " + EvenkeelProcessor::bankName (pr.getAuditionBank()) + ")"
                      : d != nullptr && k >= 0 ? "Plays " + String (d->voices[(size_t) k].name).trim() + " (the selected voice)"
                                               : String ("The selected voice"), dontSendNotification);
        return;
    }
    if (! voice.isPopupActive()) sequi::fillPartVoices (voice, pr, part);
    const bool plays = pr.getPart (part).status == evk::PartRack::Status::Playable;
    num.setColour (Label::textColourId, plays ? ui::ink : ui::muted);
    String tip = "Part " + String (part + 1);
    if (part < 15) tip << ": song track " << (part + 1);
    if ((pr.getSequence().channel[15] & 15) == part) tip << (part < 15 ? " and the patterns" : ": the patterns");
    num.setTooltip (tip);
    mute.setToggleState (pr.trackMute[(size_t) part].load(), dontSendNotification);
    solo.setToggleState (pr.trackSolo[(size_t) part].load(), dontSendNotification);
}

void MixerView::Row::resized()
{
    auto r = getLocalBounds().reduced (6, 0);
    num.setBounds (r.removeFromLeft (kNum));
    if (part < 0) note.setBounds (r.removeFromLeft (kVoice + kVol + kPan + kMS + kComp + 12));
    else
    {
        voice.setBounds (r.removeFromLeft (kVoice).reduced (2, 5));
        r.removeFromLeft (4);
        vol.setBounds (r.removeFromLeft (kVol).reduced (2, 6));
        pan.setBounds (r.removeFromLeft (kPan).reduced (2, 6));
        auto ms = r.removeFromLeft (kMS);
        mute.setBounds (ms.removeFromLeft (kMS / 2));
        solo.setBounds (ms);
        comp.setBounds (r.removeFromLeft (kComp).reduced (2, 6));
        r.removeFromLeft (8);
    }
    for (auto& sd : sends) sd.setBounds (r.removeFromLeft (kSend).reduced (6, 1));
    if (part >= 0) meter.setBounds (r.removeFromLeft (kMeter));
}

void MixerView::Row::paint (Graphics& g)
{
    g.setColour (part < 0 ? ui::panel2.brighter (0.06f) : ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0, 2), 6.0f);
}

MixerView::MixerView (EvenkeelProcessor& p) : proc (p)
{
    title.setText ("Mixer", dontSendNotification);
    title.setFont (ui::sans (20.0f, true));
    addAndMakeVisible (title);
    masterView.setViewedComponent (&master, false);
    masterView.setScrollBarsShown (true, false);
    addAndMakeVisible (masterView);
    help.setText ("Every part on one page: part n plays song track n (and the patterns play on their own channel's part). "
                  "Volume and pan are the multi's; the six knobs send into the FX buses (FX tab), whose returns are at the bottom.", dontSendNotification);
    help.setFont (ui::sans (13.0f));
    help.setColour (Label::textColourId, ui::muted);
    help.setMinimumHorizontalScale (1.0f);
    help.setJustificationType (Justification::topLeft);
    addAndMakeVisible (help);
    const char* h[5] = { "Voice", "Volume", "Pan", "Mute  Solo   Compressor", "Level" };
    for (int i = 0; i < 5; ++i)
    {
        heads[i].setText (h[i], dontSendNotification);
        heads[i].setFont (ui::sans (12.0f, true));
        heads[i].setColour (Label::textColourId, ui::muted);
        heads[i].setAccessible (false);
        addAndMakeVisible (heads[i]);
    }
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        auto& l = sendHeads[(size_t) b];
        l.setText ("FX" + String (b + 1), dontSendNotification);
        l.setFont (ui::sans (12.0f, true));
        l.setColour (Label::textColourId, ui::muted);
        l.setJustificationType (Justification::centred);
        l.setAccessible (false);
        addAndMakeVisible (l);
    }
    for (int c = -1; c < 16; ++c) holder.addAndMakeVisible (rows.add (new Row (*this, c)));
    view.setViewedComponent (&holder, false);
    view.setScrollBarsShown (true, false);
    view.onMove = [this] { placeHeads(); };
    addAndMakeVisible (view);

    retH.setFont (ui::sans (13.0f, true));
    retH.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (retH);
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        retL[(size_t) b].setText ("FX " + String (b + 1), dontSendNotification);
        retL[(size_t) b].setFont (ui::sans (12.0f, true));
        retL[(size_t) b].setColour (Label::textColourId, ui::ink);
        retL[(size_t) b].setAccessible (false);
        addAndMakeVisible (retL[(size_t) b]);
        auto& rs = rets[(size_t) b];
        rs.setSliderStyle (Slider::LinearHorizontal);
        styleBar (rs, "FX " + String (b + 1) + " return", b == 0 ? 0.6 : 0.5);
        rs.setTextBoxStyle (Slider::TextBoxRight, false, 40, 18);
        rs.setColour (Slider::thumbColourId, ui::signal);
        retA[(size_t) b] = live::attach (proc.params, EvenkeelProcessor::fxId (b, "ret"), rs);
        rs.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
        rs.updateText();
        addAndMakeVisible (rs);
    }
    toFx.onClick = [this] { if (onShowFx) onShowFx(); };
    toFx.setTooltip ("The six buses' effects: Space, Echo, Chorus, Flanger, Phaser, up to three in a row per bus");
    setAll.setTooltip ("Set every send into one bus at once");
    setAll.onClick = [this]
    {
        PopupMenu m;
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            PopupMenu sub;
            for (int v : { 0, 25, 50, 75, 100 }) sub.addItem (1 + b * 1000 + v, String (v) + "%");
            m.addSubMenu ("Every send into FX " + String (b + 1) + "  (" + chainOf (proc, b) + ")", sub);
        }
        SafePointer<MixerView> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&setAll), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            const int bus = (r - 1) / 1000;
            const float v = (float) ((r - 1) % 1000) / 100.0f;
            safe->proc.fxEdit ("Every send into FX " + String (bus + 1), [&] {
                for (int c = -1; c < 16; ++c)
                    if (auto* prm = safe->proc.params.getParameter (EvenkeelProcessor::fxSendId (bus, c)))
                    { prm->beginChangeGesture(); prm->setValueNotifyingHost (v); prm->endChangeGesture(); }
            });
        });
    };
    for (auto* b : { &toFx, &setAll }) addAndMakeVisible (*b);

    refresh();
    startTimerHz (20);
}

MixerView::~MixerView() { stopTimer(); }

void MixerView::refresh()
{
    for (auto* r : rows) r->refresh();
}

void MixerView::timerCallback()
{
    int key = proc.getSequence().channel[15] * 7919 + proc.getVoiceIndex() * 31 + proc.getMultiIndex();
    for (int c = 0; c < 16; ++c)
        key = key * 31 + proc.getPart (c).voiceIndex * 7 + (int) proc.getPart (c).status
              + (proc.trackMute[(size_t) c].load() ? 3 : 0) + (proc.trackSolo[(size_t) c].load() ? 5 : 0);
    if (key != seen && isShowing()) { seen = key; refresh(); }
    for (auto* r : rows)
        if (r->part >= 0)
        {
            const bool on = proc.params.getRawParameterValue ("pc" + String (r->part + 1) + "On")->load() > 0.5f;
            if (r->comp.getToggleState() != on) r->comp.setToggleState (on, dontSendNotification);
            const float gr = proc.channelCompReduction (r->part);
            const String t = on ? (gr > 0.1f ? "-" + String (gr, 1) : String ("On")) : String ("Comp");
            if (r->comp.getButtonText() != t) r->comp.setButtonText (t);
        }
    unsigned chains = 0;
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        for (int sl = 0; sl < evk::kFxSlots; ++sl) chains = chains * 7u + (unsigned) proc.fxSlotType (b, sl);
        chains = chains * 2u + (proc.fxIsInsert (b) ? 1u : 0u);
    }
    if ((int) chains != seenChains)
    {
        seenChains = (int) chains;
        for (int b = 0; b < evk::kFxBuses; ++b)
        {
            const String c = chainOf (proc, b);
            sendHeads[(size_t) b].setTooltip ("FX " + String (b + 1) + ": " + c);
            sendHeads[(size_t) b].setText (proc.fxIsInsert (b) ? "FX" + String (b + 1) + "i" : "FX" + String (b + 1), dontSendNotification);
            sendHeads[(size_t) b].setColour (Label::textColourId, proc.fxIsInsert (b) ? ui::acc : ui::muted);
            retL[(size_t) b].setTooltip ("FX " + String (b + 1) + ": " + c);
            for (auto* r : rows) r->sends[(size_t) b].setTooltip ("Send into FX " + String (b + 1) + " (" + c + ")");
        }
    }
    if (isShowing())
        for (int c = 0; c < 16; ++c) { const float pk = proc.takePartPeak (c); rows[c + 1]->meter.set (proc.reduceMotion ? 0.0f : pk); }
}

void MixerView::paint (Graphics& g) { g.fillAll (ui::panel); }

void MixerView::resized()
{
    auto r = getLocalBounds().reduced (16, 10);
    title.setBounds (r.removeFromTop (30));
    help.setBounds (r.removeFromTop (36));
    masterView.setBounds (r.removeFromRight (jmin (340, r.getWidth() / 3)));   // the master, down the right
    master.setSize (masterView.getWidth() - (master.preferredHeight() > masterView.getHeight() ? masterView.getScrollBarThickness() : 0),
                    jmax (masterView.getHeight(), master.preferredHeight()));
    r.removeFromRight (12);
    // the returns along the bottom: one row, or two when the window is narrow
    {
        const bool twoRows = r.getWidth() < 1000;
        auto b = r.removeFromBottom (twoRows ? 72 : 40).reduced (0, 4);
        if (twoRows)                                     // the two buttons stacked at the right
        {
            auto btn = b.removeFromRight (130);
            toFx.setBounds (btn.removeFromTop (btn.getHeight() / 2).reduced (0, 2));
            setAll.setBounds (btn.reduced (0, 2));
            b.removeFromRight (12);
        }
        auto first = twoRows ? b.removeFromTop (32) : b;
        retH.setBounds (first.removeFromLeft (64));
        if (! twoRows)
        {
            setAll.setBounds (first.removeFromRight (130).reduced (0, 2));
            first.removeFromRight (8);
            toFx.setBounds (first.removeFromRight (90).reduced (0, 2));
            first.removeFromRight (12);
        }
        if (twoRows) b = b.withTrimmedLeft (64);
        auto row = first;                                // (one row: what is left of it after the heading and the buttons)
        const int perRow = twoRows ? 3 : evk::kFxBuses;
        int w = row.getWidth() / perRow;
        for (int k = 0; k < evk::kFxBuses; ++k)
        {
            if (twoRows && k == 3) { row = b; w = row.getWidth() / perRow; }
            auto c = row.removeFromLeft (w).withTrimmedRight (8);
            retL[(size_t) k].setBounds (c.removeFromLeft (38));
            rets[(size_t) k].setBounds (c.reduced (0, 4));
        }
        r.removeFromBottom (6);
    }
    const int totalW = 12 + kNum + kVoice + 4 + kVol + kPan + kMS + kComp + 8 + evk::kFxBuses * kSend + kMeter;
    headArea = r.removeFromTop (20);
    view.setBounds (r);
    const int w = jmax (totalW, view.getWidth() - view.getScrollBarThickness());
    holder.setSize (w, kRowH * rows.size() + 6);
    int y = 0;
    for (auto* row : rows) { row->setBounds (0, y, w, kRowH); y += kRowH + (row->part < 0 ? 6 : 0); }
    holder.setSize (w, y);
    view.setScrollBarsShown (true, totalW > view.getWidth());
    placeHeads();
}

void MixerView::placeHeads()
{
    // the column heads follow the rows when they scroll sideways
    auto h = juce::Rectangle<int> (headArea.getX() + 6 + kNum - view.getViewPositionX(), headArea.getY(), 4000, headArea.getHeight());
    const int w[4] = { kVoice + 4, kVol, kPan, kMS + kComp + 8 };
    for (int i = 0; i < 4; ++i) heads[i].setBounds (h.removeFromLeft (w[i]));
    for (auto& l : sendHeads) l.setBounds (h.removeFromLeft (kSend));
    heads[4].setBounds (h.removeFromLeft (kMeter));
    for (auto& l : heads) l.setVisible (l.getRight() <= headArea.getRight() + 4 && l.getX() >= headArea.getX());
    for (auto& l : sendHeads) l.setVisible (l.getRight() <= headArea.getRight() + 4 && l.getX() >= headArea.getX());
}
