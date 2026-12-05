// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PanelView.h"
#include "SongView.h"
#include <cmath>

using namespace juce;
namespace rg = evk::rig;

namespace panelui {

// ---------------------------------------------------------------- an XY area
class XYArea : public Component
{
public:
    std::function<void (float, float)> moved;
    float x = 0.5f, y = 0.5f;
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (1);
        g.setColour (ui::panel2); g.fillRoundedRectangle (b, 4);
        g.setColour (ui::line); g.drawRoundedRectangle (b, 4, 1);
        g.drawLine (b.getCentreX(), b.getY(), b.getCentreX(), b.getBottom(), 0.5f);
        g.drawLine (b.getX(), b.getCentreY(), b.getRight(), b.getCentreY(), 0.5f);
        const float px = b.getX() + x * b.getWidth(), py = b.getBottom() - y * b.getHeight();
        g.setColour (ui::acc); g.fillEllipse (px - 7, py - 7, 14, 14);
        if (hasKeyboardFocus (false)) { g.setColour (ui::focus); g.drawRoundedRectangle (b, 4, 2); }
    }
    void mouseDown (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) drag (e); else if (auto* p = getParentComponent()) p->mouseDown (e.getEventRelativeTo (p)); }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) drag (e); }
    bool keyPressed (const KeyPress& k) override
    {
        const float st = k.getModifiers().isShiftDown() ? 0.1f : 0.02f;
        if (k == KeyPress::leftKey) x -= st; else if (k == KeyPress::rightKey) x += st;
        else if (k == KeyPress::upKey) y += st; else if (k == KeyPress::downKey) y -= st; else return false;
        x = jlimit (0.0f, 1.0f, x); y = jlimit (0.0f, 1.0f, y);
        if (moved) moved (x, y);
        repaint();
        return true;
    }
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
private:
    void drag (const MouseEvent& e)
    {
        auto b = getLocalBounds().toFloat().reduced (1);
        x = jlimit (0.0f, 1.0f, (e.position.x - b.getX()) / b.getWidth());
        y = jlimit (0.0f, 1.0f, (b.getBottom() - e.position.y) / b.getHeight());
        if (moved) moved (x, y);
        repaint();
    }
};

// ---------------------------------------------------------------- a step sequencer's steps (drag to draw)
class StepsArea : public Component
{
public:
    std::function<void (int, float)> set;
    std::array<float, rg::kSteps> v {};
    int length = 8, now = -1;
    float out = 0;
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (ui::panel2); g.fillRoundedRectangle (b, 3);
        const float w = b.getWidth() / (float) jmax (1, length);
        for (int i = 0; i < length; ++i)
        {
            auto c = Rectangle<float> (b.getX() + i * w + 1, b.getY(), w - 2, b.getHeight());
            const float hgt = c.getHeight() * v[(size_t) i];
            g.setColour (i == now ? ui::acc : ui::signal.withAlpha (0.75f));
            g.fillRect (c.removeFromBottom (jmax (2.0f, hgt)));
        }
    }
    void mouseDown (const MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (auto* p = getParentComponent()) p->mouseDown (e.getEventRelativeTo (p)); return; } draw (e); }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) draw (e); }
private:
    void draw (const MouseEvent& e)
    {
        const int i = jlimit (0, length - 1, (int) (e.position.x / (getWidth() / (float) jmax (1, length))));
        const float val = jlimit (0.0f, 1.0f, 1.0f - e.position.y / (float) getHeight());
        v[(size_t) i] = val;
        if (set) set (i, val);
        repaint();
    }
};

