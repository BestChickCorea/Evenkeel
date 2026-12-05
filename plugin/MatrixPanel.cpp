// SPDX-License-Identifier: AGPL-3.0-or-later
#include "MatrixPanel.h"
#include "../core/MatrixPresets.h"
#include "Theme.h"

using namespace juce;

// ---------------------------------------------------------------- step lane editor
StepEditor::StepEditor()
{
    setWantsKeyboardFocus (true);
    setDescription ("Drag to draw the steps. Left and right arrows pick a step, up and down change it (Shift: by 1), 0 resets it.");
}

void StepEditor::setSteps (const std::array<int, evk::StepLane::kSteps>& s, int len)
{
    if (s == steps && len == length) return;
    steps = s; length = jlimit (1, evk::StepLane::kSteps, len);
    repaint();
}

void StepEditor::paint (Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (b, 5);
    const float w = b.getWidth() / evk::StepLane::kSteps, mid = b.getCentreY(), half = b.getHeight() / 2 - 4;
    g.setColour (ui::line);
    g.drawHorizontalLine (roundToInt (mid), b.getX() + 2, b.getRight() - 2);
    for (int i = 0; i < evk::StepLane::kSteps; ++i)
    {
        auto cell = Rectangle<float> (b.getX() + i * w, b.getY(), w, b.getHeight()).reduced (2, 0);
        const bool used = i < length;
        if (i == play && used) { g.setColour (ui::acc.withAlpha (0.15f)); g.fillRect (cell); }
        const float v = steps[(size_t) i] / 100.f;
        auto bar = v >= 0 ? Rectangle<float> (cell.getX(), mid - v * half, cell.getWidth(), v * half)
                          : Rectangle<float> (cell.getX(), mid, cell.getWidth(), -v * half);
        g.setColour ((used ? ui::acc : ui::muted).withAlpha (used ? 0.9f : 0.25f));
        g.fillRect (bar.withHeight (jmax (2.0f, bar.getHeight())).withY (v >= 0 ? jmin (bar.getY(), mid - 1) : mid));
        if (i % 4 == 0) { g.setColour (ui::line.withAlpha (0.6f)); g.drawVerticalLine (roundToInt (cell.getX() - 2), b.getY() + 2, b.getBottom() - 2); }
        if (i == selected && hasKeyboardFocus (false)) { g.setColour (ui::focus); g.drawRect (cell, 1.5f); }
    }
    if (hasKeyboardFocus (false)) { g.setColour (ui::focus); g.drawRoundedRectangle (b.reduced (0.5f), 5, 1.5f); }
}

void StepEditor::setAt (Point<float> p)
{
    const auto b = getLocalBounds().toFloat();
    const int i = jlimit (0, evk::StepLane::kSteps - 1, (int) ((p.x - b.getX()) / b.getWidth() * evk::StepLane::kSteps));
    const float half = b.getHeight() / 2 - 4;
    int v = roundToInt ((b.getCentreY() - p.y) / half * 100.f);
    v = jlimit (-100, 100, std::abs (v) < 4 ? 0 : v);
    selected = i;
    if (steps[(size_t) i] != v) { steps[(size_t) i] = v; repaint(); if (onChange) onChange (steps); }
}

void StepEditor::mouseDown (const MouseEvent& e) { setAt (e.position); }
void StepEditor::mouseDrag (const MouseEvent& e) { setAt (e.position); }
void StepEditor::mouseUp (const MouseEvent&) {}
void StepEditor::mouseDoubleClick (const MouseEvent& e)
{
    setAt (e.position);
    steps[(size_t) selected] = 0;
    repaint();
    if (onChange) onChange (steps);
}

void StepEditor::announce()
{
    const int v = steps[(size_t) selected];
    AccessibilityHandler::postAnnouncement ("Step " + String (selected + 1) + (selected >= length ? " (past the lane's length)" : String())
                                            + ": " + (v > 0 ? "+" : "") + String (v) + "%", AccessibilityHandler::AnnouncementPriority::low);
}

