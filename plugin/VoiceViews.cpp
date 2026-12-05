// SPDX-License-Identifier: AGPL-3.0-or-later
#include "VoiceViews.h"
#include "../core/WaveTables.h"
#include "../core/Modulation.h"
#include <algorithm>
#include <map>
#include <array>
#include <functional>

using namespace juce;

String evk_ui::freqLabel (const evk::Operator& o)
{
    if (o.fpm)
    {
        static const double base[5] = { 0, 1, 10, 100, 1000 };
        const double f = base[jlimit (0, 4, o.fpc)] * std::pow (10.0, o.fpf / 100.0);
        return String (f, f < 10 ? 2 : 1) + " Hz fixed";
    }
    return String::fromUTF8 ("\xc3\x97 ") + String ((o.fpc == 0 ? 0.5 : (double) o.fpc) * (1.0 + o.fpf / 100.0), 2);
}

static void arrowHead (Graphics& g, Point<float> tip, Point<float> from, Colour c)
{
    auto dir = tip - from;
    const float len = std::sqrt (dir.x * dir.x + dir.y * dir.y);
    if (len < 0.001f) return;
    dir /= len;
    const Point<float> n (-dir.y, dir.x);
    Path p;
    p.addTriangle (tip, tip - dir * 9.0f + n * 4.5f, tip - dir * 9.0f - n * 4.5f);
    g.setColour (c);
    g.fillPath (p);
}

static void strokeMaybeDashed (Graphics& g, const Path& p, Colour c, float w, const float* dash, int ndash)
{
    g.setColour (c);
    if (dash == nullptr) { g.strokePath (p, PathStrokeType (w)); return; }
    Path d;
    PathStrokeType (w).createDashedStroke (d, p, dash, ndash);
    g.fillPath (d);
}

// ---------------------------------------------------------------- LCD / scope
void LcdView::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (r, 8.0f);
    r = r.reduced (6.0f);
    g.setColour (ui::lcdBg);
    g.fillRoundedRectangle (r, 5.0f);
    if (const auto& img = ui::getSkin().lcdImage; img.isValid() && ! ui::isHighContrast())   // a skin's picture behind the characters
    {
        Graphics::ScopedSaveState ss (g);
        Path clip; clip.addRoundedRectangle (r, 5.0f);
        g.reduceClipRegion (clip);
        g.drawImage (img, r, RectanglePlacement::fillDestination);
    }
    r = r.reduced (14.0f, 8.0f);
    g.setColour (ui::lcdInk);
    g.setFont (ui::mono (28.0f));
    g.drawText (line1, r.removeFromTop (r.getHeight() * 0.58f), Justification::bottomLeft, true);
    g.setColour (ui::lcdInk.withAlpha (0.8f));
    g.setFont (ui::mono (14.0f));
    g.drawText (line2, r, Justification::centredLeft, true);
}

void ScopeView::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (ui::line);
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
    for (int i = 1; i < 4; ++i)
        g.drawHorizontalLine ((int) (r.getY() + r.getHeight() * i / 4), r.getX() + 4, r.getRight() - 4);
    g.setColour (ui::muted);
    g.setFont (ui::sans (10.0f, true));
    g.drawText ("OUTPUT", r.reduced (10, 6), Justification::topLeft);

    if (frozen)
    {
        g.setColour (ui::signal);
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX() + 4, r.getRight() - 4);
        return;
    }
    const int N = EvenkeelProcessor::scopeSize, w = proc.scopeWrite.load();
    // find a rising zero crossing in the older half for a steady trace
    int start = (w + 1) % N;
    for (int i = 0; i < N / 2; ++i)
    {
        const int a = (w + i) % N, b = (w + i + 1) % N;
        if (proc.scope[(size_t) a] < 0 && proc.scope[(size_t) b] >= 0) { start = b; break; }
    }
    Path p;
    const int span = N / 2;
    for (int x = 0; x < (int) r.getWidth(); ++x)
    {
        const float v = proc.scope[(size_t) ((start + x * span / (int) r.getWidth()) % N)];
        const float y = r.getCentreY() - v * r.getHeight() * 0.45f;
        if (x == 0) p.startNewSubPath (r.getX() + x, y); else p.lineTo (r.getX() + x, y);
    }
    g.setColour (ui::signal);
    g.strokePath (p, PathStrokeType (1.8f));
}

