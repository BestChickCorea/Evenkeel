// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ClockworkView.h"
#include "LiveControls.h"
#include "../core/VoiceParams.h"
#include "../core/NoteFx.h"
#include "../core/VoiceJobs.h"
#include "HumanizePanel.h"
#include <set>

using namespace juce;
namespace cw = evk::clockwork;

namespace clockui
{
using SA = AudioProcessorValueTreeState::SliderAttachment;
using CA = AudioProcessorValueTreeState::ComboBoxAttachment;
using BA = AudioProcessorValueTreeState::ButtonAttachment;

static void styleLabel (Label& l)
{
    l.setFont (ui::sans (11.5f, true));
    l.setColour (Label::textColourId, ui::muted);
    l.setMinimumHorizontalScale (1.0f);
}
static int helpHeight (const Label& l, int width)        // the help text's lines at this width, so it never squeezes
{
    const float w = GlyphArrangement::getStringWidth (l.getFont(), l.getText());
    return 18 * jlimit (1, 5, (int) std::ceil (w / jmax (100.0f, (float) width - 20.0f)) + 0) + 4;
}
static const StringArray& divNames() { static const StringArray d { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" }; return d; }
static double stepTicks (int division) { return (double) evk::quantizeTicks (jlimit (1, 48, division)); }

// A sub-tab: its name, and a light that shows the sequencer is playing (it flashes with the hits)
class SubTab : public Button
{
public:
    explicit SubTab (const String& name) : Button (name), base (name)
    {
        setClickingTogglesState (true);
        setRadioGroupId (771);
        setWantsKeyboardFocus (true);
        setTitle (name);
    }
    void setState (bool isPlaying, float level)
    {
        if (isPlaying != playing) { playing = isPlaying; setTitle (base + (playing ? ", playing" : "")); setTooltip (playing ? base + " is playing" : String()); }
        if (std::abs (level - glow) > 0.02f || (level == 0) != (glow == 0)) { glow = level; repaint(); }
        else if (! playing && glow != 0) { glow = 0; repaint(); }
    }
    void paintButton (Graphics& g, bool over, bool) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.5f);
        const bool sel = getToggleState();
        g.setColour (sel ? ui::panel2 : (over ? ui::panel2.withAlpha (0.5f) : ui::panel));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (sel ? ui::signal : ui::line);
        g.drawRoundedRectangle (r, 6.0f, sel ? 1.6f : 1.0f);
        if (hasKeyboardFocus (false)) { g.setColour (ui::focus); g.drawRoundedRectangle (r.reduced (2.0f), 5.0f, 2.0f); }
        // the light: off (an outline) when it isn't playing; lit while playing, brighter on each hit
        auto led = Rectangle<float> (r.getX() + 10, r.getCentreY() - 5, 10, 10);
        if (playing)
        {
            g.setColour (ui::signal.withAlpha (0.35f + 0.65f * glow));
            g.fillEllipse (led);
            if (glow > 0.05f) { g.setColour (ui::signal.withAlpha (0.25f * glow)); g.fillEllipse (led.expanded (4.0f * glow)); }
        }
        else { g.setColour (ui::muted); g.drawEllipse (led, 1.2f); }
        g.setColour (sel ? ui::ink : ui::muted);
        g.setFont (ui::sans (13.0f, sel));
        g.drawText (base, r.withTrimmedLeft (28).toNearestInt(), Justification::centredLeft);
    }
    String base;
    bool playing = false;
    float glow = 0;
};

// Which voice a lane plays: its part's own (the part on its channel), the voice you're on, or a voice of the internal
// bank, which goes onto its part (and the lane moves to a channel of its own if another lane's part is there).
class VoiceChooser : public ComboBox
{
public:
    VoiceChooser (EvenkeelProcessor& p, int engine, int lane) : proc (p), e (engine), n (lane), id (EvenkeelProcessor::laneVoiceId (engine, lane))
    {
        setTooltip ("Which voice this lane plays. A voice from the list (or the voice you're on, which follows as you choose "
                    "another) goes onto the lane's part, its channel, and plays in the mix at that part's level; "
                    "lanes on different parts play different voices at once");
        onChange = [this]
        {
            if (loading) return;
            const int c = getSelectedId();
            chosen (c <= 2 ? c - 1 : 2 + sequi::voiceForId (c - 10));   // the parameter: 0, 1, or 2 + a part voice
        };
    }
    void sync()
    {
        const auto* d = proc.getDisk();
        const int v = value();
        const int ch = channel();
        const auto& pt = proc.getPart (ch);
        const String own = "Part " + String (ch + 1) + "'s own" + (pt.voice != nullptr ? ": " + String (pt.voice->name).trim() : String (" (none)"));
        const int64 key = ((int64) v << 40) ^ ((int64) ch << 32) ^ (int64) (pointer_sized_int) d ^ (int64) proc.editSerial.load() * 7;
        if (key == seen && own == shownOwn) return;
        seen = key; shownOwn = own;
        loading = true;
        clear (dontSendNotification);
        addItem (own, 1);
        addItem ("The voice you're on", 2);
        // every bank, as a part's voice is chosen anywhere: this disk's, Evenkeel's own, P1, P2, the card
        sequi::partVoiceList (proc, ch, [this] (const String& t, int sid) { if (sid >= 100) addItem (t, sid + 10); },
                                         [this] (const String& h) { addSeparator(); addSectionHeading (h); });
        setSelectedId (v < 2 ? v + 1 : sequi::idForVoice (v - 2) + 10, dontSendNotification);
        loading = false;
    }
private:
    EvenkeelProcessor& proc;
    int e, n;
    String id;
    int64 seen = -1;
    String shownOwn;
    bool loading = false;
    int value() const { auto* x = proc.params.getRawParameterValue (id); return x != nullptr ? roundToInt (x->load()) : 0; }
    int channel() const { auto* x = proc.params.getRawParameterValue (EvenkeelProcessor::laneChannelId (e, n)); return x != nullptr ? jlimit (0, 15, roundToInt (x->load()) - 1) : 0; }
    static void set (EvenkeelProcessor& pr, const String& pid, float v) { if (auto* q = pr.params.getParameter (pid)) q->setValueNotifyingHost (q->convertTo0to1 (v)); }
    void chosen (int v)
    {
        set (proc, id, (float) v);
        if (v < 1) { seen = -1; return; }
        // another lane already puts a different voice on this part: this lane moves to a channel nobody's lanes use
        const int ch = channel();
        std::array<bool, 16> used {};
        bool clash = false;
        for (int e2 = 0; e2 < evk::clockwork::NumEngines; ++e2)
            for (int n2 = 0; n2 < EvenkeelProcessor::clockLanes (e2); ++n2)
            {
                if (e2 == e && n2 == n) continue;
                auto* cp = proc.params.getRawParameterValue (EvenkeelProcessor::laneChannelId (e2, n2));
                auto* vp = proc.params.getRawParameterValue (EvenkeelProcessor::laneVoiceId (e2, n2));
                if (cp == nullptr || vp == nullptr) continue;
                const int c2 = jlimit (0, 15, roundToInt (cp->load()) - 1), v2 = roundToInt (vp->load());
                if (proc.laneOn (e2, n2)) used[(size_t) c2] = true;
                if (c2 == ch && v2 >= 2 && v2 != v && proc.laneOn (e2, n2)) clash = true;
            }
        if (clash)
        {
            int free = -1;
            for (int c = 0; c < 16 && free < 0; ++c) if (! used[(size_t) c] && c != 9) free = c;   // (10 stays the drums')
            if (free >= 0)
            {
                set (proc, EvenkeelProcessor::laneChannelId (e, n), (float) free + 1);
                AccessibilityHandler::postAnnouncement ("Moved to channel " + String (free + 1) + ", so it doesn't change another lane's voice",
                                                        AccessibilityHandler::AnnouncementPriority::medium);
            }
        }
        seen = -1;
    }
};

// A page: a sequencer's lanes, scrolled when the window is small
class Page : public Component
{
public:
    Page (EvenkeelProcessor& p, const String& name) : proc (p)
    {
        setTitle (name);
        content.setTitle (name);
        view.setViewedComponent (&content, false);
        view.setScrollBarsShown (true, false);
        addAndMakeVisible (view);
    }
    ~Page() override { detach(); content.removeAllChildren(); }
    // a page's controls are its own members, gone before this base class: each page lets go of them first
    void detach() { sa.clear(); ca.clear(); ba.clear(); }
    virtual void tick (double clock, bool reduceMotion) = 0;
    void syncVoices() { for (auto* v : voices) v->sync(); }
    virtual int layout (int width) = 0;                  // places the content, returns its height
    void resized() override
    {
        view.setBounds (getLocalBounds());
        const int w = view.getWidth() - (view.isVerticalScrollBarShown() ? view.getScrollBarThickness() : 0) - 2;
        content.setSize (w, layout (w));
    }
    void paint (Graphics& g) override { g.fillAll (ui::panel); }
protected:
    EvenkeelProcessor& proc;
    Component content;
    Viewport view;
    std::vector<std::unique_ptr<SA>> sa;
    std::vector<std::unique_ptr<CA>> ca;
    std::vector<std::unique_ptr<BA>> ba;
    OwnedArray<Label> labels;
    OwnedArray<VoiceChooser> voices;
    VoiceChooser* voiceFor (int engine, int lane, const String& title)
    {
        auto* v = voices.add (new VoiceChooser (proc, engine, lane));
        v->setTitle (title);
        content.addAndMakeVisible (v);
        return v;
    }