bool StepEditor::keyPressed (const KeyPress& k)
{
    const int code = k.getKeyCode(), step = k.getModifiers().isShiftDown() ? 1 : 5;
    int& v = steps[(size_t) selected];
    if (code == KeyPress::leftKey) selected = jmax (0, selected - 1);
    else if (code == KeyPress::rightKey) selected = jmin (evk::StepLane::kSteps - 1, selected + 1);
    else if (code == KeyPress::upKey) { v = jmin (100, v + step); if (onChange) onChange (steps); }
    else if (code == KeyPress::downKey) { v = jmax (-100, v - step); if (onChange) onChange (steps); }
    else if (k.getTextCharacter() == '0') { v = 0; if (onChange) onChange (steps); }
    else return false;
    repaint();
    announce();
    return true;
}

// ---------------------------------------------------------------- the page

MatrixPanel::MatrixPanel (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Mod matrix");
    intro.setText ("Each route moves a destination by its source: at 100% the source at full sweeps the whole range shown. "
                   "Negative amounts move it the other way. Saved in sessions and in a .evkmod file beside the disk.",
                   dontSendNotification);
    intro.setFont (ui::sans (12.5f));
    intro.setColour (Label::textColourId, ui::muted);
    intro.setJustificationType (Justification::topLeft);
    addAndMakeVisible (intro);
    const char* h[6] = { "", "Source", "Destination", "Element", "Operator", "Amount" };
    for (int i = 0; i < 6; ++i)
    {
        heads[i].setText (h[i], dontSendNotification);
        heads[i].setFont (ui::sans (11.5f, true));
        heads[i].setColour (Label::textColourId, ui::muted);
        heads[i].setAccessible (false);                       // each control is named in full
        addAndMakeVisible (heads[i]);
    }
    for (int i = 0; i < evk::ModMatrix::kSlots; ++i)
    {
        auto* r = rows.add (new Row());
        const String n = "Route " + String (i + 1);
        r->number.setText (String (i + 1), dontSendNotification);
        r->number.setFont (ui::mono (12.0f));
        r->number.setColour (Label::textColourId, ui::muted);
        r->number.setAccessible (false);
        r->range.setFont (ui::sans (11.5f));
        r->range.setColour (Label::textColourId, ui::muted);
        r->source.setTitle (n + " source");
        r->dest.setTitle (n + " destination");
        r->element.setTitle (n + " element");
        r->op.setTitle (n + " operator");
        {
            using M = evk::ModSlot;
            r->source.addItem ("(none)", M::None + 1);
            const std::pair<const char*, std::vector<int>> groups[] = {
                { "Element", { M::MainLfo, M::SubLfo, M::PitchEg, M::FilterEg } },
                { "Playing", { M::Velocity, M::Key, M::Random } },
                { "Controllers", { M::ModWheel1, M::ModWheel2, M::Aftertouch, M::Breath, M::Foot, M::Expression, M::PitchBend } },
                { "Perform tab", { M::Macro1, M::Macro2, M::Macro3, M::Macro4, M::PadX, M::PadY } },
                { "Tempo LFOs and step lanes", { M::Lfo3, M::Lfo4, M::LaneA, M::LaneB } },
                { "The Perform panel's pieces", { M::Piece1, M::Piece2, M::Piece3, M::Piece4, M::Piece5, M::Piece6, M::Piece7, M::Piece8,
                                                  M::Piece9, M::Piece10, M::Piece11, M::Piece12, M::Piece13, M::Piece14, M::Piece15, M::Piece16 } } };
            for (auto& [heading, list] : groups)
            {
                r->source.addSectionHeading (heading);
                for (int src : list) r->source.addItem (evk::modSourceName (src), src + 1);
            }
        }
        for (int d = 0; d < evk::ModSlot::NumDests; ++d) r->dest.addItem (d == 0 ? String ("(off)") : String (evk::modDestName (d)), d + 1);
        r->amount.setTitle (n + " amount");
        r->amount.setRange (-100.0, 100.0, 1.0);
        r->amount.setDoubleClickReturnValue (true, 0.0);
        r->amount.setTextBoxStyle (Slider::TextBoxRight, false, 56, 22);
        r->amount.textFromValueFunction = [] (double v) { return (v > 0 ? "+" : "") + String ((int) std::lround (v)) + "%"; };
        r->amount.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("-0123456789").getDoubleValue(); };
        r->amount.updateText();
        r->curve.setTitle (n + " curve");
        for (int c = 0; c < evk::ModSlot::NumCurves; ++c) r->curve.addItem (evk::modCurveName (c), c + 1);
        r->lag.setTitle (n + " lag");
        r->lag.setRange (0.0, 2000.0, 1.0);
        r->lag.setSkewFactorFromMidPoint (300.0);
        r->lag.setDoubleClickReturnValue (true, 0.0);
        r->lag.setTextBoxStyle (Slider::TextBoxRight, false, 66, 22);
        r->lag.textFromValueFunction = [] (double v) { return v < 0.5 ? String ("none") : String ((int) std::lround (v)) + " ms"; };
        r->lag.valueFromTextFunction = [] (const String& t) { return t.retainCharacters ("0123456789").getDoubleValue(); };
        r->lag.updateText();
        r->lag.setTooltip ("How long the route takes to follow its source (95% of the way): smooths jumps and steps");
        r->lag.setHasFocusOutline (true);
        r->lag.onValueChange = [this, i] { changed (i); };
        r->curveL.setText ("Curve", dontSendNotification);
        r->lagL.setText ("Lag", dontSendNotification);
        for (auto* l : { &r->curveL, &r->lagL }) { l->setFont (ui::sans (11.5f)); l->setColour (Label::textColourId, ui::muted); l->setAccessible (false); addAndMakeVisible (*l); }
        addAndMakeVisible (r->lag);
        for (auto* c : { &r->source, &r->dest, &r->element, &r->op, &r->curve })
        {
            c->setHasFocusOutline (true);
            c->onChange = [this, i] { changed (i); };
            addAndMakeVisible (*c);
        }
        r->amount.setHasFocusOutline (true);
        r->amount.onValueChange = [this, i] { changed (i); };
        addAndMakeVisible (r->amount);
        addAndMakeVisible (r->number);
        addAndMakeVisible (r->range);
    }
    // Tempo LFO 1 and 2
    lfoHead.setText ("One cycle per division, locked to the song or your DAW's beat. Use them as Mod matrix sources.", dontSendNotification);
    laneHead.setText ("A value per step, stepped through in time with the song or your DAW. Use them as Mod matrix sources.", dontSendNotification);
    for (auto* l : { &lfoHead, &laneHead }) { l->setFont (ui::sans (12.5f, true)); l->setColour (Label::textColourId, ui::ink); addAndMakeVisible (*l); }
    for (int i = 0; i < 2; ++i)
    {
        auto& l = lfos[(size_t) i];
        const String n = "Tempo LFO " + String (i + 1);
        l.name.setText (n, dontSendNotification);
        l.name.setFont (ui::sans (13.0f, true));
        l.name.setColour (Label::textColourId, ui::ink);
        l.name.setAccessible (false);
        l.division.setTitle (n + " length");
        l.shape.setTitle (n + " wave");
        l.retrigger.setTitle (n + " restarts with each note");
        for (int d = 0; d < evk::kSyncDivisions; ++d) l.division.addItem (evk::syncDivisionName (d), d + 1);
        for (int w = 0; w < evk::SyncLfo::NumShapes; ++w) l.shape.addItem (evk::syncLfoShapeName (w), w + 1);
        l.division.onChange = l.shape.onChange = [this, i] { lfoChanged (i); };
        l.retrigger.onClick = [this, i] { lfoChanged (i); };
        l.used.setFont (ui::sans (12.0f));
        l.used.setColour (Label::textColourId, ui::muted);
        addAndMakeVisible (l.used);
        for (auto* c : std::initializer_list<Component*> { &l.name, &l.division, &l.shape, &l.retrigger }) addAndMakeVisible (*c);
    }
    for (int i = 0; i < 2; ++i)
    {
        auto& l = lanes[(size_t) i];
        const String n = String ("Step lane ") + char ('A' + i);
        l.name.setText (n, dontSendNotification);
        l.name.setFont (ui::sans (13.0f, true));
        l.name.setColour (Label::textColourId, ui::ink);
        l.name.setAccessible (false);
        l.used.setFont (ui::sans (12.0f));
        l.used.setColour (Label::textColourId, ui::muted);
        addAndMakeVisible (l.used);
        l.lengthL.setText ("Steps", dontSendNotification);
        l.lengthL.setFont (ui::sans (11.5f));
        l.lengthL.setColour (Label::textColourId, ui::muted);
        l.lengthL.setAccessible (false);
        l.length.setTitle (n + " number of steps");
        l.length.setRange (1, 16, 1);
        l.length.setTextBoxStyle (Slider::TextBoxLeft, false, 36, 22);
        l.length.onValueChange = [this, i] { laneChanged (i, -230 - i); };
        l.division.setTitle (n + " step length");
        for (int d = 0; d < evk::kSyncDivisions; ++d) l.division.addItem (evk::syncDivisionName (d), d + 1);
        l.division.onChange = [this, i] { laneChanged (i, -240 - i); };
        l.glide.setTitle (n + " glides between steps");
        l.glide.onClick = [this, i] { laneChanged (i, -250 - i); };
        l.steps.setTitle (n + " steps");
        l.steps.onChange = [this, i] (const std::array<int, evk::StepLane::kSteps>&) { laneChanged (i, -220 - i); };
        l.clear.setTooltip ("Every step back to 0");
        l.clear.onClick = [this, i] {
            auto m = proc.voiceMatrix();
            m.lane[(size_t) i].step = {};
            proc.setMatrix (m, String ("Clear step lane ") + char ('A' + i), -260 - i);
            refresh();
        };
        l.random.setTooltip ("Random values for the steps in use (undo takes them back)");
        l.random.onClick = [this, i] {
            auto m = proc.voiceMatrix();
            for (auto& v : m.lane[(size_t) i].step) v = rng.nextInt (201) - 100;
            proc.setMatrix (m, String ("Randomize step lane ") + char ('A' + i), -270 - i);
            refresh();
        };
        for (auto* c : std::initializer_list<Component*> { &l.name, &l.lengthL, &l.length, &l.division, &l.glide, &l.clear, &l.random, &l.steps }) addAndMakeVisible (*c);
    }
    startTimerHz (15);

    clearAll.setHasFocusOutline (true);
    clearAll.setTooltip ("Turn every route off; the Tempo LFOs and step lanes stay as they are (undo puts the routes back)");
    clearAll.onClick = [this] {
        auto m = proc.voiceMatrix();
        m.slot = {};
        proc.setMatrix (m, "Clear all routes", -300);
        refresh();
        AccessibilityHandler::postAnnouncement ("All routes cleared", AccessibilityHandler::AnnouncementPriority::medium);
    };
    addAndMakeVisible (clearAll);
    presets.setHasFocusOutline (true);
    presets.setTooltip ("Replace this voice's matrix (routes, Tempo LFOs and step lanes) with a ready-made one to play with and edit; undo puts the old one back");
    presets.onClick = [this] { showPresets(); };
    randomize.setHasFocusOutline (true);
    randomize.setTitle ("Randomize this voice's matrix");
    randomize.setTooltip ("Replace this voice's matrix with a random one: Tempo LFOs, step lanes and a few routes to the filter, level, "
                          "pan, FM and pitch. Undo puts the old one back; try again for another.");
    randomize.onClick = [this]
    {
        PopupMenu m;
        m.addItem (1, "Gentle (slow movement, small amounts)");
        m.addItem (2, "Bold (faster, more routes)");
        m.addItem (3, "Unhinged (everything, all the way)");
        SafePointer<MatrixPanel> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&randomize), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            auto mx = evk::randomMatrix ((uint32_t) Random::getSystemRandom().nextInt(), r - 1);
            mx.models = safe->proc.voiceMatrix().models;    // (the voice's model engines aren't the matrix's to change)
            const char* level[] = { "gentle", "bold", "unhinged" };
            safe->proc.setMatrix (mx, "Random matrix (" + String (level[r - 1]) + ")", -311);
            String what;
            for (const auto& s : mx.slot)
                if (s.active()) what << (what.isEmpty() ? "" : ", ") << evk::modSourceName (s.source) << " to " << evk::modDestName (s.dest);
            safe->presetNote.setText ("Random (" + String (level[r - 1]) + "): " + what + ". Randomize again for another, or edit it.", dontSendNotification);
            safe->refresh();
            AccessibilityHandler::postAnnouncement ("Random matrix: " + what, AccessibilityHandler::AnnouncementPriority::medium);
        });
    };
    addAndMakeVisible (randomize);
    addAndMakeVisible (presets);
    presetNote.setFont (ui::sans (13.0f));
    presetNote.setColour (Label::textColourId, ui::muted);
    presetNote.setJustificationType (Justification::topLeft);
    addAndMakeVisible (presetNote);
    filterWarn.setFont (ui::sans (13.0f));
    filterWarn.setColour (Label::textColourId, ui::signal);
    filterWarn.setJustificationType (Justification::topLeft);
    filterWarn.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (filterWarn);
    setSection (Section::Routes);
}