// ---------------------------------------------------------------- mini algorithm chart
// The element's wiring drawn the way Yamaha's algorithm chart draws it, as a bare shape: carriers side by side on the bottom row (1 at
// the right), each modulator stacked above what it modulates. Carriers in the signal colour, feedback in the feedback
// colour, a sample-element (WM) or noise input as a small tag. Drawn from the element's own wiring, so a voice's
// own variations show too.
static void drawMiniChart (Graphics& g, Rectangle<float> area, const evk::FmElement& e, const evk::Routing& r)
{
    // modulation edges (from > to), as the chart draws them
    std::array<std::vector<int>, 7> targets, mods;
    for (const auto& ed : r.edges)
        if ((ed.kind == evk::Edge::Thru || ed.kind == evk::Edge::Register || ed.kind == evk::Edge::Accumulator)
            && ed.from >= 1 && ed.from <= 6 && ed.to >= 1 && ed.to <= 6 && ed.from != ed.to)
        {
            if (std::find (targets[(size_t) ed.from].begin(), targets[(size_t) ed.from].end(), ed.to) == targets[(size_t) ed.from].end())
                targets[(size_t) ed.from].push_back (ed.to);
        }
    auto isCarrier = [&] (int k) { return std::find (r.carriers.begin(), r.carriers.end(), k) != r.carriers.end(); };
    // height above the bottom row: carriers (and operators that feed nothing) 0, a modulator one above its highest target
    std::array<int, 7> lvl {};
    for (int k = 1; k <= 6; ++k)                 // targets are always lower-numbered, so 1..6 is a valid order
        for (int t : targets[(size_t) k]) lvl[(size_t) k] = jmax (lvl[(size_t) k], lvl[(size_t) t] + 1);
    // each modulator sits on one target (the highest, then the highest-numbered); the rest are extra lines
    std::array<int, 7> parent {};
    for (int k = 1; k <= 6; ++k)
    {
        int best = 0;
        for (int t : targets[(size_t) k])
            if (best == 0 || lvl[(size_t) t] > lvl[(size_t) best] || (lvl[(size_t) t] == lvl[(size_t) best] && t > best)) best = t;
        parent[(size_t) k] = best;
        if (best) mods[(size_t) best].push_back (k);
    }
    std::array<int, 7> height {};                // tallest stack above each operator
    for (int k = 6; k >= 1; --k) for (int c : mods[(size_t) k]) height[(size_t) k] = jmax (height[(size_t) k], height[(size_t) c] + 1);
    for (auto& m : mods)                         // the tallest stack directly above, the others to the right
        std::stable_sort (m.begin(), m.end(), [&] (int a, int b) { return height[(size_t) a] != height[(size_t) b] ? height[(size_t) a] > height[(size_t) b] : a < b; });
    std::array<int, 7> width {}, col {}, row {};
    std::function<int (int)> measure = [&] (int k) {
        int w = 0; for (int c : mods[(size_t) k]) w += measure (c);
        return width[(size_t) k] = jmax (1, w);
    };
    std::function<void (int, int, int)> place = [&] (int k, int x, int y) {
        col[(size_t) k] = x; row[(size_t) k] = y;
        for (int c : mods[(size_t) k]) { place (c, x, y + 1); x += width[(size_t) c]; }
    };
    int x = 0, rows = 1;
    for (int k = 6; k >= 1; --k)                 // roots left to right, highest number first (1 ends up on the right)
        if (parent[(size_t) k] == 0) { measure (k); place (k, x, 0); x += width[(size_t) k]; }
    const int cols = jmax (1, x);
    for (int k = 1; k <= 6; ++k) rows = jmax (rows, row[(size_t) k] + 1);

    // just the shape: no frame or title, right-aligned in the area (the output arrow ends at its right edge)
    auto inner = area;
    inner.removeFromBottom (9);                  // room for the output line

    const float cw = jmin (34.0f, inner.getWidth() / (float) cols), rh = jmin (26.0f, inner.getHeight() / (float) rows);
    const float bw = jmin (24.0f, cw * 0.72f), bh = jmin (16.0f, rh * 0.72f);
    const float x0 = inner.getRight() - 3.0f - cw * (cols - 0.05f), yBottom = inner.getBottom();
    auto cx = [&] (int k) { return x0 + (col[(size_t) k] + 0.5f) * cw; };
    auto cy = [&] (int k) { return yBottom - (row[(size_t) k] + 0.5f) * rh; };
    auto top = [&] (int k) { return cy (k) - bh * 0.5f; };
    auto bottom = [&] (int k) { return cy (k) + bh * 0.5f; };

    // modulation lines: straight down onto the target, or a step across to it
    g.setColour (ui::ink.withAlpha (0.75f));
    for (int k = 1; k <= 6; ++k)
        for (int t : targets[(size_t) k])
        {
            const float xs = cx (k), xt = cx (t), yt = top (t);
            if (row[(size_t) k] == row[(size_t) t] + 1 || std::abs (xs - xt) < 1.0f)
            {
                const float ym = yt - (rh - bh) * 0.5f;
                Path p;
                p.startNewSubPath (xs, bottom (k));
                p.lineTo (xs, ym); p.lineTo (xt, ym); p.lineTo (xt, yt);
                g.strokePath (p, PathStrokeType (1.2f));
            }
            else
            {   // skips a row: out of the side, down past the rows between, then in from above
                const float side = xs - cw * 0.42f, ym = yt - (rh - bh) * 0.5f;
                Path p;
                p.startNewSubPath (xs - bw * 0.5f, cy (k));
                p.lineTo (side, cy (k)); p.lineTo (side, ym); p.lineTo (xt, ym); p.lineTo (xt, yt);
                g.strokePath (p, PathStrokeType (1.2f));
            }
        }
    // feedback: a loop over the box (its own output), or a dashed line from the operator it comes from
    for (const auto& ed : r.edges)
    {
        if (ed.kind != evk::Edge::Feedback || ed.to < 1 || ed.to > 6 || ed.from < 1 || ed.from > 6) continue;
        g.setColour (ui::fb);
        if (ed.from == ed.to)
        {
            const float xr = cx (ed.to) + bw * 0.5f, y = cy (ed.to);
            Path p;
            p.startNewSubPath (xr, y);
            p.lineTo (xr + 4, y); p.lineTo (xr + 4, top (ed.to) - 4); p.lineTo (cx (ed.to) + bw * 0.2f, top (ed.to) - 4);
            p.lineTo (cx (ed.to) + bw * 0.2f, top (ed.to));
            g.strokePath (p, PathStrokeType (1.4f));
        }
        else
        {
            Path p, d;
            p.startNewSubPath (cx (ed.from) + bw * 0.3f, top (ed.from));
            p.quadraticTo ((cx (ed.from) + cx (ed.to)) * 0.5f, jmin (top (ed.from), top (ed.to)) - rh * 0.6f, cx (ed.to) + bw * 0.3f, top (ed.to));
            const float dash[] = { 3.0f, 2.5f };
            PathStrokeType (1.2f).createDashedStroke (d, p, dash, 2);
            g.fillPath (d);
        }
    }
    // sample element / noise inputs: a small tag above the box
    g.setFont (ui::mono (8.5f));
    for (const auto& ed : r.edges)
        if ((ed.kind == evk::Edge::Wm || ed.kind == evk::Edge::Noise) && ed.to >= 1 && ed.to <= 6)
        {
            g.setColour (ui::reg);
            g.drawText (ed.kind == evk::Edge::Wm ? "A" : "N", Rectangle<float> (cx (ed.to) - bw * 0.5f - 9, top (ed.to) - 9, 9, 9), Justification::centred);
        }
    // output: carriers joined along the bottom
    if (! r.carriers.empty())
    {
        float lo = 1e9f, hi = -1e9f;
        g.setColour (ui::signal);
        for (int k : r.carriers) { lo = jmin (lo, cx (k)); hi = jmax (hi, cx (k)); g.drawLine (cx (k), bottom (k), cx (k), yBottom + 5, 1.4f); }
        g.drawLine (lo, yBottom + 5, hi + cw * 0.45f, yBottom + 5, 1.4f);
        arrowHead (g, { hi + cw * 0.45f + 3, yBottom + 5 }, { hi, yBottom + 5 }, ui::signal);
    }
    // operator boxes
    g.setFont (ui::sans (jmin (11.0f, bh * 0.9f), true));
    for (int k = 1; k <= 6; ++k)
    {
        const bool car = isCarrier (k);
        Rectangle<float> b (cx (k) - bw * 0.5f, cy (k) - bh * 0.5f, bw, bh);
        g.setColour (car ? ui::signal.withAlpha (0.18f) : ui::chassis);
        g.fillRect (b);
        g.setColour (car ? ui::signal : ui::ink.withAlpha (0.8f));
        g.drawRect (b, car ? 1.5f : 1.0f);
        g.setColour (ui::ink);
        g.drawText (String (k), b, Justification::centred);
    }
}

// ---------------------------------------------------------------- signal flow
void FlowView::setElement (const evk::Element* e)
{
    element = (e != nullptr && e->type == evk::Element::Type::FM) ? e : nullptr;
    routing = element ? evk::analyseRouting (element->fm) : evk::Routing {};
    // full text in the title: every screen reader reads titles, not all read descriptions
    setTitle (element ? "Signal flow. " + evk_ui::describeRouting (element->fm) : String ("Signal flow diagram"));
    if (auto* h = getAccessibilityHandler()) h->notifyAccessibilityEvent (AccessibilityEvent::titleChanged);
    repaint();
}