    Label* label (const String& text) { auto* l = labels.add (new Label ({}, text)); styleLabel (*l); content.addAndMakeVisible (l); return l; }
    void number (Slider& s, const String& id, const String& title)
    {
        sequi::number (s, title, 0, 127, 0);
        s.setTextBoxStyle (Slider::TextBoxLeft, false, 38, 24);
        sa.push_back (live::attach (proc.params, id, s));
        content.addAndMakeVisible (s);
    }
    void noteNumber (Slider& s, const String& id, const String& title)
    {
        number (s, id, title);
        s.textFromValueFunction = [] (double v) { return String (evk::noteName ((int) v)); };
        s.valueFromTextFunction = [] (const String& t) { for (int k = 0; k < 128; ++k) if (t.trim().equalsIgnoreCase (String (evk::noteName (k)))) return (double) k; return t.getDoubleValue(); };
        s.updateText();
    }
    void combo (ComboBox& c, const String& id, const StringArray& items, const String& title)
    {
        c.addItemList (items, 1);
        c.setTitle (title);
        ca.push_back (std::make_unique<CA> (proc.params, id, c));
        content.addAndMakeVisible (c);
    }
    void toggle (ToggleButton& b, const String& id, const String& text, const String& title)
    {
        b.setButtonText (text);
        b.setTitle (title);
        ba.push_back (std::make_unique<BA> (proc.params, id, b));
        content.addAndMakeVisible (b);
    }
    int param (const String& id) const { if (auto* v = proc.params.getRawParameterValue (id)) return roundToInt (v->load()); return 0; }
    void setParam (const String& id, float plain)
    {
        if (auto* p = proc.params.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (plain));
    }
};

// One step of a drawn rhythm lane: click (or Space) to draw it in or out
class StepButton : public Button
{
public:
    StepButton() : Button ({}) { setWantsKeyboardFocus (true); }
    void paintButton (Graphics& g, bool over, bool) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.5f);
        g.setColour (! inUse ? ui::panel : on ? (laneOn ? ui::signal : ui::muted) : (over ? ui::panel2 : ui::panel2.withAlpha (0.6f)));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (now ? ui::acc : hasKeyboardFocus (false) ? ui::focus : ui::line.withAlpha (inUse ? 1.0f : 0.4f));
        g.drawRoundedRectangle (r, 3.0f, now || hasKeyboardFocus (false) ? 2.0f : 1.0f);
    }
    bool on = false, inUse = true, now = false, laneOn = true;
};

// ---------------------------------------------------------------- Rhythm lanes
// Eight lanes, each Euclidean (Steps and Hits spread the hits) or drawn (click the steps), each with its own speed and
// swing. Clicking a step of a Euclidean lane makes it a drawn lane starting from the hits it had.
class RhythmPage : public Page
{
public:
    ~RhythmPage() override { detach(); }
    explicit RhythmPage (EvenkeelProcessor& p) : Page (p, "Rhythm lanes")
    {
        StringArray speeds;
        for (auto& r : cw::ratios()) speeds.add (r.name);
        for (int n = 0; n < EvenkeelProcessor::kLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            const String id = "eu" + String (n + 1), nm = "Lane " + String (n + 1) + " ";
            toggle (L.on, id + "on", "Lane " + String (n + 1), nm + "on");
            combo (L.mode, id + "mode", { "Euclidean", "Drawn" }, nm + "mode");
            L.mode.setTooltip ("Euclidean: Steps and Hits spread the hits evenly. Drawn: click the steps you want (clicking a step of a Euclidean lane starts a drawing from its hits)");
            for (int k = 0; k < 32; ++k)
            {
                auto* b = L.steps.add (new StepButton());
                b->setTitle (nm + "step " + String (k + 1));
                b->onClick = [this, n, k] { flip (n, k); };
                content.addChildComponent (b);
            }
            L.stepsL = label ("Steps"); number (L.stepsS, id + "steps", nm + "steps");
            L.hitsL = label ("Hits"); number (L.hits, id + "pulses", nm + "hits");
            L.rotL = label ("Rotation"); number (L.rot, id + "rot", nm + "rotation");
            L.divL = label ("Step length"); combo (L.div, id + "div", divNames(), nm + "step length");
            L.speedL = label ("Speed"); combo (L.speed, id + "speed", speeds, nm + "speed");
            L.swingL = label ("Swing %"); number (L.swing, id + "swing", nm + "swing");
            {
                StringArray leaders { "Its own" };
                for (int k = 1; k <= EvenkeelProcessor::kLanes; ++k) leaders.add ("Lane " + String (k));
                L.clockL = label ("Clock"); combo (L.clock, id + "follow", leaders, nm + "clock");
                L.rateL = label ("Rate"); combo (L.rate, id + "rate", { "/4", "/3", "/2", "x1", "x2", "x3", "x4" }, nm + "rate against the lane it follows");
                L.clock.setTooltip ("Its own clock, or another lane's: its step length, speed and swing, so the two stay locked together");
                L.rate.setTooltip ("Against the lane it follows: x2 twice as fast, /2 half as fast ...");
            }
            L.noteL = label ("Note"); noteNumber (L.note, id + "note", nm + "note");
            L.velL = label ("Velocity"); number (L.vel, id + "vel", nm + "velocity");
            L.accL = label ("Accent"); number (L.acc, id + "acc", nm + "accent on its first hit");
            L.gateL = label ("Gate %"); number (L.gate, id + "gate", nm + "gate");
            L.chL = label ("Channel"); number (L.ch, id + "ch", nm + "channel");
            L.voice = voiceFor (cw::Euclidean, n, nm + "voice");
            L.speed.setTooltip ("3:2 plays three steps in the time of two (against the other lanes); 1:1 is as set");
            L.swing.setTooltip ("Every second step later, up to a triplet shuffle at 100");
            L.stepsS.setTooltip ("How many steps before the lane repeats: lanes of different lengths drift apart and meet again");
        }
        help.setText ("Each lane repeats after its own Steps, at its own Speed: Euclidean lanes spread their Hits as evenly as "
                      "possible, drawn lanes play the steps you click. Lanes of different lengths drift apart and meet again "
                      "(7 against 16), and a 3:2 lane plays three steps in the time of two. A lane can follow another lane's Clock "
                      "(its step length, speed and swing) at a Rate against it: x2 twice as fast, /2 half as fast.", dontSendNotification);
        help.setFont (ui::sans (12.5f));
        help.setColour (Label::textColourId, ui::muted);
        content.addAndMakeVisible (help);
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        for (auto& L : lanes)
        {
            L.on.setBounds (0, y, 76, 26);
            L.mode.setBounds (80, y + 1, 104, 24);
            L.voice->setBounds (190, y + 1, 180, 24);
            const int n = jlimit (1, 32, roundToInt (L.stepsS.getValue()));
            const int x0 = 378, sw = jlimit (10, 24, (width - x0) / jmax (1, n));
            for (int k = 0; k < 32; ++k)
            {
                L.steps[k]->setVisible (k < n);
                L.steps[k]->setBounds (x0 + k * sw, y, sw, 26);
            }
            L.shownSteps = n;
            y += 30;
            std::vector<sequi::Field> f { { L.stepsL, &L.stepsS, 80 }, { L.hitsL, &L.hits, 80 }, { L.rotL, &L.rot, 80 }, { L.divL, &L.div, 100 },
                                          { L.speedL, &L.speed, 68 }, { L.swingL, &L.swing, 80 }, { L.clockL, &L.clock, 92 }, { L.rateL, &L.rate, 62 },
                                          { L.noteL, &L.note, 82 }, { L.velL, &L.vel, 80 },
                                          { L.accL, &L.acc, 80 }, { L.gateL, &L.gate, 80 }, { L.chL, &L.ch, 80 } };
            y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        }
        return y;
    }
    void tick (double clock, bool reduceMotion) override
    {
        const auto cs = proc.clockSettings();
        bool relayout = false;
        for (int n = 0; n < EvenkeelProcessor::kLanes; ++n)
        {
            const auto& l = cs.eu[(size_t) n];
            auto& L = lanes[(size_t) n];
            const int len = jlimit (1, 32, l.steps);
            if (len != L.shownSteps) relayout = true;
            const bool drawn = param ("eu" + String (n + 1) + "mode") == 1;
            L.hits.setEnabled (! drawn); L.rot.setEnabled (! drawn);
            const int lead = (int) param ("eu" + String (n + 1) + "follow");
            const bool follows = lead >= 1 && lead - 1 != n;
            L.div.setEnabled (! follows); L.speed.setEnabled (! follows); L.swing.setEnabled (! follows); L.rate.setEnabled (follows);
            // the playing step (the euclid masks are worked out by the timer: read them as the sequencer does)
            const double step = stepTicks (l.division) * jmax (1, l.ratioDen) / jmax (1, l.ratioNum);
            const int cur = clock >= 0 && l.on && ! reduceMotion ? (int) ((long long) std::floor (clock / step) % len) : -1;
            for (int k = 0; k < len; ++k)
            {
                auto* b = L.steps[k];
                const bool on = (l.mask >> k) & 1u, now = k == cur;
                if (b->on != on || b->now != now || ! b->inUse || b->laneOn != l.on)
                {
                    b->on = on; b->now = now; b->inUse = true; b->laneOn = l.on;
                    b->setDescription (on ? "plays" : "rests");
                    b->repaint();
                }
            }
        }
        if (relayout) resized();
    }
private:
    struct Lane
    {
        ToggleButton on;
        ComboBox mode, div, speed, clock, rate;
        OwnedArray<StepButton> steps;
        Slider stepsS, hits, rot, swing, note, vel, acc, gate, ch;
        Label *stepsL {}, *hitsL {}, *rotL {}, *divL {}, *speedL {}, *swingL {}, *clockL {}, *rateL {}, *noteL {}, *velL {}, *accL {}, *gateL {}, *chL {};
        VoiceChooser* voice {};
        int shownSteps = -1;
    };
    std::array<Lane, EvenkeelProcessor::kLanes> lanes;
    Label help;
    void flip (int n, int k)
    {
        const String id = "eu" + String (n + 1);
        uint64_t mask = proc.clockSettings().eu[(size_t) n].mask;   // what it plays now (a Euclidean lane's hits too)
        mask ^= uint64_t (1) << k;
        if (param (id + "mode") != 1) setParam (id + "mode", 1.0f);  // drawing: the lane becomes a drawn lane
        setParam (id + "maskA", (float) (mask & 0xFFFF));
        setParam (id + "maskB", (float) ((mask >> 16) & 0xFFFF));
        AccessibilityHandler::postAnnouncement ("Step " + String (k + 1) + ((mask >> k) & 1 ? " plays" : " rests"), AccessibilityHandler::AnnouncementPriority::low);
    }
};

