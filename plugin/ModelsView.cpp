// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ModelsView.h"
#include "../core/FmEngine.h"
using namespace juce;

namespace {
const char* kAbout =
    "Eight small synths that play in place of an operator's sine or a sample element's wave.\n\n"
    "Pluck: a plucked string. Tonewheel: a drawbar organ, or flue pipes. Modal: a struck bar, bell, glass, drum or plate. "
    "Scanned: a ring of masses set moving by a hammer and read as a wave. Formant: a sung vowel. Analog: two band-limited "
    "oscillators with sync, a sub and drift. Morph: a blend of two single cycles, swept over time. Drum: a synthesized kick, "
    "snare, tom, hats, clap, rim or cowbell.\n\n"
    "Pick an element and an operator, then a model's tab, and press Put on. As a carrier you hear it through the "
    "operator's envelope and level. As a modulator it moves or drives what it feeds. What reaches a model from its own "
    "modulators moves Tonewheel, Scanned, Formant, Analog, Morph and the pitched drums in time, as it would a sine; it drives "
    "Pluck and Modal, like a bow, so they ring at what the modulator plays.\n\n"
    "A sample element can play a model in place of its wave, through its own envelope, filters and LFO.\n\n"
    "The models are Evenkeel's own additions: they are kept with the voice in sessions and in the .evkmod file beside a "
    "disk, are silent in Original only, and aren't sent to an SY77. Changes take effect from the next note.";
juce::String slotName (int k) { return k == evk::VoiceModels::kSample ? juce::String ("Wave") : "OP" + juce::String (k + 1); }
}

// ---------------------------------------------------------------- the picture
void ModelPicture::set (const evk::ModelSlot& s, bool isLive)
{
    if (s == slot && isLive == live && ! env.empty()) return;
    slot = s; live = isLive;
    env.clear(); cycle.clear();
    if (slot.on())
    {
        const float sr = 22050.f, hz = 130.81f;          // C3, at half rate: the picture needs no more
        evk::ModelVoice m;
        m.start (slot, sr, hz, 100, 4321);
        const int n = int (sr * 1.5f), per = 256;
        float pk = 0;
        for (int i = 0; i < n; i += per)
        {
            for (int j = 0; j < per; ++j)
            {
                const float y = m.next();
                pk = std::max (pk, std::abs (y));
                if (i + j >= int (sr * 0.06f) && cycle.size() < size_t (3 * sr / hz)) cycle.push_back (y);
            }
            env.push_back (pk); pk = 0;
        }
    }
    repaint();
}

