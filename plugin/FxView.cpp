// SPDX-License-Identifier: AGPL-3.0-or-later
#include "FxView.h"
#include "LiveControls.h"

using namespace juce;

namespace {
constexpr int kColMin = 178, kSlotH = 104;
void styleSmall (Label& l, bool bold = false, Colour c = ui::muted)
{
    l.setFont (ui::sans (11.5f, bold));
    l.setColour (Label::textColourId, c);
    l.setJustificationType (Justification::centred);
    l.setMinimumHorizontalScale (0.5f);
    l.setAccessible (false);
}
String busName (int b) { return "FX " + String (b + 1); }
// the bus's effects in a few words: "Space > Echo"
String chainName (EvenkeelProcessor& p, int b)
{
    StringArray s;
    for (int sl = 0; sl < evk::kFxSlots; ++sl)
        if (const int t = p.fxSlotType (b, sl); t != evk::FxNone) s.add (evk::fxTypeName (t));
    return s.isEmpty() ? String ("empty") : s.joinIntoString (" > ");
}
}

// ---------------------------------------------------------------- one control as a knob
void FxView::bindValue (ValueKnob& k, int bus, int slot, int index, bool withText)
{
    k.att.reset();
    const int type = proc.fxSlotType (bus, slot);
    const auto& d = evk::fxParams (type);
    const String sn = busName (bus) + " slot " + String (slot + 1) + " ";
    if (index == 20)
    {
        k.att = live::attach (proc.params, EvenkeelProcessor::fxSlotId (bus, slot, "mix"), k.s);
        k.s.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "% wet"; };
        k.name.setText ("Mix", dontSendNotification);
        k.s.setTitle (sn + "mix");
        k.s.setTooltip ("How much of this slot's effect you hear, against what came into it: 100% is all effect "
                        "(right for a reverb or delay on a send), around 50% for chorus, flanger and phaser.");
        k.s.setDoubleClickReturnValue (true, evk::fxTypeDefaultMix (type, proc.fxIsInsert (bus)));
        k.s.setColour (Slider::rotarySliderFillColourId, ui::signal);
    }
    else if (index >= 0 && index < (int) d.size())
    {
        const auto& pd = d[(size_t) index];
        k.att = live::attach (proc.params, EvenkeelProcessor::fxValueId (bus, slot, index), k.s);
        k.s.textFromValueFunction = [pd] (double v) { return String (evk::fxValueText (pd, evk::fxToValue (pd, (float) v))); };
        k.name.setText (pd.name, dontSendNotification);
        k.s.setTitle (sn + evk::fxTypeName (type) + " " + String (pd.name));
        k.s.setTooltip (String (pd.name) + ": " + String (pd.tip));
        k.s.setDoubleClickReturnValue (true, evk::fxToNorm (pd, pd.def));
        k.s.setColour (Slider::rotarySliderFillColourId, ui::acc);
    }
    k.s.updateText();
    k.s.setVisible (k.att != nullptr);
    k.name.setVisible (k.att != nullptr);
    if (withText) k.s.setTextBoxStyle (Slider::TextBoxBelow, false, 78, 18);
    else k.s.setPopupDisplayEnabled (true, true, nullptr, 1500);
}

// ---------------------------------------------------------------- a slot: its effect, three main controls and its mix
FxView::Slot::Slot (FxView& o, int b, int s) : v (o), bus (b), slot (s)
{
    for (int t = 0; t < evk::FxNumTypes; ++t) type.addItem (evk::fxTypeName (t), t + 1);
    type.setTitle (busName (bus) + " slot " + String (slot + 1) + " effect");
    type.setTooltip ("This slot's effect. Changing it starts the effect from its default settings; Edit has the presets.");
    type.onChange = [this]
    {
        const int t = type.getSelectedId() - 1;
        if (t < 0 || t == v.proc.fxSlotType (bus, slot)) return;
        // chorus, flanger or phaser into a bus that has nothing else and nothing sent yet: make it an insert, where they
        // sound as strong as a pedal (on a send they're only added to the dry, so the sweep is shallow)
        if (evk::fxIsModulation (t) && ! v.proc.fxIsInsert (bus))
        {
            bool alone = true;
            for (int o = 0; o < evk::kFxSlots; ++o) alone = alone && (o == slot || v.proc.fxSlotType (bus, o) == evk::FxNone);
            for (int c = -1; c < 16; ++c)
                alone = alone && v.proc.params.getRawParameterValue (EvenkeelProcessor::fxSendId (bus, c))->load() < 0.001f;
            if (alone)
            {
                v.proc.fxEdit ("FX " + String (bus + 1) + " slot " + String (slot + 1) + ": " + evk::fxTypeName (t),
                               [&] { v.proc.setFxInsert (bus, true); v.proc.setFxSlotType (bus, slot, t); });
                sync();
                return;
            }
        }
        v.proc.setFxSlotType (bus, slot, t);
        sync();
    };
    addAndMakeVisible (type);
    edit.setTooltip ("Every control of this slot's effect, and its presets");
    edit.setTitle ("Edit " + busName (bus) + " slot " + String (slot + 1));
    edit.onClick = [this] { v.openEditor (bus, slot); };
    addAndMakeVisible (edit);
    for (auto& k : knobs)
    {
        styleSmall (k.name);
        addChildComponent (k.s);
        addChildComponent (k.name);
    }
    sync();
}