void FlowView::paint (Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (bounds, 10.0f);
    g.setColour (ui::line);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 10.0f, 1.0f);
    if (element == nullptr) return;

    // design space 980 x 300, scaled to fit
    const float W = 980.0f, H = 300.0f;
    const float sc = jmin (bounds.getWidth() / W, bounds.getHeight() / H);
    Graphics::ScopedSaveState save (g);
    g.addTransform (AffineTransform::scale (sc).translated ((bounds.getWidth() - W * sc) * 0.5f, (bounds.getHeight() - H * sc) * 0.5f));

    auto X = [] (int k) { return 56.0f + (6 - k) * 112.0f; };
    const float BW = 84, BH = 56, Y = 128, OUTX = 905;
    const auto& e = element->fm;
    const float dashReg[] = { 6, 4 }, dashAcc[] = { 2, 4 };

    g.setColour (ui::muted);
    g.setFont (ui::sans (11.0f, true));
    g.drawText (String::fromUTF8 ("MODULATION ABOVE  \xc2\xb7  FEEDBACK BELOW  \xc2\xb7  L = INPUT LEVEL 0-7  \xc2\xb7  CARRIERS -> FILTERS -> OUT"), Rectangle<float> (16, 8, 700, 16), Justification::left);

    std::map<int, int> up, down;
    for (const auto& ed : routing.edges)
    {
        const float x2 = X (ed.to);
        g.setFont (ui::mono (10.0f));
        if (ed.kind == evk::Edge::Wm || ed.kind == evk::Edge::Noise)
        {
            const float x = x2 + (ed.slot == 0 ? -18.0f : 18.0f);
            g.setColour (ui::muted);
            g.drawLine (x, Y - 62, x, Y - BH / 2 - 9, 1.5f);
            arrowHead (g, { x, Y - BH / 2 - 2 }, { x, Y - 60 }, ui::muted);
            g.drawText (ed.kind == evk::Edge::Wm ? "WM" : "NOISE", Rectangle<float> (x - 30, Y - 80, 60, 14), Justification::centred);
            continue;
        }
        const float x1 = X (ed.from);
        const String lvl = "L" + String (ed.level);
        if (ed.kind == evk::Edge::Thru)
        {
            const float y = Y + (ed.slot == 0 ? -8.0f : 8.0f);
            g.setColour (ui::ink);
            g.drawLine (x1 + BW / 2, y, x2 - BW / 2 - 8, y, 2.0f);
            arrowHead (g, { x2 - BW / 2 - 2, y }, { x1, y }, ui::ink);
            g.setColour (ui::muted);
            g.drawText (lvl, Rectangle<float> ((x1 + x2) / 2 - 20, y + (ed.slot == 0 ? -18.0f : 4.0f), 40, 12), Justification::centred);
            continue;
        }
        if (ed.kind == evk::Edge::Feedback)
        {
            const int i = ++down[ed.to];
            const float yb = Y + BH / 2;
            Path p;
            Point<float> c2, end;
            if (ed.from == ed.to)
            {
                const float r = 16.0f + i * 8.0f;
                end = { x1 - 18, yb + 2 };
                c2 = { x1 - 18 - r, yb + 40 + r };
                p.startNewSubPath (x1 + 18, yb);
                p.cubicTo ({ x1 + 18 + r, yb + 40 + r }, c2, end);
                g.setColour (ui::fb);
                g.drawText ("FB" + String (ed.code - 5) + " " + lvl, Rectangle<float> (x1 - 40, yb + 34 + r * 0.7f, 80, 12), Justification::centred);
            }
            else
            {
                const float depth = 46.0f + std::abs (x2 - x1) * 0.12f + i * 10.0f;
                end = { x2 + 6, yb + 2 };
                c2 = { x2, yb + depth };
                p.startNewSubPath (x1, yb);
                p.cubicTo ({ x1, yb + depth }, c2, end);
                g.setColour (ui::fb);
                g.drawText ("FB" + String (ed.code - 5) + " " + lvl, Rectangle<float> ((x1 + x2) / 2 - 40, yb + depth * 0.75f + 4, 80, 12), Justification::centred);
            }
            strokeMaybeDashed (g, p, ui::fb, 2.0f, nullptr, 0);
            arrowHead (g, end, c2, ui::fb);
            continue;
        }
        // register / accumulator: forward arcs above
        const int i = ++up[ed.to];
        const float yt = Y - BH / 2, h = 36.0f + std::abs (x2 - x1) * 0.1f + i * 12.0f;
        const bool isReg = ed.kind == evk::Edge::Register;
        const Colour c = isReg ? ui::reg : ui::acc;
        Path p;
        p.startNewSubPath (x1 + 10, yt);
        p.cubicTo ({ x1 + 10, yt - h }, { x2 - 10, yt - h }, { x2 - 10, yt - 3 });
        strokeMaybeDashed (g, p, c, 2.0f, isReg ? dashReg : dashAcc, 2);
        arrowHead (g, { x2 - 10, yt - 1 }, { x2 - 10, yt - 20 }, c);
        g.setColour (c);
        g.drawText ((isReg ? "R" + String (ed.code - 2) + " " : String ("ACC ")) + lvl,
                    Rectangle<float> ((x1 + x2) / 2 - 40, yt - h * 0.78f - 12, 80, 12), Justification::centred);
    }

    // output bus -> filter 1 -> filter 2 -> out (the element's signal path)
    const float busY = H - 18, F1X = 702, F2X = 804, FY = Y;
    if (! routing.carriers.empty())
    {
        float minx = 1e9f;
        g.setColour (ui::signal);
        for (int k : routing.carriers) { minx = jmin (minx, X (k)); g.drawLine (X (k), Y + BH / 2, X (k), busY, 2.0f); }
        g.drawLine (minx, busY, F1X, busY, 2.5f);
        g.drawLine (F1X, busY, F1X, FY + 30, 2.5f);
        arrowHead (g, { F1X, FY + 23 }, { F1X, busY }, ui::signal);
    }
    auto filterBox = [&] (float cx, int index)
    {
        const auto& f = element->fm.filter[index];
        static const char* modeName[] = { "thru", "LPF", "HPF" };
        static const char* ctrlName[] = { "EG", "LFO", "EG-VA" };
        Rectangle<float> box (cx - 40, FY - 22, 80, 44);
        g.setColour (ui::panel2);
        g.fillRoundedRectangle (box, 8.0f);
        g.setColour (f.mode == evk::FilterParams::Thru ? ui::line : ui::reg);
        g.drawRoundedRectangle (box, 8.0f, f.mode == evk::FilterParams::Thru ? 1.2f : 2.0f);
        g.setColour (ui::ink);
        g.setFont (ui::sans (13.0f, true));
        g.drawText ("FILTER " + String (index + 1), box.withHeight (22).translated (0, 2), Justification::centred);
        g.setColour (ui::muted);
        g.setFont (ui::mono (10.0f));
        String sub = modeName[jlimit (0, 2, f.mode)];
        if (f.mode != evk::FilterParams::Thru)
        {
            const double hz = evk::filterCutoffHz (f.cutoff);
            sub << " " << (hz >= 1000 ? String (hz / 1000.0, 1) + "k" : String ((int) hz)) << " " << ctrlName[jlimit (0, 2, f.control)];
        }
        g.drawText (sub, box.withTrimmedTop (22).withTrimmedBottom (4), Justification::centred);
    };
    filterBox (F1X, 0);
    filterBox (F2X, 1);
    g.setColour (ui::signal);
    g.drawLine (F1X + 40, FY, F2X - 48, FY, 2.5f);
    arrowHead (g, { F2X - 41, FY }, { F1X, FY }, ui::signal);
    g.drawLine (F2X + 40, FY, OUTX - 38, FY, 2.5f);
    arrowHead (g, { OUTX - 31, FY }, { F2X, FY }, ui::signal);
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (OUTX - 30, Y - 20, 60, 40, 20);
    g.setColour (ui::signal);
    g.drawRoundedRectangle (OUTX - 30, Y - 20, 60, 40, 20, 2.0f);
    g.setFont (ui::sans (13.0f, true));
    g.drawText ("OUT", Rectangle<float> (OUTX - 30, Y - 20, 60, 40), Justification::centred);

    // operator boxes
    for (int k = 6; k >= 1; --k)
    {
        const auto& o = e.byNumber (k);
        const bool car = std::find (routing.carriers.begin(), routing.carriers.end(), k) != routing.carriers.end();
        Rectangle<float> box (X (k) - BW / 2, Y - BH / 2, BW, BH);
        g.setColour (ui::panel2);
        g.fillRoundedRectangle (box, 8.0f);
        g.setColour (car ? ui::signal : ui::line);
        g.drawRoundedRectangle (box, 8.0f, car ? 2.2f : 1.4f);
        g.setColour (ui::signal);
        g.fillRoundedRectangle (box.getX() + 3, box.getBottom() - 8, meters[(size_t) (k - 1)] * (BW - 6), 4, 2);
        g.setColour (ui::ink);
        g.setFont (ui::sans (16.0f, true));
        g.drawText ("OP" + String (k), box.withHeight (BH * 0.55f), Justification::centredBottom);
        g.setColour (ui::muted);
        g.setFont (ui::mono (10.5f));
        g.drawText (evk_ui::freqLabel (o), box.withTrimmedTop (BH * 0.55f).withTrimmedBottom (8), Justification::centred);
        if (o.dst)
        {
            g.setColour (ui::reg);
            g.setFont (ui::mono (9.5f));
            g.drawText ("->R" + String (o.dst), box.reduced (4, 2), Justification::topRight);
        }
    }

    // the same wiring in the algorithm chart's shape, in the free corner under the filters
    drawMiniChart (g, Rectangle<float> (754.0f, 176.0f, 212.0f, 120.0f), e, routing);
}