void ModelPicture::drawThing (Graphics& g, Rectangle<float> r)
{
    const auto& s = slot.set;
    const float u0 = s[0] / 255.f;
    g.setColour (ui::ink);
    switch (slot.type)
    {
        case 1:                                          // the string between its bridges, bent where it's plucked
        {
            const float y = r.getCentreY(), x0 = r.getX() + 16, x1 = r.getRight() - 16;
            const float pick = 0.02f + 0.48f * s[2] / 255.f, px = x0 + (x1 - x0) * pick;
            const float lift = r.getHeight() * (0.12f + 0.28f * (1.f - s[1] / 255.f));
            g.setColour (ui::muted);
            g.fillRect (x0 - 6, y - 14, 6.f, 28.f);
            const float flat = s[5] / 255.f;             // the buzz: a flat bridge
            g.fillRoundedRectangle (x1, y - 14, 6.f + 10.f * flat, 28.f, 2.f);
            g.setColour (ui::line); g.drawHorizontalLine (int (y), x0, x1);
            Path p; p.startNewSubPath (x0, y); p.lineTo (px, y - lift); p.lineTo (x1, y);
            g.setColour (ui::acc); g.strokePath (p, PathStrokeType (2.5f + 2.f * u0));
            g.fillEllipse (Rectangle<float> (10, 10).withCentre ({ px, y - lift }));
            g.setColour (ui::muted); g.setFont (ui::sans (12.0f));
            g.drawText ("pick", Rectangle<float> (px - 30, y - lift - 22, 60, 16), Justification::centred);
            break;
        }
        case 2:                                          // the drawbars, as they're pulled
        {
            static const char* feet[9] = { "16'", "5 1/3'", "8'", "4'", "2 2/3'", "2'", "1 3/5'", "1 1/3'", "1'" };
            const bool pipes = (s[5] >> 4) & 1;
            const float w = r.getWidth() / 9.f;
            for (int k = 0; k < 9; ++k)
            {
                const int d = std::min (8, (s[(size_t) (k >> 1)] >> ((k & 1) * 4)) & 15);
                const auto col = Rectangle<float> (r.getX() + k * w, r.getY(), w, r.getHeight() - 16).reduced (w * 0.22f, 0);
                if (pipes)
                {                                        // a pipe a rank, its height the rank's length, lit by its level
                    const float len = col.getHeight() * (0.35f + 0.65f * (1.f - k / 9.f));
                    auto body = col.withTop (col.getBottom() - len);
                    g.setColour (ui::line); g.drawRect (body, 1.f);
                    g.setColour (ui::acc.withAlpha (0.15f + 0.85f * d / 8.f)); g.fillRect (body.reduced (2).withTop (body.getBottom() - body.getHeight() * d / 8.f));
                    g.setColour (ui::muted); g.fillRect (body.getX(), body.getY() + body.getHeight() * 0.72f, body.getWidth(), 3.f);
                }
                else
                {
                    const float len = col.getHeight() * d / 8.f;
                    g.setColour (ui::line); g.drawRect (col, 1.f);
                    const auto c = (k == 0 || k == 2) ? ui::muted.brighter (0.2f) : (k == 1 || k == 4 || k == 6 || k == 7) ? ui::ink.darker (0.4f) : ui::ink;
                    g.setColour (c.withAlpha (0.9f)); g.fillRect (col.withHeight (len).reduced (2, 0));
                    g.setColour (ui::acc); g.fillRect (col.getX(), col.getY() + len - 6, col.getWidth(), 6.f);
                }
                g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
                g.drawText (feet[k], Rectangle<float> (r.getX() + k * w, r.getBottom() - 14, w, 14), Justification::centred);
            }
            break;
        }
        case 3:                                          // the modes: where they sit, how strongly struck, how long they ring
        {
            static const float ratio[8][10] = {
                { 1.f, 3.98f, 9.38f, 15.6f, 23.4f, 32.8f, 43.6f, 56.0f, 70.0f, 85.5f }, { 1.f, 2.756f, 5.404f, 8.933f, 13.34f, 18.64f, 24.81f, 31.87f, 39.81f, 48.63f },
                { 0.5f, 1.f, 1.183f, 1.506f, 2.f, 2.514f, 2.662f, 3.011f, 4.166f, 5.433f }, { 1.f, 2.32f, 4.25f, 6.63f, 9.38f, 12.6f, 16.1f, 20.0f, 24.3f, 29.0f },
                { 1.f, 6.267f, 17.55f, 34.39f, 56.84f, 84.91f, 118.6f, 157.9f, 202.8f, 253.3f }, { 1.f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f, 3.6f, 3.652f },
                { 1.f, 1.62f, 2.21f, 2.67f, 3.16f, 3.6f, 4.04f, 4.5f, 4.94f, 5.37f }, { 1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f, 9.f, 10.f } };
            const int body = s[0] & 7;
            const float hard = s[1] / 255.f, pos = 0.02f + 0.48f * s[5] / 255.f, damp = s[3] / 255.f * 1.5f;
            const float stretch = 1.f + (s[4] - 128.f) / 1280.f;
            const float lo = std::log2 (0.4f), hi = std::log2 (300.f);
            g.setColour (ui::line);
            g.drawHorizontalLine (int (r.getBottom() - 14), r.getX(), r.getRight());
            for (int i = 0; i < 10; ++i)
            {
                const float rt = std::exp2 (std::log2 (ratio[body][i]) * stretch);
                const float x = r.getX() + r.getWidth() * (std::log2 (rt) - lo) / (hi - lo);
                float a = std::max (0.08f, std::abs (std::sin (MathConstants<float>::pi * (i + 1) * pos)));
                a *= std::exp2 (-std::log2 (std::max (rt, 0.5f)) * (1.f - hard) * 1.6f);
                const float life = 1.f / (1.f + damp * std::max (0.f, rt - 1.f));
                const float h = (r.getHeight() - 20) * std::min (1.f, a);
                g.setColour (ui::acc.withAlpha (0.25f + 0.75f * life));
                g.fillRoundedRectangle (x - 3, r.getBottom() - 14 - h, 6.f, h, 2.f);
            }
            g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
            g.drawText ("overtones (log scale: the note at 1)", r.removeFromBottom (13), Justification::centredLeft);
            break;
        }
        case 4:                                          // the ring of masses in its starting shape
        {
            const int N = 32, shape = s[0];
            const float width = 0.04f + 0.5f * s[4] / 255.f;
            const auto c = r.getCentre();
            const float R = std::min (r.getWidth(), r.getHeight()) * 0.36f;
            Path ring;
            for (int i = 0; i <= N; ++i)
            {
                const float uu = float (i % N) / N;
                float v;
                switch (shape)
                {
                    case 0: v = uu < 0.3f ? uu / 0.3f : (1.f - uu) / 0.7f; break;
                    case 1: { const float t = (uu - 0.3f) / width; v = 1.f - t * t; v = v > 0.f ? v * v : 0.f; break; }
                    case 2: v = std::sin (MathConstants<float>::twoPi * uu); break;
                    case 3: v = 2.f * uu - 1.f; break;
                    case 4: v = uu < 0.5f ? 1.f : -1.f; break;
                    default: v = std::sin (uu * 91.f) * std::cos (uu * 37.f); break;
                }
                const float ang = MathConstants<float>::twoPi * uu - MathConstants<float>::halfPi;
                const float rr = R * (1.f + 0.28f * v);
                const Point<float> p (c.x + rr * std::cos (ang), c.y + rr * std::sin (ang));
                if (i == 0) ring.startNewSubPath (p); else ring.lineTo (p);
                if (i < N) { g.setColour (ui::acc); g.fillEllipse (Rectangle<float> (7, 7).withCentre (p)); }
            }
            g.setColour (ui::line); g.drawEllipse (Rectangle<float> (2 * R, 2 * R).withCentre (c), 1.f);
            g.setColour (ui::acc.withAlpha (0.6f)); g.strokePath (ring, PathStrokeType (1.5f));
            static const int stride[4] = { 1, 3, 5, 7 };
            g.setColour (ui::muted); g.setFont (ui::sans (11.0f));
            g.drawText (stride[s[5] & 3] == 1 ? "read round the ring" : "read every " + String (stride[s[5] & 3]) + "th mass",
                        r.removeFromBottom (14), Justification::centred);
            break;
        }
        case 5:                                          // the vocal tract's resonances over the voice's harmonics
        {
            evk::ModelSlot probe = slot;
            const float lo = 100.f, hi = 5000.f;
            g.setColour (ui::line);
            g.drawHorizontalLine (int (r.getBottom() - 14), r.getX(), r.getRight());
            // a sweep: the model's own resonators measured with a pulse, drawn as a curve
            evk::ModelVoice m; m.start (probe, 22050.f, 98.f, 100, 7);
            std::vector<float> y (4096);
            for (auto& v : y) v = m.next();
            Path curve;
            const int cols = std::max (8, int (r.getWidth() / 3));
            float mx = 1e-9f;
            std::vector<float> mag ((size_t) cols);
            for (int c = 0; c < cols; ++c)
            {
                const float f = lo * std::pow (hi / lo, float (c) / (cols - 1));
                double re = 0, im = 0;
                for (size_t i = 1024; i < y.size(); ++i) { const double ph = 2 * M_PI * f * double (i) / 22050.0; re += y[i] * std::cos (ph); im += y[i] * std::sin (ph); }
                mag[(size_t) c] = (float) std::sqrt (re * re + im * im);
                mx = std::max (mx, mag[(size_t) c]);
            }
            for (int c = 0; c < cols; ++c)
            {
                const float db = Decibels::gainToDecibels (mag[(size_t) c] / mx, -48.f);
                const Point<float> p (r.getX() + r.getWidth() * c / (cols - 1), r.getBottom() - 14 - (r.getHeight() - 20) * (db + 48.f) / 48.f);
                if (c == 0) curve.startNewSubPath (p); else curve.lineTo (p);
            }
            g.setColour (ui::acc); g.strokePath (curve, PathStrokeType (2.f));
            g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
            g.drawText ("100 Hz", r.removeFromBottom (13), Justification::centredLeft);
            g.drawText ("5 kHz", r.withTop (r.getBottom()).withHeight (13).translated (0, 0), Justification::centredRight);
            break;
        }
        case 6:                                          // the oscillators: a cycle and a half of each wave, and the sub
        {
            static const char* waves[5] = {"saw", "square", "pulse", "triangle", "three saws"};
            const int w = std::min<int> (s[0], 4);
            const float pw = 0.5f - 0.45f * s[1] / 255.f, spread = s[1] / 255.f * 0.0289f;
            const float lvl2 = s[4] / 255.f, sub = s[8] / 255.f;
            static const float intervals[5] = {1.f, 1.4983f, 2.f, 0.5f, 4.f};
            const float ratio = s[7] > 0 ? 1.f + 3.f * s[7] / 255.f : intervals[std::min<int> (s[6], 4)];
            auto shape = [&] (float p, int wave) {
                p -= std::floor (p);
                switch (wave) { case 1: return p < 0.5f ? 1.f : -1.f; case 2: return p < pw ? 1.f : -1.f;
                                case 3: return 4.f * std::abs (p - 0.5f) - 1.f; default: return 2.f * p - 1.f; }
            };
            auto lane = [&] (Rectangle<float> band, std::function<float (float)> f, Colour col, const String& label) {
                Path pth;
                const int n = std::max (32, int (band.getWidth()));
                for (int i = 0; i <= n; ++i)
                {
                    const float t = 1.5f * float (i) / float (n);
                    const Point<float> pt (band.getX() + band.getWidth() * float (i) / float (n), band.getCentreY() - band.getHeight() * 0.4f * f (t));
                    if (i == 0) pth.startNewSubPath (pt); else pth.lineTo (pt);
                }
                g.setColour (ui::line); g.drawHorizontalLine (int (band.getCentreY()), band.getX(), band.getRight());
                g.setColour (col); g.strokePath (pth, PathStrokeType (1.6f));
                g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
                g.drawText (label, band.withHeight (13), Justification::topLeft);
            };
            auto top = r.removeFromTop (r.getHeight() / 3);
            lane (top, [&] (float t) { if (w != 4) return shape (t, w);
                                       return (shape (t, 0) + shape (t * (1.f + spread * 8.f), 0) + shape (t * (1.f - spread * 8.f), 0)) / 3.f; },
                  ui::ink, String ("oscillator 1: ") + waves[w]);
            auto mid = r.removeFromTop (r.getHeight() / 2);
            if (lvl2 > 0.f)
                lane (mid, [&] (float t) { return lvl2 * (s[7] > 0 ? shape (std::fmod (t, 1.f) * ratio, w == 4 ? 0 : w) : shape (t * ratio, w == 4 ? 0 : w)); },
                      ui::acc, String ("oscillator 2") + (s[7] > 0 ? ": synced" : ""));
            if (sub > 0.f) lane (r, [&] (float t) { return sub * shape (t * 0.5f, 1); }, ui::muted, "sub");
            break;
        }
        case 7:                                          // the two cycles, and where the blend starts and travels
        {
            const int a = s[0] & 31, b2 = s[1] & 31;
            const float pos0 = s[2] / 255.f, sweep = (s[3] - 128.f) / 127.f;
            const float pos1 = jlimit (0.f, 1.f, pos0 + sweep);
            auto drawCycle = [&] (Rectangle<float> band, int which, const String& label) {
                const auto y = evk::morphCycleShape (which, std::max (32, int (band.getWidth())));
                Path pth;
                for (size_t i = 0; i < y.size(); ++i)
                {
                    const Point<float> pt (band.getX() + band.getWidth() * float (i) / float (y.size() - 1), band.getCentreY() - band.getHeight() * 0.38f * y[i]);
                    if (i == 0) pth.startNewSubPath (pt); else pth.lineTo (pt);
                }
                g.setColour (ui::line); g.drawHorizontalLine (int (band.getCentreY()), band.getX(), band.getRight());
                g.setColour (ui::ink); g.strokePath (pth, PathStrokeType (1.6f));
                g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
                g.drawText (label, band.withHeight (13), Justification::topLeft);
            };
            auto bar = r.removeFromBottom (26);
            auto left = r.removeFromLeft (r.getWidth() / 2).reduced (4, 0);
            drawCycle (left, a, String ("A: ") + evk::morphCycleName (a));
            drawCycle (r.reduced (4, 0), b2, String ("B: ") + evk::morphCycleName (b2));
            const float x0 = bar.getX() + 8, x1 = bar.getRight() - 8, yb = bar.getCentreY();
            g.setColour (ui::line); g.drawLine (x0, yb, x1, yb, 2.f);
            const float px0 = x0 + (x1 - x0) * pos0, px1 = x0 + (x1 - x0) * pos1;
            g.setColour (ui::acc);
            if (std::abs (px1 - px0) > 2.f) g.drawArrow (Line<float> (px0, yb, px1, yb), 2.f, 9.f, 9.f);
            g.fillEllipse (Rectangle<float> (9, 9).withCentre ({ px0, yb }));
            g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
            g.drawText ("A", bar.withWidth (12), Justification::centredLeft);
            g.drawText ("B", bar.withX (bar.getRight() - 12).withWidth (12), Justification::centredRight);
            break;
        }
        case 8:                                          // the drum's first 150 ms, as a waveform
        {
            static const char* drums[8] = {"kick", "snare", "tom", "closed hat", "open hat", "clap", "rim", "cowbell"};
            evk::ModelVoice m; m.start (slot, 22050.f, 261.63f, 100, 99);
            const int n = int (22050 * 0.15f);
            std::vector<float> y ((size_t) n);
            float mx = 1e-6f;
            for (auto& v : y) { v = m.next(); mx = std::max (mx, std::abs (v)); }
            auto band = r.withTrimmedBottom (14);
            const int cols = std::max (16, int (band.getWidth()));
            g.setColour (ui::line); g.drawHorizontalLine (int (band.getCentreY()), band.getX(), band.getRight());
            g.setColour (ui::ink);
            for (int c = 0; c < cols; ++c)
            {
                const size_t i0 = size_t (c) * y.size() / size_t (cols), i1 = size_t (c + 1) * y.size() / size_t (cols);
                float lo = 0, hi = 0;
                for (size_t i = i0; i < i1; ++i) { lo = std::min (lo, y[i]); hi = std::max (hi, y[i]); }
                const float x = band.getX() + band.getWidth() * float (c) / float (cols);
                g.drawVerticalLine (int (x), band.getCentreY() - band.getHeight() * 0.45f * hi / mx, band.getCentreY() - band.getHeight() * 0.45f * lo / mx + 1.f);
            }
            g.setColour (ui::muted); g.setFont (ui::sans (10.5f));
            g.drawText (String (drums[std::min<int> (s[0], 7)]) + ": its first 150 ms", r.removeFromBottom (13), Justification::centredLeft);
            break;
        }
        default: break;
    }
}