void FxView::Slot::sync()
{
    const int t = v.proc.fxSlotType (bus, slot);
    if (! type.isPopupActive()) type.setSelectedId (t + 1, dontSendNotification);
    if (t == shownType) return;
    shownType = t;
    const auto main = evk::fxMainParams (t);
    for (int k = 0; k < 3; ++k) v.bindValue (knobs[(size_t) k], bus, slot, main[(size_t) k], false);
    if (t == evk::FxNone) { knobs[3].att.reset(); knobs[3].s.setVisible (false); knobs[3].name.setVisible (false); }
    else v.bindValue (knobs[3], bus, slot, 20, false);
    edit.setEnabled (true);
    repaint();
}

void FxView::Slot::resized()
{
    auto r = getLocalBounds().reduced (6, 5);
    auto top = r.removeFromTop (24);
    edit.setBounds (top.removeFromRight (44));
    top.removeFromRight (4);
    type.setBounds (top);
    r.removeFromTop (4);
    const int w = r.getWidth() / 4;
    for (auto& k : knobs)
    {
        auto c = r.removeFromLeft (w);
        k.name.setBounds (c.removeFromBottom (15));
        k.s.setBounds (c.reduced (1, 0));
    }
}

void FxView::Slot::paint (Graphics& g)
{
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1), 6);
    if (shownType == evk::FxNone)
    {
        g.setColour (ui::muted);
        g.setFont (ui::sans (12.0f));
        g.drawText ("(empty: passes through)", getLocalBounds().withTrimmedTop (34).reduced (8, 0), Justification::centred);
    }
}

// ---------------------------------------------------------------- a bus column
void FxView::Meter::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1, 1);
    g.setColour (ui::line);
    g.drawRoundedRectangle (r, 2, 1);
    g.setColour (ui::signal.withAlpha (0.85f));
    g.fillRoundedRectangle (r.withWidth (r.getWidth() * jlimit (0.0f, 1.0f, std::sqrt (level * 1.6f))).reduced (1.5f), 2);
}

FxView::Bus::Bus (FxView& o, int b) : v (o), bus (b)
{
    name.setText (busName (bus), dontSendNotification);
    name.setFont (ui::sans (16.0f, true));
    name.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (name);
    addAndMakeVisible (meter);
    meter.setTitle (busName (bus) + " level");
    mute.setTitle ("Mute " + busName (bus));
    mute.setTooltip ("Silence this bus's return (what it feeds into another bus keeps going)");
    muteA = std::make_unique<BA> (v.proc.params, EvenkeelProcessor::fxId (bus, "mute"), mute);
    addAndMakeVisible (mute);
    insert.setTitle (busName (bus) + " insert");
    insert.setTooltip ("Insert: what's sent here leaves the dry mix and plays only through this bus, so a send at 100% runs "
                       "the part entirely through its effects (the way a pedal does). Chorus, flanger and phaser need this to sound "
                       "strong. Off (a send bus): the bus's effect is added on top of the dry sound, right for reverb and delay.");
    insert.onClick = [this] { v.proc.setFxInsert (bus, insert.getToggleState()); sync(); };
    addAndMakeVisible (insert);
    note.setFont (ui::sans (11.5f));
    note.setColour (Label::textColourId, ui::muted);
    note.setJustificationType (Justification::topLeft);
    note.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (note);
    for (int s = 0; s < evk::kFxSlots; ++s) addAndMakeVisible (slots.add (new Slot (v, bus, s)));
    for (auto* l : { &retL, &intoL })
    {
        l->setFont (ui::sans (12.0f, true));
        l->setColour (Label::textColourId, ui::ink);
        l->setAccessible (false);
        addAndMakeVisible (*l);
    }
    ret.setTitle (busName (bus) + " return");
    ret.setTooltip ("How loud this bus comes back into the mix (onto output 1)");
    ret.setTextBoxStyle (Slider::TextBoxRight, false, 44, 18);
    ret.setColour (Slider::thumbColourId, ui::signal);
    retA = live::attach (v.proc.params, EvenkeelProcessor::fxId (bus, "ret"), ret);
    ret.textFromValueFunction = [] (double x) { return String (roundToInt (x * 100)) + "%"; };
    ret.updateText();
    addAndMakeVisible (ret);
    into.setTitle (busName (bus) + " feeds into");
    into.setTooltip ("Send this bus's output on into another bus too (an echo into a reverb, say). "
                     "A bus can't feed one that feeds it back, so the choices that would make a loop are greyed out.");
    into.addItem ("(no other bus)", 1);
    for (int k = 0; k < evk::kFxBuses; ++k) into.addItem (busName (k), k + 2);
    into.onChange = [this]
    {
        const int to = into.getSelectedId() - 2;
        if (to == v.proc.fxInto (bus)) return;
        if (! v.proc.fxIntoAllowed (bus, to)) { sync(); return; }
        if (auto* p = v.proc.params.getParameter (EvenkeelProcessor::fxId (bus, "into")))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (to + 1)));
            p->endChangeGesture();
        }
    };
    addAndMakeVisible (into);
    intoAmt.setTitle (busName (bus) + " amount into the other bus");
    intoAmt.setTooltip ("How much of this bus goes on into the bus chosen beside Into");
    intoAmt.setTextBoxStyle (Slider::TextBoxRight, false, 44, 18);
    intoAmtA = live::attach (v.proc.params, EvenkeelProcessor::fxId (bus, "intoAmt"), intoAmt);
    intoAmt.textFromValueFunction = [] (double x) { return String (roundToInt (x * 100)) + "%"; };
    intoAmt.updateText();
    addAndMakeVisible (intoAmt);
    sync();
}

