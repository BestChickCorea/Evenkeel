// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PerformView.h"
#include "LiveControls.h"
#include "../core/VoiceJobs.h"

using namespace juce;

namespace {
void setParam (EvenkeelProcessor& proc, const String& id, float v, bool gesture)
{
    if (auto* p = proc.params.getParameter (id))
    {
        const float n = p->convertTo0to1 (v);
        if (gesture) p->beginChangeGesture();
        p->setValueNotifyingHost (n);
        if (gesture) p->endChangeGesture();
    }
}
float getParam (EvenkeelProcessor& proc, const String& id) { return proc.params.getRawParameterValue (id)->load(); }
String percent (float v, bool sign) { const int p = roundToInt (v * 100); return (sign && p > 0 ? "+" : "") + String (p) + "%"; }
}

// ---------------------------------------------------------------- the pad
XYPad::XYPad (EvenkeelProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    setTitle ("XY pad");
    setDescription ("Drag to move X and Y together. Arrow keys move it (Shift: fine), Space or C centres it.");
    setMouseCursor (MouseCursor::CrosshairCursor);
    startTimerHz (30);
}

Point<float> XYPad::toScreen (float px, float py) const
{
    const auto r = getLocalBounds().toFloat().reduced (10);
    return { r.getX() + (px + 1) * 0.5f * r.getWidth(), r.getBottom() - (py + 1) * 0.5f * r.getHeight() };
}

void XYPad::paint (Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    const auto r = b.reduced (10);
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (b, 8);
    // grid: quarters, with the centre lines stronger
    g.setColour (ui::line);
    for (int i = 1; i < 8; ++i)
    {
        const float fx = r.getX() + r.getWidth() * i / 8.f, fy = r.getY() + r.getHeight() * i / 8.f;
        g.setOpacity (i == 4 ? 0.9f : 0.35f);
        g.drawVerticalLine (roundToInt (fx), r.getY(), r.getBottom());
        g.drawHorizontalLine (roundToInt (fy), r.getX(), r.getRight());
    }
    g.setOpacity (1);
    // axis notes: what X and Y move
    g.setColour (ui::muted);
    g.setFont (ui::sans (12.0f));
    g.drawText ("X: " + (xRoutes.isEmpty() ? String ("no routes yet") : xRoutes), r.withTop (r.getBottom() - 18).reduced (6, 0), Justification::centredRight);
    {
        Graphics::ScopedSaveState s (g);
        g.addTransform (AffineTransform::rotation (-MathConstants<float>::halfPi, r.getX() + 9, r.getCentreY()));
        g.drawText ("Y: " + (yRoutes.isEmpty() ? String ("no routes yet") : yRoutes),
                    Rectangle<float> (r.getX() + 9 - r.getHeight() / 2, r.getCentreY() - 9, r.getHeight(), 18), Justification::centred);
    }
    // trail and the puck
    for (size_t i = 0; i < trail.size(); ++i)
    {
        g.setColour (ui::acc.withAlpha (0.08f + 0.35f * float (i) / float (trail.size())));
        g.fillEllipse (Rectangle<float> (8, 8).withCentre (trail[i]));
    }
    const auto c = toScreen (x, y);
    g.setColour (ui::acc.withAlpha (0.25f));
    g.drawHorizontalLine (roundToInt (c.y), r.getX(), r.getRight());
    g.drawVerticalLine (roundToInt (c.x), b.getY() + 10, b.getBottom() - 10);
    g.setColour (ui::acc);
    g.fillEllipse (Rectangle<float> (22, 22).withCentre (c));
    g.setColour (ui::chassis);
    g.drawEllipse (Rectangle<float> (22, 22).withCentre (c), 2);
    g.setColour (ui::ink);
    g.setFont (ui::mono (12.0f));
    g.drawText ("X " + percent (x, true) + "   Y " + percent (y, true), getLocalBounds().reduced (16, 12).removeFromTop (16), Justification::topRight);
    if (hasKeyboardFocus (false))
    {
        g.setColour (ui::focus);
        g.drawRoundedRectangle (b.reduced (1), 8, 2);
    }
}

void XYPad::moveTo (float nx, float ny, bool gesture)
{
    x = jlimit (-1.f, 1.f, nx); y = jlimit (-1.f, 1.f, ny);
    setParam (proc, "padX", x, gesture);
    setParam (proc, "padY", y, gesture);
    repaint();
}