void ModelPicture::paint (Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (b, 8);
    if (! slot.on()) return;
    b = b.reduced (12);
    if (! live)
    {
        g.setColour (ui::muted); g.setFont (ui::sans (12.0f, true));
        g.drawText ("Not playing yet: Put on to hear it", b.removeFromTop (16), Justification::centredRight);
        b.removeFromTop (4);
    }
    auto top = b.removeFromTop (b.getHeight() * 0.58f);
    drawThing (g, top);
    b.removeFromTop (8);
    // the sound: its envelope over 1.5 s (left) and a few cycles of its start (right)
    auto envR = b.removeFromLeft (b.getWidth() * 0.62f).reduced (0, 2);
    b.removeFromLeft (10);
    auto cycR = b.reduced (0, 2);
    g.setColour (ui::muted); g.setFont (ui::sans (11.0f));
    g.drawText ("1.5 s at C3", envR.removeFromTop (14), Justification::centredLeft);
    g.drawText ("its first cycles", cycR.removeFromTop (14), Justification::centredLeft);
    float mx = 1e-6f; for (float v : env) mx = std::max (mx, v);
    Path e; e.startNewSubPath (envR.getX(), envR.getCentreY());
    for (size_t i = 0; i < env.size(); ++i)
        e.lineTo (envR.getX() + envR.getWidth() * float (i) / float (env.size() - 1), envR.getCentreY() - envR.getHeight() * 0.48f * env[i] / mx);
    for (size_t i = env.size(); i-- > 0;)
        e.lineTo (envR.getX() + envR.getWidth() * float (i) / float (env.size() - 1), envR.getCentreY() + envR.getHeight() * 0.48f * env[i] / mx);
    e.closeSubPath();
    g.setColour (ui::acc.withAlpha (0.55f)); g.fillPath (e);
    float cm = 1e-6f; for (float v : cycle) cm = std::max (cm, std::abs (v));
    Path c;
    for (size_t i = 0; i < cycle.size(); ++i)
    {
        const Point<float> p (cycR.getX() + cycR.getWidth() * float (i) / float (std::max<size_t> (1, cycle.size() - 1)), cycR.getCentreY() - cycR.getHeight() * 0.45f * cycle[i] / cm);
        if (i == 0) c.startNewSubPath (p); else c.lineTo (p);
    }
    g.setColour (ui::line); g.drawHorizontalLine (int (cycR.getCentreY()), cycR.getX(), cycR.getRight());
    g.setColour (ui::ink); g.strokePath (c, PathStrokeType (1.5f));
}