// ---------------------------------------------------------------- operator card
void OpCard::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (r, 10.0f);
    g.setColour (isCarrier ? ui::signal.withAlpha (0.7f) : ui::line);
    g.drawRoundedRectangle (r, 10.0f, 1.0f);
    if (op == nullptr) return;
    const auto& o = *op;
    r = r.reduced (12.0f, 10.0f);

    auto head = r.removeFromTop (18);
    g.setColour (ui::ink);
    g.setFont (ui::sans (15.0f, true));
    g.drawText ("OP" + String (o.op), head.removeFromLeft (40), Justification::centredLeft);
    g.setColour (isCarrier ? ui::signal : ui::muted);
    g.setFont (ui::sans (10.0f, true));
    g.drawText (isCarrier ? "CARRIER" : "MODULATOR", head.removeFromLeft (76), Justification::centredLeft);
    auto meterBox = head.withSizeKeepingCentre (head.getWidth(), 5);
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (meterBox, 2.5f);
    g.setColour (ui::signal);
    g.fillRoundedRectangle (meterBox.withWidth (meterBox.getWidth() * meter), 2.5f);

    r.removeFromTop (6);
    auto pic = r.removeFromTop (54);
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (pic, 6.0f);
    // waveform (left 38%)
    auto wbox = pic.removeFromLeft (pic.getWidth() * 0.38f).reduced (4, 6);
    const float* wave = evk::kWaves[jlimit (0, evk::kNumWaves - 1, o.pwave)];
    Path wp;
    for (int x = 0; x <= (int) wbox.getWidth(); ++x)
    {
        const float v = wave[jmin (evk::kWaveLen - 1, (int) (x / wbox.getWidth() * evk::kWaveLen))];
        const float y = wbox.getCentreY() - v * wbox.getHeight() * 0.5f;
        if (x == 0) wp.startNewSubPath (wbox.getX() + x, y); else wp.lineTo (wbox.getX() + x, y);
    }
    g.setColour (ui::line);
    g.drawHorizontalLine ((int) wbox.getCentreY(), wbox.getX(), wbox.getRight());
    g.setColour (isCarrier ? ui::signal : ui::ink);
    g.strokePath (wp, PathStrokeType (1.6f));
    // envelope sketch: segment widths ~ log of estimated time
    auto ebox = pic.reduced (8, 6);
    struct Seg { float w, lv; };
    std::vector<Seg> segs;
    float lv = 0, tot = 0;
    auto add = [&] (int rate, int level, bool keyOn) {
        const float target = evk::egLevel127 (level);
        const float t = std::abs (target - lv) / (evk::egSpeed (rate, 0) * ((keyOn && target > lv) ? 2.5f : 1.0f));
        const float w = std::log2 (1.0f + t * 20.0f) + 0.15f;
        segs.push_back ({ w, target }); tot += w; lv = target;
    };
    for (int i = 0; i < 4; ++i) add (o.R[i], o.L[i], true);
    segs.push_back ({ 1.2f, lv }); tot += 1.2f;
    for (int i = 0; i < 2; ++i) add (o.RR[i], o.RL[i], false);
    Path ep;
    float x = ebox.getX();
    auto yv = [&] (float L) { return ebox.getBottom() - L / 127.0f * ebox.getHeight(); };
    ep.startNewSubPath (x, yv (0));
    for (auto& s : segs) { x += s.w / tot * ebox.getWidth(); ep.lineTo (x, yv (s.lv)); }
    g.setColour (isCarrier ? ui::signal : ui::reg);
    g.strokePath (ep, PathStrokeType (1.6f));

    r.removeFromTop (8 + (float) controlsHeight);
    auto row = [&] (const String& k, const String& v) {
        auto line = r.removeFromTop (17);
        g.setColour (ui::muted);
        g.setFont (ui::sans (12.0f));
        g.drawText (k, line, Justification::centredLeft);
        g.setColour (ui::ink);
        g.setFont (ui::mono (12.0f));
        g.drawText (v, line.withTrimmedLeft (jmin (150.0f, line.getWidth() * 0.4f)), Justification::centredRight, true);
    };
    auto input = [] (int code, int level) { return code ? String (evk::inputSourceName (code)) + String::fromUTF8 (" \xc2\xb7 L") + String (level) : String ("-"); };
    row ("Frequency", evk_ui::freqLabel (o) + (o.fpd ? "  det " + String (o.fpd > 0 ? "+" : "") + String (o.fpd) : String()));
    row ("Input 1", input (o.src0, o.shift0));
    row ("Input 2", input (o.src1, o.shift1));
    row ("Envelope R", String (o.R[0]) + " " + String (o.R[1]) + " " + String (o.R[2]) + " " + String (o.R[3]));
    row ("Envelope L", String (o.L[0]) + " " + String (o.L[1]) + " " + String (o.L[2]) + " " + String (o.L[3]));
    row ("Loop / velocity", "S" + String (o.SLP + 1) + "  vel " + String (o.VSON > 0 ? "+" : "") + String (o.VSON));
    row ("LFO sens / pitch EG", "P" + String (o.fmlpms) + " A" + String (o.FAMS) + "  PEG " + String (o.pes ? "on" : "off"));
}

// ---------------------------------------------------------------- main panel (scrollable)
VoicePanel::VoicePanel (EvenkeelProcessor& p) : scopeView (p)
{
    {
        const auto& defs = evk::allParams();
        std::map<String, std::vector<ParamControl*>> byGroup;
        for (int i = 0; i < (int) defs.size(); ++i)
        {
            if (! defs[(size_t) i].core()) continue;      // the rest live in the Edit tab
            paramControls.push_back (std::make_unique<ParamControl> (p, i));
            byGroup[String (defs[(size_t) i].group)].push_back (paramControls.back().get());
        }
        modCards[1].setControls (byGroup["Main LFO"]);
        modCards[2].setControls (byGroup["Sub LFO"]);
        modCards[3].setControls (byGroup["Pitch envelope"]);
        filterCards[0].setControls (byGroup["Filter 1"]);
        filterCards[1].setControls (byGroup["Filter 2"]);
        outCard.setControls (byGroup["Effects"]);
        for (int op = 1; op <= 6; ++op)
            cards[(size_t) (6 - op)].setControls (byGroup["Operator " + String (op)]);
    }
    addAndMakeVisible (lcd);
    addAndMakeVisible (scopeView);
    for (auto& c : cards) addAndMakeVisible (c);
    for (auto& c : modCards) addAndMakeVisible (c);
    for (auto& c : filterCards) addAndMakeVisible (c);
    addChildComponent (outCard);
    for (auto* b : { &modInfo, &opsInfo, &filterInfo, &outInfo }) addChildComponent (b);
}

int VoicePanel::layoutFor (int width)
{
    const int pad = 16, w = width - 2 * pad;
    int y = 12;
    // display + scope
    const int lcdH = 100;
    if (w >= 640)
    {
        const int scopeW = jlimit (200, 320, w / 4);
        lcd.setBounds (pad, y, w - scopeW - 14, lcdH);
        scopeView.setBounds (pad + w - scopeW, y, scopeW, lcdH);
        y += lcdH + 14;
    }
    else
    {
        lcd.setBounds (pad, y, w, lcdH); y += lcdH + 10;
        scopeView.setBounds (pad, y, w, 80); y += 80 + 14;
    }
    const bool showFm = cards[0].isVisible();
    const int gap = 12;
    // modulation sources (act on the operators)
    modHeading = { pad, y, w, 20 };
    if (showFm)
    {
        y += 26;
        const int mcols = w >= 1100 ? 4 : (w >= 560 ? 2 : 1), mw = (w - (mcols - 1) * gap) / mcols;
        int mh = 0;
        for (auto& c : modCards) mh = jmax (mh, c.preferredHeight (mw));
        for (int i = 0; i < 4; ++i)
            modCards[(size_t) i].setBounds (pad + (i % mcols) * (mw + gap), y + (i / mcols) * (mh + gap), mw, mh);
        const int mrows = (4 + mcols - 1) / mcols;
        y += mrows * mh + (mrows - 1) * gap + 14;
    }
    // operator cards
    opsHeading = { pad, y, w, 20 };
    y += 26;
    const int cols = w >= 900 ? 3 : (w >= 560 ? 2 : 1);
    const int cw = (w - (cols - 1) * gap) / cols;
    int ch = 0;
    for (auto& c : cards) ch = jmax (ch, c.preferredHeight (cw));
    for (int i = 0; i < 6; ++i)
        cards[(size_t) i].setBounds (pad + (i % cols) * (cw + gap), y + (i / cols) * (ch + gap), cw, ch);
    const int rows = (6 + cols - 1) / cols;
    y += showFm ? rows * ch + (rows - 1) * gap : 0;
    // filters (after the operators)
    filterHeading = { pad, y + 14, w, 20 };
    if (showFm)
    {
        y += 40;
        const int fcols = w >= 560 ? 2 : 1, fw = (w - (fcols - 1) * gap) / fcols;
        int fh = 0;
        for (auto& c : filterCards) fh = jmax (fh, c.preferredHeight (fw));
        for (int i = 0; i < 2; ++i)
            filterCards[(size_t) i].setBounds (pad + (i % fcols) * (fw + gap), y + (i / fcols) * (fh + gap), fw, fh);
        y += (fcols == 2 ? fh : 2 * fh + gap);
    }
    // output: pan, output groups, effects (straight after the display when there are no FM sections)
    if (! showFm) y -= 26 + 14;              // (no operator heading or cards above)
    outHeading = { pad, y + 14, w, 20 };
    if (outCard.isVisible())
    {
        y += 40;
        const int oh = outCard.preferredHeight (w);
        outCard.setBounds (pad, y, w, oh);
        y += oh;
    }
    placeInfo (modInfo, modHeading, "1  MODULATION", showFm);
    modInfo.setInfo (showFm ? "Controllers, the LFOs and the pitch envelope move the operators." : String(), "modulation");
    placeInfo (opsInfo, opsHeading, "2  OPERATORS", showFm);
    opsInfo.setInfo (showFm ? String::fromUTF8 ("The six operators, computed 6 \xe2\x86\x92 1 every sample, wired by the algorithm (signal flow above).") : String(), "operators");
    placeInfo (filterInfo, filterHeading, "3  FILTERS", showFm);
    filterInfo.setInfo (showFm ? "The carriers pass through filter 1, then filter 2." : String(), "filters");
    placeInfo (outInfo, outHeading, showFm ? "4  OUTPUT" : "OUTPUT", outCard.isVisible());
    outInfo.setInfo (! outCard.isVisible() ? String() : drumOutput ? "Each key is panned and sent to output group 1 and/or 2, then through the effects."
                                                                   : "Each element is panned and sent to output group 1 and/or 2, then through the effects.", "output");
    return y + 16;
}