// ---------------------------------------------------------------- Turing machine
// what a lane plays next: its next 16 steps, a bar for each note (taller is higher), dim where it rests
class TuringStrip : public Component
{
public:
    TuringStrip() { setAccessible (true); }
    void set (const std::array<cw::TuringStep, 16>& s, int lo, int hi, bool isOn)
    {
        bool same = lo == low && hi == high && on == isOn;
        for (size_t i = 0; same && i < 16; ++i) same = s[i].hit == steps[i].hit && s[i].note == steps[i].note;
        if (same) return;
        steps = s; low = lo; high = hi; on = isOn;
        String d;
        for (auto& x : steps) d << (x.hit ? String (evk::noteName (x.note)) : String ("-")) << " ";
        setDescription ("Next 16 steps: " + d.trim());
        repaint();
    }
    void paint (Graphics& g) override
    {
        const float w = (float) getWidth() / 16.0f, h = (float) getHeight();
        for (int i = 0; i < 16; ++i)
        {
            auto cell = Rectangle<float> (i * w, 0, w, h).reduced (1.5f);
            g.setColour (ui::panel2.withAlpha (0.6f));
            g.fillRoundedRectangle (cell, 2.0f);
            const auto& s = steps[(size_t) i];
            if (! s.hit) continue;
            const float f = high > low ? (float) (s.note - low) / (float) (high - low) : 0.5f;
            auto bar = cell.withTop (cell.getBottom() - cell.getHeight() * (0.2f + 0.8f * jlimit (0.0f, 1.0f, f)));
            g.setColour ((on ? ui::signal : ui::muted).withAlpha (i == 0 ? 1.0f : 0.75f));
            g.fillRoundedRectangle (bar, 2.0f);
        }
        g.setColour (ui::acc);
        g.drawRoundedRectangle (Rectangle<float> (0, 0, w, h).reduced (1.0f), 2.0f, 1.5f);
    }
    std::array<cw::TuringStep, 16> steps {};
    int low = 0, high = 1;
    bool on = false;
};

class TuringPage : public Page
{
public:
    ~TuringPage() override { detach(); }
    explicit TuringPage (EvenkeelProcessor& p) : Page (p, "Turing machines")
    {
        StringArray scales;
        for (int k = 0; k < evk::NoteFx::numScales(); ++k) scales.add (k == 0 ? "Chromatic" : evk::NoteFx::scaleName (k));
        for (int n = 0; n < cw::kTuringLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            const String id = "tm" + String (n + 1), nm = "Turing machine " + String (n + 1) + " ";
            toggle (L.on, id + "on", "Machine " + String (n + 1), nm + "on");
            L.strip.setTitle (nm + "next steps");
            content.addAndMakeVisible (L.strip);
            L.lenL = label ("Length"); number (L.len, id + "len", nm + "length");
            L.lockL = label ("Lock %"); number (L.lock, id + "lock", nm + "lock");
            L.densL = label ("Density %"); number (L.dens, id + "dens", nm + "density");
            L.noteL = label ("Lowest note"); noteNumber (L.note, id + "note", nm + "lowest note");
            L.octL = label ("Octaves"); number (L.oct, id + "oct", nm + "octaves");
            L.scaleL = label ("Scale"); combo (L.scale, id + "scale", scales, nm + "scale");
            L.divL = label ("Step length"); combo (L.div, id + "div", divNames(), nm + "step length");
            L.velL = label ("Velocity"); number (L.vel, id + "vel", nm + "velocity");
            L.gateL = label ("Gate %"); number (L.gate, id + "gate", nm + "gate");
            L.chL = label ("Channel"); number (L.ch, id + "ch", nm + "channel");
            L.voiceL = label ("Voice"); L.voice = voiceFor (cw::Turing, n, nm + "voice");
            L.seedL = label ("Seed"); number (L.seed, id + "seed", nm + "seed");
            L.fresh.setButtonText ("New");
            L.fresh.setTitle (nm + "new sequence");
            L.fresh.setTooltip ("A new sequence (a new seed)");
            L.fresh.onClick = [this, id]
            {
                const int s = 1 + Random::getSystemRandom().nextInt (999);
                setParam (id + "seed", (float) s);
                AccessibilityHandler::postAnnouncement ("New sequence, seed " + String (s), AccessibilityHandler::AnnouncementPriority::low);
            };
            content.addAndMakeVisible (L.fresh);
            L.lock.setTooltip ("100 repeats the loop exactly; lower, it changes now and then; 0, it never repeats");
            L.dens.setTooltip ("How many of the steps play");
        }
        help.setText ("A looping random sequence of notes and rests. Lock at 100 repeats it exactly (every Length steps); "
                      "a little lower and it slowly changes as it goes; at 0 it never repeats. Notes stay in the scale, from "
                      "the lowest note up. New picks another sequence; the same seed always plays the same one.", dontSendNotification);
        help.setFont (ui::sans (12.5f));
        help.setColour (Label::textColourId, ui::muted);
        content.addAndMakeVisible (help);
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        for (auto& L : lanes)
        {
            L.on.setBounds (0, y, 104, 26);
            L.strip.setBounds (110, y, jmin (16 * 26, width - 110), 26);
            y += 30;
            std::vector<sequi::Field> f { { L.lenL, &L.len, 96 }, { L.lockL, &L.lock, 96 }, { L.densL, &L.dens, 96 }, { L.noteL, &L.note, 100 },
                                          { L.octL, &L.oct, 90 }, { L.scaleL, &L.scale, 150 }, { L.divL, &L.div, 112 }, { L.velL, &L.vel, 96 },
                                          { L.gateL, &L.gate, 96 }, { L.voiceL, L.voice, 180 }, { L.chL, &L.ch, 96 }, { L.seedL, &L.seed, 100 }, { nullptr, &L.fresh, 60 } };
            y += sequi::flow (f, { 0, y, width, 400 }) + 10;
        }
        return y;
    }
    void tick (double clock, bool) override
    {
        const auto cs = proc.clockSettings();
        for (int n = 0; n < cw::kTuringLanes; ++n)
        {
            const auto& l = cs.turing[(size_t) n];
            const double step = stepTicks (l.division);
            const long at = clock >= 0 ? (long) std::floor (clock / step) : 0;
            // the register at `at`, then the next 16 steps (worked out again only when something changed)
            const int64 key = ((int64) at << 20) ^ ((int64) l.seed << 8) ^ (l.length << 4) ^ (l.lock * 7919) ^ (l.density * 131) ^ (l.note * 31) ^ (l.scale * 17) ^ l.octaves;
            auto& L = lanes[(size_t) n];
            if (key == L.key && L.wasOn == l.on) continue;
            L.key = key; L.wasOn = l.on;
            std::array<cw::TuringStep, 16> s {};
            for (int i = 0; i < 16; ++i) s[(size_t) i] = cw::turingAt (l, at + i);
            L.strip.set (s, l.note, l.note + 12 * l.octaves, l.on);
        }
    }
private:
    struct Lane
    {
        ToggleButton on;
        TuringStrip strip;
        Slider len, lock, dens, note, oct, vel, gate, ch, seed;
        ComboBox scale, div;
        TextButton fresh;
        Label *lenL {}, *lockL {}, *densL {}, *noteL {}, *octL {}, *scaleL {}, *divL {}, *velL {}, *gateL {}, *chL {}, *seedL {}, *voiceL {};
        VoiceChooser* voice {};
        int64 key = -1;
        bool wasOn = false;
    };
    std::array<Lane, cw::kTuringLanes> lanes;
    Label help;
};