// ---------------------------------------------------------------- the tab
ModelsView::ModelsView (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Models");
    title.setText ("Models", dontSendNotification);
    title.setFont (ui::sans (20.0f, true));
    addAndMakeVisible (title);
    voiceLine.setFont (ui::sans (13.0f));
    voiceLine.setColour (Label::textColourId, ui::muted);
    addAndMakeVisible (voiceLine);
    about.setInfo (kAbout, "Models");
    addAndMakeVisible (about);
    whereHead.setText ("Play a model on", dontSendNotification);
    whereHead.setFont (ui::sans (13.0f, true));
    addAndMakeVisible (whereHead);
    for (int e = 0; e < 4; ++e)
    {
        auto* b = elementButtons.add (new TextButton ("Element " + String (e + 1)));
        b->setClickingTogglesState (false);
        b->onClick = [this, e] { choose (e, slot); };
        addAndMakeVisible (b);
    }
    for (int k = 0; k < 7; ++k)
    {
        auto* b = slotButtons.add (new TextButton (slotName (k)));
        b->onClick = [this, k] { choose (element, k); };
        addAndMakeVisible (b);
    }
    for (int t = 1; t <= evk::kModelTypes; ++t)
        engines.addTab (evk::modelName (t), ui::panel2, -1);
    engines.setTitle ("Model");
    engines.onChange = [this] (int i) { if (updating) return; engine = i + 1; buildControls(); updateControls(); };
    addAndMakeVisible (engines);
    for (int t = 1; t <= evk::kModelTypes; ++t) draft[(size_t) t] = evk::modelDefault (t);

    use.onClick = [this] { assign (true); };
    off.onClick = [this] { assign (false); };
    addAndMakeVisible (use);
    addAndMakeVisible (off);
    play.setTooltip ("Play middle C on the voice (the keyboard and MIDI play it too)");
    play.onClick = [this]
    {
        proc.keyboardState.noteOn (1, 60, 0.8f);
        SafePointer<ModelsView> safe (this);
        Timer::callAfterDelay (900, [safe] { if (safe != nullptr) safe->proc.keyboardState.noteOff (1, 60, 0.0f); });
    };
    addAndMakeVisible (play);
    presetL.setText ("Start from", dontSendNotification);
    presetL.setFont (ui::sans (13.0f));
    addAndMakeVisible (presetL);
    presets.setTitle ("Ready-made settings");
    presets.onChange = [this]
    {
        if (updating) return;
        const int id = presets.getSelectedId();
        if (id <= 0) return;
        const auto& pr = evk::modelPresets()[(size_t) (id - 1)];
        evk::ModelSlot s; s.type = pr.type; s.set = pr.set;
        change (s, String ("Model ") + pr.name, -420);
        status.setText (pr.about, dontSendNotification);
    };
    addAndMakeVisible (presets);
    addAndMakeVisible (picture);
    addAndMakeVisible (controlArea);
    help.setFont (ui::sans (13.0f));
    help.setColour (Label::textColourId, ui::muted);
    help.setJustificationType (Justification::topLeft);
    addAndMakeVisible (help);
    status.setFont (ui::sans (13.0f));
    status.setJustificationType (Justification::centredLeft);
    addAndMakeVisible (status);
    buildControls();
    refresh();
    startTimerHz (8);
}