void MatrixPanel::showPresets()
{
    const auto& all = evk::matrixPresets();
    PopupMenu m;
    std::vector<std::string> sections;                    // in the order they first appear
    for (const auto& p : all) if (std::find (sections.begin(), sections.end(), p.category) == sections.end()) sections.push_back (p.category);
    for (const auto& sec : sections)
    {
        m.addSectionHeader (sec);
        for (int i = 0; i < (int) all.size(); ++i)
            if (all[(size_t) i].category == sec) m.addItem (i + 1, all[(size_t) i].name);
    }
    SafePointer<MatrixPanel> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&presets), [safe] (int r) {
        if (safe == nullptr || r <= 0) return;
        const auto& p = evk::matrixPresets()[(size_t) (r - 1)];
        auto mx = p.matrix;
        mx.models = safe->proc.voiceMatrix().models;        // (the voice's model engines stay)
        safe->proc.setMatrix (mx, "Ready-made matrix: " + String (p.name), -310);
        // (the macro knobs keep their names: they're shared by every voice, and the Perform tab says what each one
        // moves on the selected voice)
        safe->presetNote.setText (String (p.name) + ": " + String (p.description), dontSendNotification);
        safe->refresh();
        AccessibilityHandler::postAnnouncement (String (p.name) + " loaded. " + String (p.description), AccessibilityHandler::AnnouncementPriority::medium);
    });
}

