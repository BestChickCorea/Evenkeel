// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PatternGrid.h"
#include "Theme.h"
#include "../core/WmWaves.h"

using namespace juce;

PatternGrid::PatternGrid (EvenkeelProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    setTitle ("Step grid");
    setDescription ("Rows are sounds or notes, columns are steps. Arrow keys pick a step, Space turns it on or off, Delete turns it off. "
                    "Click to turn a step on or off, drag to paint several, right-click or Shift-click to select one without changing it.");
}

PatternGrid::~PatternGrid() { if (auditioning >= 0) proc.keyboardState.noteOff (1, auditioning, 0.0f); }

const evk::Pattern* PatternGrid::pat() const
{
    static const evk::Pattern none;
    const auto* p = proc.getSequence().patternAt (pattern);
    return p != nullptr ? p : &none;
}

const evk::Voice* PatternGrid::patternVoice() const
{
    const auto* d = proc.getDisk();
    if (d == nullptr) return nullptr;
    const auto& q = proc.getSequence();
    const int part = pattern >= 1000 && pattern - 1000 < (int) q.clips.size() ? q.clips[(size_t) pattern - 1000].part : q.channel[15];   // a clip: its part's voice
    if (const auto* v = proc.getPart (jlimit (0, 15, part)).voice; v != nullptr) return v;   // (a stand-in voice too)
    int k = proc.getPart (jlimit (0, 15, part)).voiceIndex;
    if (k < 0 || k >= (int) d->voices.size()) k = proc.getVoiceIndex();
    return k >= 0 && k < (int) d->voices.size() ? &d->voices[(size_t) k] : nullptr;
}

String PatternGrid::rowName (int note) const
{
    String n (evk::noteName (note));
    if (const auto* v = patternVoice(); v != nullptr && v->isDrumSet && note >= 36 && note - 36 < (int) v->drumKeys.size())
    {
        const auto& k = v->drumKeys[(size_t) note - 36];
        n << "  " << (k.source == 1 ? String (evk::WaveBank::cardName (k.wave)) : String (evk::WaveBank::presetName (k.wave)));
    }
    return n;
}

int PatternGrid::kitKeyFor (int gm) const
{
    const auto* v = patternVoice();
    if (v == nullptr || ! v->isDrumSet) return gm;
    struct Want { int key; std::vector<const char*> words; };
    static const Want wants[] = { { 36, { "bd", "kick" } }, { 38, { "sd", "snare" } }, { 39, { "clap" } },
                                  { 42, { "hh closed", "hh cl", "closed", "hh light", "hh mid", "hh pedal", "hihat", "hh" } },
                                  { 46, { "hh open", "open" } }, { 44, { "hh pedal", "pedal", "hh closed", "hh" } },
                                  { 49, { "crash", "cymbal" } }, { 51, { "ride", "crash", "cymbal" } }, { 37, { "rim", "sd 1 rim", "clap" } },
                                  { 48, { "tom 1", "tom1", "hi tom", "tom" } }, { 45, { "tom 2", "tom2", "low tom", "tom" } },
                                  { 54, { "tamb", "shaker" } }, { 56, { "cowbell", "bell", "analg perc", "perc" } },
                                  { 70, { "shaker", "tamb", "maraca" } } };
    for (const auto& w : wants)
    {
        if (w.key != gm) continue;
        for (auto* word : w.words)          // words in order of preference, each over the whole kit
            for (int k = 0; k < (int) v->drumKeys.size(); ++k)
            {
                const auto& dk = v->drumKeys[(size_t) k];
                const String name = String (dk.source == 1 ? evk::WaveBank::cardName (dk.wave) : evk::WaveBank::presetName (dk.wave)).toLowerCase();
                if (name.contains (word) && ! name.contains ("roll")) return 36 + k;
            }
    }
    return gm;
}

void PatternGrid::setPattern (int n)
{
    pattern = n >= 1000 ? n : jlimit (1, 99, n);          // 1000 + n: clip n
    selStep = 0;
    // a pattern with no notes starts with a useful set of rows: drum sounds on a drum voice, a scale otherwise
    if (! startRows.count (pattern))
    {
        const auto* v = patternVoice();
        std::vector<int> start = v != nullptr && v->isDrumSet ? std::vector<int> { 49, 46, 42, 39, 38, 36 }
                                                               : std::vector<int> { 72, 71, 69, 67, 65, 64, 62, 60 };
        for (auto& k : start) k = kitKeyFor (k);
        startRows[pattern].insert (start.begin(), start.end());
    }
    const auto r = rows();
    selNote = r.empty() ? -1 : r.back();
    refresh();
}