void FxView::Bus::sync()
{
    for (auto* s : slots) s->sync();
    auto& p = v.proc;
    const int to = p.fxInto (bus);
    if (! into.isPopupActive())
    {
        into.setSelectedId (to + 2, dontSendNotification);
        for (int k = 0; k < evk::kFxBuses; ++k) into.setItemEnabled (k + 2, k == to || p.fxIntoAllowed (bus, k));
    }
    intoAmt.setEnabled (to >= 0);

    // what reaches this bus: a warning when nothing does (item: silent sends)
    int sends = 0;
    for (int c = -1; c < 16; ++c)
        if (p.params.getRawParameterValue (EvenkeelProcessor::fxSendId (bus, c))->load() > 0.001f) ++sends;
    StringArray fedBy;
    for (int f = 0; f < evk::kFxBuses; ++f)
        if (f != bus && p.fxInto (f) == bus) fedBy.add (busName (f));
    bool moved = false;
    for (auto& rt : p.fxRoutes)
        if (rt.source.load() >= 0 && rt.target.load() == EvenkeelProcessor::fxTarget (bus, 91)) moved = true;
    bool any = false;
    for (int s = 0; s < evk::kFxSlots; ++s) any = any || p.fxSlotType (bus, s) != evk::FxNone;
    String t;
    Colour c = ui::muted;
    if (! any) t = "Empty: pick an effect in a slot.";
    else if (sends == 0 && fedBy.isEmpty() && ! moved)
    {
        t = "Nothing is sent here yet: turn up its sends on the Mixer.";
        note.setTooltip ("Turn up this bus's sends on the Mixer, feed another bus into it, or send notes to it from a voice's mod matrix (FX sends).");
        c = Colour (0xffd9a441);
    }
    else
    {
        if (sends > 0) t << (sends == 1 ? String ("1 send up") : String (sends) + " sends up");
        if (! fedBy.isEmpty()) t << (t.isEmpty() ? "" : "; ") << "fed by " << fedBy.joinIntoString (", ");
        if (moved && sends == 0) t << (t.isEmpty() ? "" : "; ") << "sends moved by the table below";
    }
    const bool ins = p.fxIsInsert (bus);
    insert.setToggleState (ins, dontSendNotification);
    bool mod = false;
    for (int s = 0; s < evk::kFxSlots; ++s) mod = mod || evk::fxIsModulation (p.fxSlotType (bus, s));
    if (ins) t = "Insert: " + (t.isEmpty() ? String ("what's sent plays only through here") : t);
    else if (mod && c != Colour (0xffd9a441)) { t = "Chorus, flanger, phaser: turn on Insert to hear them fully. " + t; }
    if (p.params.getRawParameterValue (EvenkeelProcessor::fxId (bus, "mute"))->load() > 0.5f)
    { t = ins ? "Muted: bypassed, the parts play dry. " : "Muted. " + t; c = ui::muted; }
    if (note.getText() != t) note.setText (t, dontSendNotification);
    note.setColour (Label::textColourId, c);
}

void FxView::Bus::resized()
{
    auto r = getLocalBounds().reduced (6, 6);
    {
        auto top = r.removeFromTop (26);
        name.setBounds (top.removeFromLeft (46));
        mute.setBounds (top.removeFromRight (58));
        insert.setBounds (top.removeFromRight (62));
    }
    meter.setBounds (r.removeFromTop (6));
    note.setBounds (r.removeFromTop (34));
    for (auto* s : slots) { s->setBounds (r.removeFromTop (kSlotH)); r.removeFromTop (4); }
    r.removeFromTop (2);
    {
        auto row = r.removeFromTop (26);
        retL.setBounds (row.removeFromLeft (48));
        ret.setBounds (row.reduced (0, 3));
    }
    {
        auto row = r.removeFromTop (28);
        intoL.setBounds (row.removeFromLeft (48));
        into.setBounds (row.reduced (0, 2));
    }
    intoAmt.setBounds (r.removeFromTop (26).withTrimmedLeft (48).reduced (0, 3));
}

void FxView::Bus::paint (Graphics& g)
{
    g.setColour (ui::panel2.brighter (0.04f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 8);
    g.setColour (ui::line);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8, 1);
}