// ---------------------------------------------------------------- one piece
class PieceView : public Component
{
public:
    PieceView (RigPanel& p, int pieceId) : panel (p), id (pieceId)
    {
        const auto* pc = panel.proc.getRig().find (id);
        kind = pc != nullptr ? pc->kind : rg::Knob;
        setTitle (pc != nullptr ? String (pc->name) : String ("Piece"));
        auto& proc = panel.proc;
        switch (kind)
        {
            case rg::Knob: case rg::Fader:
                knob.setSliderStyle (kind == rg::Knob ? Slider::RotaryHorizontalVerticalDrag : Slider::LinearVertical);
                knob.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
                knob.setRange (0.0, 1.0);
                knob.setTitle (getTitle());
                knob.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
                knob.onValueChange = [this] { if (! loading) panel.proc.setPieceValue (id, (float) knob.getValue()); };
                knob.onDragStart = [this] { dragging = true; };
                knob.onDragEnd = [this] { dragging = false; };
                addAndMakeVisible (knob);
                break;
            case rg::Button: case rg::Toggle:
                btn.setButtonText (pc != nullptr ? String (pc->name) : String());
                btn.setClickingTogglesState (kind == rg::Toggle);
                if (kind == rg::Button)
                    btn.onStateChange = [this] { const bool down = btn.isDown(); if (down != wasDown) { wasDown = down; panel.proc.setPieceValue (id, down ? 1.0f : 0.0f); } };
                else btn.onClick = [this] { panel.proc.setPieceValue (id, btn.getToggleState() ? 1.0f : 0.0f); };
                addAndMakeVisible (btn);
                break;
            case rg::XY:
                xy.setTitle (getTitle() + " (arrow keys move it)");
                xy.setWantsKeyboardFocus (true);
                xy.moved = [this] (float x, float y) { panel.proc.setPieceValue (id, x, y); };
                addAndMakeVisible (xy);
                break;
            case rg::Steps:
                steps.set = [this] (int i, float v) { panel.proc.editRig ([&] (rg::Rig& r) { if (auto* q = r.find (id)) q->step[(size_t) i] = v; }, "draw steps"); };
                addAndMakeVisible (steps);
                break;
            case rg::Scenes:
                for (int k = 0; k < rg::kMaxScenes; ++k)
                {
                    auto* b = scenes.add (new TextButton (String (k + 1)));
                    b->setTooltip ("Click: go to scene " + String (k + 1) + ". Right-click or Shift-click: store the panel as it is now in it");
                    b->onClick = [this, k]
                    {
                        if (ModifierKeys::currentModifiers.isShiftDown()) store (k);
                        else panel.proc.recallScene (id, k);
                    };
                    b->addMouseListener (this, false);
                    addAndMakeVisible (b);
                }
                break;
            default: break;   // movers draw themselves
        }
        links.setFont (ui::sans (10.5f));
        links.setColour (Label::textColourId, ui::muted);
        links.setJustificationType (Justification::centredLeft);
        links.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (links);
        (void) proc;
        update (true);
    }
    void store (int k)
    {
        panel.proc.storeScene (id, k);
        AccessibilityHandler::postAnnouncement ("Stored scene " + String (k + 1), AccessibilityHandler::AnnouncementPriority::low);
        update (true);
    }
    int id = 0, kind = 0, index = 0;
    void update (bool all)
    {
        const auto& R = panel.proc.getRig();
        const int idx = R.indexOf (id);
        const auto* pc = R.find (id);
        if (pc == nullptr) return;
        index = idx;
        const float v = panel.proc.pieceValue (idx), vy = panel.proc.pieceValue (idx, true);
        loading = true;
        if ((kind == rg::Knob || kind == rg::Fader) && ! dragging && std::abs (knob.getValue() - v) > 1e-4) knob.setValue (v, dontSendNotification);
        if (kind == rg::Toggle) btn.setToggleState (v > 0.5f, dontSendNotification);
        if (kind == rg::XY && ! xy.isMouseButtonDown() && (std::abs (xy.x - v) > 1e-4 || std::abs (xy.y - vy) > 1e-4)) { xy.x = v; xy.y = vy; xy.repaint(); }
        loading = false;
        if (rg::isMover (kind))
        {
            trace.push_back (v);
            if (trace.size() > 120) trace.erase (trace.begin());
            if (kind == rg::Steps)
            {
                steps.v = pc->step; steps.length = jlimit (1, rg::kSteps, pc->length);
                const double len = evk::syncDivisionBeats (pc->division) / jlimit (0.25, 4.0, (double) pc->rate);
                const double beat = panel.proc.rigBeat();             // (the song's, or the free-running clock when it's stopped)
                steps.now = beat >= 0 && len > 0 ? (int) ((long long) std::floor (beat / len) % steps.length) : -1;
                steps.repaint();
            }
            repaint();
        }
        if (kind == rg::Scenes)
            for (int k = 0; k < scenes.size(); ++k)
            {
                scenes[k]->setColour (TextButton::buttonColourId, ! pc->scene[(size_t) k].empty() ? (k == pc->lastScene ? ui::acc : ui::signal.withAlpha (0.45f)) : ui::panel2);
                scenes[k]->setTitle ("Scene " + String (k + 1) + (pc->scene[(size_t) k].empty() ? String (", empty") : String (", stored")));
            }
        if (all)
        {
            name = pc->name;
            setTitle (name);
            knob.setTitle (name);
            String l;
            int n = 0;
            for (const auto& lk : R.links)
                if (lk.piece == id) { l << (n++ ? ", " : "") << RigPanel::targetName (panel.proc, lk.target) << (lk.out == 1 ? " (Y)" : ""); }
            String what = rg::kindName (kind);
            if (kind == rg::Lfo) what = String (rg::lfoShapeName (pc->shape)) + " every " + evk::syncDivisionName (pc->division);
            else if (kind == rg::Drift) what = String ("Drifts every ") + evk::syncDivisionName (pc->division);
            else if (kind == rg::Follower) what = "Follows part " + String (pc->part + 1);
            else if (kind == rg::Steps) what = String (pc->length) + " steps of " + evk::syncDivisionName (pc->division);
            summary = what;
            links.setText (n == 0 ? (kind == rg::Scenes ? String ("Click a scene to go there; right-click to store one") : String ("Moves nothing yet: right-click"))
                                  : "Moves " + l, dontSendNotification);
            setDescription (summary + ". " + links.getText() + ". Right-click for its links, Learn and settings.");
            const int idx2 = R.indexOf (id);
            source = idx2 >= 0 ? "Piece " + String (idx2 + 1) : String();
            repaint();
        }
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced (6);
        b.removeFromTop (18);
        links.setBounds (b.removeFromBottom (16));
        b.removeFromBottom (2);
        switch (kind)
        {
            case rg::Knob: knob.setBounds (b.withSizeKeepingCentre (jmin (b.getWidth(), b.getHeight()), jmin (b.getWidth(), b.getHeight()))); break;
            case rg::Fader: knob.setBounds (b.withSizeKeepingCentre (40, b.getHeight())); break;
            case rg::Button: case rg::Toggle: btn.setBounds (b.withSizeKeepingCentre (jmin (b.getWidth(), 120), jmin (b.getHeight(), 40))); break;
            case rg::XY: xy.setBounds (b); break;
            case rg::Steps: steps.setBounds (b.withTrimmedTop (14)); break;
            case rg::Scenes:
            {
                const int n = scenes.size(), w = b.getWidth() / jmax (1, n / 2);
                for (int k = 0; k < n; ++k) scenes[k]->setBounds (b.getX() + (k % (n / 2)) * w, b.getY() + (k / (n / 2)) * (b.getHeight() / 2), w - 3, b.getHeight() / 2 - 3);
                break;
            }
            default: break;
        }
        body = b;
    }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (2);
        g.setColour (rg::isMover (kind) ? ui::panel2.interpolatedWith (ui::signal, 0.08f) : ui::panel2);
        g.fillRoundedRectangle (r, 6);
        g.setColour (ui::line);
        g.drawRoundedRectangle (r, 6, 1);
        g.setColour (ui::ink);
        g.setFont (ui::sans (12.0f, true));
        g.drawText (name, getLocalBounds().reduced (8, 4).removeFromTop (16).withTrimmedRight (50), Justification::centredLeft, true);
        g.setColour (ui::muted);
        g.setFont (ui::sans (10.5f));
        g.drawText (source, getLocalBounds().reduced (8, 4).removeFromTop (16), Justification::centredRight, true);
        if (rg::isMover (kind) && kind != rg::Steps)
        {
            auto b = body.toFloat();
            g.setColour (ui::muted);
            g.setFont (ui::sans (10.5f));
            g.drawText (summary, body.withHeight (14), Justification::centredLeft, true);
            b.removeFromTop (16);
            if (b.getHeight() < 6 || b.getWidth() < 10) b = b.withHeight (0);
            auto yOf = [&] (float v) { return b.getBottom() - jlimit (0.0f, 1.0f, v) * b.getHeight(); };
            g.setColour (ui::line.withAlpha (0.5f));                    // the floor and the top of its travel
            g.drawHorizontalLine (roundToInt (b.getY()), b.getX(), b.getRight());
            g.drawHorizontalLine (roundToInt (b.getBottom()), b.getX(), b.getRight());
            if (kind == rg::Lfo || kind == rg::Drift)
            {
                // the wave itself, worked out from the beat: the last cycle or two it has played, solid, up to now (the
                // line), and what's coming, faint, so you see its shape and where it is in it
                const auto P = panel.proc.livePiece (index);
                const double now = panel.proc.rigBeat();
                const double cyc = evk::syncDivisionBeats (P.division) / jlimit (0.25, 4.0, (double) P.rate);
                const double span = jlimit (1.0, 64.0, cyc * 2.5), from = now - span * 0.7;
                const float nowX = b.getX() + b.getWidth() * 0.7f;
                const int n = jmax (8, roundToInt (b.getWidth() / 1.5f));
                Path past, ahead, under;
                bool inPast = false, inAhead = false;
                for (int i = 0; i <= n; ++i)
                {
                    const float x = b.getX() + b.getWidth() * (float) i / (float) n;
                    const double beat = from + span * i / n;
                    const float y = yOf (rg::moverValue (P, beat));
                    if (x <= nowX)
                    {
                        if (! inPast) { inPast = true; past.startNewSubPath (x, y); under.startNewSubPath (x, b.getBottom()); }
                        else past.lineTo (x, y);
                        under.lineTo (x, y);
                    }
                    if (x >= nowX - b.getWidth() / (float) n)
                    {
                        if (! inAhead) { inAhead = true; ahead.startNewSubPath (x, y); } else ahead.lineTo (x, y);
                    }
                }
                under.lineTo (nowX, b.getBottom()); under.closeSubPath();
                g.setColour (ui::acc.withAlpha (0.12f));
                g.fillPath (under);
                g.setColour (ui::acc.withAlpha (0.35f));
                g.strokePath (ahead, PathStrokeType (1.3f));
                g.setColour (ui::acc);
                g.strokePath (past, PathStrokeType (1.8f));
                g.setColour (ui::ink.withAlpha (0.5f));
                g.drawVerticalLine (roundToInt (nowX), b.getY(), b.getBottom());
                const float v = panel.proc.pieceValue (index), y = yOf (v);
                g.setColour (ui::acc);
                g.fillEllipse (nowX - 3.5f, y - 3.5f, 7.0f, 7.0f);
            }
            else                                                        // a follower: what it has done, up to now
            {
                Path p, under;
                for (size_t i = 0; i < trace.size(); ++i)
                {
                    const float x = b.getX() + b.getWidth() * (float) (i + 120 - trace.size()) / 119.0f, y = yOf (trace[i]);
                    if (i == 0) { p.startNewSubPath (x, y); under.startNewSubPath (x, b.getBottom()); } else p.lineTo (x, y);
                    under.lineTo (x, y);
                }
                if (! trace.empty())
                {
                    under.lineTo (b.getRight(), b.getBottom()); under.closeSubPath();
                    g.setColour (ui::acc.withAlpha (0.12f));
                    g.fillPath (under);
                    g.setColour (ui::acc);
                    g.strokePath (p, PathStrokeType (1.6f));
                }
            }
        }
        if (kind == rg::Steps) { g.setColour (ui::muted); g.setFont (ui::sans (10.5f)); g.drawText (summary, body.withHeight (14), Justification::centredLeft, true); }
        if (dragTo.getWidth() > 0) { g.setColour (ui::focus); g.drawRoundedRectangle (r, 6, 2); }
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (kind == rg::Scenes)
                for (int k = 0; k < scenes.size(); ++k)
                    if (e.eventComponent == scenes[k]) { store (k); return; }
            panel.pieceMenu (id, this);
            return;
        }
        dragStart = e.getEventRelativeTo (this).position.toInt();
        moving = e.eventComponent == this && dragStart.y < 22;          // dragged by its name
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! moving) return;
        const auto pt = e.getEventRelativeTo (&panel).position.toInt() - dragStart + Point<int> (panel.cellW() / 2, panel.cellH() / 2);
        dragTo = Rectangle<int> (1, 1);
        setTopLeftPosition (e.getEventRelativeTo (&panel).position.toInt() - dragStart);
        cellTo = panel.cellAt (pt);
        toFront (false);
    }
    void mouseUp (const MouseEvent&) override
    {
        if (moving && dragTo.getWidth() > 0) { dragTo = {}; panel.movePiece (id, cellTo.x, cellTo.y); }
        moving = false;
    }