void PatternGrid::setStepTicks (int t) { stepTicks = jmax (6, t); selStep = jmin (selStep, steps() - 1); refresh(); }

std::vector<int> PatternGrid::rows() const
{
    std::set<int> notes (extraRows.count (pattern) ? extraRows.at (pattern) : std::set<int> {});
    bool any = false;
    for (const auto& e : pat()->events) if (e.kind == evk::TrackEvent::Note) { notes.insert (e.a); any = true; }
    if (! any && startRows.count (pattern)) notes.insert (startRows.at (pattern).begin(), startRows.at (pattern).end());
    return std::vector<int> (notes.rbegin(), notes.rend());      // high notes at the top
}

void PatternGrid::reset() { extraRows.clear(); startRows.clear(); setPattern (pattern); }

void PatternGrid::voiceChanged()
{
    startRows.clear();                       // the starting set follows the voice (a new disk: new sounds)
    setPattern (pattern);
}

void PatternGrid::addRow (int note) { extraRows[pattern].insert (jlimit (0, 127, note)); select (note, selStep, true); refresh(); }

void PatternGrid::removeRow (int note)
{
    const int n = pattern;
    bool any = false;
    for (const auto& e : pat()->events) any |= e.kind == evk::TrackEvent::Note && e.a == note;
    extraRows[pattern].erase (note);
    startRows[pattern].erase (note);
    if (any)
        proc.editSequence ([=] (evk::Sequence& s)
        {
            auto* pp = s.patternAt (n);
            if (pp == nullptr) return;
            auto& ev = pp->events;
            ev.erase (std::remove_if (ev.begin(), ev.end(), [&] (const evk::TrackEvent& e) { return e.kind == evk::TrackEvent::Note && e.a == note; }), ev.end());
        }, "Remove row " + String (evk::noteName (note)) + (n >= 1000 ? String (" (clip)") : " (pattern " + String (n) + ")"));
    const auto r = rows();
    selNote = r.empty() ? -1 : r.front();
    refresh();
    if (onSelectionChanged) onSelectionChanged();
}

int PatternGrid::steps() const
{
    const auto* p = pat();
    const auto& s = proc.getSequence();
    const uint32_t len = p->empty() ? (uint32_t) jlimit (1, 32, proc.newPatternBars) * s.ticksPerBar()
                                    : (uint32_t) p->bars * evk::Sequence::ticksPerBar (p->beatsPerBar, p->beatUnit);
    return jmax (1, (int) ((len + (uint32_t) stepTicks - 1) / (uint32_t) stepTicks));
}

void PatternGrid::fitTo (int viewWidth, int viewHeight)
{
    const int n = steps();
    cellW = jmax (20, (viewWidth - labelW - 2) / n);
    setSize (jmax (viewWidth, labelW + n * cellW + 1), jmax (viewHeight, headH + (int) rows().size() * rowH + 1));
}

void PatternGrid::refresh()
{
    if (auto* vp = findParentComponentOfClass<Viewport>()) fitTo (vp->getMaximumVisibleWidth(), vp->getMaximumVisibleHeight());
    repaint();
}

void PatternGrid::setPlayTick (double t)
{
    if (t == playTick) return;
    const int before = playTick < 0 ? -1 : (int) (playTick / stepTicks), after = t < 0 ? -1 : (int) (t / stepTicks);
    playTick = t;
    if (before != after) repaint();
}

Rectangle<int> PatternGrid::viewArea() const
{
    if (auto* vp = findParentComponentOfClass<Viewport>()) return vp->getViewArea();
    return getLocalBounds();
}

bool PatternGrid::isOn (int note, int step, bool* onGrid) const
{
    return evk::findStepNote (*pat(), note, (uint32_t) (step * stepTicks), (uint32_t) stepTicks, onGrid) >= 0;
}

bool PatternGrid::cellAt (Point<int> p, int& note, int& step) const
{
    const auto r = rows();
    const int row = (p.y - headH) / rowH;
    if (p.y < headH || row < 0 || row >= (int) r.size()) return false;
    step = (p.x - labelW) / cellW;
    if (p.x < labelW || step < 0 || step >= steps()) return false;
    note = r[(size_t) row];
    return true;
}