// ---------------------------------------------------------------- Grids
// the beat as it stands: three rows (kick, snare, hats), 32 steps, the playhead
class GridsDisplay : public Component
{
public:
    GridsDisplay() { setAccessible (true); setTitle ("Grids: the beat now"); }
    void set (const cw::GridsSettings& g, int now)
    {
        std::array<std::array<uint8_t, 32>, 3> h {};
        for (int p = 0; p < 3; ++p)
            for (int k = 0; k < 32; ++k)
            {
                int v = 0;
                h[(size_t) p][(size_t) k] = cw::gridsHit (g, p, k, &v) ? (uint8_t) v : 0;
            }
        if (h == hits && now == current && g.on == on) return;
        if (h != hits)
        {
            String d;
            static const char* names[3] = { "Kick", "Snare", "Hats" };
            for (int p = 0; p < 3; ++p)
            {
                d << names[p] << ": ";
                for (int k = 0; k < 32; ++k) d << (h[(size_t) p][(size_t) k] ? "x" : ".");
                d << ". ";
            }
            setDescription (d.trim());
        }
        hits = h; current = now; on = g.on;
        repaint();
    }
    void paint (Graphics& g) override
    {
        static const char* names[3] = { "Kick", "Snare", "Hats" };
        const float lw = 48.0f, w = ((float) getWidth() - lw) / 32.0f, rh = (float) getHeight() / 3.0f;
        g.setFont (ui::sans (11.5f, true));
        for (int p = 0; p < 3; ++p)
        {
            g.setColour (ui::muted);
            g.drawText (names[p], 0, (int) (p * rh), (int) lw - 4, (int) rh, Justification::centredLeft);
            for (int k = 0; k < 32; ++k)
            {
                auto cell = Rectangle<float> (lw + k * w, p * rh, w, rh).reduced (1.2f);
                const int v = hits[(size_t) p][(size_t) k];
                g.setColour (v > 0 ? (on ? ui::signal : ui::muted).withAlpha (0.45f + 0.55f * v / 127.0f) : ui::panel2.withAlpha (k % 4 == 0 ? 0.9f : 0.5f));
                g.fillRoundedRectangle (cell, 2.0f);
                if (k == current) { g.setColour (ui::acc); g.drawRoundedRectangle (cell, 2.0f, 1.6f); }
            }
        }
    }
    std::array<std::array<uint8_t, 32>, 3> hits {};
    int current = -1;
    bool on = false;
};

class GridsPage : public Page
{
public:
    ~GridsPage() override { detach(); }
    explicit GridsPage (EvenkeelProcessor& p) : Page (p, "Grids")
    {
        const StringArray from { "This knob", "Pad X", "Pad Y", "Macro 1", "Macro 2", "Macro 3", "Macro 4" };
        toggle (on, "grOn", "Grids", "Grids on");
        content.addAndMakeVisible (display);
        for (auto* s : { &x, &y })
        {
            s->setSliderStyle (Slider::LinearHorizontal);
            s->setTextBoxStyle (Slider::TextBoxRight, false, 52, 22);
            s->setNumDecimalPlacesToDisplay (2);
            content.addAndMakeVisible (s);
        }
        x.setTitle ("Grids X: straight to broken"); y.setTitle ("Grids Y: sparse to busy");
        sa.push_back (live::attach (proc.params, "grX", x));
        sa.push_back (live::attach (proc.params, "grY", y));
        xL = label ("X: straight to broken"); yL = label ("Y: sparse to busy");
        xFromL = label ("X from"); combo (xFrom, "grXfrom", from, "Grids X from");
        yFromL = label ("Y from"); combo (yFrom, "grYfrom", from, "Grids Y from");
        chaosL = label ("Chaos %"); number (chaos, "grChaos", "Grids chaos");
        seedL = label ("Seed"); number (seed, "grSeed", "Grids seed");
        divL = label ("Step length"); combo (div, "grDiv", divNames(), "Grids step length");
        chL = label ("Channel"); number (ch, "grCh", "Grids channel");
        voiceL = label ("Voice"); voice = voiceFor (cw::Grids, 0, "Grids voice");
        accL = label ("Accent"); number (acc, "grAcc", "Grids accent on the strongest hits");
        static const char* key[3] = { "K", "S", "H" };
        static const char* names[3] = { "Kick", "Snare", "Hats" };
        for (int k = 0; k < 3; ++k)
        {
            auto& P = parts[(size_t) k];
            const String id = String ("gr") + key[k], nm = String ("Grids ") + names[k] + " ";
            P.name = label (names[k]);
            P.densL = label ("Density %"); number (P.dens, id + "dens", nm + "density");
            P.noteL = label ("Note"); noteNumber (P.note, id + "note", nm + "note");
            P.velL = label ("Velocity"); number (P.vel, id + "vel", nm + "velocity");
        }
        xFrom.setTooltip ("Let the Perform tab's pad or a macro move X, to morph the beat as you play");
        yFrom.setTooltip ("Let the Perform tab's pad or a macro move Y");
        chaos.setTooltip ("Some hits come and go at random (the same way every time for a seed)");
        help.setText ("A map of drum patterns: X goes from straight to broken, Y from sparse to busy, and the beat is read "
                      "from wherever you are between them. Each drum's density sets how many of its hits play. Let the pad "
                      "or a macro move X and Y to morph the beat while it plays.", dontSendNotification);
        help.setFont (ui::sans (12.5f));
        help.setColour (Label::textColourId, ui::muted);
        content.addAndMakeVisible (help);
    }
    int layout (int width) override
    {
        int yy = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, yy, width, hh); yy += hh + 4; }
        on.setBounds (0, yy, 90, 26);
        yy += 30;
        display.setBounds (0, yy, jmin (width, 48 + 32 * 22), 78);
        yy += 86;
        const int half = jmin (360, (width - 20) / 2);
        xL->setBounds (0, yy, half, 18); yL->setBounds (half + 20, yy, half, 18); yy += 18;
        x.setBounds (0, yy, half, 26); y.setBounds (half + 20, yy, half, 26); yy += 32;
        std::vector<sequi::Field> f { { xFromL, &xFrom, 110 }, { yFromL, &yFrom, 110 }, { chaosL, &chaos, 96 }, { seedL, &seed, 100 },
                                      { divL, &div, 112 }, { voiceL, voice, 180 }, { chL, &ch, 96 }, { accL, &acc, 96 } };
        yy += sequi::flow (f, { 0, yy, width, 400 }) + 6;
        for (auto& P : parts)
        {
            std::vector<sequi::Field> g { { nullptr, P.name, 60 }, { P.densL, &P.dens, 96 }, { P.noteL, &P.note, 100 }, { P.velL, &P.vel, 96 } };
            yy += sequi::flow (g, { 0, yy, width, 400 });
        }
        return yy + 8;
    }
    void tick (double clock, bool reduceMotion) override
    {
        const auto cs = proc.clockSettings();
        const double step = stepTicks (cs.grids.division);
        const int now = clock >= 0 && cs.grids.on && ! reduceMotion ? (int) ((long long) std::floor (clock / step) % cw::kGridSteps) : -1;
        display.set (cs.grids, now);
    }