ModelsView::~ModelsView() { stopTimer(); }

const evk::Voice* ModelsView::voice() const
{
    const auto* d = proc.getEditDisk();
    const int v = proc.getEditIndex();
    return d != nullptr && v >= 0 && v < (int) d->voices.size() ? &d->voices[(size_t) v] : nullptr;
}

bool ModelsView::slotUsesEngine() const
{
    const auto m = proc.voiceMatrix();
    return m.models.at[(size_t) element][(size_t) slot].type == engine;
}

evk::ModelSlot ModelsView::shown() const
{
    const auto m = proc.voiceMatrix();
    const auto& s = m.models.at[(size_t) element][(size_t) slot];
    return s.type == engine ? s : draft[(size_t) engine];
}

void ModelsView::choose (int e, int k)
{
    const auto* v = voice();
    if (v == nullptr) return;
    element = jlimit (0, std::max (0, (int) v->elements.size() - 1), e);
    const bool wm = element < (int) v->elements.size() && v->elements[(size_t) element].type == evk::Element::Type::WM;
    slot = wm ? evk::VoiceModels::kSample : jlimit (0, 5, k == evk::VoiceModels::kSample ? 0 : k);
    const auto m = proc.voiceMatrix();
    const int t = m.models.at[(size_t) element][(size_t) slot].type;
    if (t >= 1 && t <= evk::kModelTypes && t != engine) { engine = t; updating = true; engines.setCurrentTabIndex (engine - 1); updating = false; buildControls(); }
    updateWhere();
    updateControls();
}