private:
    RigPanel& panel;
    Slider knob;
    TextButton btn;
    XYArea xy;
    StepsArea steps;
    OwnedArray<TextButton> scenes;
    Label links;
    String name, summary, source;
    std::vector<float> trace;
    Rectangle<int> body, dragTo;
    Point<int> dragStart, cellTo;
    bool loading = false, dragging = false, wasDown = false, moving = false;
};

// ---------------------------------------------------------------- a piece's links, in a call-out
class LinksPanel : public Component, private Timer
{
public:
    LinksPanel (RigPanel& p, int pieceId) : panel (p), id (pieceId)
    {
        heading.setFont (ui::sans (13.5f, true));
        addAndMakeVisible (heading);
        addTarget.onClick = [this]
        {
            Component::SafePointer<LinksPanel> safe (this);
            RigPanel::targetMenu (panel.proc, id, &addTarget, [safe] (const std::string& t)
            {
                if (safe == nullptr) return;
                safe->panel.proc.editRig ([&] (rg::Rig& r) { r.links.push_back ({ safe->id, 0, t, 0.0f, 1.0f }); }, "add a link");
                safe->rebuild();
            });
        };
        learn.onClick = [this]
        {
            panel.proc.startLearn (id, 0);
            note.setText ("Learning: move the control you want this piece to move (any FX, Clockwork, macro or pad control). Esc stops.",
                          dontSendNotification);
        };
        addTarget.setTooltip ("Pick what this piece moves");
        learn.setTooltip ("Link the next control you move (on any tab)");
        note.setFont (ui::sans (11.5f));
        note.setColour (Label::textColourId, ui::muted);
        for (Component* c : std::initializer_list<Component*> { &addTarget, &learn, &note }) addAndMakeVisible (c);
        rebuild();
        startTimerHz (4);
    }
    ~LinksPanel() override { if (panel.proc.learningPiece() == id) panel.proc.stopLearn(); }
    void rebuild()
    {
        rows.clear();
        const auto& R = panel.proc.getRig();
        const auto* pc = R.find (id);
        heading.setText ((pc != nullptr ? String (pc->name) : String ("Piece")) + " moves:", dontSendNotification);
        for (int i = 0; i < (int) R.links.size(); ++i)
        {
            const auto& L = R.links[(size_t) i];
            if (L.piece != id) continue;
            auto* row = rows.add (new Row());
            row->index = i;
            row->what.setText (RigPanel::targetName (panel.proc, L.target), dontSendNotification);
            row->what.setFont (ui::sans (12.0f));
            for (auto* s : { &row->lo, &row->hi })
            {
                s->setSliderStyle (Slider::LinearBar);
                s->setRange (0.0, 1.0, 0.01);
                s->textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
                s->valueFromTextFunction = [] (const String& t) { return t.getDoubleValue() / 100.0; };
                row->addAndMakeVisible (*s);
            }
            row->lo.setValue (L.lo, dontSendNotification); row->hi.setValue (L.hi, dontSendNotification);
            row->lo.setTitle (row->what.getText() + ": from (at the piece's 0)");
            row->hi.setTitle (row->what.getText() + ": to (at the piece's 100%)");
            row->lo.setTooltip ("Where the target is when the piece is at 0");
            row->hi.setTooltip ("Where the target is when the piece is at 100% (below From turns it round)");
            const int li = i;
            auto push = [this, li, row] { panel.proc.editRig ([&] (rg::Rig& r) { if (li < (int) r.links.size()) { r.links[(size_t) li].lo = (float) row->lo.getValue(); r.links[(size_t) li].hi = (float) row->hi.getValue(); } }, "link range"); };
            row->lo.onValueChange = push; row->hi.onValueChange = push;
            row->y.setButtonText ("Y");
            row->y.setTooltip ("Use the pad's Y rather than its X");
            row->y.setToggleState (L.out == 1, dontSendNotification);
            row->y.onClick = [this, li, row] { panel.proc.editRig ([&] (rg::Rig& r) { if (li < (int) r.links.size()) r.links[(size_t) li].out = row->y.getToggleState() ? 1 : 0; }, "X or Y"); };
            row->remove.setButtonText ("Remove");
            row->remove.onClick = [this, li] { panel.proc.editRig ([&] (rg::Rig& r) { if (li < (int) r.links.size()) r.links.erase (r.links.begin() + li); }, "remove a link"); rebuild(); };
            row->addAndMakeVisible (row->what);
            if (pc != nullptr && pc->kind == rg::XY) row->addAndMakeVisible (row->y);
            row->addAndMakeVisible (row->remove);
            addAndMakeVisible (row);
        }
        if (rows.isEmpty()) note.setText ("Nothing yet: Add a target, or Learn.", dontSendNotification);
        else if (panel.proc.learningPiece() != id) note.setText ("From and To: where each target is at the piece's 0 and 100%.", dontSendNotification);
        setSize (560, 96 + rows.size() * 32);
        resized();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        heading.setBounds (r.removeFromTop (22));
        for (auto* row : rows)
        {
            row->setBounds (r.removeFromTop (30));
            auto b = row->getLocalBounds();
            row->remove.setBounds (b.removeFromRight (70).reduced (2, 3));
            if (row->y.isVisible()) row->y.setBounds (b.removeFromRight (40));
            row->hi.setBounds (b.removeFromRight (90).reduced (2, 3));
            row->lo.setBounds (b.removeFromRight (90).reduced (2, 3));
            row->what.setBounds (b);
            r.removeFromTop (2);
        }
        r.removeFromTop (4);
        auto b = r.removeFromTop (28);
        addTarget.setBounds (b.removeFromLeft (130).reduced (0, 1));
        b.removeFromLeft (8);
        learn.setBounds (b.removeFromLeft (90).reduced (0, 1));
        note.setBounds (r);
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
    bool keyPressed (const KeyPress& k) override { if (k == KeyPress::escapeKey) { panel.proc.stopLearn(); return true; } return false; }
private:
    struct Row : public Component { int index = 0; Label what; Slider lo, hi; ToggleButton y; TextButton remove; };
    void timerCallback() override
    {
        int n = 0;
        for (const auto& L : panel.proc.getRig().links) n += L.piece == id;
        if (n != rows.size()) rebuild();                // Learn linked something
    }
    RigPanel& panel;
    int id;
    Label heading, note;
    TextButton addTarget { "Add a target..." }, learn { "Learn" };
    OwnedArray<Row> rows;
};

// ---------------------------------------------------------------- a mover's (or a scene bank's) settings
class SettingsPanel : public Component
{
public:
    SettingsPanel (RigPanel& p, int pieceId) : panel (p), id (pieceId)
    {
        const auto* pc = panel.proc.getRig().find (id);
        if (pc == nullptr) { setSize (200, 40); return; }
        kind = pc->kind;
        heading.setText (String (pc->name) + ": " + rg::kindName (kind), dontSendNotification);
        heading.setFont (ui::sans (13.5f, true));
        addAndMakeVisible (heading);
        auto addRow = [this] (const String& label, Component& c) { auto* l = labels.add (new Label ({}, label)); l->setFont (ui::sans (12.0f)); addAndMakeVisible (l); addAndMakeVisible (c); order.push_back ({ l, &c }); c.setTitle (label); };
        auto slider = [] (Slider& s, double lo, double hi, double step, double v) { s.setSliderStyle (Slider::LinearHorizontal); s.setTextBoxStyle (Slider::TextBoxRight, false, 64, 20); s.setRange (lo, hi, step); s.setValue (v, dontSendNotification); };
        if (kind == rg::Lfo)
        {
            for (int k = 0; k < rg::NumLfoShapes; ++k) shape.addItem (rg::lfoShapeName (k), k + 1);
            shape.setSelectedId (pc->shape + 1, dontSendNotification);
            shape.onChange = [this] { edit ([&] (rg::Piece& q) { q.shape = shape.getSelectedId() - 1; }); };
            addRow ("Shape", shape);
        }
        if (rg::isMover (kind) && kind != rg::Follower)
        {
            for (int k = 0; k < evk::kSyncDivisions; ++k) division.addItem (evk::syncDivisionName (k), k + 1);
            division.setSelectedId (pc->division + 1, dontSendNotification);
            division.onChange = [this] { edit ([&] (rg::Piece& q) { q.division = division.getSelectedId() - 1; }); };
            addRow (kind == rg::Steps ? "Each step" : kind == rg::Drift ? "A new point every" : "A cycle every", division);
            slider (rate, 0.25, 4.0, 0.01, pc->rate);
            rate.setSkewFactorFromMidPoint (1.0);
            rate.textFromValueFunction = [] (double v) { return "x" + String (v, 2); };
            rate.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.rate = (float) rate.getValue(); }); };
            addRow ("Speed", rate);
        }
        if (kind == rg::Follower)
        {
            for (int c = 0; c < 16; ++c) part.addItem ("Part " + String (c + 1), c + 1);
            part.setSelectedId (pc->part + 1, dontSendNotification);
            part.onChange = [this] { edit ([&] (rg::Piece& q) { q.part = part.getSelectedId() - 1; }); };
            addRow ("Listens to", part);
            slider (attack, 0.001, 1.0, 0.001, pc->attack); attack.setSkewFactorFromMidPoint (0.05); attack.setTextValueSuffix (" s");
            attack.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.attack = (float) attack.getValue(); }); };
            addRow ("Rises in", attack);
            slider (release, 0.01, 4.0, 0.01, pc->release); release.setSkewFactorFromMidPoint (0.4); release.setTextValueSuffix (" s");
            release.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.release = (float) release.getValue(); }); };
            addRow ("Falls in", release);
        }
        if (kind == rg::Steps)
        {
            slider (length, 1, rg::kSteps, 1, pc->length);
            length.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.length = roundToInt (length.getValue()); }); };
            addRow ("Steps", length);
            glideB.setButtonText ("Slide from step to step");
            glideB.setToggleState (pc->glide, dontSendNotification);
            glideB.onClick = [this] { edit ([&] (rg::Piece& q) { q.glide = glideB.getToggleState(); }); };
            addRow ("", glideB);
        }
        if (kind == rg::Drift || (kind == rg::Lfo))
        {
            slider (seed, 1, 999, 1, pc->seed);
            seed.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.seed = roundToInt (seed.getValue()); }); };
            addRow ("Seed (random)", seed);
        }
        if (rg::isMover (kind))
        {
            slider (depth, 0, 1, 0.01, pc->depth);
            depth.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
            depth.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.depth = (float) depth.getValue(); }); };
            addRow ("Depth", depth);
            slider (centre, 0, 1, 0.01, pc->centre);
            centre.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
            centre.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.centre = (float) centre.getValue(); }); };
            addRow ("Around", centre);
        }
        if (kind == rg::Scenes)
        {
            slider (glideS, 0, 10, 0.05, pc->glideSeconds);
            glideS.setSkewFactorFromMidPoint (1.0);
            glideS.setTextValueSuffix (" s");
            glideS.onValueChange = [this] { edit ([&] (rg::Piece& q) { q.glideSeconds = (float) glideS.getValue(); }); };
            addRow ("Glide", glideS);
        }
        setSize (380, 40 + (int) order.size() * 32);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        heading.setBounds (r.removeFromTop (24));
        for (auto& [l, c] : order)
        {
            auto row = r.removeFromTop (30);
            l->setBounds (row.removeFromLeft (120));
            c->setBounds (row.reduced (0, 3));
            r.removeFromTop (2);
        }
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
private:
    void edit (const std::function<void (rg::Piece&)>& f) { panel.proc.editRig ([&] (rg::Rig& r) { if (auto* q = r.find (id)) f (*q); }, "settings"); panel.refresh(); }
    RigPanel& panel;
    int id, kind = 0;
    Label heading;
    OwnedArray<Label> labels;
    std::vector<std::pair<Label*, Component*>> order;
    ComboBox shape, division, part;
    Slider rate, attack, release, length, seed, depth, centre, glideS;
    ToggleButton glideB;
};

} // namespace panelui