// ---------------------------------------------------------------- the full editor
FxView::Editor::Editor (FxView& o) : v (o)
{
    setWantsKeyboardFocus (true);
    title.setFont (ui::sans (18.0f, true));
    title.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (title);
    desc.setFont (ui::sans (13.0f));
    desc.setColour (Label::textColourId, ui::muted);
    desc.setJustificationType (Justification::topLeft);
    desc.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (desc);
    close.setTooltip ("Back to the six buses (Escape)");
    close.onClick = [this] { setVisible (false); };
    addAndMakeVisible (close);
    presets.setTooltip ("Ready-made settings. One of another effect's presets changes this slot's effect too.");
    presets.onClick = [this]
    {
        PopupMenu m;
        const auto& all = evk::fxPresets();
        const int cur = v.proc.fxSlotType (bus, slot);
        auto addType = [&] (PopupMenu& menu, int t)
        {
            for (int i = 0; i < (int) all.size(); ++i)
                if (all[(size_t) i].type == t) menu.addItem (i + 1, all[(size_t) i].name);
        };
        if (cur != evk::FxNone) { m.addSectionHeader (evk::fxTypeName (cur)); addType (m, cur); m.addSeparator(); }
        for (int t = 1; t < evk::FxNumTypes; ++t)
            if (t != cur) { PopupMenu sub; addType (sub, t); m.addSubMenu (evk::fxTypeName (t), sub); }
        SafePointer<Editor> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&presets), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            safe->v.proc.applyFxPreset (safe->bus, safe->slot, r - 1);
            const auto& pr = evk::fxPresets()[(size_t) (r - 1)];
            safe->build();
            safe->desc.setText (String (pr.name) + ": " + String (pr.description), dontSendNotification);
            AccessibilityHandler::postAnnouncement (String (evk::fxTypeName (pr.type)) + " preset " + String (pr.name),
                                                    AccessibilityHandler::AnnouncementPriority::medium);
        });
    };
    addAndMakeVisible (presets);
}

void FxView::Editor::open (int b, int s)
{
    bus = b; slot = s; shownType = -1;
    build();
    setVisible (true);
    toFront (true);
    grabKeyboardFocus();
}

void FxView::Editor::build()
{
    auto& p = v.proc;
    const int t = p.fxSlotType (bus, slot);
    shownType = t;
    title.setText (busName (bus) + ", slot " + String (slot + 1) + ": " + evk::fxTypeName (t), dontSendNotification);
    desc.setText (evk::fxTypeDescription (t), dontSendNotification);
    knobs.clear(); choices.clear(); choiceNames.clear(); toggles.clear();
    knobControl.clear(); choiceControl.clear(); toggleControl.clear(); order.clear();
    const auto& d = evk::fxParams (t);
    for (int i = 0; i < (int) d.size(); ++i)
    {
        const auto& pd = d[(size_t) i];
        if (pd.unit == evk::FxParamDef::Choice)
        {
            auto* c = choices.add (new ComboBox());
            for (int k = 0; k < (int) pd.choices.size(); ++k) c->addItem (pd.choices[(size_t) k], k + 1);
            c->setTitle (String (pd.name));
            c->setTooltip (String (pd.name) + ": " + String (pd.tip));
            const int bb = bus, ss = slot;
            c->onChange = [this, c, i, bb, ss]
            {
                const float val = (float) (c->getSelectedId() - 1);
                if (val >= 0 && std::abs (val - v.proc.fxSlotValue (bb, ss, i)) > 0.01f) v.proc.setFxSlotValue (bb, ss, i, val);
            };
            auto* l = choiceNames.add (new Label ({}, pd.name));
            styleSmall (*l, true, ui::ink);
            addAndMakeVisible (c);
            addAndMakeVisible (l);
            order.push_back ({ 1, choices.size() - 1 });
            choiceControl.push_back (i);
        }
        else if (pd.unit == evk::FxParamDef::Toggle)
        {
            auto* tb = toggles.add (new ToggleButton (pd.name));
            tb->setTooltip (String (pd.tip));
            const int bb = bus, ss = slot;
            tb->onClick = [this, tb, i, bb, ss] { v.proc.setFxSlotValue (bb, ss, i, tb->getToggleState() ? 1.0f : 0.0f); };
            addAndMakeVisible (tb);
            order.push_back ({ 2, toggles.size() - 1 });
            toggleControl.push_back (i);
        }
        else
        {
            auto* k = knobs.add (new ValueKnob());
            styleSmall (k->name, true, ui::ink);
            v.bindValue (*k, bus, slot, i, true);
            addAndMakeVisible (k->s);
            addAndMakeVisible (k->name);
            order.push_back ({ 0, knobs.size() - 1 });
            knobControl.push_back (i);
        }
    }
    if (t != evk::FxNone)
    {
        auto* k = knobs.add (new ValueKnob());
        styleSmall (k->name, true, ui::ink);
        v.bindValue (*k, bus, slot, 20, true);
        addAndMakeVisible (k->s);
        addAndMakeVisible (k->name);
        order.push_back ({ 0, knobs.size() - 1 });
        knobControl.push_back (20);
    }
    presets.setEnabled (true);
    sync();
    resized();
    repaint();
}