void XYPad::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { if (onRightClick) onRightClick (e); return; }
    springing = false;
    dragging = true;
    for (auto* id : { "padX", "padY" }) if (auto* p = proc.params.getParameter (id)) p->beginChangeGesture();
    mouseDrag (e);
}

void XYPad::mouseDrag (const MouseEvent& e)
{
    if (! dragging) return;
    const auto r = getLocalBounds().toFloat().reduced (10);
    moveTo ((e.position.x - r.getX()) / r.getWidth() * 2 - 1, (r.getBottom() - e.position.y) / r.getHeight() * 2 - 1, false);
    if (! proc.reduceMotion) trail.push_back (toScreen (x, y));   // the fading trail is motion
    if (trail.size() > 24) trail.erase (trail.begin());
}

void XYPad::mouseUp (const MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    for (auto* id : { "padX", "padY" }) if (auto* p = proc.params.getParameter (id)) p->endChangeGesture();
    if (proc.padSpring.load()) springing = true;
}

bool XYPad::keyPressed (const KeyPress& k)
{
    const float step = k.getModifiers().isShiftDown() ? 0.01f : 0.05f;
    const int code = k.getKeyCode();
    if (code == KeyPress::leftKey)  { moveTo (x - step, y, true); }
    else if (code == KeyPress::rightKey) { moveTo (x + step, y, true); }
    else if (code == KeyPress::upKey)    { moveTo (x, y + step, true); }
    else if (code == KeyPress::downKey)  { moveTo (x, y - step, true); }
    else if (code == KeyPress::spaceKey || k.getTextCharacter() == 'c' || k.getTextCharacter() == 'C') { moveTo (0, 0, true); }
    else return false;
    AccessibilityHandler::postAnnouncement ("X " + percent (x, true) + ", Y " + percent (y, true), AccessibilityHandler::AnnouncementPriority::low);
    return true;
}

void XYPad::refresh()
{
    if (dragging) return;
    // a lane or the panel moving the pad: the puck goes along with it, leaving its trail
    const float lx = proc.liveValue ("padX"), ly = proc.liveValue ("padY");
    const bool moved = lx >= 0 || ly >= 0;
    const float nx = lx >= 0 ? lx * 2 - 1 : getParam (proc, "padX"), ny = ly >= 0 ? ly * 2 - 1 : getParam (proc, "padY");
    if (nx != x || ny != y)
    {
        x = nx; y = ny;
        if (moved && ! proc.reduceMotion) { trail.push_back (toScreen (x, y)); if (trail.size() > 24) trail.erase (trail.begin()); }
        repaint();
    }
}

void XYPad::timerCallback()
{
    if (springing)
    {
        const float nx = std::abs (x) < 0.01f ? 0.f : x * 0.6f, ny = std::abs (y) < 0.01f ? 0.f : y * 0.6f;
        moveTo (nx, ny, false);
        if (nx == 0 && ny == 0) springing = false;
    }
    if (! dragging && ! trail.empty() && proc.liveValue ("padX") < 0 && proc.liveValue ("padY") < 0) { trail.erase (trail.begin()); repaint(); }
    refresh();
}