void MatrixPanel::refreshRow (int i, const evk::ModSlot& s, const evk::Voice& v)
{
    auto* r = rows[i];
    r->source.setSelectedId (s.source + 1, dontSendNotification);
    r->dest.setSelectedId (s.dest + 1, dontSendNotification);
    // elements of this voice
    r->element.clear (dontSendNotification);
    r->element.addItem ("All elements", 1);
    const int ne = v.isDrumSet ? 0 : (int) v.elements.size();
    for (int e = 0; e < 4; ++e)
    {
        const bool has = e < ne;
        const bool fm = has && v.elements[(size_t) e].type == evk::Element::Type::FM;
        r->element.addItem ("Element " + String (e + 1) + (has ? (fm ? String (" (FM)") : String (" (sample)")) : String (" (not in this voice)")), e + 2);
    }
    r->element.setSelectedId (s.element + 1, dontSendNotification);
    // operators: only for pitch and operator level of FM elements
    const bool opMatters = s.dest == evk::ModSlot::Pitch || s.dest == evk::ModSlot::OpLevel;
    r->op.clear (dontSendNotification);
    r->op.addItem (opMatters ? "All" : "-", 1);
    for (int o = 1; o <= 6; ++o) r->op.addItem ("Op " + String (o), o + 1);
    r->op.setSelectedId (s.op + 1, dontSendNotification);
    r->op.setEnabled (opMatters);
    r->amount.setValue (s.amount, dontSendNotification);
    const bool on = s.source != evk::ModSlot::None && s.dest != evk::ModSlot::Off;
    r->amount.setEnabled (on);
    r->element.setEnabled (on);
    String range = on ? "100% = " + String (evk::modDestRange (s.dest)) : String();
    if (on && s.dest == evk::ModSlot::OpLevel && s.element > 0 && s.element <= ne && v.elements[(size_t) s.element - 1].type == evk::Element::Type::WM)
        range << " (a sample element: its level)";
    if (on && s.element > ne) range = "This voice has no element " + String (s.element) + ": the route does nothing";
    r->range.setText (range, dontSendNotification);
    r->amount.setHelpText (range);
    r->amount.setTooltip (range);
    r->curve.setSelectedId (s.curve + 1, dontSendNotification);
    r->lag.setValue (s.smooth, dontSendNotification);
    r->curve.setEnabled (on);
    r->lag.setEnabled (on);
}