void FxView::Editor::sync()
{
    if (! isVisible()) return;
    auto& p = v.proc;
    const int t = p.fxSlotType (bus, slot);
    if (t != shownType) { build(); return; }
    float vals[evk::kFxValues] {};
    const auto& d = evk::fxParams (t);
    for (int i = 0; i < (int) d.size(); ++i) vals[i] = p.fxSlotValue (bus, slot, i);
    for (int k = 0; k < choices.size(); ++k)
    {
        const int i = choiceControl[(size_t) k];
        if (! choices[k]->isPopupActive()) choices[k]->setSelectedId ((int) std::lround (vals[i]) + 1, dontSendNotification);
        const bool on = evk::fxParamActive (t, vals, i);
        choices[k]->setAlpha (on ? 1.0f : 0.4f);
        choiceNames[k]->setAlpha (on ? 1.0f : 0.4f);
    }
    for (int k = 0; k < toggles.size(); ++k)
        toggles[k]->setToggleState (vals[toggleControl[(size_t) k]] > 0.5f, dontSendNotification);
    for (int k = 0; k < knobs.size(); ++k)
    {
        const int i = knobControl[(size_t) k];
        const bool on = i == 20 || evk::fxParamActive (t, vals, i);
        knobs[k]->s.setAlpha (on ? 1.0f : 0.35f);
        knobs[k]->name.setAlpha (on ? 1.0f : 0.35f);
    }
}

Rectangle<int> FxView::Editor::box() const
{
    const int n = jmax (1, (int) order.size());
    const int cols = jlimit (1, 10, jmin (n, (getWidth() - 60) / 96));
    const int rows = (n + cols - 1) / cols;
    const int w = jmax (520, cols * 96 + 36), h = 14 + 30 + 40 + 6 + rows * 100 + 20;
    return getLocalBounds().withSizeKeepingCentre (jmin (w, getWidth() - 24), jmin (h, getHeight() - 24));
}

void FxView::Editor::resized()
{
    auto r = box().reduced (18, 14);
    {
        auto top = r.removeFromTop (30);
        close.setBounds (top.removeFromRight (80).reduced (0, 2));
        top.removeFromRight (8);
        presets.setBounds (top.removeFromRight (110).reduced (0, 2));
        title.setBounds (top);
    }
    desc.setBounds (r.removeFromTop (40));
    r.removeFromTop (6);
    const int cellW = 96, cellH = 100;
    const int cols = jmax (1, (r.getWidth() + 18) / cellW);
    int n = 0;
    for (auto [kind, idx] : order)
    {
        auto cell = Rectangle<int> (r.getX() + (n % cols) * cellW, r.getY() + (n / cols) * cellH, cellW, cellH).reduced (4);
        ++n;
        if (kind == 0)
        {
            knobs[idx]->name.setBounds (cell.removeFromTop (18));
            knobs[idx]->s.setBounds (cell);
        }
        else if (kind == 1)
        {
            choiceNames[idx]->setBounds (cell.removeFromTop (18));
            choices[idx]->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 26).translated (0, -10));
        }
        else toggles[idx]->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 28).translated (0, -4));
    }
}

void FxView::Editor::paint (Graphics& g)
{
    g.fillAll (Colours::black.withAlpha (0.45f));
    const auto b = box().toFloat();
    g.setColour (ui::panel);
    g.fillRoundedRectangle (b, 10);
    g.setColour (ui::line);
    g.drawRoundedRectangle (b.reduced (0.5f), 10, 1.5f);
}

bool FxView::Editor::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey) { setVisible (false); return true; }
    return false;
}

void FxView::Editor::mouseDown (const MouseEvent& e)
{
    if (! box().contains (e.getPosition())) setVisible (false);     // a click outside the box closes it
}