private:
    struct Part { Label* name {}; Slider dens, note, vel; Label *densL {}, *noteL {}, *velL {}; };
    ToggleButton on;
    GridsDisplay display;
    Slider x, y, chaos, seed, ch, acc;
    ComboBox xFrom, yFrom, div;
    Label *xL {}, *yL {}, *xFromL {}, *yFromL {}, *chaosL {}, *seedL {}, *divL {}, *chL {}, *accL {}, *voiceL {};
    VoiceChooser* voice {};
    std::array<Part, 3> parts;
    Label help;
};
// ---------------------------------------------------------------- the second round
// a small picture: one row of marks across a span, a playhead; `rows` of them stacked (Cellular: generations)
class Strip : public Component
{
public:
    Strip() { setAccessible (true); }
    void setRows (std::vector<std::vector<float>> r, int now, int nowRow, bool isOn, const String& text, std::vector<int> perRow = {})
    {
        if (r == rows && now == current && nowRow == currentRow && isOn == on && perRow == marks) return;
        marks = std::move (perRow);
        if (text != said) { said = text; setDescription (text); }
        rows = std::move (r); current = now; currentRow = nowRow; on = isOn;
        repaint();
    }
    void paint (Graphics& g) override
    {
        if (rows.empty()) return;
        const float rh = (float) getHeight() / (float) rows.size();
        for (size_t y = 0; y < rows.size(); ++y)
        {
            const auto& row = rows[y];
            if (row.empty()) continue;
            const float w = (float) getWidth() / (float) row.size();
            for (size_t k = 0; k < row.size(); ++k)
            {
                auto cell = Rectangle<float> (k * w, y * rh, w, rh).reduced (w > 6 ? 1.0f : 0.3f, rh > 6 ? 1.0f : 0.3f);
                const float v = row[k];
                g.setColour (v > 0 ? (on ? ui::signal : ui::muted).withAlpha (0.35f + 0.65f * jlimit (0.0f, 1.0f, v)) : ui::panel2.withAlpha (0.55f));
                g.fillRect (cell);
                const bool mark = ! marks.empty() ? (y < marks.size() && (int) k == marks[y]) : ((int) k == current && ((int) y == currentRow || currentRow < 0));
                if (mark) { g.setColour (ui::acc); g.drawRect (cell, 1.5f); }
            }
        }
    }
    std::vector<std::vector<float>> rows;
    std::vector<int> marks;
    int current = -1, currentRow = -1;
    bool on = false;
    String said;
};

// a clip to read, from the song's clips ("Part 3: Bass A"); the parameter holds its number + 1 (0: none)
class ClipChooser : public ComboBox
{
public:
    ClipChooser (EvenkeelProcessor& p, const String& paramId) : proc (p), id (paramId)
    {
        onChange = [this]
        {
            if (loading) return;
            const int v = jmax (0, getSelectedId() - 1);
            if (auto* q = proc.params.getParameter (id)) q->setValueNotifyingHost (q->convertTo0to1 ((float) v));
        };
    }
    void sync()
    {
        const auto& sq = proc.getSequence();
        const int serial = proc.seqSerial.load();
        auto* raw = proc.params.getRawParameterValue (id);
        const int want = raw != nullptr ? roundToInt (raw->load()) : 0;
        if (serial == seen && want == shownValue) return;
        seen = serial; shownValue = want;
        loading = true;
        clear (dontSendNotification);
        addItem ("(none)", 1);
        for (size_t c = 0; c < sq.clips.size(); ++c)
        {
            const auto& cl = sq.clips[c];
            addItem ("Part " + String (cl.part + 1) + ": " + (cl.pattern.name.empty() ? "clip " + String ((int) c + 1) : String (cl.pattern.name)), (int) c + 2);
        }
        setSelectedId (want >= 1 && want <= (int) sq.clips.size() ? want + 1 : 1, dontSendNotification);
        setTextWhenNoChoicesAvailable ("No clips in the song yet");
        loading = false;
    }
private:
    EvenkeelProcessor& proc;
    String id;
    int seen = -1, shownValue = -2;
    bool loading = false;
};

static Label* makeHelp (Label& l, Component& parent, const String& text)
{
    l.setText (text, dontSendNotification);
    l.setFont (ui::sans (12.5f));
    l.setColour (Label::textColourId, ui::muted);
    l.setJustificationType (Justification::topLeft);
    parent.addAndMakeVisible (l);
    return &l;
}

class BouncePage : public Page
{
public:
    ~BouncePage() override { detach(); }
    explicit BouncePage (EvenkeelProcessor& p) : Page (p, "Bouncing ball")
    {
        for (int n = 0; n < cw::kBounceLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            const String id = "bb" + String (n + 1), nm = "Bouncing ball " + String (n + 1) + " ";
            toggle (L.on, id + "on", "Ball " + String (n + 1), nm + "on");
            L.strip.setTitle (nm + "a drop");
            content.addAndMakeVisible (L.strip);
            L.everyL = label ("Drops every"); combo (L.every, id + "every", { "1 bar", "2 bars", "4 bars", "8 bars" }, nm + "drops every");
            L.firstL = label ("First gap"); combo (L.first, id + "first", { "1/2", "1/4", "1/8", "1/16" }, nm + "first gap");
            L.bounceL = label ("Bounce %"); number (L.bounce, id + "bounce", nm + "bounce");
            L.fadeL = label ("Fade %"); number (L.fade, id + "fade", nm + "fade");
            toggle (L.rise, id + "rise", "Rising", nm + "rising (the gaps grow towards the next drop)");
            L.noteL = label ("Note"); noteNumber (L.note, id + "note", nm + "note");
            L.velL = label ("Velocity"); number (L.vel, id + "vel", nm + "velocity");
            L.gateL = label ("Gate %"); number (L.gate, id + "gate", nm + "gate");
            L.chL = label ("Channel"); number (L.ch, id + "ch", nm + "channel");
            L.voiceL = label ("Voice"); L.voice = voiceFor (cw::Bounce, n, nm + "voice");
            L.bounce.setTooltip ("Each gap this much of the one before: low numbers settle fast, high ones bounce on");
        }
        makeHelp (help, content, "Repeats that speed up like a dropped ball: the first gap, then each one shorter by Bounce, the hits "
                                 "fading. Rising plays it backwards, the gaps growing into the next drop: a roll into the bar line.");
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        for (auto& L : lanes)
        {
            L.on.setBounds (0, y, 84, 26);
            L.strip.setBounds (92, y, jmin (width - 92, 520), 26);
            y += 30;
            std::vector<sequi::Field> f { { L.everyL, &L.every, 100 }, { L.firstL, &L.first, 80 }, { L.bounceL, &L.bounce, 84 }, { L.fadeL, &L.fade, 84 },
                                          { nullptr, &L.rise, 80 }, { L.noteL, &L.note, 84 }, { L.velL, &L.vel, 84 }, { L.gateL, &L.gate, 84 }, { L.voiceL, L.voice, 180 }, { L.chL, &L.ch, 84 } };
            y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        }
        return y;
    }
    void tick (double clock, bool reduceMotion) override
    {
        const auto cs = proc.clockSettings();
        for (int n = 0; n < cw::kBounceLanes; ++n)
        {
            const auto& l = cs.bounce[(size_t) n];
            cw::Settings one; one.bounce[(size_t) n] = l; one.bounce[(size_t) n].on = true;
            const double period = cw::kBar * l.everyBars;
            std::vector<cw::Hit> h;
            cw::hits (one, 0, period, h);
            std::vector<float> row (96, 0.0f);
            for (auto& x : h) row[(size_t) jlimit (0, 95, (int) (x.tick / period * 96))] = (float) x.velocity / 127.0f;
            const int now = clock >= 0 && l.on && ! reduceMotion ? (int) (std::fmod (clock, period) / period * 96) : -1;
            lanes[(size_t) n].strip.setRows ({ row }, now, -1, l.on, String ((int) h.size()) + " hits a drop");
        }
    }
private:
    struct Lane
    {
        ToggleButton on, rise;
        Strip strip;
        ComboBox every, first;
        Slider bounce, fade, note, vel, gate, ch;
        Label *everyL {}, *firstL {}, *bounceL {}, *fadeL {}, *noteL {}, *velL {}, *gateL {}, *chL {}, *voiceL {};
        VoiceChooser* voice {};
    };
    std::array<Lane, cw::kBounceLanes> lanes;
    Label help;
};