// ---------------------------------------------------------------- the panel
RigPanel::RigPanel (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Perform panel");
    add.setTooltip ("Add a control, a mover or a scene bank");
    add.onClick = [this]
    {
        PopupMenu m;
        m.addSectionHeader ("Controls: you move them");
        for (int k : { rg::Knob, rg::Fader, rg::Button, rg::Toggle, rg::XY }) m.addItem (k + 1, rg::kindName (k));
        m.addSectionHeader ("Movers: they move by themselves, in time");
        for (int k : { rg::Lfo, rg::Drift, rg::Follower, rg::Steps }) m.addItem (k + 1, rg::kindName (k));
        m.addSectionHeader ("Scenes: the whole panel, stored and recalled");
        m.addItem (rg::Scenes + 1, "Scene bank (8 scenes)");
        const bool full = (int) proc.getRig().pieces.size() >= rg::kMaxPieces;
        if (full) m.addItem (-1, "The panel is full (16 pieces)", false);
        Component::SafePointer<RigPanel> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&add), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            int made = 0;
            safe->proc.editRig ([&] (rg::Rig& g) { made = g.add (r - 1); }, String ("add ") + rg::kindName (r - 1));
            safe->refresh();
            if (made > 0) AccessibilityHandler::postAnnouncement (String ("Added ") + rg::kindName (r - 1) + ". Right-click it to choose what it moves.",
                                                                  AccessibilityHandler::AnnouncementPriority::medium);
        });
    };
    addAndMakeVisible (add);
    help.setText ("Add pieces, then right-click one for what it moves (Links), Learn, its settings and size. Drag a piece by its name to move it. "
                  "Each piece is also a mod matrix source (Piece 1-16) for the voice's own parameters.", dontSendNotification);
    help.setFont (ui::sans (12.0f));
    help.setColour (Label::textColourId, ui::muted);
    addAndMakeVisible (help);
    learnLine.setFont (ui::sans (12.0f, true));
    learnLine.setColour (Label::textColourId, ui::signal);
    addAndMakeVisible (learnLine);
    proc.onLearned = [this] (const String& s) { learnLine.setText ("Learn: " + s, dontSendNotification); refresh(); };
    refresh();
    startTimerHz (30);
}