// ---------------------------------------------------------------- the tab
FxView::FxView (EvenkeelProcessor& p) : proc (p)
{
    title.setText ("FX", dontSendNotification);
    title.setFont (ui::sans (20.0f, true));
    addAndMakeVisible (title);
    help.setText ("Six send buses, separate from the original synth's own effects (which stay as they were). Each bus runs up "
                  "to three effects in a row; the parts' sends into them are on the Mixer. Edit opens every control and the presets.",
                  dontSendNotification);
    help.setFont (ui::sans (13.0f));
    help.setColour (Label::textColourId, ui::muted);
    help.setJustificationType (Justification::topLeft);
    help.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (help);
    toMixer.setTooltip ("How much of each part goes into each bus");
    toMixer.onClick = [this] { if (onShowMixer) onShowMixer(); };
    addAndMakeVisible (toMixer);

    for (int b = 0; b < evk::kFxBuses; ++b) holder.addAndMakeVisible (buses.add (new Bus (*this, b)));

    // ---- movers
    for (auto* l : { &moversH, &routesH })
    {
        l->setFont (ui::sans (15.0f, true));
        l->setColour (Label::textColourId, ui::ink);
        holder.addAndMakeVisible (*l);
    }
    moversHelp.setText ("The FX section's own movers, locked to the tempo and the song position (separate from any voice's).",
                        dontSendNotification);
    routesHelp.setText ("Pick a source and what it moves: any control of a slot, its mix, a bus's return or all its sends. "
                        "Negative amounts turn it the other way. Try a step lane on a reverb's Freeze for a gated, stuttering tail.",
                        dontSendNotification);
    for (auto* l : { &moversHelp, &routesHelp })
    {
        l->setFont (ui::sans (12.0f));
        l->setColour (Label::textColourId, ui::muted);
        l->setJustificationType (Justification::topLeft);
        l->setMinimumHorizontalScale (1.0f);
        holder.addAndMakeVisible (*l);
    }
    for (int i = 0; i < 2; ++i)
    {
        auto& lf = lfos[(size_t) i];
        lf.name.setText ("FX LFO " + String (i + 1), dontSendNotification);
        lf.name.setFont (ui::sans (12.5f, true));
        lf.name.setColour (Label::textColourId, ui::ink);
        for (int d = 0; d < evk::kSyncDivisions; ++d) lf.div.addItem (evk::syncDivisionName (d), d + 1);
        for (int s = 0; s < evk::SyncLfo::NumShapes; ++s) lf.shape.addItem (evk::syncLfoShapeName (s), s + 1);
        lf.div.setTitle ("FX LFO " + String (i + 1) + " cycle");
        lf.shape.setTitle ("FX LFO " + String (i + 1) + " shape");
        lf.retrig.setTooltip ("Start the cycle from the top each time the song starts");
        lf.div.onChange = [this, i] { auto m = proc.getFxMovers(); m.lfo[(size_t) i].division = lfos[(size_t) i].div.getSelectedId() - 1; moversChanged (m); };
        lf.shape.onChange = [this, i] { auto m = proc.getFxMovers(); m.lfo[(size_t) i].shape = lfos[(size_t) i].shape.getSelectedId() - 1; moversChanged (m); };
        lf.retrig.onClick = [this, i] { auto m = proc.getFxMovers(); m.lfo[(size_t) i].retrigger = lfos[(size_t) i].retrig.getToggleState(); moversChanged (m); };
        for (Component* c : { (Component*) &lf.name, (Component*) &lf.div, (Component*) &lf.shape, (Component*) &lf.retrig }) holder.addAndMakeVisible (c);

        auto& ln = lanes[(size_t) i];
        ln.name.setText (String ("FX lane ") + char ('A' + i), dontSendNotification);
        ln.name.setFont (ui::sans (12.5f, true));
        ln.name.setColour (Label::textColourId, ui::ink);
        for (int d = 0; d < evk::kSyncDivisions; ++d) ln.div.addItem (evk::syncDivisionName (d), d + 1);
        for (int k = 1; k <= evk::StepLane::kSteps; ++k) ln.length.addItem (String (k) + (k == 1 ? " step" : " steps"), k);
        ln.div.setTitle (String ("FX lane ") + char ('A' + i) + " step length");
        ln.length.setTitle (String ("FX lane ") + char ('A' + i) + " steps");
        ln.steps.setTitle (String ("FX lane ") + char ('A' + i));
        ln.glide.setTooltip ("Slide from each step to the next instead of jumping");
        ln.div.onChange = [this, i] { auto m = proc.getFxMovers(); m.lane[(size_t) i].division = lanes[(size_t) i].div.getSelectedId() - 1; moversChanged (m); };
        ln.length.onChange = [this, i] { auto m = proc.getFxMovers(); m.lane[(size_t) i].length = lanes[(size_t) i].length.getSelectedId(); moversChanged (m); };
        ln.glide.onClick = [this, i] { auto m = proc.getFxMovers(); m.lane[(size_t) i].glide = lanes[(size_t) i].glide.getToggleState(); moversChanged (m); };
        ln.steps.onChange = [this, i] (const std::array<int, evk::StepLane::kSteps>& s) { auto m = proc.getFxMovers(); m.lane[(size_t) i].step = s; proc.fxEdit (String ("FX lane ") + char ('A' + i) + " steps", [&] { proc.setFxMovers (m); }); };
        for (Component* c : { (Component*) &ln.name, (Component*) &ln.div, (Component*) &ln.length, (Component*) &ln.glide, (Component*) &ln.steps })
            holder.addAndMakeVisible (c);
    }

    // ---- the modulation table
    for (int k = 0; k < EvenkeelProcessor::kFxRoutes; ++k)
    {
        auto& rr = routes[(size_t) k];
        rr.source.setTitle ("Route " + String (k + 1) + " source");
        rr.source.onChange = [this, k]
        {
            auto& rt = proc.fxRoutes[(size_t) k];
            proc.fxEdit ("FX route " + String (k + 1) + " source", [&] { rt.source.store (routes[(size_t) k].source.getSelectedId() - 2); });
            if (rt.source.load() >= 0 && rt.target.load() <= 0) showTargetMenu (k);
            syncRoutes();
        };
        rr.target.setTitle ("Route " + String (k + 1) + " moves");
        rr.target.setTooltip ("What this route moves");
        rr.target.onClick = [this, k] { showTargetMenu (k); };
        rr.amount.setRange (-100, 100, 1);
        rr.amount.setTextValueSuffix ("%");
        rr.amount.setTextBoxStyle (Slider::TextBoxRight, false, 48, 18);
        rr.amount.setDoubleClickReturnValue (true, 50.0);
        rr.amount.setTitle ("Route " + String (k + 1) + " amount");
        rr.amount.onValueChange = [this, k] {
            proc.fxEdit ("FX route " + String (k + 1) + " amount",
                         [&] { proc.fxRoutes[(size_t) k].amount.store ((float) routes[(size_t) k].amount.getValue() / 100.0f); });
        };
        holder.addAndMakeVisible (rr.source);
        holder.addAndMakeVisible (rr.target);
        holder.addAndMakeVisible (rr.amount);
    }

    view.setViewedComponent (&holder, false);
    view.setScrollBarsShown (true, true);
    addAndMakeVisible (view);
    addChildComponent (editor);
    refresh();
    startTimerHz (15);
}