void ModelsView::change (const evk::ModelSlot& s, const String& what, int tag)
{
    if (s.type != engine) return;
    if (slotUsesEngine())
    {
        auto m = proc.voiceMatrix();
        m.models.at[(size_t) element][(size_t) slot] = s;
        proc.setMatrix (m, what + " (" + slotName (slot) + ", element " + String (element + 1) + ")", tag);
    }
    else draft[(size_t) engine] = s;
    updateControls();
}

void ModelsView::assign (bool on)
{
    auto m = proc.voiceMatrix();
    auto& s = m.models.at[(size_t) element][(size_t) slot];
    const String where = slotName (slot) + ", element " + String (element + 1);
    if (on) { s = shown(); s.type = engine; }
    else s = evk::ModelSlot {};
    proc.setMatrix (m, (on ? String ("Model ") + evk::modelName (engine) + " on " : "Model off ") + where, -430);
    if (on) draft[(size_t) engine] = s;
    const String said = on ? evk::modelTitle (engine) + String (" now plays on ") + where
                           : where + (slot == evk::VoiceModels::kSample ? " plays its wave again" : " plays its sine again");
    status.setText (said, dontSendNotification);
    AccessibilityHandler::postAnnouncement (said, AccessibilityHandler::AnnouncementPriority::medium);
    updateWhere();
    updateControls();
}

void ModelsView::buildControls()
{
    controls.clear();
    const auto& ps = evk::modelParams (engine);
    for (int i = 0; i < (int) ps.size(); ++i)
    {
        const auto& p = ps[(size_t) i];
        auto* c = controls.add (new Control());
        c->param = i;
        c->name.setText (p.name, dontSendNotification);
        c->name.setFont (ui::sans (13.0f));
        c->name.setTooltip (p.help);
        controlArea.addAndMakeVisible (c->name);
        if (p.kind == evk::ModelParam::List || p.kind == evk::ModelParam::Cycle)
        {
            c->combo = std::make_unique<ComboBox>();
            if (p.kind == evk::ModelParam::Cycle) for (int k = 0; k < evk::kMorphCycles; ++k) c->combo->addItem (evk::morphCycleName (k), k + 1);
            else for (int k = 0; k < (int) p.items.size(); ++k) c->combo->addItem (p.items[(size_t) k], k + 1);
            c->combo->setTitle (p.name);
            c->combo->setTooltip (p.help);
            c->combo->onChange = [this, i]
            {
                if (updating) return;
                auto s = shown();
                const auto& pp = evk::modelParams (engine)[(size_t) i];
                evk::modelParamSet (s, pp, controls[i]->combo->getSelectedId() - 1);
                change (s, String ("Model ") + pp.name, -440 - i);
            };
            controlArea.addAndMakeVisible (*c->combo);
        }
        else
        {
            const bool bar = p.kind == evk::ModelParam::Drawbar;
            c->slider = std::make_unique<Slider> (bar ? Slider::LinearVertical : Slider::LinearHorizontal, Slider::NoTextBox);
            c->slider->setRange (p.lo, p.hi, 1);
            if (p.kind == evk::ModelParam::Millis) c->slider->setSkewFactorFromMidPoint (1500.0);
            if (p.kind == evk::ModelParam::Ms50) c->slider->setSkewFactorFromMidPoint (40.0);
            if (bar) c->slider->setSliderStyle (Slider::LinearBarVertical);
            c->slider->setTitle (p.name);
            c->slider->setTooltip (p.help);
            c->slider->setDoubleClickReturnValue (true, p.kind == evk::ModelParam::Centred ? 128 : p.lo);
            c->slider->textFromValueFunction = [this, i] (double v)
            {
                auto s = shown();
                evk::modelParamSet (s, evk::modelParams (engine)[(size_t) i], (int) v);
                return String (evk::modelParamText (s, evk::modelParams (engine)[(size_t) i]));
            };
            c->slider->onValueChange = [this, i]
            {
                if (updating) return;
                auto s = shown();
                const auto& pp = evk::modelParams (engine)[(size_t) i];
                evk::modelParamSet (s, pp, (int) controls[i]->slider->getValue());
                change (s, String ("Model ") + pp.name, -440 - i);
            };
            controlArea.addAndMakeVisible (*c->slider);
            c->value.setFont (ui::mono (13.0f));
            c->value.setJustificationType (bar ? Justification::centred : Justification::centredRight);
            controlArea.addAndMakeVisible (c->value);
        }
    }
    presets.clear (dontSendNotification);
    const auto& all = evk::modelPresets();
    for (int i = 0; i < (int) all.size(); ++i) if (all[(size_t) i].type == engine) presets.addItem (all[(size_t) i].name, i + 1);
    help.setText (String (evk::modelTitle (engine)) + ". " + (engine == 1 ? "A delay line the length of one cycle, a filter that takes its highs, and a pluck to start it. Its modulators drive it like a bow."
                  : engine == 2 ? "Nine drawbars of wheels a little off equal temperament, folding back at the top; or ranks of pipes. Its modulators move it in time, as they would a sine."
                  : engine == 3 ? "Ten resonating modes in the overtones of a bar, bell, glass, tine, drum, plate or string, set ringing by a mallet. Its modulators drive it, so it rings at what they play."
                  : engine == 4 ? "A ring of 32 masses on springs, struck and left to move, read round as a wave at the note's pitch. Its modulators move the reading in time."
                  : engine == 5 ? "A glottal pulse through five resonances of the vocal tract. Its modulators move the pulse in time."
                  : engine == 6 ? "Two oscillators with their aliasing smoothed away (PolyBLEP), hard sync, a sub an octave down, noise, pulse-width modulation and a slow drift, as on an analog synth. Its modulators move both oscillators in time."
                  : engine == 7 ? "Two of 32 single cycles, blended: where it starts, how far it sweeps and how fast, and an LFO. Each cycle is played from a copy with no harmonics past what the note can hold. Its modulators move the reading in time."
                                : "Eight drums made from sines, squares and filtered noise, as drum machines make them. They play at their own pitch unless Key follow is up. Its modulators move the kick's, tom's, snare's and rim's tones in time."),
                  dontSendNotification);
    resized();
}