void MatrixPanel::refresh()
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    if (d == nullptr || k < 0) return;
    const ScopedValueSetter<bool> busy (updating, true);
    const auto m = proc.voiceMatrix();
    for (int i = 0; i < evk::ModMatrix::kSlots; ++i)
        if (! rows[i]->amount.isMouseButtonDown() && ! rows[i]->lag.isMouseButtonDown()) refreshRow (i, m.slot[(size_t) i], d->voices[(size_t) k]);
    for (int i = 0; i < 2; ++i)
    {
        auto& l = lfos[(size_t) i];
        l.division.setSelectedId (m.lfo[(size_t) i].division + 1, dontSendNotification);
        l.shape.setSelectedId (m.lfo[(size_t) i].shape + 1, dontSendNotification);
        l.retrigger.setToggleState (m.lfo[(size_t) i].retrigger, dontSendNotification);
        auto& n = lanes[(size_t) i];
        const auto& lane = m.lane[(size_t) i];
        n.length.setValue (lane.length, dontSendNotification);
        n.division.setSelectedId (lane.division + 1, dontSendNotification);
        n.glide.setToggleState (lane.glide, dontSendNotification);
        if (! n.steps.isMouseButtonDown()) n.steps.setSteps (lane.step, lane.length);
        l.used.setText (usedBy (evk::ModSlot::Lfo3 + i), dontSendNotification);
        n.used.setText (usedBy (evk::ModSlot::LaneA + i), dontSendNotification);
    }
    clearAll.setEnabled (m.slot != decltype (m.slot) {});

    // routes to cutoff or resonance only do something where a filter is on (and positive cutoff needs room to open)
    const auto& v = d->voices[(size_t) k];
    bool toFilter = false, anyOn = false, anyRoom = false, upOnly = true;
    for (const auto& s : m.slot)
    {
        if (! s.active() || (s.dest != evk::ModSlot::Cutoff && s.dest != evk::ModSlot::Resonance)) continue;
        toFilter = true;
        if (s.dest == evk::ModSlot::Resonance || s.amount < 0) upOnly = false;
        for (int e = 0; e < (int) v.elements.size(); ++e)
        {
            if (s.element != 0 && s.element != e + 1) continue;
            const auto& el = v.elements[(size_t) e];
            const auto* f = el.type == evk::Element::Type::FM ? el.fm.filter : el.wm.filter;
            for (int q = 0; q < 2; ++q)
                if (f[q].mode != evk::FilterParams::Thru) { anyOn = true; anyRoom = anyRoom || f[q].mode == evk::FilterParams::HighPass || f[q].cutoff < 118; }
        }
    }
    String w;
    if (v.isDrumSet) w = toFilter ? "Drum sets have no filters, so the routes to cutoff and resonance do nothing here." : "";
    else if (toFilter && ! anyOn)
        w = "This voice's filters are Off, so the routes to cutoff and resonance do nothing. Turn a filter on in the element's Filters "
            "page (there's a button for it there).";
    else if (toFilter && upOnly && ! anyRoom)
        w = "This voice's low-pass is wide open, so routes that raise the cutoff can't open it further. Lower the cutoff on the Filters "
            "page, or give the route a negative amount.";
    filterWarn.setText (w, dontSendNotification);
}