FxView::~FxView() { stopTimer(); }

void FxView::openEditor (int bus, int slot)
{
    editor.setBounds (getLocalBounds());
    editor.open (bus, slot);
}

void FxView::moversChanged (const evk::ModMatrix& m)
{
    proc.fxEdit ("FX LFOs and lanes", [&] { proc.setFxMovers (m); });
    syncMovers();
}

void FxView::syncMovers()
{
    const auto m = proc.getFxMovers();
    for (int i = 0; i < 2; ++i)
    {
        auto& lf = lfos[(size_t) i];
        const auto& l = m.lfo[(size_t) i];
        if (! lf.div.isPopupActive()) lf.div.setSelectedId (l.division + 1, dontSendNotification);
        if (! lf.shape.isPopupActive()) lf.shape.setSelectedId (l.shape + 1, dontSendNotification);
        lf.retrig.setToggleState (l.retrigger, dontSendNotification);
        auto& ln = lanes[(size_t) i];
        const auto& lane = m.lane[(size_t) i];
        if (! ln.div.isPopupActive()) ln.div.setSelectedId (lane.division + 1, dontSendNotification);
        if (! ln.length.isPopupActive()) ln.length.setSelectedId (lane.length, dontSendNotification);
        ln.glide.setToggleState (lane.glide, dontSendNotification);
        if (! ln.steps.isMouseButtonDown()) ln.steps.setSteps (lane.step, lane.length);
    }
}

void FxView::syncRoutes()
{
    for (int k = 0; k < EvenkeelProcessor::kFxRoutes; ++k)
    {
        auto& rr = routes[(size_t) k];
        auto& rt = proc.fxRoutes[(size_t) k];
        if (! rr.source.isPopupActive())
        {
            rr.source.clear (dontSendNotification);
            rr.source.addItem ("(off)", 1);
            for (int s = 0; s < EvenkeelProcessor::kFxSources; ++s)
            {
                const String n = s < 4 && proc.macroNames[(size_t) s].isNotEmpty() ? String (EvenkeelProcessor::fxSourceName (s)) + ": " + proc.macroNames[(size_t) s]
                                                                                    : String (EvenkeelProcessor::fxSourceName (s));
                rr.source.addItem (n, s + 2);
            }
            rr.source.setSelectedId (rt.source.load() + 2, dontSendNotification);
        }
        const bool on = rt.source.load() >= 0;
        const String tn = rt.target.load() > 0 ? proc.fxTargetName (rt.target.load()) : String ("(choose what it moves)");
        if (rr.target.getButtonText() != tn) { rr.target.setButtonText (tn); rr.target.setTooltip (tn); }
        rr.target.setEnabled (on);
        rr.amount.setEnabled (on);
        if (! rr.amount.isMouseButtonDown()) rr.amount.setValue (rt.amount.load() * 100.0f, dontSendNotification);
    }
}

void FxView::showTargetMenu (int route)
{
    PopupMenu m;
    const int cur = proc.fxRoutes[(size_t) route].target.load();
    m.addItem (1, "(nothing)", true, cur <= 0);
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        PopupMenu bm;
        for (int s = 0; s < evk::kFxSlots; ++s)
        {
            const int t = proc.fxSlotType (b, s);
            if (t == evk::FxNone) continue;
            PopupMenu sm;
            const auto& d = evk::fxParams (t);
            for (int i = 0; i < (int) d.size(); ++i)
            {
                const int tg = EvenkeelProcessor::fxTarget (b, s * 25 + i);
                sm.addItem (tg + 1, String (d[(size_t) i].name) + (d[(size_t) i].main ? "  (main)" : ""), true, tg == cur);
            }
            const int mixT = EvenkeelProcessor::fxTarget (b, s * 25 + 20);
            sm.addItem (mixT + 1, "Mix", true, mixT == cur);
            bm.addSubMenu ("Slot " + String (s + 1) + ": " + evk::fxTypeName (t), sm);
        }
        const int retT = EvenkeelProcessor::fxTarget (b, 90), sendT = EvenkeelProcessor::fxTarget (b, 91);
        bm.addSeparator();
        bm.addItem (retT + 1, "Return", true, retT == cur);
        bm.addItem (sendT + 1, "Every send into it", true, sendT == cur);
        m.addSubMenu (busName (b) + "  (" + chainName (proc, b) + ")", bm);
    }
    SafePointer<FxView> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&routes[(size_t) route].target), [safe, route] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        safe->proc.fxEdit ("FX route " + String (route + 1) + " target", [&] { safe->proc.fxRoutes[(size_t) route].target.store (r - 1); });
        safe->syncRoutes();
    });
}