void ModelsView::updateControls()
{
    const ScopedValueSetter<bool> busy (updating, true);
    const auto s = shown();
    const bool live = slotUsesEngine();
    const auto& ps = evk::modelParams (engine);
    for (auto* c : controls)
    {
        const auto& p = ps[(size_t) c->param];
        const int v = evk::modelParamGet (s, p);
        if (c->combo) c->combo->setSelectedId (v + 1, dontSendNotification);
        if (c->slider) { c->slider->setValue (v, dontSendNotification); c->value.setText (evk::modelParamText (s, p), dontSendNotification); }
    }
    int sel = 0;
    const auto& all = evk::modelPresets();
    for (int i = 0; i < (int) all.size(); ++i) if (all[(size_t) i].type == engine && all[(size_t) i].set == s.set) sel = i + 1;
    presets.setSelectedId (sel, dontSendNotification);
    if (sel == 0) presets.setText ("Edited", dontSendNotification);
    picture.set (s, live);
    const auto* v = voice();
    const bool any = v != nullptr && ! v->isDrumSet && ! v->elements.empty();
    const String where = slotName (slot);
    use.setButtonText ("Put on " + where);
    use.setEnabled (any && ! live);
    off.setButtonText (slot == evk::VoiceModels::kSample ? "Back to the wave" : "Back to the sine");
    const auto m = proc.voiceMatrix();
    off.setEnabled (any && m.models.at[(size_t) element][(size_t) slot].on());
    for (auto* b : slotButtons) b->setEnabled (any);
}

void ModelsView::updateWhere()
{
    const auto* v = voice();
    const auto m = proc.voiceMatrix();
    const bool any = v != nullptr && ! v->isDrumSet && ! v->elements.empty();
    if (v == nullptr) voiceLine.setText ("No voice", dontSendNotification);
    else if (v->isDrumSet) voiceLine.setText (String (v->name).trim() + " is a drum set: models play on a voice's operators and sample elements",
                                              dontSendNotification);
    else
    {
        int n = 0; for (auto& e : m.models.at) for (auto& s : e) if (s.on()) ++n;
        voiceLine.setText (String (v->name).trim() + ": " + (n == 0 ? String ("no models yet") : String (n) + (n == 1 ? " model playing" : " models playing"))
                           + (proc.params.getRawParameterValue ("originalOnly")->load() > 0.5f ? " (Original only is on: they're silent)" : ""), dontSendNotification);
    }
    const int ne = any ? (int) v->elements.size() : 0;
    for (int e = 0; e < 4; ++e)
    {
        auto* b = elementButtons[e];
        b->setVisible (e < ne);
        if (e >= ne) continue;
        const bool wm = v->elements[(size_t) e].type == evk::Element::Type::WM;
        int on = 0; for (auto& s : m.models.at[(size_t) e]) if (s.on()) ++on;
        b->setButtonText (String (e + 1) + (wm ? " Sample" : " FM") + (on ? " *" : ""));
        b->setTooltip ("Element " + String (e + 1) + (wm ? ", a sample element" : ", an FM element") + (on ? ": " + String (on) + " model" + (on > 1 ? "s" : "") : String()));
        b->setToggleState (e == element, dontSendNotification);
    }
    const bool wm = any && element < ne && v->elements[(size_t) element].type == evk::Element::Type::WM;
    std::vector<int> carriers;
    if (any && ! wm && element < ne) carriers = evk::analyseRouting (v->elements[(size_t) element].fm).carriers;
    for (int k = 0; k < 7; ++k)
    {
        auto* b = slotButtons[k];
        const bool show = any && (wm ? k == evk::VoiceModels::kSample : k < 6);
        b->setVisible (show);
        if (! show) continue;
        const auto& s = m.models.at[(size_t) element][(size_t) k];
        const bool car = std::find (carriers.begin(), carriers.end(), k + 1) != carriers.end();
        b->setButtonText (slotName (k) + "\n" + (s.on() ? String (evk::modelName (s.type)) : wm ? String ("wave") : String ("sine")));
        b->setTooltip (slotName (k) + (wm ? "" : car ? " (a carrier: you hear it)" : " (a modulator: it shapes what it feeds)") + ": "
                       + (s.on() ? String (evk::modelTitle (s.type)) : wm ? String ("the element's own wave") : String ("its sine")));
        b->setToggleState (k == slot, dontSendNotification);
        b->setColour (TextButton::buttonColourId, s.on() ? ui::acc.withAlpha (0.35f) : ui::panel2);
    }
    resized();
}