// ---------------------------------------------------------------- the tab
PerformView::PerformView (EvenkeelProcessor& p) : proc (p), pad (p), panel (p)
{
    for (auto* b : { &showMacros, &showPanel })
    {
        b->setClickingTogglesState (false);
        b->setRadioGroupId (771);
        addAndMakeVisible (*b);
    }
    showMacros.setTooltip ("The four macros and the XY pad");
    showPanel.setTooltip ("Your own panel: knobs, faders, buttons, XY pads, LFOs, drifts, followers, step sequencers and scenes, each moving what you link it to");
    showMacros.onClick = [this] { setPage (false); };
    showPanel.onClick = [this] { setPage (true); };
    panelView.setViewedComponent (&panel, false);
    panelView.setScrollBarsShown (true, false);
    addChildComponent (panelView);
    showMacros.setToggleState (true, dontSendNotification);
    setTitle ("Perform");
    title.setText ("Perform", dontSendNotification);
    title.setFont (ui::sans (20.0f, true));
    title.setColour (Label::textColourId, ui::ink);
    addAndMakeVisible (title);
    about.setInfo ("The macros and the XY pad are sources for the selected voice's mod matrix (Edit > Mod matrix). On their own they "
                   "do nothing: give one a route (\"Route to...\" adds one at +50%; \"Edit routes\" opens the matrix) and it moves "
                   "what the route says. One macro can drive several routes at once. The pad's X and Y are -100% (left, bottom) "
                   "to +100% (right, top), with no change at the centre; the macros are 0 to 100%. All six are plugin parameters "
                   "your DAW can automate; right-click one to tie it to a knob on your MIDI keyboard. Double-click a macro to "
                   "return it to 0, and double-click its name to rename it.", "Perform");
    addAndMakeVisible (about);
    for (auto* l : { &voiceLine, &help, &padTitle })
    {
        l->setFont (ui::sans (13.0f));
        l->setColour (Label::textColourId, ui::muted);
        addAndMakeVisible (*l);
    }
    help.setText ("Macros and the pad move the voice's mod matrix routes. Right-click any of them for MIDI learn.", dontSendNotification);
    padTitle.setText ("XY pad", dontSendNotification);
    padTitle.setFont (ui::sans (14.0f, true));
    padTitle.setColour (Label::textColourId, ui::ink);

    addAndMakeVisible (pad);
    pad.onRightClick = [this] (const MouseEvent&) {
        PopupMenu m;
        m.addItem (1, "MIDI learn for X...");
        m.addItem (2, "MIDI learn for Y...");
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&pad), [this] (int r) {
            if (r == 1) learnMenu (EvenkeelProcessor::kPerformLearn + 4, "XY pad X", &padX);
            if (r == 2) learnMenu (EvenkeelProcessor::kPerformLearn + 5, "XY pad Y", &padY);
        });
    };
    for (auto* s : { &padX, &padY })
    {
        s->setTitle (s == &padX ? "XY pad X" : "XY pad Y");
        s->setTextBoxStyle (Slider::TextBoxRight, false, 60, 22);
        s->setDoubleClickReturnValue (true, 0.0);
        addAndMakeVisible (*s);
    }
    padXAtt = live::attach (proc.params, "padX", padX);
    padYAtt = live::attach (proc.params, "padY", padY);
    for (auto* l : { &padXL, &padYL }) { l->setFont (ui::sans (13.0f, true)); l->setColour (Label::textColourId, ui::muted); l->setAccessible (false); addAndMakeVisible (*l); }
    assignX.onClick = [this] { assignMenu (evk::ModSlot::PadX, &assignX); };
    assignY.onClick = [this] { assignMenu (evk::ModSlot::PadY, &assignY); };
    centre.onClick = [this] { setParam (proc, "padX", 0, true); setParam (proc, "padY", 0, true); };
    centre.setTooltip ("Put the pad back in the middle (no change from X or Y)");
    editRoutes.onClick = [this] { if (onOpenMatrix) onOpenMatrix(); };
    editRoutes.setTooltip ("Edit tab > Mod matrix, for amounts, curves, elements and more");
    spring.setToggleState (proc.padSpring.load(), dontSendNotification);
    spring.onClick = [this] { proc.padSpring.store (spring.getToggleState()); };
    for (auto* b : std::initializer_list<Component*> { &assignX, &assignY, &centre, &editRoutes, &spring }) addAndMakeVisible (*b);

    for (int k = 0; k < 4; ++k)
    {
        auto& m = macros[(size_t) k];
        m.knob.setTitle ("Macro " + String (k + 1));
        m.knob.setTextBoxStyle (Slider::TextBoxBelow, false, 70, 22);
        m.knob.setDoubleClickReturnValue (true, 0.0);
        m.knob.setColour (Slider::rotarySliderFillColourId, ui::acc);
        m.att = live::attach (proc.params, "macro" + String (k + 1), m.knob);
        m.knob.addMouseListener (this, false);
        m.knob.getProperties().set ("macro", k);
        m.name.setFont (ui::sans (15.0f, true));
        m.name.setColour (Label::textColourId, ui::ink);
        m.name.setJustificationType (Justification::centred);
        m.name.setEditable (false, true, false);
        m.name.setTooltip ("Double-click to rename");
        m.name.setTitle ("Macro " + String (k + 1) + " name");
        m.name.onTextChange = [this, k] {
            auto t = macros[(size_t) k].name.getText().trim();
            proc.macroNames[(size_t) k] = t == "Macro " + String (k + 1) ? String() : t;
            refresh();
        };
        m.routes.setFont (ui::sans (12.0f));
        m.routes.setColour (Label::textColourId, ui::muted);
        m.routes.setJustificationType (Justification::centredTop);
        m.routes.setMinimumHorizontalScale (0.8f);
        m.assign.onClick = [this, k] { assignMenu (evk::ModSlot::Macro1 + k, &macros[(size_t) k].assign); };
        addAndMakeVisible (m.knob);
        addAndMakeVisible (m.name);
        addAndMakeVisible (m.routes);
        addAndMakeVisible (m.assign);
    }
    refresh();
    startTimerHz (4);
}