RigPanel::~RigPanel() { proc.onLearned = nullptr; if (proc.learningPiece() != 0) proc.stopLearn(); }

void RigPanel::refresh()
{
    seenSerial = proc.rigSerial();
    const auto& R = proc.getRig();
    bool same = (int) views.size() == (int) R.pieces.size();
    for (int i = 0; same && i < views.size(); ++i) same = views[i]->id == R.pieces[(size_t) i].id;
    if (! same)
    {
        views.clear();
        for (const auto& pc : R.pieces) addAndMakeVisible (views.add (new panelui::PieceView (*this, pc.id)));
    }
    for (auto* v : views) v->update (true);
    resized();
}

void RigPanel::resized()
{
    auto r = getLocalBounds().reduced (4);
    auto head = r.removeFromTop (30);
    add.setBounds (head.removeFromLeft (140).reduced (0, 2));
    head.removeFromLeft (10);
    learnLine.setBounds (head.removeFromRight (jmin (360, head.getWidth() / 2)));
    help.setBounds (head);
    top = r.getY() + 4;
    cw = jmax (60, r.getWidth() / rg::kCols);
    ch = jlimit (80, 130, cw);
    const auto& R = proc.getRig();
    for (auto* v : views)
        if (const auto* pc = R.find (v->id)) v->setBounds (cellBounds (pc->col, pc->row, pc->w, pc->h));
    setSize (getWidth(), jmax (getHeight(), top + (R.rows() + 1) * ch));
}