void MatrixPanel::changed (int i)
{
    if (updating) return;
    auto* r = rows[i];
    evk::ModSlot s;
    s.source = jmax (0, r->source.getSelectedId() - 1);
    s.dest = jmax (0, r->dest.getSelectedId() - 1);
    s.element = jmax (0, r->element.getSelectedId() - 1);
    s.op = jmax (0, r->op.getSelectedId() - 1);
    s.amount = (int) std::lround (r->amount.getValue());
    s.curve = jmax (0, r->curve.getSelectedId() - 1);
    s.smooth = (int) std::lround (r->lag.getValue());
    const auto before = proc.voiceMatrix().slot[(size_t) i];
    // a new route starts at a useful amount, so choosing source and destination is heard at once
    if (s.amount == 0 && s.source != 0 && s.dest != 0 && (before.source == 0 || before.dest == 0)) s.amount = 50;
    if (s.dest != evk::ModSlot::Pitch && s.dest != evk::ModSlot::OpLevel) s.op = 0;
    proc.setMatrixSlot (i, s);
    refresh();
}

void MatrixPanel::lfoChanged (int i)
{
    if (updating) return;
    auto m = proc.voiceMatrix();
    auto& l = lfos[(size_t) i];
    m.lfo[(size_t) i] = evk::SyncLfo { jmax (0, l.division.getSelectedId() - 1), jmax (0, l.shape.getSelectedId() - 1), l.retrigger.getToggleState() };
    proc.setMatrix (m, "Tempo LFO " + String (i + 1), -200 - i);
    refresh();
}