PerformView::~PerformView()
{
    for (auto& m : macros) m.knob.removeMouseListener (this);
}

String PerformView::macroName (int k) const
{
    return proc.macroNames[(size_t) k].isNotEmpty() ? proc.macroNames[(size_t) k] : "Macro " + String (k + 1);
}

void PerformView::learnMenu (int learnIndex, const String& what, Component* target)
{
    PopupMenu m;
    const int cc = proc.ccForParam (learnIndex);
    m.addSectionHeader (what);
    m.addItem (1, proc.learningParam() == learnIndex ? "Cancel MIDI learn" : "Learn MIDI controller (then move a knob or slider)");
    if (cc >= 0) m.addItem (2, "Forget controller CC " + String (cc));
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target), [this, learnIndex, what] (int r) {
        if (r == 1)
        {
            if (proc.learningParam() == learnIndex) proc.cancelLearn();
            else
            {
                proc.startLearn (learnIndex);
                AccessibilityHandler::postAnnouncement ("Move a controller on your MIDI keyboard to link it to " + what, AccessibilityHandler::AnnouncementPriority::high);
            }
        }
        else if (r == 2) proc.forgetLearn (learnIndex);
        refresh();
    });
}

void PerformView::assignMenu (int source, Component* target)
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    if (d == nullptr || k < 0 || d->voices[(size_t) k].isDrumSet)
    {
        AccessibilityHandler::postAnnouncement ("Drum sets have no mod matrix", AccessibilityHandler::AnnouncementPriority::medium);
        return;
    }
    PopupMenu m;
    m.addSectionHeader (String (evk::modSourceName (source)) + " moves...");
    for (int dst = 1; dst < evk::ModSlot::NumDests; ++dst) m.addItem (dst, evk::modDestName (dst));
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target), [this, source] (int dst) {
        if (dst <= 0) return;
        const int slot = proc.addRoute (source, dst);
        const String what = String (evk::modSourceName (source)) + " to " + evk::modDestName (dst);
        AccessibilityHandler::postAnnouncement (slot >= 0 ? what + " added as route " + String (slot + 1) + " at +50%"
                                                          : "All eight routes are in use: edit or clear one in the mod matrix",
                                                AccessibilityHandler::AnnouncementPriority::medium);
        refresh();
    });
}

void PerformView::refresh()
{
    const auto* d = proc.getEditDisk();
    const int k = proc.getEditIndex();
    String line;
    const bool drum = d != nullptr && k >= 0 && d->voices[(size_t) k].isDrumSet;
    if (d != nullptr && k >= 0)
        line = "Routes act on " + String (evk::slotName (k)) + " " + String (d->voices[(size_t) k].name).trim()
             + (drum ? String (" (a drum set: no mod matrix)") : String (", the selected voice."));
    voiceLine.setText (line, dontSendNotification);
    for (int i = 0; i < 4; ++i)
    {
        auto& m = macros[(size_t) i];
        const String routes = proc.routesFrom (evk::ModSlot::Macro1 + i);
        m.name.setText (macroName (i), dontSendNotification);
        m.knob.setTitle (macroName (i));
        const int cc = proc.ccForParam (EvenkeelProcessor::kPerformLearn + i);
        m.routes.setText ((routes.isEmpty() ? String ("Nothing on this voice") : "On this voice: " + routes) + (cc >= 0 ? " · CC " + String (cc) : String()), dontSendNotification);
        m.knob.setHelpText (routes.isEmpty() ? String ("No routes yet") : "Moves " + routes);
        m.assign.setEnabled (! drum);
    }
    pad.xRoutes = proc.routesFrom (evk::ModSlot::PadX);
    pad.yRoutes = proc.routesFrom (evk::ModSlot::PadY);
    padX.setHelpText (pad.xRoutes.isEmpty() ? String ("No routes yet") : "Moves " + pad.xRoutes);
    padY.setHelpText (pad.yRoutes.isEmpty() ? String ("No routes yet") : "Moves " + pad.yRoutes);
    assignX.setEnabled (! drum); assignY.setEnabled (! drum);
    pad.repaint();
    seenSerial = proc.editSerial.load();
    seenVoice = k;
}