Rectangle<int> RigPanel::cellBounds (int col, int row, int w, int h) const { return { 4 + col * cw, top + row * ch, w * cw - 4, h * ch - 4 }; }
Point<int> RigPanel::cellAt (Point<int> p) const { return { jlimit (0, rg::kCols - 1, (p.x - 4) / jmax (1, cw)), jmax (0, (p.y - top) / jmax (1, ch)) }; }

void RigPanel::movePiece (int pieceId, int col, int row)
{
    bool moved = false;
    proc.editRig ([&] (rg::Rig& r)
    {
        auto* p = r.find (pieceId);
        if (p != nullptr && r.fits (col, row, p->w, p->h, pieceId)) { p->col = col; p->row = row; moved = true; }
    }, "move a piece");
    if (! moved) AccessibilityHandler::postAnnouncement ("It doesn't fit there", AccessibilityHandler::AnnouncementPriority::low);
    refresh();
}

void RigPanel::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    const auto& R = proc.getRig();
    g.setColour (ui::line.withAlpha (0.25f));
    const int rows = R.rows() + 1;
    for (int c = 0; c < rg::kCols; ++c)
        for (int r = 0; r < rows; ++r)
            g.drawRoundedRectangle (cellBounds (c, r, 1, 1).toFloat().reduced (2), 5, 1);
    if (R.pieces.empty())
    {
        g.setColour (ui::muted);
        g.setFont (ui::sans (14.0f));
        g.drawFittedText ("An empty panel. \"Add a piece...\" puts a knob, fader, button, toggle or XY pad here, a mover (an LFO, a random "
                          "drift, an envelope follower or a step sequencer) or a bank of scenes.", getLocalBounds().reduced (40).withTrimmedTop (60),
                          Justification::centredTop, 4);
    }
}