class PhasingPage : public Page
{
public:
    ~PhasingPage() override { detach(); }
    explicit PhasingPage (EvenkeelProcessor& p) : Page (p, "Phasing")
    {
        StringArray figs;
        for (auto& f : cw::phasingFigures()) figs.add (f.name);
        toggle (on, "phOn", "Phasing", "Phasing on");
        strip.setTitle ("Phasing: where the two voices are");
        content.addAndMakeVisible (strip);
        figL = label ("Figure"); combo (fig, "phFig", figs, "Phasing figure");
        rootL = label ("Root note"); noteNumber (root, "phRoot", "Phasing root note");
        divL = label ("Step length"); combo (div, "phDiv", divNames(), "Phasing step length");
        modeL = label ("Voice 2 moves"); combo (mode, "phMode", { "Gradually", "A step at a time" }, "Phasing: how voice 2 moves");
        driftL = label ("Faster by"); number (drift, "phDrift", "Phasing drift");
        everyL = label ("A step every"); number (every, "phEvery", "Phasing: a step further every so many bars");
        v1L = label ("Voice 1 vel"); number (v1, "phVel1", "Phasing voice 1 velocity");
        v2L = label ("Voice 2 vel"); number (v2, "phVel2", "Phasing voice 2 velocity");
        c1L = label ("Voice 1 ch"); number (c1, "phCh1", "Phasing voice 1 channel");
        c2L = label ("Voice 2 ch"); number (c2, "phCh2", "Phasing voice 2 channel");
        vo1L = label ("Voice 1 plays"); vo1 = voiceFor (cw::Phasing, 0, "Phasing voice 1 plays");
        vo2L = label ("Voice 2 plays"); vo2 = voiceFor (cw::Phasing, 1, "Phasing voice 2 plays");
        gateL = label ("Gate %"); number (gate, "phGate", "Phasing gate");
        drift.textFromValueFunction = [] (double v) { return String (v / 10.0, 1) + "%"; };
        drift.updateText();
        every.setTooltip ("bars");
        makeHelp (help, content, "Two voices play the same figure. Voice 2 runs a little faster, so it slides out of step and back "
                                 "into it (Gradually), or jumps one step further on every few bars (A step at a time), as in Steve "
                                 "Reich's phase pieces. The two voices can play different parts (channels).");
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        on.setBounds (0, y, 100, 26);
        strip.setBounds (108, y, jmin (width - 108, 520), 44);
        y += 50;
        std::vector<sequi::Field> f { { figL, &fig, 220 }, { rootL, &root, 90 }, { divL, &div, 100 }, { modeL, &mode, 150 }, { driftL, &drift, 96 },
                                      { everyL, &every, 90 }, { v1L, &v1, 86 }, { v2L, &v2, 86 }, { vo1L, vo1, 180 }, { c1L, &c1, 86 }, { vo2L, vo2, 180 }, { c2L, &c2, 86 }, { gateL, &gate, 86 } };
        y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        return y;
    }
    void tick (double clock, bool) override
    {
        const auto cs = proc.clockSettings();
        const auto& ph = cs.phasing;
        const auto& fig2 = cw::phasingFigures()[(size_t) jlimit (0, (int) cw::phasingFigures().size() - 1, ph.figure)].notes;
        const int n = (int) fig2.size();
        const double step = stepTicks (ph.division);
        const double t = jmax (0.0, clock);
        // where each voice is in the figure (voice 2 ahead by a fraction of a step, gradually)
        const double pos1 = std::fmod (t / step, (double) n);
        const double pos2 = ph.stepwise ? std::fmod (t / step + std::floor (t / (cw::kBar * ph.everyBars)), (double) n)
                                        : std::fmod (t / (step * (1.0 - ph.drift / 1000.0)), (double) n);
        std::vector<float> r1 ((size_t) n, 0.0f), r2 ((size_t) n, 0.0f);
        for (int k = 0; k < n; ++k) { r1[(size_t) k] = r2[(size_t) k] = fig2[(size_t) k] >= 0 ? 0.25f + 0.75f * fig2[(size_t) k] / 12.0f : 0.0f; }
        double ahead = pos2 - pos1; if (ahead < 0) ahead += n;
        const int a1 = (int) pos1, a2 = (int) pos2;
        std::vector<std::vector<float>> rows { r1, r2 };
        strip.setRows (rows, -1, -1, ph.on, "Voice 2 is " + String (ahead, 1) + " steps ahead of voice 1",
                       clock >= 0 && ph.on ? std::vector<int> { a1, a2 } : std::vector<int> { -1, -1 });
    }
private:
    ToggleButton on;
    Strip strip;
    ComboBox fig, div, mode;
    Slider root, drift, every, v1, v2, c1, c2, gate;
    Label *figL {}, *rootL {}, *divL {}, *modeL {}, *driftL {}, *everyL {}, *v1L {}, *v2L {}, *c1L {}, *c2L {}, *gateL {}, *vo1L {}, *vo2L {};
    VoiceChooser *vo1 {}, *vo2 {};
    Label help;
};

class CellPage : public Page
{
public:
    ~CellPage() override { detach(); }
    explicit CellPage (EvenkeelProcessor& p) : Page (p, "Cellular")
    {
        StringArray scales;
        for (int k = 0; k < evk::NoteFx::numScales(); ++k) scales.add (k == 0 ? "Chromatic" : evk::NoteFx::scaleName (k));
        for (int n = 0; n < cw::kCellLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            const String id = "ca" + String (n + 1), nm = "Cellular " + String (n + 1) + " ";
            toggle (L.on, id + "on", "Cells " + String (n + 1), nm + "on");
            L.strip.setTitle (nm + "generations");
            content.addAndMakeVisible (L.strip);
            L.kindL = label ("Kind"); combo (L.kind, id + "kind", { "A row (1D rule)", "Life (a grid)" }, nm + "kind");
            L.kind.setTooltip ("A row of cells growing by a rule, a generation a cycle; or Conway's Life on a grid, its columns the steps");
            L.rowsL = label ("Rows"); number (L.rows, id + "rows", nm + "rows (Life)");
            L.ruleL = label ("Rule"); number (L.rule, id + "rule", nm + "rule");
            L.startL = label ("Start"); combo (L.start, id + "start", { "One cell", "Random" }, nm + "start");
            L.seedL = label ("Seed"); number (L.seed, id + "seed", nm + "seed");
            L.widthL = label ("Cells"); number (L.width, id + "width", nm + "cells");
            L.restartL = label ("Start again"); number (L.restart, id + "restart", nm + "start again after generations (0 never)");
            L.divL = label ("Step length"); combo (L.div, id + "div", divNames(), nm + "step length");
            L.playL = label ("Notes"); combo (L.play, id + "play", { "One note", "Climb the scale" }, nm + "notes");
            L.noteL = label ("Note"); noteNumber (L.note, id + "note", nm + "note");
            L.scaleL = label ("Scale"); combo (L.scale, id + "scale", scales, nm + "scale");
            L.velL = label ("Velocity"); number (L.vel, id + "vel", nm + "velocity");
            L.gateL = label ("Gate %"); number (L.gate, id + "gate", nm + "gate");
            L.chL = label ("Channel"); number (L.ch, id + "ch", nm + "channel");
            L.voiceL = label ("Voice"); L.voice = voiceFor (cw::Cellular, n, nm + "voice");
            L.rule.setTooltip ("Try 90 (a triangle of triangles), 30 (chaos), 110, 150, 184 (traffic), 60");
            L.restart.setTooltip ("Start from the first generation again after this many (0: never), so it loops");
        }
        makeHelp (help, content, "A row of cells (one per step) that grows by a rule, one generation per cycle: a live cell plays. "
                                 "Rule 90 from one cell grows a triangle of triangles; 30 is chaos; 184 moves like traffic. "
                                 "Climb the scale gives each cell its own note, low on the left. Life plays Conway's game on a grid: "
                                 "each generation one cycle, its columns the steps, a column's live cells playing (Climb the scale: "
                                 "each row its own note); one cell starts a glider.");
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        for (auto& L : lanes)
        {
            L.on.setBounds (0, y, 84, 26);
            L.strip.setBounds (92, y, jmin (width - 92, 520), 96);
            y += 102;
            std::vector<sequi::Field> f { { L.kindL, &L.kind, 140 }, { L.ruleL, &L.rule, 84 }, { L.rowsL, &L.rows, 84 }, { L.startL, &L.start, 100 },
                                          { L.seedL, &L.seed, 84 }, { L.widthL, &L.width, 84 },
                                          { L.restartL, &L.restart, 90 }, { L.divL, &L.div, 100 }, { L.playL, &L.play, 136 }, { L.noteL, &L.note, 84 },
                                          { L.scaleL, &L.scale, 150 }, { L.velL, &L.vel, 84 }, { L.gateL, &L.gate, 84 }, { L.voiceL, L.voice, 180 }, { L.chL, &L.ch, 84 } };
            y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        }
        return y;
    }
    void tick (double clock, bool reduceMotion) override
    {
        const auto cs = proc.clockSettings();
        for (int n = 0; n < cw::kCellLanes; ++n)
        {
            const auto& l = cs.cell[(size_t) n];
            const int w = jlimit (4, 32, l.width);
            const double step = stepTicks (l.division);
            const long k = clock >= 0 ? (long) std::floor (clock / step) : 0;
            const long g = k / w;
            auto& L = lanes[(size_t) n];
            L.rule.setEnabled (! l.life); L.rows.setEnabled (l.life);
            if (l.life)                                   // the grid as it is now, the playing column marked
            {
                const auto grid = cw::lifeGrid (l, g);
                std::vector<std::vector<float>> rows;
                int alive = 0;
                for (auto bits : grid)
                {
                    std::vector<float> row ((size_t) w);
                    for (int c = 0; c < w; ++c) { row[(size_t) c] = (bits >> c) & 1u ? 1.0f : 0.0f; alive += (bits >> c) & 1u; }
                    rows.push_back (row);
                }
                L.strip.setRows (rows, clock >= 0 && l.on && ! reduceMotion ? (int) (k % w) : -1, -1, l.on,
                                 "Life, generation " + String (g + 1) + ": " + String (alive) + " cells alive");
                continue;
            }
            // eight generations: the one playing in the middle, the next ones below
            std::vector<std::vector<float>> rows;
            const long g0 = jmax (0L, g - 3);
            String d;
            for (long r = g0; r < g0 + 8; ++r)
            {
                const uint32_t bits = cw::cellRow (l, r);
                std::vector<float> row ((size_t) w);
                for (int c = 0; c < w; ++c) row[(size_t) c] = (bits >> c) & 1u ? 1.0f : 0.0f;
                rows.push_back (row);
                if (r == g) for (int c = 0; c < w; ++c) d << ((bits >> c) & 1u ? "x" : ".");
            }
            L.strip.setRows (rows, clock >= 0 && l.on && ! reduceMotion ? (int) (k % w) : -1, (int) (g - g0), l.on, "This generation: " + d);
        }
    }
private:
    struct Lane
    {
        ToggleButton on;
        Strip strip;
        ComboBox start, div, play, scale, kind;
        Slider rule, rows, seed, width, restart, note, vel, gate, ch;
        Label *kindL {}, *rowsL {}, *ruleL {}, *startL {}, *seedL {}, *widthL {}, *restartL {}, *divL {}, *playL {}, *noteL {}, *scaleL {}, *velL {}, *gateL {}, *chL {}, *voiceL {};
        VoiceChooser* voice {};
    };
    std::array<Lane, cw::kCellLanes> lanes;
    Label help;
};