void VoicePanel::placeInfo (ui::InfoButton& b, Rectangle<int> h, const String& title, bool show)
{
    const int w = (int) GlyphArrangement::getStringWidth (ui::sans (11.0f, true), title) + 8;
    b.setBounds (h.getX() + w, h.getCentreY() - ui::InfoButton::size / 2, ui::InfoButton::size, ui::InfoButton::size);
    if (! show) b.setVisible (false);
}

void VoicePanel::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    g.setColour (ui::muted);
    g.setFont (ui::sans (11.0f, true));
    if (cards[0].isVisible())
    {
        g.drawText ("1  MODULATION", modHeading, Justification::centredLeft);
        g.drawText ("2  OPERATORS", opsHeading, Justification::centredLeft);
        g.drawText ("3  FILTERS", filterHeading, Justification::centredLeft);
    }
    if (outCard.isVisible())       // (sample elements and drum sets too)
        g.drawText (cards[0].isVisible() ? "4  OUTPUT" : "OUTPUT", outHeading, Justification::centredLeft);
}


// ---------------------------------------------------------------- the signal flow strip
SignalStrip::SignalStrip()
{
    setTitle ("Signal flow");
    note.setColour (Label::textColourId, ui::muted);
    note.setFont (ui::sans (13.0f));
    note.setJustificationType (Justification::topLeft);
    note.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (note);
    addChildComponent (info);
    toggle.setHasFocusOutline (true);
    toggle.onClick = [this] { setDiagramShown (! shown); if (onToggle) onToggle(); };
    addChildComponent (toggle);
    addChildComponent (flow);
    setDiagramShown (true);
}

void SignalStrip::setDiagramShown (bool s)
{
    shown = s;
    toggle.setButtonText (shown ? "Hide diagram" : "Show diagram");
    toggle.setTitle (shown ? "Hide the signal flow diagram" : "Show the signal flow diagram");
    flow.setVisible (shown && isFm);
}

void SignalStrip::setFm (bool fm)
{
    isFm = fm;
    toggle.setVisible (fm);
    flow.setVisible (shown && fm);
}

int SignalStrip::noteLines (int width) const
{
    if (note.getText().isEmpty()) return 0;
    const int w = jmax (100, width - 2 * pad);
    const float tw = GlyphArrangement::getStringWidth (note.getFont(), note.getText());
    return jlimit (1, 4, (int) std::ceil (tw / (float) w * 1.08f));
}

int SignalStrip::preferredHeight (int width) const
{
    int h = pad + headH;
    // (the note fits on the tab row when there's room: then no extra line)
    int used = 112 + 6;
    for (auto* b : elementTabs) used += juce::jlimit (60, 104, b->getWidth() > 0 ? b->getWidth() : 104) + 6;
    if (toggle.isVisible()) used += 132;
    const int nw = (int) GlyphArrangement::getStringWidth (note.getFont(), note.getText()) + 18 + ui::InfoButton::size + 18;
    if (const int lines = noteLines (width); lines > 0 && width - 2 * pad - used < nw) h += 4 + lines * 18;
    if (isFm && shown) h += 8 + jlimit (150, 230, (int) (width * 0.21f));
    return h + pad;
}