void RigPanel::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu()) add.triggerClick();
}

void RigPanel::timerCallback()
{
    if (proc.rigSerial() != seenSerial) { seenSerial = proc.rigSerial(); refresh(); return; }   // changed (an undo, Learn ...)
    for (auto* v : views) v->update (false);
}

void RigPanel::pieceMenu (int pieceId, Component* near)
{
    const auto* pc = proc.getRig().find (pieceId);
    if (pc == nullptr) return;
    PopupMenu m, size;
    m.addSectionHeader (pc->name);
    if (pc->kind != rg::Scenes)
    {
        m.addItem (1, "Links: what it moves...");
        m.addItem (2, "Learn: link the next control I move");
    }
    if (rg::isMover (pc->kind) || pc->kind == rg::Scenes) m.addItem (3, "Settings...");
    m.addItem (4, "Rename...");
    size.addItem (10, "Wider", pc->col + pc->w < rg::kCols);
    size.addItem (11, "Narrower", pc->w > 1);
    size.addItem (12, "Taller");
    size.addItem (13, "Shorter", pc->h > 1);
    m.addSubMenu ("Size", size);
    m.addSeparator();
    m.addItem (20, "Delete");
    Component::SafePointer<RigPanel> safe (this);
    Component::SafePointer<Component> at (near);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (near), [safe, at, pieceId] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto& P = safe->proc;
        auto* target = at != nullptr ? at.getComponent() : (Component*) safe.getComponent();
        if (r == 1) safe->openLinks (pieceId, target);
        else if (r == 2)
        {
            P.startLearn (pieceId, 0);
            safe->learnLine.setText ("Learn: move the control this piece should move (on any tab). Right-click the piece again to stop.", dontSendNotification);
        }
        else if (r == 3) safe->openSettings (pieceId, target);
        else if (r == 4)
        {
            auto* aw = new AlertWindow ("Rename", "A name for this piece", MessageBoxIconType::NoIcon);
            aw->addTextEditor ("name", P.getRig().find (pieceId) != nullptr ? String (P.getRig().find (pieceId)->name) : String());
            aw->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
            aw->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
            aw->enterModalState (true, ModalCallbackFunction::create ([safe, aw, pieceId] (int ok)
            {
                if (safe != nullptr && ok == 1)
                {
                    const auto nm = aw->getTextEditorContents ("name").trim().substring (0, 24).toStdString();
                    if (! nm.empty()) safe->proc.editRig ([&] (rg::Rig& g) { if (auto* q = g.find (pieceId)) q->name = nm; }, "rename");
                    safe->refresh();
                }
            }), true);
        }
        else if (r >= 10 && r <= 13)
        {
            P.editRig ([&] (rg::Rig& g)
            {
                auto* q = g.find (pieceId);
                if (q == nullptr) return;
                int w = q->w + (r == 10 ? 1 : r == 11 ? -1 : 0), h = q->h + (r == 12 ? 1 : r == 13 ? -1 : 0);
                if (w >= 1 && h >= 1 && g.fits (q->col, q->row, w, h, pieceId)) { q->w = w; q->h = h; }
            }, "resize");
            safe->refresh();
        }
        else if (r == 20) { P.editRig ([&] (rg::Rig& g) { g.remove (pieceId); }, "delete a piece"); safe->refresh(); }
    });
}

void RigPanel::openLinks (int pieceId, Component* near)
{
    auto c = std::make_unique<panelui::LinksPanel> (*this, pieceId);
    CallOutBox::launchAsynchronously (std::move (c), near->getScreenBounds(), nullptr);
}

void RigPanel::openSettings (int pieceId, Component* near)
{
    auto c = std::make_unique<panelui::SettingsPanel> (*this, pieceId);
    CallOutBox::launchAsynchronously (std::move (c), near->getScreenBounds(), nullptr);
}