void PerformView::timerCallback()
{
    if (proc.editSerial.load() != seenSerial || proc.getEditIndex() != seenVoice) refresh();
}

void PerformView::paint (Graphics& g) { g.fillAll (ui::panel); }

void PerformView::mouseDown (const MouseEvent& e)
{
    if (! e.mods.isPopupMenu()) return;
    for (int i = 0; i < 4; ++i)
        if (e.eventComponent == &macros[(size_t) i].knob || macros[(size_t) i].knob.isParentOf (e.eventComponent))
            learnMenu (EvenkeelProcessor::kPerformLearn + i, macroName (i), &macros[(size_t) i].knob);
}

void PerformView::setPage (bool p)
{
    panelShown = p;
    showMacros.setToggleState (! p, dontSendNotification);
    showPanel.setToggleState (p, dontSendNotification);
    for (Component* c : std::initializer_list<Component*> { &voiceLine, &help, &padTitle, &pad, &padX, &padY, &padXL, &padYL, &assignX, &assignY, &centre,
                                                            &spring, &editRoutes })
        c->setVisible (! p);
    for (auto& m : macros) for (Component* c : std::initializer_list<Component*> { &m.knob, &m.name, &m.routes, &m.assign }) c->setVisible (! p);
    panelView.setVisible (p);
    if (p) panel.refresh();
    resized();
}

void PerformView::resized()
{
    auto r = getLocalBounds().reduced (16, 12);
    auto head = r.removeFromTop (30);
    title.setBounds (head.removeFromLeft (110));
    about.setBounds (head.removeFromLeft (26).withSizeKeepingCentre (22, 22));
    showMacros.setBounds (head.removeFromLeft (130).reduced (2, 2));
    showPanel.setBounds (head.removeFromLeft (80).reduced (2, 2));
    if (panelShown)
    {
        panelView.setBounds (r);
        panel.setSize (r.getWidth() - 10, jmax (r.getHeight(), panel.getHeight()));
        panel.resized();
        return;
    }
    editRoutes.setBounds (head.removeFromRight (120).reduced (0, 2));
    voiceLine.setBounds (head.reduced (10, 0));
    help.setBounds (r.removeFromTop (22));
    r.removeFromTop (8);
    // the pad on the left (square as space allows), the macros on the right
    const int padSide = jmax (160, jmin (r.getHeight() - 118, r.getWidth() / 2 - 20));
    auto left = r.removeFromLeft (padSide + 20);
    padTitle.setBounds (left.removeFromTop (20));
    pad.setBounds (left.removeFromTop (padSide).withWidth (padSide));
    left.removeFromTop (6);
    auto rowX = left.removeFromTop (26), rowY = left.removeFromTop (26);
    padXL.setBounds (rowX.removeFromLeft (16)); padYL.setBounds (rowY.removeFromLeft (16));
    assignX.setBounds (rowX.removeFromRight (110).reduced (2, 1)); assignY.setBounds (rowY.removeFromRight (110).reduced (2, 1));
    padX.setBounds (rowX); padY.setBounds (rowY);
    left.removeFromTop (4);
    auto rowB = left.removeFromTop (26);
    centre.setBounds (rowB.removeFromLeft (80).reduced (2, 1));
    spring.setBounds (rowB.reduced (6, 0));

    r.removeFromLeft (20);
    // macros: a 2 x 2 grid when tall enough, else a row
    const bool grid = r.getHeight() >= 380;
    const int cols = grid ? 2 : 4, rows = grid ? 2 : 1;
    const int cw = r.getWidth() / cols, ch = r.getHeight() / rows;
    for (int i = 0; i < 4; ++i)
    {
        auto cell = Rectangle<int> (r.getX() + (i % cols) * cw, r.getY() + (i / cols) * ch, cw, ch).reduced (8);
        auto& m = macros[(size_t) i];
        m.name.setBounds (cell.removeFromTop (24));
        auto bottom = cell.removeFromBottom (28);
        m.assign.setBounds (bottom.withSizeKeepingCentre (jmin (130, bottom.getWidth()), 26));
        m.routes.setBounds (cell.removeFromBottom (34));
        const int side = jmin (cell.getWidth(), cell.getHeight(), 170);
        if (m.knob.getSliderStyle() == Slider::LinearBar)       // "Controls as sliders": a bar as wide as a knob, not a square
            m.knob.setBounds (cell.withSizeKeepingCentre (jmin (cell.getWidth(), 200), 32));
        else
            m.knob.setBounds (cell.withSizeKeepingCentre (side, side));
    }
}