void ModelsView::refresh()
{
    const auto* v = voice();
    if (v != nullptr && element >= (int) v->elements.size()) element = 0;
    if (v != nullptr && ! v->elements.empty())
    {
        const bool wm = v->elements[(size_t) element].type == evk::Element::Type::WM;
        if (wm) slot = evk::VoiceModels::kSample; else if (slot == evk::VoiceModels::kSample) slot = 0;
    }
    updateWhere();
    updateControls();
}

void ModelsView::showEngine (int type)
{
    engine = jlimit (1, evk::kModelTypes, type);
    updating = true; engines.setCurrentTabIndex (engine - 1); updating = false;
    buildControls(); updateControls();
}

void ModelsView::timerCallback()
{
    if (isShowing()) sync();
}

void ModelsView::sync()
{
    const int s = proc.editSerial.load(), vi = proc.getEditIndex();
    const auto bank = (int) (pointer_sized_int) proc.getEditDisk();
    if (s != seenSerial || vi != seenVoice || bank != seenBank)
    {
        const bool other = vi != seenVoice || bank != seenBank;
        seenSerial = s; seenVoice = vi; seenBank = bank;
        if (other) { element = 0; slot = 0; choose (0, 0); }
        refresh();
    }
}

void ModelsView::paint (Graphics& g) { g.fillAll (ui::panel); }

void ModelsView::resized()
{
    auto r = getLocalBounds().reduced (12, 10);
    auto head = r.removeFromTop (28);
    about.setBounds (head.removeFromRight (ui::InfoButton::size).withSizeKeepingCentre (ui::InfoButton::size, ui::InfoButton::size));
    title.setBounds (head.removeFromLeft (110));
    voiceLine.setBounds (head);
    r.removeFromTop (6);
    auto where = r.removeFromTop (44);
    whereHead.setBounds (where.removeFromLeft (118));
    for (auto* b : elementButtons) if (b->isVisible()) { b->setBounds (where.removeFromLeft (92).reduced (2, 4)); }
    where.removeFromLeft (14);
    for (auto* b : slotButtons) if (b->isVisible()) { b->setBounds (where.removeFromLeft (86).reduced (2, 0)); }
    r.removeFromTop (10);
    engines.setBounds (r.removeFromTop (32));
    r.removeFromTop (8);
    auto bottom = r.removeFromBottom (24);
    status.setBounds (bottom);
    r.removeFromBottom (6);
    auto act = r.removeFromTop (30);
    use.setBounds (act.removeFromLeft (150).reduced (0, 1));
    act.removeFromLeft (8);
    off.setBounds (act.removeFromLeft (150).reduced (0, 1));
    act.removeFromLeft (8);
    play.setBounds (act.removeFromLeft (90).reduced (0, 1));
    act.removeFromLeft (16);
    presets.setBounds (act.removeFromRight (std::min (220, act.getWidth() / 2)).reduced (0, 1));
    presetL.setBounds (act.removeFromRight (80));
    r.removeFromTop (10);
    const bool wide = r.getWidth() > 760;
    auto pic = wide ? r.removeFromLeft (r.getWidth() * 45 / 100) : r.removeFromTop (r.getHeight() * 45 / 100);
    if (wide) r.removeFromLeft (14); else r.removeFromTop (10);
    help.setBounds (r.removeFromBottom (54));
    r.removeFromBottom (4);
    picture.setBounds (pic);
    controlArea.setBounds (r);
    // the controls: drawbars in a row, then the rest, one a line
    auto c = controlArea.getLocalBounds();
    int nBars = 0; for (auto* k : controls) if (k->slider && k->slider->getSliderStyle() == Slider::LinearBarVertical) ++nBars;
    if (nBars > 0)
    {
        auto row = c.removeFromTop (std::min (150, c.getHeight() * 2 / 5));
        const int w = row.getWidth() / nBars;
        for (auto* k : controls)
            if (k->slider && k->slider->getSliderStyle() == Slider::LinearBarVertical)
            {
                auto col = row.removeFromLeft (w).reduced (3, 0);
                k->name.setBounds (col.removeFromBottom (18));
                k->name.setJustificationType (Justification::centred);
                k->value.setBounds (col.removeFromTop (18));
                k->slider->setBounds (col);
            }
        c.removeFromTop (8);
    }
    const int lineH = std::clamp (c.getHeight() / std::max (1, (int) controls.size() - nBars), 22, 34);
    for (auto* k : controls)
    {
        if (k->slider && k->slider->getSliderStyle() == Slider::LinearBarVertical) continue;
        auto line = c.removeFromTop (lineH);
        k->name.setJustificationType (Justification::centredLeft);
        k->name.setBounds (line.removeFromLeft (120));
        if (k->combo) k->combo->setBounds (line.removeFromLeft (std::min (220, line.getWidth())).reduced (0, 3));
        else { k->value.setBounds (line.removeFromRight (78)); k->slider->setBounds (line); }
    }
}