String RigPanel::targetName (const EvenkeelProcessor& p, const std::string& t)
{
    if (t == "tempo") return "Tempo";
    if (t.rfind ("piece:", 0) == 0)
    {
        const int id = std::atoi (t.c_str() + 6);
        const auto colon = t.find (':', 6);
        const std::string f = colon == std::string::npos ? std::string() : t.substr (colon + 1);
        const int idx = p.getRig().indexOf (id);
        const auto* pc = p.getRig().find (id);
        String n = pc != nullptr ? String (pc->name) : "Piece " + String (idx + 1);
        return n + (f == "y" ? " (Y)" : f == "depth" ? ": depth" : f == "rate" ? ": speed" : String());
    }
    int a = 0, b = 0;
    if (std::sscanf (t.c_str(), "cc:%d:%d", &a, &b) == 2 && b == 10) return "Part " + String (a + 1) + ": Pan";
    if (std::sscanf (t.c_str(), "cc:%d:%d", &a, &b) == 2 && b == 74) return "Part " + String (a + 1) + ": Brightness (CC 74)";
    return AutomationView::laneName (p, t);
}

void RigPanel::targetMenu (EvenkeelProcessor& p, int pieceId, Component* near, std::function<void (const std::string&)> chosen)
{
    PopupMenu m, parts, perform, fx, clock, pieces;
    std::vector<std::string> targets;
    auto add = [&] (PopupMenu& menu, const String& label, const std::string& t) { targets.push_back (t); menu.addItem ((int) targets.size(), label); };
    for (int pt = 0; pt < 16; ++pt)
    {
        PopupMenu sub;
        for (auto [cc, n] : std::initializer_list<std::pair<int, const char*>> { { 7, "Volume" }, { 10, "Pan" }, { 11, "Expression" }, { 1, "Mod wheel" }, { 2, "Breath" }, { 4, "Foot" } })
            add (sub, n, "cc:" + std::to_string (pt) + ":" + std::to_string (cc));
        const auto& part = p.getPart (pt);
        parts.addSubMenu ("Part " + String (pt + 1) + (part.voice != nullptr ? "  " + String (part.voice->name).trim() : String()), sub);
    }
    for (int k = 1; k <= 4; ++k) add (perform, AutomationView::laneName (p, "macro" + std::to_string (k)), "macro" + std::to_string (k));
    add (perform, "Pad X", "padX");
    add (perform, "Pad Y", "padY");
    add (perform, "Tempo", "tempo");
    for (int b = 0; b < evk::kFxBuses; ++b)
    {
        PopupMenu sub, sends;
        add (sub, "Return", "fx" + std::to_string (b + 1) + "ret");
        for (int pt = 0; pt < 16; ++pt) add (sends, "From part " + String (pt + 1), "fx" + std::to_string (b + 1) + "send" + std::to_string (pt + 1));
        add (sends, "From the keyboard", "fx" + std::to_string (b + 1) + "sendKbd");
        sub.addSubMenu ("Send", sends);
        for (int sl = 0; sl < evk::kFxSlots; ++sl)
        {
            const int type = p.fxSlotType (b, sl);
            if (type == evk::FxNone) continue;
            PopupMenu slot;
            add (slot, "Mix", "fx" + std::to_string (b + 1) + "s" + std::to_string (sl + 1) + "mix");
            for (int i : evk::fxMainParams (type))
                if (i >= 0) add (slot, evk::fxParams (type)[(size_t) i].name, "fx" + std::to_string (b + 1) + "s" + std::to_string (sl + 1) + "v" + std::to_string (i));
            sub.addSubMenu ("Slot " + String (sl + 1) + ": " + evk::fxTypeName (type), slot);
        }
        fx.addSubMenu ("FX " + String (b + 1), sub);
    }
    {
        PopupMenu onOff, moves;
        for (int n = 1; n <= 8; ++n) add (onOff, "Rhythm lane " + String (n), "eu" + std::to_string (n) + "on");
        for (int n = 1; n <= 4; ++n) add (onOff, "Turing machine " + String (n), "tm" + std::to_string (n) + "on");
        for (auto [id, nm] : std::initializer_list<std::pair<const char*, const char*>> { { "grOn", "Grids" }, { "bb1on", "Bouncing ball 1" }, { "bb2on", "Bouncing ball 2" },
                                                                                           { "phOn", "Phasing" }, { "ca1on", "Cellular 1" }, { "ca2on", "Cellular 2" },
                                                                                           { "mk1on", "Markov 1" }, { "mk2on", "Markov 2" }, { "mmOn", "Metamorph" } })
            add (onOff, nm, id);
        for (const char* id : { "grX", "grY", "grChaos", "tm1lock", "tm1dens", "tm2lock", "tm2dens", "phDrift", "mk1wild", "bb1bounce", "ca1rule" })
            if (EvenkeelProcessor::isClockTarget (id)) add (moves, AutomationView::laneName (p, id).fromFirstOccurrenceOf ("Clockwork: ", false, false), id);
        clock.addSubMenu ("On and off", onOff);
        clock.addSubMenu ("Controls", moves);
    }
    for (const auto& pc : p.getRig().pieces)
    {
        if (pc.id == pieceId) continue;
        const std::string me = "piece:" + std::to_string (pc.id);
        if (rg::isControl (pc.kind)) { add (pieces, String (pc.name), me); if (pc.kind == rg::XY) add (pieces, String (pc.name) + " (Y)", me + ":y"); }
        if (rg::isMover (pc.kind)) { add (pieces, String (pc.name) + ": depth", me + ":depth"); add (pieces, String (pc.name) + ": speed", me + ":rate"); }
    }
    m.addSubMenu ("A part (volume, pan, expression ...)", parts);
    m.addSubMenu ("Perform (macros, pad) and tempo", perform);
    m.addSubMenu ("The FX buses", fx);
    m.addSubMenu ("Clockwork", clock);
    m.addSubMenu ("Another piece", pieces, pieces.getNumItems() > 0);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (near), [targets, chosen] (int r)
    {
        if (r > 0 && r <= (int) targets.size() && chosen) chosen (targets[(size_t) r - 1]);
    });
}