void SignalStrip::resized()
{
    auto r = getLocalBounds().reduced (pad);
    auto head = r.removeFromTop (headH);
    head.removeFromLeft (112);                           // the heading (painted)
    if (toggle.isVisible()) { toggle.setBounds (head.removeFromRight (124)); head.removeFromRight (8); }
    if (const int n = elementTabs.size(); n > 0)
    {
        const int tw = jlimit (60, 104, (head.getWidth() - 6 * (n - 1)) / n);   // narrower tabs in a narrow window
        for (auto* b : elementTabs) { b->setBounds (head.removeFromLeft (tw)); head.removeFromLeft (6); }
    }
    // the short note sits on the tab row when there's room, else under it; the info button follows it
    const int nw = (int) std::ceil (GlyphArrangement::getStringWidth (note.getFont(), note.getText())) + note.getBorderSize().getLeftAndRight() + 8;
    const int iw = info.isVisible() ? ui::InfoButton::size + 6 : 0;
    if (note.getText().isNotEmpty() && head.getWidth() >= nw + iw + 12)
    {
        head.removeFromLeft (8);
        note.setBounds (head.removeFromLeft (nw).withSizeKeepingCentre (nw, 20));
        info.setBounds (note.getRight(), head.getCentreY() - ui::InfoButton::size / 2, ui::InfoButton::size, ui::InfoButton::size);
    }
    else if (const int lines = noteLines (getWidth()); lines > 0)
    {
        r.removeFromTop (4);
        auto row = r.removeFromTop (lines * 18);
        info.setBounds (row.removeFromRight (iw).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
        note.setBounds (row);
    }
    else { note.setBounds ({}); info.setBounds ({}); }
    if (flow.isVisible()) { r.removeFromTop (8); flow.setBounds (r); }
}

void SignalStrip::paint (Graphics& g)
{
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    g.setColour (ui::muted);
    g.setFont (ui::sans (11.0f, true));
    g.drawText ("SIGNAL FLOW", pad, pad, 110, headH, Justification::centredLeft);
}

// ---------------------------------------------------------------- accessibility text
String evk_ui::describeOperator (const evk::Operator& o, bool carrier)
{
    auto input = [] (int code, int level) {
        return code && level ? String (evk::inputSourceName (code)) + " at level " + String (level) : String ("none");
    };
    return "Operator " + String (o.op) + ", " + (carrier ? "carrier (heard directly)" : "modulator (shapes another operator)")
         + ". Wave " + String (o.pwave + 1) + " of 16. Frequency " + freqLabel (o).replace (String::fromUTF8 ("\xc3\x97"), "ratio")
         + (o.fpd ? ", detune " + String (o.fpd) : String())
         + ". Output level " + String (o.tl) + " of 127. Input 1: " + input (o.src0, o.shift0) + ". Input 2: " + input (o.src1, o.shift1)
         + ". Envelope rates " + String (o.R[0]) + ", " + String (o.R[1]) + ", " + String (o.R[2]) + ", " + String (o.R[3])
         + "; levels " + String (o.L[0]) + ", " + String (o.L[1]) + ", " + String (o.L[2]) + ", " + String (o.L[3])
         + ". Velocity sensitivity " + String (o.VSON) + ". LFO pitch sensitivity " + String (o.fmlpms) + ", amplitude sensitivity " + String (o.FAMS)
         + ". Pitch envelope " + (o.pes ? "on" : "off") + ".";
}

String evk_ui::describeRouting (const evk::FmElement& e)
{
    const auto r = evk::analyseRouting (e);
    StringArray parts;
    for (const auto& ed : r.edges)
    {
        const String lvl = " at level " + String (ed.level);
        switch (ed.kind)
        {
            case evk::Edge::Thru:        parts.add ("operator " + String (ed.from) + " modulates operator " + String (ed.to) + lvl); break;
            case evk::Edge::Register:    parts.add ("operator " + String (ed.from) + " modulates operator " + String (ed.to) + " through register " + String (ed.code - 2) + lvl); break;
            case evk::Edge::Accumulator: parts.add ("operator " + String (ed.from) + " modulates operator " + String (ed.to) + " through the accumulator" + lvl); break;
            case evk::Edge::Feedback:    parts.add (ed.from == ed.to ? "operator " + String (ed.to) + " feeds back into itself" + lvl
                                                                    : "operator " + String (ed.from) + " feeds back into operator " + String (ed.to) + lvl); break;
            case evk::Edge::Wm:         parts.add ("the sample element modulates operator " + String (ed.to) + lvl); break;
            case evk::Edge::Noise:       parts.add ("noise modulates operator " + String (ed.to) + lvl); break;
        }
    }
    StringArray car;
    for (int k : r.carriers) car.add (String (k));
    auto filt = [&] (int i) {
        const auto& f = e.filter[i];
        if (f.mode == evk::FilterParams::Thru) return "filter " + String (i + 1) + " is off";
        const double hz = evk::filterCutoffHz (f.cutoff);
        return "filter " + String (i + 1) + " is a " + String (f.mode == evk::FilterParams::HighPass ? "high-pass" : "low-pass") + " at "
             + (hz >= 1000 ? String (hz / 1000.0, 1) + " kilohertz" : String ((int) hz) + " hertz");
    };
    return "Algorithm " + String (e.algNum) + ". " + (parts.isEmpty() ? String ("No modulation connections") : parts.joinIntoString ("; "))
         + ". Heard at the output: operator" + (car.size() > 1 ? "s " : " ") + car.joinIntoString (", ")
         + ", which then pass through the filters: " + filt (0) + ", " + filt (1) + ".";
}

LcdView::LcdView() { setTitle ("Display"); }

void LcdView::set (String l1, String l2)
{
    line1 = std::move (l1); line2 = std::move (l2);
    setTitle (line1 + ". " + line2);
    if (auto* h = getAccessibilityHandler()) h->notifyAccessibilityEvent (AccessibilityEvent::titleChanged);
    repaint();
}

std::unique_ptr<AccessibilityHandler> LcdView::createAccessibilityHandler()
{
    return std::make_unique<AccessibilityHandler> (*this, AccessibilityRole::staticText);
}

FlowView::FlowView() { setTitle ("Signal flow diagram"); }

std::unique_ptr<AccessibilityHandler> FlowView::createAccessibilityHandler()
{
    return std::make_unique<AccessibilityHandler> (*this, AccessibilityRole::image);
}

OpCard::OpCard() { setTitle ("Operator"); }

void OpCard::set (const evk::Operator* o, bool carrier)
{
    op = o; isCarrier = carrier;
    setTitle (o ? evk_ui::describeOperator (*o, carrier) : String ("Operator"));
    if (auto* h = getAccessibilityHandler()) h->notifyAccessibilityEvent (AccessibilityEvent::titleChanged);
    repaint();
}

std::unique_ptr<AccessibilityHandler> OpCard::createAccessibilityHandler()
{
    return std::make_unique<AccessibilityHandler> (*this, AccessibilityRole::staticText);
}

// ---------------------------------------------------------------- info cards (LFOs, pitch EG, filters)
void InfoCard::set (String t, String tag, std::vector<std::pair<String, String>> rows, Painter picture, bool active)
{
    heading = std::move (t); tagText = std::move (tag); items = std::move (rows); pic = std::move (picture); on = active;
    String spoken = heading + (tagText.isNotEmpty() ? ", " + tagText : String()) + ".";
    for (auto& [k, v] : items) spoken << " " << k << " " << v << ".";
    setTitle (spoken);
    if (auto* h = getAccessibilityHandler()) h->notifyAccessibilityEvent (AccessibilityEvent::titleChanged);
    repaint();
}

std::unique_ptr<AccessibilityHandler> InfoCard::createAccessibilityHandler()
{
    return std::make_unique<AccessibilityHandler> (*this, AccessibilityRole::staticText);
}

void InfoCard::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (r, 10.0f);
    g.setColour (on ? ui::reg.withAlpha (0.8f) : ui::line);
    g.drawRoundedRectangle (r, 10.0f, 1.0f);
    r = r.reduced (12.0f, 10.0f);
    auto head = r.removeFromTop (18);
    g.setColour (ui::ink);
    g.setFont (ui::sans (14.0f, true));
    g.drawText (heading, head, Justification::centredLeft);
    g.setColour (on ? ui::reg : ui::muted);
    g.setFont (ui::sans (10.0f, true));
    g.drawText (tagText.toUpperCase(), head, Justification::centredRight);
    r.removeFromTop (6);
    auto picArea = r.removeFromTop (46);
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (picArea, 6.0f);
    if (pic) pic (g, picArea.reduced (8, 6));
    r.removeFromTop (6 + (float) controlsHeight);
    for (auto& [k, v] : items)
    {
        auto line = r.removeFromTop (17);
        if (line.getHeight() < 12) break;
        g.setColour (ui::muted);
        g.setFont (ui::sans (12.0f));
        g.drawText (k, line, Justification::centredLeft);
        g.setColour (ui::ink);
        g.setFont (ui::mono (12.0f));
        g.drawText (v, line.withTrimmedLeft (jmin (150.0f, line.getWidth() * 0.4f)), Justification::centredRight, true);
    }
}

static void drawLfoWave (Graphics& g, Rectangle<float> r, int wave, Colour c)
{
    Path p;
    for (int x = 0; x <= (int) r.getWidth(); ++x)
    {
        const double ph = std::fmod (2.0 * x / r.getWidth(), 1.0);
        double v = 0;
        switch (wave)
        {
            case 0: v = ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph; break;
            case 1: v = 1 - 2 * ph; break;
            case 2: v = 2 * ph - 1; break;
            case 3: v = ph < 0.5 ? 1 : -1; break;
            case 4: v = std::sin (6.283185307 * ph); break;
            default: { const int step = (int) (8.0 * x / r.getWidth()); v = std::sin (step * 12.9898) * 0.9; break; }
        }
        const float y = r.getCentreY() - (float) v * r.getHeight() * 0.45f;
        if (x == 0) p.startNewSubPath (r.getX(), y); else p.lineTo (r.getX() + x, y);
    }
    g.setColour (c);
    g.strokePath (p, PathStrokeType (1.6f));
}

// levels: start level then one per rate; values in [lo, hi]
static void drawEg (Graphics& g, Rectangle<float> r, const std::vector<int>& levels, const std::vector<int>& rates,
                    const std::vector<int>& relLevels, const std::vector<int>& relRates, float lo, float hi, Colour c)
{
    struct Seg { float w, lv; };
    std::vector<Seg> segs;
    float lv = (float) levels[0], tot = 0;
    auto add = [&] (int rate, int level) {
        const float t = std::abs (level - lv) / std::max (0.001f, evk::egSpeed (rate, 0));
        const float w = std::log2 (1.0f + t * 20.0f) + 0.15f;
        segs.push_back ({ w, (float) level }); tot += w; lv = (float) level;
    };
    for (size_t i = 0; i < rates.size(); ++i) add (rates[i], levels[i + 1]);
    segs.push_back ({ 1.0f, lv }); tot += 1.0f;
    for (size_t i = 0; i < relRates.size(); ++i) add (relRates[i], relLevels[i]);
    auto yv = [&] (float L) { return r.getBottom() - (L - lo) / (hi - lo) * r.getHeight(); };
    if (lo < 0)
    {
        g.setColour (ui::line);
        g.drawHorizontalLine ((int) yv (0), r.getX(), r.getRight());
    }
    Path p;
    float x = r.getX();
    p.startNewSubPath (x, yv ((float) levels[0]));
    for (auto& s : segs) { x += s.w / tot * r.getWidth(); p.lineTo (x, yv (s.lv)); }
    g.setColour (c);
    g.strokePath (p, PathStrokeType (1.6f));
}