void MatrixPanel::laneChanged (int i, int tag)
{
    if (updating) return;
    auto m = proc.voiceMatrix();
    auto& l = lanes[(size_t) i];
    auto& lane = m.lane[(size_t) i];
    lane.length = (int) l.length.getValue();
    lane.division = jmax (0, l.division.getSelectedId() - 1);
    lane.glide = l.glide.getToggleState();
    lane.step = l.steps.getSteps();
    proc.setMatrix (m, String ("Step lane ") + char ('A' + i), tag);
    refresh();
}

void MatrixPanel::timerCallback()
{
    // the lanes' current steps, following the clock
    const double beat = proc.matrixClockBeat.load();
    const auto m = proc.voiceMatrix();
    for (int i = 0; i < 2; ++i)
    {
        const auto& lane = m.lane[(size_t) i];
        const int len = jlimit (1, evk::StepLane::kSteps, lane.length);
        const int64_t c = (int64_t) std::floor (beat / evk::syncDivisionBeats (lane.division));
        lanes[(size_t) i].steps.setPlayStep ((int) (((c % len) + len) % len));
    }
}

String MatrixPanel::usedBy (int source) const
{
    StringArray r;
    const auto m = proc.voiceMatrix();
    for (int i = 0; i < evk::ModMatrix::kSlots; ++i)
        if (m.slot[(size_t) i].source == source && m.slot[(size_t) i].active())
            r.add ("route " + String (i + 1) + " (" + evk::modDestName (m.slot[(size_t) i].dest) + ")");
    return r.isEmpty() ? String ("Not used by a route yet: add one on the Mod matrix page") : "Used by " + r.joinIntoString (", ");
}

void MatrixPanel::setSection (Section s)
{
    if (s == section && getHeight() == preferredHeight()) return;
    section = s;
    const bool routes = s == Section::Routes, tempo = s == Section::TempoLfos, steps = s == Section::StepLanes;
    intro.setVisible (routes);
    for (auto& h : heads) h.setVisible (routes);
    for (auto* r : rows)
        for (Component* c : std::initializer_list<Component*> { &r->number, &r->range, &r->curveL, &r->lagL, &r->source, &r->dest, &r->element, &r->op, &r->curve, &r->amount, &r->lag })
            c->setVisible (routes);
    lfoHead.setVisible (tempo);
    for (auto& l : lfos) for (Component* c : std::initializer_list<Component*> { &l.name, &l.used, &l.division, &l.shape, &l.retrigger }) c->setVisible (tempo);
    laneHead.setVisible (steps);
    for (auto& l : lanes) for (Component* c : std::initializer_list<Component*> { &l.name, &l.used, &l.lengthL, &l.length, &l.division, &l.glide, &l.clear, &l.random, &l.steps }) c->setVisible (steps);
    clearAll.setVisible (routes);
    presets.setVisible (routes);
    randomize.setVisible (routes);
    presetNote.setVisible (routes);
    filterWarn.setVisible (routes);
    setSize (jmax (1, getWidth()), preferredHeight());
    resized();
}

int MatrixPanel::preferredHeight() const
{
    switch (section)
    {
        case Section::TempoLfos: return 30 + 2 * 60 + 10;
        case Section::StepLanes: return 30 + 2 * (32 + 22 + 96 + 12) + 10;
        default: return 38 + 22 + evk::ModMatrix::kSlots * 66 + 54 + 44 + 40;
    }
}

void MatrixPanel::paint (Graphics& g) { g.fillAll (ui::panel); }