void PatternGrid::paint (Graphics& g)
{
    const auto view = viewArea();
    const auto r = rows();
    const int n = steps();
    const auto* p = pat();
    const int beat = jmax (1, (int) (evk::Sequence::ppq * 4 / jmax (1, p->empty() ? proc.getSequence().beatUnit : p->beatUnit)) / stepTicks);
    const int bar = beat * (p->empty() ? proc.getSequence().beatsPerBar : p->beatsPerBar);
    const int play = playTick < 0 ? -1 : (int) (playTick / stepTicks);
    g.fillAll (ui::panel);
    // cells
    for (int i = 0; i < n; ++i)
    {
        const int x = labelW + i * cellW;
        if (x + cellW < view.getX() + labelW || x > view.getRight()) continue;
        if ((i / beat) % 2 == 1) { g.setColour (ui::panel2.withAlpha (0.6f)); g.fillRect (x, headH, cellW, (int) r.size() * rowH); }
        if (i == play) { g.setColour (ui::acc.withAlpha (0.16f)); g.fillRect (x, headH, cellW, (int) r.size() * rowH); }
        for (size_t row = 0; row < r.size(); ++row)
        {
            const int note = r[row], y = headH + (int) row * rowH;
            auto cell = Rectangle<int> (x, y, cellW, rowH).reduced (2, 3);
            bool onGrid = false;
            const int idx = evk::findStepNote (*p, note, (uint32_t) (i * stepTicks), (uint32_t) stepTicks, &onGrid);
            bool on = idx >= 0;
            if (painting && std::find (painted.begin(), painted.end(), std::make_pair (note, i)) != painted.end()) on = paintOn;
            g.setColour (ui::line.withAlpha (0.5f));
            g.drawRoundedRectangle (cell.toFloat(), 3.0f, 0.8f);
            if (on)
            {
                const evk::TrackEvent* e = idx >= 0 ? &p->events[(size_t) idx] : nullptr;
                const int vel = e != nullptr ? e->b : newVelocity, chance = e != nullptr ? e->chance : 100, ratchet = e != nullptr ? e->ratchet : 1;
                const float a = (0.35f + 0.65f * vel / 127.0f) * (chance < 100 ? 0.4f + 0.6f * chance / 100.0f : 1.0f);
                if (idx >= 0 && ! onGrid && ! painting)
                {
                    g.setColour (ui::acc.withAlpha (a));            // a note between steps: a ring
                    g.drawEllipse (cell.toFloat().withSizeKeepingCentre (10, 10), 2.0f);
                }
                else
                {
                    g.setColour (ui::acc.withAlpha (a));
                    g.fillRoundedRectangle (cell.toFloat(), 3.0f);
                    if (chance < 100)
                    {
                        Path path; path.addRoundedRectangle (cell.toFloat(), 3.0f);
                        const float dash[] = { 3.f, 2.f };
                        PathStrokeType (1.2f).createDashedStroke (path, path, dash, 2);
                        g.setColour (ui::ink); g.fillPath (path);
                    }
                    g.setColour (ui::chassis);
                    for (int k = 1; k < ratchet; ++k) g.drawVerticalLine (cell.getX() + cell.getWidth() * k / ratchet, (float) cell.getY() + 2, (float) cell.getBottom() - 2);
                    if (e != nullptr && e->cond != evk::TrackEvent::Always)     // a play condition: a corner cut
                    {
                        Path tri; const float cx = (float) cell.getX(), cy = (float) cell.getY();
                        tri.addTriangle (cx, cy, cx + 8, cy, cx, cy + 8);
                        g.setColour (ui::ink); g.fillPath (tri);
                    }
                    if (e != nullptr && evk::anyLocks (e->locks))              // parameter locks: a dot
                    {
                        g.setColour (ui::ink);
                        g.fillEllipse ((float) cell.getRight() - 7, (float) cell.getBottom() - 7, 4.f, 4.f);
                    }
                }
            }
            if (note == selNote && i == selStep && hasKeyboardFocus (false))
            {
                g.setColour (ui::focus);
                g.drawRoundedRectangle (cell.toFloat().expanded (1.5f), 3.0f, 2.0f);
            }
            else if (note == selNote && i == selStep)
            {
                g.setColour (ui::ink.withAlpha (0.7f));
                g.drawRoundedRectangle (cell.toFloat().expanded (1.0f), 3.0f, 1.2f);
            }
        }
        if (i % bar == 0) { g.setColour (ui::muted.withAlpha (0.6f)); g.drawVerticalLine (x, (float) headH, (float) (headH + (int) r.size() * rowH)); }
    }
    // the header (step numbers, bars) and the row names stay in view while the grid scrolls
    g.setColour (ui::panel);
    g.fillRect (view.getX(), view.getY(), view.getWidth(), headH);
    g.setFont (ui::mono (10.5f));
    for (int i = 0; i < n; ++i)
    {
        const int x = labelW + i * cellW;
        if (x < view.getX() + labelW - 3 * cellW || x > view.getRight()) continue;
        if (i % bar == 0)          // a bar: its number, bold
        {
            g.setColour (i / bar == play / bar && play >= 0 ? ui::acc : ui::ink);
            g.setFont (ui::sans (11.5f, true));
            g.drawText ("Bar " + String (i / bar + 1), x + 3, view.getY(), cellW * 3, headH, Justification::centredLeft);
        }
        else if (i % beat == 0 && cellW * beat >= 40)    // a beat within the bar: its number
        {
            g.setColour (ui::muted);
            g.setFont (ui::mono (10.5f));
            g.drawText (String (i % bar / beat + 1), x, view.getY(), cellW, headH, Justification::centred);
        }
    }
    g.setColour (ui::panel);
    g.fillRect (view.getX(), view.getY() + headH, labelW, getHeight());
    g.fillRect (view.getX(), view.getY(), labelW, headH);
    for (size_t row = 0; row < r.size(); ++row)
    {
        const int y = headH + (int) row * rowH;
        const bool sel = r[row] == selNote;
        if (sel) { g.setColour (ui::panel2); g.fillRect (view.getX(), y, labelW - 4, rowH); }
        g.setColour (sel ? ui::ink : ui::muted);
        g.setFont (ui::sans (12.0f, sel));
        g.drawText (rowName (r[row]), view.getX() + 8, y, labelW - 14, rowH, Justification::centredLeft, true);
    }
    if (r.empty())
    {
        g.setColour (ui::muted);
        g.setFont (ui::sans (13.0f));
        g.drawText ("No rows: add one with \"Add row\" above.", view.withTrimmedTop (headH).reduced (12), Justification::topLeft);
    }
}