class MarkovPage : public Page
{
public:
    ~MarkovPage() override { detach(); }
    explicit MarkovPage (EvenkeelProcessor& p) : Page (p, "Markov melody")
    {
        for (int n = 0; n < cw::kMarkovLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            const String id = "mk" + String (n + 1), nm = "Markov melody " + String (n + 1) + " ";
            L.src = std::make_unique<ClipChooser> (p, id + "src");
            L.src->setTitle (nm + "learns from");
            content.addAndMakeVisible (*L.src);
            toggle (L.on, id + "on", "Melody " + String (n + 1), nm + "on");
            L.srcL = label ("Learns from");
            L.status.setFont (ui::sans (12.0f));
            L.status.setColour (Label::textColourId, ui::muted);
            content.addAndMakeVisible (L.status);
            L.divL = label ("Step length"); combo (L.div, id + "div", divNames(), nm + "step length");
            L.rhythmL = label ("Rhythm"); combo (L.rhythm, id + "rhythm", { "The clip's rhythm", "Every step" }, nm + "rhythm");
            L.wildL = label ("Wildness %"); number (L.wild, id + "wild", nm + "wildness");
            L.seedL = label ("Seed"); number (L.seed, id + "seed", nm + "seed");
            L.transL = label ("Transpose"); number (L.trans, id + "trans", nm + "transpose");
            L.velL = label ("Velocity"); number (L.vel, id + "vel", nm + "velocity (0: the clip's)");
            L.gateL = label ("Gate %"); number (L.gate, id + "gate", nm + "gate");
            L.chL = label ("Channel"); number (L.ch, id + "ch", nm + "channel");
            L.voiceL = label ("Voice"); L.voice = voiceFor (cw::Markov, n, nm + "voice");
            L.wild.setTooltip ("0: always the note that most often comes next; 100: as often as in the clip");
            L.vel.textFromValueFunction = [] (double v) { return v < 1 ? String ("clip") : String ((int) v); };
            L.vel.updateText();
        }
        makeHelp (help, content, "A line that sounds like a clip without repeating it: it learns which note follows which in the "
                                 "clip you choose (on any part), and walks from note to note by those odds, in the clip's rhythm "
                                 "or on every step. Wildness 0 always takes the likeliest next note.");
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        for (auto& L : lanes)
        {
            L.on.setBounds (0, y + 18, 100, 26);
            L.srcL->setBounds (108, y, 240, 18);
            L.src->setBounds (108, y + 18, 240, 26);
            L.status.setBounds (356, y + 18, jmax (100, width - 356), 26);
            y += 50;
            std::vector<sequi::Field> f { { L.divL, &L.div, 100 }, { L.rhythmL, &L.rhythm, 150 }, { L.wildL, &L.wild, 90 }, { L.seedL, &L.seed, 84 },
                                          { L.transL, &L.trans, 90 }, { L.velL, &L.vel, 90 }, { L.gateL, &L.gate, 84 }, { L.voiceL, L.voice, 180 }, { L.chL, &L.ch, 84 } };
            y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        }
        return y;
    }
    void tick (double, bool) override
    {
        const auto cs = proc.clockSettings();
        for (int n = 0; n < cw::kMarkovLanes; ++n)
        {
            auto& L = lanes[(size_t) n];
            L.src->sync();
            const auto* c = cs.markov[(size_t) n].source;
            String t;
            if (c == nullptr) t = "Choose a clip to learn from";
            else
            {
                std::set<int> distinct;
                for (auto& x : c->notes) distinct.insert (x.note);
                t = String ((int) c->notes.size()) + " notes, " + String ((int) distinct.size()) + " different";
            }
            if (L.status.getText() != t) L.status.setText (t, dontSendNotification);
        }
    }
private:
    struct Lane
    {
        ToggleButton on;
        std::unique_ptr<ClipChooser> src;
        Label status;
        ComboBox div, rhythm;
        Slider wild, seed, trans, vel, gate, ch;
        Label *srcL {}, *divL {}, *rhythmL {}, *wildL {}, *seedL {}, *transL {}, *velL {}, *gateL {}, *chL {}, *voiceL {};
        VoiceChooser* voice {};
    };
    std::array<Lane, cw::kMarkovLanes> lanes;
    Label help;
};

class MorphPage : public Page
{
public:
    ~MorphPage() override { detach(); }
    explicit MorphPage (EvenkeelProcessor& p) : Page (p, "Metamorph"), a (p, "mmA"), b (p, "mmB")
    {
        toggle (on, "mmOn", "Metamorph", "Metamorph on");
        a.setTitle ("Metamorph from clip A"); b.setTitle ("Metamorph to clip B");
        content.addAndMakeVisible (a); content.addAndMakeVisible (b);
        aL = label ("From clip A"); bL = label ("To clip B");
        modeL = label ("Moves"); combo (mode, "mmMode", { "Over the bars and back", "Over the bars, then stays", "With pad X", "With pad Y",
                                                           "With macro 1", "With macro 2", "With macro 3", "With macro 4" }, "Metamorph moves");
        barsL = label ("Bars"); number (bars, "mmBars", "Metamorph bars");
        seedL = label ("Seed"); number (seed, "mmSeed", "Metamorph seed");
        chL = label ("Channel"); number (ch, "mmCh", "Metamorph channel");
        voiceL = label ("Voice"); voice = voiceFor (cw::Metamorph, 0, "Metamorph voice");
        meter.setTitle ("How far from A to B");
        content.addAndMakeVisible (meter);
        makeHelp (help, content, "One clip turning into another: as it moves from A to B, A's notes drop away (the weakest beats first) "
                                 "and B's arrive (the strongest first), over a number of bars and back, or as the pad or a macro moves. "
                                 "Both play on the channel set here.");
    }
    int layout (int width) override
    {
        int y = 4;
        { const int hh = helpHeight (help, width); help.setBounds (0, y, width, hh); y += hh + 4; }
        on.setBounds (0, y + 18, 110, 26);
        aL->setBounds (118, y, 240, 18); a.setBounds (118, y + 18, 240, 26);
        bL->setBounds (370, y, 240, 18); b.setBounds (370, y + 18, 240, 26);
        y += 50;
        meter.setBounds (0, y, jmin (width, 492), 22);
        y += 28;
        std::vector<sequi::Field> f { { modeL, &mode, 200 }, { barsL, &bars, 84 }, { seedL, &seed, 84 }, { voiceL, voice, 180 }, { chL, &ch, 84 } };
        y += sequi::flow (f, { 0, y, width, 400 }) + 8;
        return y;
    }
    void tick (double clock, bool) override
    {
        a.sync(); b.sync();
        const auto cs = proc.clockSettings();
        const double amt = cw::morphAmount (cs.morph, jmax (0.0, clock));
        std::vector<float> row (40, 0.0f);
        for (int k = 0; k < 40; ++k) row[(size_t) k] = k < (int) std::round (amt * 40) ? 0.8f : 0.0f;
        meter.setRows ({ row }, -1, -1, cs.morph.on, "From A to B: " + String (roundToInt (amt * 100)) + "%");
    }
private:
    ToggleButton on;
    ClipChooser a, b;
    ComboBox mode;
    Slider bars, seed, ch;
    Strip meter;
    Label *aL {}, *bL {}, *modeL {}, *barsL {}, *seedL {}, *chL {}, *voiceL {};
    VoiceChooser* voice {};
    Label help;
};
} // namespace clockui