void MatrixPanel::resized()
{
    auto r = getLocalBounds();
    intro.setBounds (r.removeFromTop (34));
    r.removeFromTop (4);
    const int w = r.getWidth();
    // the range note ("100% = 12 semitones") gets its own column when there's room; otherwise it's the amount's tooltip
    const bool roomForRange = w >= 900;
    const int numW = 22, srcW = jlimit (130, 190, w * 21 / 100), dstW = jlimit (110, 170, w * 18 / 100), elW = jlimit (100, 170, w * 16 / 100),
              opW = jlimit (90, 130, w * 13 / 100);
    const int amtW = roomForRange ? 220 : jmax (120, w - numW - srcW - dstW - elW - opW);
    auto head = r.removeFromTop (22);
    const int widths[6] = { numW, srcW, dstW, elW, opW, amtW };
    for (int i = 0; i < 6; ++i) heads[i].setBounds (head.removeFromLeft (widths[i]).reduced (4, 0));
    for (auto* row : rows)
    {
        auto block = r.removeFromTop (66);
        auto line = block.removeFromTop (36).reduced (0, 3);
        row->number.setBounds (line.removeFromLeft (numW));
        row->source.setBounds (line.removeFromLeft (srcW).reduced (3, 0));
        row->dest.setBounds (line.removeFromLeft (dstW).reduced (3, 0));
        row->element.setBounds (line.removeFromLeft (elW).reduced (3, 0));
        row->op.setBounds (line.removeFromLeft (opW).reduced (3, 0));
        row->amount.setBounds (line.removeFromLeft (amtW).reduced (3, 0));
        row->range.setVisible (roomForRange);
        row->range.setBounds (line.reduced (6, 0));
        auto second = block.removeFromTop (28).reduced (0, 2).withTrimmedLeft (numW);
        row->curveL.setBounds (second.removeFromLeft (44));
        row->curve.setBounds (second.removeFromLeft (jmin (220, srcW + 40)).reduced (3, 0));
        second.removeFromLeft (12);
        row->lagL.setBounds (second.removeFromLeft (32));
        row->lag.setBounds (second.removeFromLeft (jmin (260, second.getWidth())).reduced (3, 0));
    }
    if (section == Section::Routes)
    {
        r.removeFromTop (8);
        auto line = r.removeFromTop (30);
        clearAll.setBounds (line.removeFromLeft (190));
        line.removeFromLeft (10);
        presets.setBounds (line.removeFromLeft (240));
        line.removeFromLeft (10);
        randomize.setBounds (line.removeFromLeft (120));
        r.removeFromTop (4);
        presetNote.setBounds (r.removeFromTop (40));
        filterWarn.setBounds (r.removeFromTop (40));
        return;
    }
    r = getLocalBounds();
    if (section == Section::TempoLfos)
    {
        lfoHead.setBounds (r.removeFromTop (26));
        r.removeFromTop (4);
        for (auto& l : lfos)
        {
            auto line = r.removeFromTop (34).reduced (0, 4);
            l.name.setBounds (line.removeFromLeft (100));
            l.division.setBounds (line.removeFromLeft (150).reduced (3, 0));
            l.shape.setBounds (line.removeFromLeft (170).reduced (3, 0));
            l.retrigger.setBounds (line.removeFromLeft (220).reduced (8, 0));
            l.used.setBounds (r.removeFromTop (22).withTrimmedLeft (100));
            r.removeFromTop (4);
        }
        return;
    }
    laneHead.setBounds (r.removeFromTop (26));
    r.removeFromTop (4);
    for (auto& l : lanes)
    {
        auto line = r.removeFromTop (32).reduced (0, 3);
        l.name.setBounds (line.removeFromLeft (100));
        l.lengthL.setBounds (line.removeFromLeft (42));
        l.length.setBounds (line.removeFromLeft (110).reduced (3, 0));
        l.division.setBounds (line.removeFromLeft (140).reduced (3, 0));
        l.glide.setBounds (line.removeFromLeft (80).reduced (6, 0));
        l.clear.setBounds (line.removeFromLeft (70).reduced (3, 0));
        l.random.setBounds (line.removeFromLeft (100).reduced (3, 0));
        l.used.setBounds (r.removeFromTop (22).withTrimmedLeft (100));
        l.steps.setBounds (r.removeFromTop (96).withTrimmedRight (jmax (0, r.getWidth() - 760)).reduced (0, 2));
        r.removeFromTop (12);
    }
}