void FxView::refresh()
{
    for (auto* b : buses) b->sync();
    syncMovers();
    syncRoutes();
}

void FxView::timerCallback()
{
    if (! isShowing()) return;
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        buses[b]->meter.set (proc.reduceMotion ? 0.0f : proc.fxLevel[(size_t) b].load());   // Reduce motion: still
        buses[b]->sync();
    }
    editor.sync();
    syncMovers();
    int key = 0;
    for (auto& n : proc.macroNames) key = key * 31 + n.hashCode();
    for (auto& rt : proc.fxRoutes) key = key * 31 + rt.source.load() * 7 + rt.target.load();
    if (key != seenMacros) { seenMacros = key; syncRoutes(); }
    else
        for (int k = 0; k < EvenkeelProcessor::kFxRoutes; ++k)          // a slot's type may have changed under a route
            if (const int tg = proc.fxRoutes[(size_t) k].target.load(); tg > 0 && routes[(size_t) k].target.getButtonText() != proc.fxTargetName (tg))
            { syncRoutes(); break; }
    // the lanes' current steps
    const double beat = proc.matrixClockBeat.load();
    const auto m = proc.getFxMovers();
    for (int i = 0; i < 2; ++i)
    {
        const auto& lane = m.lane[(size_t) i];
        const int len = jlimit (1, evk::StepLane::kSteps, lane.length);
        const int64_t c = (int64_t) std::floor (beat / evk::syncDivisionBeats (lane.division));
        lanes[(size_t) i].steps.setPlayStep ((int) (((c % len) + len) % len));
    }
}

void FxView::paint (Graphics& g) { g.fillAll (ui::panel); }

void FxView::resized()
{
    auto r = getLocalBounds().reduced (16, 10);
    {
        auto top = r.removeFromTop (30);
        toMixer.setBounds (top.removeFromRight (150).reduced (0, 2));
        title.setBounds (top);
    }
    help.setBounds (r.removeFromTop (36));
    view.setBounds (r);
    const int w = jmax (kColMin * evk::kFxBuses + 5 * 8, view.getWidth() - view.getScrollBarThickness());
    const int colW = (w - 5 * 8) / evk::kFxBuses;
    const int colH = 6 + 26 + 6 + 34 + evk::kFxSlots * (kSlotH + 4) + 2 + 26 + 28 + 26 + 8;
    int y = 0;
    for (int b = 0; b < evk::kFxBuses; ++b) buses[b]->setBounds (b * (colW + 8), y, colW, colH);
    y += colH + 16;

    // movers (left) and the table (right)
    const int leftW = jmin (520, w * 2 / 5);
    auto left = Rectangle<int> (0, y, leftW, 400), right = Rectangle<int> (leftW + 24, y, w - leftW - 24, 400);
    moversH.setBounds (left.removeFromTop (24));
    moversHelp.setBounds (left.removeFromTop (32));
    for (auto& lf : lfos)
    {
        auto row = left.removeFromTop (30).reduced (0, 2);
        lf.name.setBounds (row.removeFromLeft (80));
        lf.div.setBounds (row.removeFromLeft (100)); row.removeFromLeft (6);
        lf.shape.setBounds (row.removeFromLeft (120)); row.removeFromLeft (6);
        lf.retrig.setBounds (row);
    }
    left.removeFromTop (6);
    for (auto& ln : lanes)
    {
        auto row = left.removeFromTop (30).reduced (0, 2);
        ln.name.setBounds (row.removeFromLeft (80));
        ln.div.setBounds (row.removeFromLeft (100)); row.removeFromLeft (6);
        ln.length.setBounds (row.removeFromLeft (100)); row.removeFromLeft (6);
        ln.glide.setBounds (row);
        ln.steps.setBounds (left.removeFromTop (56).withTrimmedLeft (80));
        left.removeFromTop (6);
    }
    const int leftBottom = left.getY();

    routesH.setBounds (right.removeFromTop (24));
    routesHelp.setBounds (right.removeFromTop (32));
    const int half = (int) routes.size() / 2;
    const bool twoCols = right.getWidth() >= 760;
    auto colA = twoCols ? right.removeFromLeft (right.getWidth() / 2).withTrimmedRight (10) : right, colB = right;
    for (int k = 0; k < (int) routes.size(); ++k)
    {
        auto& col = (twoCols && k >= half) ? colB : colA;
        auto row = col.removeFromTop (30).reduced (0, 2);
        auto& rr = routes[(size_t) k];
        rr.source.setBounds (row.removeFromLeft (jmin (150, row.getWidth() / 3))); row.removeFromLeft (4);
        rr.amount.setBounds (row.removeFromRight (jmin (130, row.getWidth() / 3))); row.removeFromRight (4);
        rr.target.setBounds (row);
    }
    const int bottom = jmax (leftBottom, jmax (colA.getY(), colB.getY())) + 10;
    holder.setSize (w, bottom);
    if (editor.isVisible()) editor.setBounds (getLocalBounds());
}