// ---------------------------------------------------------------- the tab
ClockworkView::ClockworkView (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Clockwork");
    run.addItemList ({ "Off", "With the sequencer", "Free running" }, 1);
    run.setTitle ("Clockwork plays");
    runAttach = std::make_unique<CA> (proc.params, "euRun", run);
    sequi::number (printBars, "Bars to print", 1, 32, 2);
    sequi::number (printAt, "Print at bar", 1, 999, 1);
    printTo.addItem ("The song: each lane on its voice's part", 1000);
    printTo.addSeparator();
    for (int n = 1; n <= 99; ++n) printTo.addItem ("Pattern " + String (n), 100 + n);
    printTo.addSeparator();
    for (int t = 1; t <= 15; ++t) printTo.addItem ("Track " + String (t), t);
    printTo.setSelectedId (1000, dontSendNotification);
    printTo.setTitle ("Print into");
    printTo.onChange = [this] { printAt.setEnabled (printTo.getSelectedId() < 100 || printTo.getSelectedId() == 1000); };
    print.onClick = [this]
    {
        const int id = printTo.getSelectedId();
        proc.printClockwork (shown, (int) printBars.getValue(), id > 100 && id < 1000 ? id - 100 : 0, id == 1000 ? -1 : id < 100 ? id : 0, (int) printAt.getValue());
        AccessibilityHandler::postAnnouncement (String (cw::engineName (shown)) + " printed into " + printTo.getText(), AccessibilityHandler::AnnouncementPriority::medium);
    };
    about.setInfo ("Sequencers that play by themselves (not on the original synth), a sub-tab each; a lit tab is playing. "
                   "With Incoming MIDI set to the multi, each lane plays the part on its channel; otherwise it plays the "
                   "voice you're on. Clockwork plays with the sequencer (in time with the song or pattern) or free running. "
                   "Print writes the sequencer on show into a pattern or a track as ordinary notes you can edit.", "Clockwork");
    for (auto* l : { &runL, &printBarsL, &printToL, &printAtL }) { clockui::styleLabel (*l); addAndMakeVisible (l); }
    humanize.onClick = [this]
    {
        const int e = shown;
        auto id = [e] (const char* w) { return EvenkeelProcessor::humanizeId (e, w); };
        HumanizePanel::Hooks h;
        h.get = [this, id]
        {
            auto v = [&] (const char* w) { auto* x = proc.params.getRawParameterValue (id (w)); return x != nullptr ? roundToInt (x->load()) : 0; };
            evk::Humanize u;
            u.timing = (uint8_t) v ("T"); u.velocity = (uint8_t) v ("V"); u.length = (uint8_t) v ("L"); u.feel = (int8_t) v ("F"); u.seed = (uint16_t) jmax (1, v ("S"));
            return u;
        };
        h.set = [this, id] (const evk::Humanize& u)
        {
            auto put = [&] (const char* w, float x) { if (auto* p = proc.params.getParameter (id (w))) p->setValueNotifyingHost (p->convertTo0to1 (x)); };
            put ("T", u.timing); put ("V", u.velocity); put ("L", u.length); put ("F", u.feel); put ("S", u.seed);
        };
        CallOutBox::launchAsynchronously (std::make_unique<HumanizePanel> (String ("the ") + cw::engineName (e) + " lanes", h), humanize.getScreenBounds(), nullptr);
    };
    for (Component* c : std::initializer_list<Component*> { &run, &printBars, &printTo, &printAt, &print, &humanize, &about }) addAndMakeVisible (c);
    for (int e = 0; e < cw::NumEngines; ++e)
    {
        auto* t = tabs.add (new clockui::SubTab (cw::engineName (e)));
        t->onClick = [this, e] { showEngine (e); };
        addAndMakeVisible (t);
    }
    pages.add (new clockui::RhythmPage (p));
    pages.add (new clockui::TuringPage (p));
    pages.add (new clockui::GridsPage (p));
    pages.add (new clockui::BouncePage (p));
    pages.add (new clockui::PhasingPage (p));
    pages.add (new clockui::CellPage (p));
    pages.add (new clockui::MarkovPage (p));
    pages.add (new clockui::MorphPage (p));
    for (auto* pg : pages) addChildComponent (pg);
    showEngine (0);
}

ClockworkView::~ClockworkView() = default;

Component* ClockworkView::pageFor (int e) { return e >= 0 && e < pages.size() ? pages[e] : nullptr; }

void ClockworkView::showEngine (int e)
{
    shown = jlimit (0, cw::NumEngines - 1, e);
    for (int k = 0; k < cw::NumEngines; ++k)
    {
        tabs[k]->setToggleState (k == shown, dontSendNotification);
        if (auto* c = pageFor (k)) c->setVisible (k == shown);
    }
    print.setTitle ("Print the " + String (cw::engineName (shown)) + " lanes that are on");
    static const char* shortName[cw::NumEngines] = { "lanes", "Turing", "Grids", "ball", "Phasing", "Cellular", "Markov", "Metamorph" };
    print.setButtonText ("Print " + String (shortName[shown]));
    resized();
}

void ClockworkView::refresh() {}

void ClockworkView::tick (bool reduceMotion)
{
    const double clock = proc.laneClock.load();
    const bool running = clock >= 0;
    for (int e = 0; e < cw::NumEngines; ++e)
    {
        const uint32_t h = proc.clockHitCount[(size_t) e].load (std::memory_order_relaxed);
        const bool playing = running && proc.clockEngineOn (e);
        if (h != seenHits[(size_t) e]) { seenHits[(size_t) e] = h; glow[(size_t) e] = reduceMotion ? 0.0f : 1.0f; }
        else glow[(size_t) e] = jmax (0.0f, glow[(size_t) e] - 0.12f);
        tabs[e]->setState (playing, playing ? glow[(size_t) e] : 0.0f);
    }
    {
        const auto cs = proc.clockSettings();
        const bool on = cs.human[(size_t) shown].any();
        const String t = on ? "Humanize: on" : "Humanize...";
        if (humanize.getButtonText() != t) { humanize.setButtonText (t); humanize.setTitle ("Humanize the " + String (cw::engineName (shown)) + (on ? " lanes (on)" : " lanes")); }
    }
    if (auto* pg = pages[shown]) { pg->syncVoices(); pg->tick (clock, reduceMotion); }
}

void ClockworkView::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    auto top = r.removeFromTop (46);
    std::vector<sequi::Field> f { { &runL, &run, 190 }, { &printBarsL, &printBars, 100 }, { &printToL, &printTo, 230 }, { &printAtL, &printAt, 110 }, { nullptr, &print, 130 },
                                  { nullptr, &humanize, 130 } };
    const int used = sequi::flow (f, top.withHeight (200).withTrimmedRight (ui::InfoButton::size + 8));
    about.setBounds (top.getRight() - ui::InfoButton::size - 4, top.getY() + 18, ui::InfoButton::size, ui::InfoButton::size);
    r.removeFromTop (jmax (0, used - 46) + 6);
    // the sub-tabs: one row when they fit at 120 or more each, otherwise two
    const int perRow = (r.getWidth() + 6) / 126 >= cw::NumEngines ? cw::NumEngines : (cw::NumEngines + 1) / 2;
    const int tw = jmin (170, (r.getWidth() - 6 * (perRow - 1)) / perRow);
    for (int i = 0; i < tabs.size(); ++i)
        tabs[i]->setBounds (r.getX() + (i % perRow) * (tw + 6), r.getY() + (i / perRow) * 34, tw, 30);
    r.removeFromTop (34 * ((tabs.size() + perRow - 1) / perRow));
    r.removeFromTop (6);
    for (auto* pg : pages) pg->setBounds (r);
}

void ClockworkView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
}