void PatternGrid::select (int note, int step, bool speak)
{
    selNote = note; selStep = jlimit (0, steps() - 1, step);
    // keep it in view
    if (auto* vp = findParentComponentOfClass<Viewport>())
    {
        const auto r = rows();
        const int row = (int) (std::find (r.begin(), r.end(), note) - r.begin());
        const auto cell = Rectangle<int> (labelW + selStep * cellW, headH + row * rowH, cellW, rowH);
        auto view = vp->getViewArea().withTrimmedLeft (labelW).withTrimmedTop (headH);
        int vx = vp->getViewPositionX(), vy = vp->getViewPositionY();
        if (cell.getX() < view.getX()) vx -= view.getX() - cell.getX();
        if (cell.getRight() > view.getRight()) vx += cell.getRight() - view.getRight();
        if (cell.getY() < view.getY()) vy -= view.getY() - cell.getY();
        if (cell.getBottom() > view.getBottom()) vy += cell.getBottom() - view.getBottom();
        vp->setViewPosition (vx, vy);
    }
    repaint();
    if (speak) announce();
    if (onSelectionChanged) onSelectionChanged();
}

void PatternGrid::announce()
{
    if (selNote < 0) return;
    bool onGrid = false;
    const int idx = evk::findStepNote (*pat(), selNote, (uint32_t) (selStep * stepTicks), (uint32_t) stepTicks, &onGrid);
    String s = "Step " + String (selStep + 1) + " of " + String (steps()) + ", " + rowName (selNote) + ": ";
    if (idx < 0) s << "off";
    else
    {
        const auto& e = pat()->events[(size_t) idx];
        s << "on, velocity " << (int) e.b;
        if (e.chance < 100) s << ", " << (int) e.chance << "% chance";
        if (e.ratchet > 1) s << ", ratchet x" << (int) e.ratchet;
        if (e.cond != evk::TrackEvent::Always) s << ", plays " << String (evk::condName (e.cond, e.condA, e.condB)).toLowerCase();
        if (evk::anyLocks (e.locks)) s << ", with parameter locks";
        if (! onGrid) s << ", between steps";
    }
    AccessibilityHandler::postAnnouncement (s, AccessibilityHandler::AnnouncementPriority::low);
}

void PatternGrid::commit (const std::vector<std::pair<int, int>>& cells, bool on, const String& what)
{
    if (cells.empty()) return;
    // the first notes in an empty pattern: its starting rows stay (they'd otherwise vanish once it has notes)
    if (startRows.count (pattern) && pat()->events.empty())
        extraRows[pattern].insert (startRows.at (pattern).begin(), startRows.at (pattern).end());
    const int n = pattern, st = stepTicks, vel = newVelocity, bars = jlimit (1, 32, proc.newPatternBars);
    proc.editSequence ([=] (evk::Sequence& s)
    {
        auto* pp = s.patternAt (n);
        if (pp == nullptr) return;
        auto& p = *pp;
        if (p.bars == 0) { p.bars = bars; p.beatsPerBar = s.beatsPerBar; p.beatUnit = s.beatUnit; }
        const uint32_t len = (uint32_t) p.bars * evk::Sequence::ticksPerBar (p.beatsPerBar, p.beatUnit);
        for (auto [note, step] : cells)
            if ((uint32_t) (step * st) < len) evk::setStep (p, note, (uint32_t) (step * st), (uint32_t) st, on, vel);
    }, what + (n >= 1000 ? String (" (clip)") : " (pattern " + String (n) + ")"));
    repaint();
}