String evk_ui::controllerName (int a)
{
    if (a == evk::VoiceControllers::aftertouch) return "Aftertouch";
    switch (a)
    {
        case 1:  return "Mod wheel (CC 1)";
        case 2:  return "Breath (CC 2)";
        case 4:  return "Foot controller (CC 4)";
        case 7:  return "Volume (CC 7)";
        case 10: return "Pan (CC 10)";
        case 11: return "Expression (CC 11)";
        case 13: return "Mod wheel 2 (CC 13)";
        case 64: return "Sustain (CC 64)";
        case 65: return "Foot switch (CC 65)";
        default: return "CC " + String (a);
    }
}

// the effect routing for a mode, as in the manual's diagram
static void drawRouting (Graphics& g, Rectangle<float> r, int mode)
{
    const float rowH = r.getHeight() / 2.0f, bw = jmin (54.0f, r.getWidth() / 6.2f), bh = jmin (22.0f, rowH - 6);
    auto box = [&] (float col, int row, const String& t, bool on)
    {
        Rectangle<float> b (r.getX() + col * (bw + 8.0f), r.getY() + row * rowH + (rowH - bh) * 0.5f, bw, bh);
        g.setColour (on ? ui::reg : ui::line);
        g.drawRoundedRectangle (b, 4.0f, 1.2f);
        g.setColour (on ? ui::ink : ui::muted);
        g.setFont (ui::sans (10.5f, true));
        g.drawText (t, b, Justification::centred);
        return b;
    };
    auto wire = [&] (Rectangle<float> a, Rectangle<float> b)
    {
        g.setColour (ui::muted);
        g.drawLine (a.getRight(), a.getCentreY(), b.getX(), b.getCentreY(), 1.2f);
    };
    const auto g1 = box (0, 0, "Grp 1", true), g2 = box (0, 1, "Grp 2", true);
    const auto o1 = box (5, 0, "Out 1", true), o2 = box (5, 1, "Out 2", true);
    if (mode == 0) { wire (g1, o1); wire (g2, o2); return; }
    const auto m1 = box (1, 0, "Mod 1", true), m2 = box (1, 1, "Mod 2", true);
    if (mode == 1)
    {
        const auto r1 = box (2, 0, "Rev 1", true), r2 = box (2, 1, "Rev 2", true);
        wire (g1, m1); wire (m1, r1); wire (r1, o1); wire (g2, m2); wire (m2, r2); wire (r2, o2);
        return;
    }
    const auto r1 = box (2, 0, "Rev 1", true), r2 = box (3, 0, "Rev 2", true);
    wire (g1, m1); wire (m1, r1); wire (r1, r2); wire (r2, o1); wire (g2, m2);
    if (mode == 2) wire (m2, o2);
    else
    {
        g.setColour (ui::muted);
        g.drawLine (m2.getRight(), m2.getCentreY(), r1.getX() - 4, r1.getBottom() - 3, 1.2f);   // Mod 2 right into Rev 1
        g.drawLine (g2.getCentreX(), g2.getBottom(), g2.getCentreX(), g2.getBottom() + 3, 1.2f);
        g.drawLine (g2.getCentreX(), g2.getBottom() + 3, o2.getCentreX(), g2.getBottom() + 3, 1.2f);   // group 2 straight to Out 2
        g.drawLine (o2.getCentreX(), g2.getBottom() + 3, o2.getCentreX(), o2.getBottom(), 1.2f);
    }
}

void VoicePanel::showOutput (const evk::Voice* v, const evk::DiskImage* d)
{
    const bool show = v != nullptr && v->decoded;
    drumOutput = show && v->isDrumSet;
    outCard.setVisible (show);
    if (! show) return;
    const auto& fx = v->effects;
    static const char* modes[] = { "off: group 1 to Out 1, group 2 to Out 2",
                                   "1: group 1 through Mod 1 and Rev 1; group 2 through Mod 2 and Rev 2",
                                   "2: group 1 through Mod 1, Rev 1 and Rev 2; group 2 through Mod 2",
                                   "3: Mod 1 (left) and Mod 2 (right) into Rev 1 and Rev 2; group 2 also straight to Out 2" };
    std::vector<std::pair<String, String>> rows;
    if (v->isDrumSet)
        rows.push_back ({ "Key pans", "each key has its own pan and output groups (Edit tab, job Drum keys)" });
    for (size_t i = 0; i < (v->isDrumSet ? 0 : v->elements.size()); ++i)
    {
        const auto& sw = v->elements[i].sw;
        const String groups = sw.out1 && sw.out2 ? "groups 1 and 2" : sw.out1 ? "group 1" : sw.out2 ? "group 2" : "no group (silent)";
        rows.push_back ({ "Element " + String ((int) i + 1) + " pan", String (evk::panMemoryLabel (d, sw.panTable)) + ", " + groups });
    }
    rows.push_back ({ "Effect mode", modes[jlimit (0, 3, fx.mode)] });
    if (fx.mode > 0)
    {
        auto unit = [&] (const String& n, bool rev, const evk::EffectUnit& u)
        {
            if (u.type == 0) { rows.push_back ({ n, "through" }); return; }
            String t = String (evk::fxTypeName (rev, u.type)) + ", balance " + String (u.balance) + "%, level " + String (u.level) + "%";
            for (int i = 0; i < evk::fxParamCount (rev, u.type); ++i)
                t << "; " << evk::fxParamName (rev, u.type, i) << " " << evk::fxParamText (rev, u.type, i, u.p[i]);
            rows.push_back ({ n, t });
        };
        unit ("Mod 1", false, fx.mod[0]); unit ("Mod 2", false, fx.mod[1]);
        unit ("Rev 1", true, fx.rev[0]); unit ("Rev 2", true, fx.rev[1]);
        rows.push_back ({ "Stereo mix", String ("1 ") + (fx.mix1 ? "on" : "off") + (fx.mode == 3 ? String() : String (", 2 ") + (fx.mix2 ? "on" : "off")) });
    }
    outCard.set ("Pan and effects", fx.mode == 0 ? "effects off" : "mode " + String (fx.mode), rows,
                 [m = fx.mode] (Graphics& g, Rectangle<float> r) { drawRouting (g, r, m); }, true);
}