void PatternGrid::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    const auto view = viewArea();
    if (e.x < view.getX() + labelW && e.y >= headH)
    {
        // the row names: hear the row; right-click to remove it
        const auto r = rows();
        const int row = (e.y - headH) / rowH;
        if (row < 0 || row >= (int) r.size()) return;
        const int note = r[(size_t) row];
        if (e.mods.isPopupMenu())
        {
            PopupMenu m;
            m.addItem (1, "Remove row " + rowName (note) + " (and its notes)");
            m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (Rectangle<int> (e.x, e.y, 1, 1))),
                             [this, note] (int res) { if (res == 1) removeRow (note); });
            return;
        }
        auditioning = note;
        proc.keyboardState.noteOn (1, note, newVelocity / 127.0f);
        select (note, selStep, false);
        return;
    }
    int note, step;
    if (! cellAt (e.getPosition(), note, step)) return;
    if (e.mods.isPopupMenu() || e.mods.isShiftDown()) { select (note, step, true); return; }
    painting = true;
    paintOn = ! isOn (note, step);
    painted = { { note, step } };
    lastDrag = e.getPosition();
    select (note, step, false);
    repaint();
}

void PatternGrid::mouseDrag (const MouseEvent& e)
{
    if (! painting) return;
    // every cell the pointer crossed since the last event, not just where it landed (a quick drag skips cells)
    const auto to = e.getPosition();
    const int n = jmax (1, (int) (lastDrag.getDistanceFrom (to) / 4.0f));
    bool any = false;
    for (int i = 1; i <= n; ++i)
    {
        const auto p = lastDrag + (to - lastDrag) * i / n;
        int note, step;
        if (cellAt (p, note, step) && std::find (painted.begin(), painted.end(), std::make_pair (note, step)) == painted.end())
        {
            painted.push_back ({ note, step });
            any = true;
        }
    }
    lastDrag = to;
    if (any) repaint();
}

void PatternGrid::mouseUp (const MouseEvent&)
{
    if (auditioning >= 0) { proc.keyboardState.noteOff (1, auditioning, 0.0f); auditioning = -1; }
    if (! painting) return;
    painting = false;
    const auto cells = painted;
    painted.clear();
    commit (cells, paintOn, String (paintOn ? "Steps on" : "Steps off"));
    announce();
    if (onSelectionChanged) onSelectionChanged();
}

bool PatternGrid::keyPressed (const KeyPress& k)
{
    const auto r = rows();
    if (r.empty()) return false;
    int row = (int) (std::find (r.begin(), r.end(), selNote) - r.begin());
    if (row >= (int) r.size()) row = 0;
    const int code = k.getKeyCode();
    if (code == KeyPress::leftKey)  { select (r[(size_t) row], selStep - (k.getModifiers().isCommandDown() ? 4 : 1), true); return true; }
    if (code == KeyPress::rightKey) { select (r[(size_t) row], selStep + (k.getModifiers().isCommandDown() ? 4 : 1), true); return true; }
    if (code == KeyPress::upKey)    { select (r[(size_t) jmax (0, row - 1)], selStep, true); return true; }
    if (code == KeyPress::downKey)  { select (r[(size_t) jmin ((int) r.size() - 1, row + 1)], selStep, true); return true; }
    if (code == KeyPress::homeKey)  { select (r[(size_t) row], 0, true); return true; }
    if (code == KeyPress::endKey)   { select (r[(size_t) row], steps() - 1, true); return true; }
    if (code == KeyPress::spaceKey || code == KeyPress::returnKey)
    {
        commit ({ { selNote, selStep } }, ! isOn (selNote, selStep), isOn (selNote, selStep) ? "Step off" : "Step on");
        announce();
        if (onSelectionChanged) onSelectionChanged();
        return true;
    }
    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey)
    {
        if (isOn (selNote, selStep)) { commit ({ { selNote, selStep } }, false, "Step off"); announce(); if (onSelectionChanged) onSelectionChanged(); }
        return true;
    }
    return false;
}