void VoicePanel::showModulation (const evk::FmElement* e, const evk::Voice* v)
{
    for (auto& c : modCards) c.setVisible (e != nullptr);
    for (auto& c : filterCards) c.setVisible (e != nullptr);
    if (e == nullptr) return;

    static const char* subWaves[] = { "triangle", "saw down", "square", "sample & hold" };
    static const int subToMain[] = { 0, 1, 3, 5 };
    auto secText = [] (double s) { return s <= 0 ? String ("none") : String (s, 2) + " s"; };

    const bool mainUsed = e->lfoPmd > 0 || e->lfoAmd > 0 || e->lfoFmd > 0;
    const int mw = jlimit (0, 5, e->lfoWave);
    modCards[1].set ("Main LFO", mainUsed ? "in use" : "depths at 0",
                     { { "Start phase", String (roundToInt (e->lfoPhase * 360.0 / 99.0)) + String::fromUTF8 ("\xc2\xb0") } },
                     [mw] (Graphics& g, Rectangle<float> r) { drawLfoWave (g, r, mw, ui::reg); }, mainUsed);

    const int sw = jlimit (0, 3, e->subWave);
    modCards[2].set ("Sub LFO", e->subPmd > 0 ? "in use" : "depth at 0",
                     { { "Wave", subWaves[sw] },
                       { e->subMode ? "Fades out after" : "Starts after", String (e->subTime) + "  (" + secText (evk::subTimeSeconds (e->subTime)) + ")" } },
                     [sw] (Graphics& g, Rectangle<float> r) { drawLfoWave (g, r, subToMain[sw], ui::reg); }, e->subPmd > 0);

    bool pegUsed = e->pegRL != 0;
    for (int l : e->pegL) pegUsed = pegUsed || l != 0;
    int pegOps = 0;
    for (auto& o : e->ops) pegOps += o.pes;
    std::vector<int> pl (e->pegL, e->pegL + 4), pr (e->pegR, e->pegR + 3);
    modCards[3].set ("Pitch envelope", pegUsed ? "in use" : "flat",
                     { { "Levels L0-L3 / release", String (e->pegL[0]) + " " + String (e->pegL[1]) + " " + String (e->pegL[2]) + " " + String (e->pegL[3]) + " / " + String (e->pegRL) },
                       { "Rates R1-R3 / release", String (e->pegR[0]) + " " + String (e->pegR[1]) + " " + String (e->pegR[2]) + " / " + String (e->pegRR) },
                       { "Operators it moves", String (pegOps) + " of 6" } },
                     [pl, pr, rl = e->pegRL, rr = e->pegRR] (Graphics& g, Rectangle<float> r) { drawEg (g, r, pl, pr, { rl }, { rr }, -64, 63, ui::reg); }, pegUsed);

    if (v != nullptr)
    {
        const auto& c = v->controllers;
        std::vector<std::pair<String, String>> rows;
        auto route = [&] (const String& what, int assign, int depth) {
            if (depth > 0 && assign > 0) rows.push_back ({ what, evk_ui::controllerName (assign) + "  " + String (depth) });
        };
        rows.push_back ({ "Pitch wheel", String::fromUTF8 ("\xc2\xb1") + String (c.bendRange) + " semitones"
                                         + (c.aftertouchBend ? ", aftertouch " + String (c.aftertouchBend) : String()) });
        route ("Vibrato", c.pitchModAssign, c.pitchModDepth);
        route ("Tremolo", c.ampModAssign, c.ampModDepth);
        route ("Filter wobble", c.filterModAssign, c.filterModDepth);
        route ("Brightness", c.cutoffAssign, c.cutoffDepth);
        route ("EG bias", c.egBiasAssign, c.egBiasDepth);
        if (c.volumeAssign > 0) rows.push_back ({ "Volume", evk_ui::controllerName (c.volumeAssign) + ", min " + String (c.volumeLowLimit) });
        if (c.portamentoTime > 0) rows.push_back ({ "Portamento", "time " + String (c.portamentoTime) + (v->isMono() ? (c.portamentoMode ? ", full time" : ", fingered") : ", follow") });
        if (c.randomPitch > 0) rows.push_back ({ "Random pitch", String (c.randomPitch) });
        if (v->isMono()) rows.push_back ({ "Voice", "mono (one note at a time)" });
        modCards[0].set ("Controllers", "from the voice", rows,
                         [bend = c.bendRange] (Graphics& g, Rectangle<float> r)
                         {
                             // a pitch wheel and a mod wheel, as drawn on the SY77 panel
                             auto w1 = r.removeFromLeft (r.getHeight() * 0.6f).reduced (2, 0);
                             r.removeFromLeft (10);
                             auto w2 = r.removeFromLeft (r.getHeight() * 0.6f).reduced (2, 0);
                             for (auto wr : { w1, w2 })
                             {
                                 g.setColour (ui::line);
                                 g.drawRoundedRectangle (wr, 4.0f, 1.2f);
                             }
                             g.setColour (ui::reg);
                             g.fillRect (w1.withSizeKeepingCentre (w1.getWidth() - 6, 3));
                             g.fillRect (w2.withTrimmedTop (w2.getHeight() - 4).reduced (3, 0));
                             g.setColour (ui::muted);
                             g.setFont (ui::sans (11.0f));
                             g.drawText (String::fromUTF8 ("pitch \xc2\xb1") + String (bend) + "   mod", r.withTrimmedLeft (10), Justification::centredLeft);
                         }, true);
    }

    static const char* ctrlNames[] = { "its envelope", "the main LFO", "its envelope + velocity attack" };
    for (int f = 0; f < 2; ++f)
    {
        const auto& p = e->filter[f];
        const bool active = p.mode != evk::FilterParams::Thru;
        const double hz = evk::filterCutoffHz (p.cutoff);
        std::vector<int> fl (p.L, p.L + 5), fr (p.R, p.R + 4), frl (p.RL, p.RL + 2), frr (p.RR, p.RR + 2);
        std::vector<std::pair<String, String>> rows;
        if (active)
        {
            rows.push_back ({ "Cutoff now", String (p.cutoff) + "  (" + (hz >= 1000 ? String (hz / 1000.0, 2) + " kHz" : String ((int) hz) + " Hz") + "), " + ctrlNames[jlimit (0, 2, p.control)] });
            rows.push_back ({ "Envelope levels", String (p.L[0]) + " " + String (p.L[1]) + " " + String (p.L[2]) + " " + String (p.L[3]) + " " + String (p.L[4]) });
            rows.push_back ({ "Key scaling offsets", String (p.os[0]) + " " + String (p.os[1]) + " " + String (p.os[2]) + " " + String (p.os[3]) });
        }
        if (f == 0 && p.mode == evk::FilterParams::HighPass) rows.push_back ({ "Resonance", "no effect with high-pass" });
        if (f == 1) rows.push_back ({ "LFO cutoff sensitivity", String (e->filterLfoSens) });
        filterCards[(size_t) f].set ("Filter " + String (f + 1), active ? "12 dB/oct" : "off", rows,
                                     [fl, fr, frl, frr, active, ctl = p.control, lw = e->lfoWave] (Graphics& g, Rectangle<float> r)
                                     {
                                         if (! active) { g.setColour (ui::line); g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight()); return; }
                                         if (ctl == evk::FilterParams::Lfo) drawLfoWave (g, r, jlimit (0, 5, lw), ui::reg);
                                         else drawEg (g, r, fl, fr, frl, frr, -64, 63, ui::reg);
                                     }, active);
    }
}

// ---------------------------------------------------------------- editable controls on the cards
// Controls flow in cells of preferredWidth; a menu with long choices takes two cells.
static int flowControls (const std::vector<ParamControl*>& controls, Rectangle<int> area, bool place)
{
    if (controls.empty()) return 0;
    const int cols = jmax (1, area.getWidth() / ParamControl::preferredWidth);
    const int w = area.getWidth() / cols;
    int col = 0, row = 0;
    for (auto* c : controls)
    {
        const int span = (c->wantsWide() && cols >= 2) ? 2 : 1;
        if (col + span > cols) { col = 0; ++row; }
        if (place) c->setBounds (area.getX() + col * w, area.getY() + row * ParamControl::preferredHeight, span * w, ParamControl::preferredHeight);
        col += span;
    }
    return (row + 1) * ParamControl::preferredHeight;
}

int controlGridHeight (const std::vector<ParamControl*>& controls, int width) { return flowControls (controls, { 0, 0, width, 0 }, false); }

int layoutControlGrid (const std::vector<ParamControl*>& controls, Rectangle<int> area) { return flowControls (controls, area, true); }

void OpCard::setControls (std::vector<ParamControl*> c) { controls = std::move (c); for (auto* x : controls) addAndMakeVisible (x); resized(); }
int OpCard::preferredHeight (int width) const { return prefix + controlGridHeight (controls, width - 24) + textRows * 17 + 14; }
void OpCard::resized() { controlsHeight = layoutControlGrid (controls, getLocalBounds().reduced (12, 0).withTrimmedTop (prefix)); }

void InfoCard::setControls (std::vector<ParamControl*> c) { controls = std::move (c); for (auto* x : controls) addAndMakeVisible (x); resized(); }
int InfoCard::preferredHeight (int width) const { return prefix + controlGridHeight (controls, width - 24) + (int) items.size() * 17 + 14; }
void InfoCard::resized() { controlsHeight = layoutControlGrid (controls, getLocalBounds().reduced (12, 0).withTrimmedTop (prefix)); }

void VoicePanel::refreshControls() { for (auto& c : paramControls) c->refreshFromVoice(); }
void VoicePanel::setControlStyle (bool sliders) { for (auto& c : paramControls) c->setStyle (sliders); }
