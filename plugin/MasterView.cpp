// SPDX-License-Identifier: AGPL-3.0-or-later
#include "MasterView.h"
#include "LiveControls.h"
#include "Theme.h"

using namespace juce;

namespace
{
float toDb (float x) { return x <= 1e-6f ? -120.0f : 20.0f * std::log10 (x); }
String dbText (float db) { return db <= -59.5f ? String ("-inf") : String (db, 1); }
Colour levelColour (float db) { return db > -0.1f ? Colour (0xffe74c3c) : db > -6.0f ? Colour (0xfff1c40f) : Colour (0xff2ecc71); }
}

// ---------------------------------------------------------------- the meter
StereoMeter::StereoMeter (EvenkeelProcessor& p, bool v) : proc (p), vertical (v)
{
    setTitle ("Master level");
    setTooltip ("What goes out, left and right: peak (falling back) with a hold line, RMS inside it. "
                "The light at the end turns red if anything reached full scale: click to clear it.");
}

float StereoMeter::dbToPos (float db) { return jlimit (0.0f, 1.0f, (db + 60.0f) / 63.0f); }

void StereoMeter::tick()
{
    const double now = Time::getMillisecondCounterHiRes();
    bool changed = false;
    for (int c = 0; c < 2; ++c)
    {
        const float pk = proc.masterMeter.peak[(size_t) c].load(), rm = proc.masterMeter.rms[(size_t) c].load();
        if (std::abs (pk - peak[c]) > 1e-4f || std::abs (rm - rms[c]) > 1e-4f) { peak[c] = pk; rms[c] = rm; changed = true; }
        if (pk >= hold[c] || now - holdAt[c] > 1500.0) { if (hold[c] != pk) changed = true; hold[c] = pk; holdAt[c] = now; }
    }
    for (int c = 0; c < 2; ++c)
        if (const int o = proc.masterMeter.overs[(size_t) c].load(); o != seenOvers[c]) { seenOvers[c] = o; clip[c] = true; changed = true; }
    if (changed) repaint();
}

void StereoMeter::mouseDown (const MouseEvent& e)
{
    if (clip[0] || clip[1]) { clip[0] = clip[1] = false; repaint(); return; }
    if (onClick && ! e.mods.isPopupMenu()) onClick();
}

void StereoMeter::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (r, 3.0f);
    const float lamp = vertical ? 8.0f : 8.0f;
    for (int c = 0; c < 2; ++c)
    {
        Rectangle<float> bar, light;
        if (vertical)
        {
            auto col = r.reduced (3).withWidth ((r.getWidth() - 9) / 2).withX (r.getX() + 3 + c * ((r.getWidth() - 9) / 2 + 3));
            light = col.removeFromTop (lamp); col.removeFromTop (3);
            bar = col;
        }
        else
        {
            auto row = r.reduced (3).withHeight ((r.getHeight() - 9) / 2).withY (r.getY() + 3 + c * ((r.getHeight() - 9) / 2 + 3));
            light = row.removeFromRight (lamp); row.removeFromRight (3);
            bar = row;
        }
        g.setColour (ui::panel2);
        g.fillRect (bar);
        auto part = [&] (float pos) { return vertical ? bar.withTop (bar.getBottom() - bar.getHeight() * pos) : bar.withWidth (bar.getWidth() * pos); };
        const float pk = toDb (peak[c]), rm = toDb (rms[c]), hd = toDb (hold[c]);
        g.setColour (levelColour (pk).withAlpha (0.45f));
        g.fillRect (part (dbToPos (pk)));
        g.setColour (levelColour (rm));
        g.fillRect (part (dbToPos (rm)));
        if (hd > -60)
        {
            g.setColour (levelColour (hd));
            const float p = dbToPos (hd);
            if (vertical) g.fillRect (bar.getX(), bar.getBottom() - bar.getHeight() * p - 1, bar.getWidth(), 2.0f);
            else g.fillRect (bar.getX() + bar.getWidth() * p - 1, bar.getY(), 2.0f, bar.getHeight());
        }
        // the 0 dB and -6 dB marks
        g.setColour (ui::muted.withAlpha (0.6f));
        for (float mk : { 0.0f, -6.0f, -18.0f })
        {
            const float p = dbToPos (mk);
            if (vertical) g.drawHorizontalLine (roundToInt (bar.getBottom() - bar.getHeight() * p), bar.getX(), bar.getRight());
            else g.drawVerticalLine (roundToInt (bar.getX() + bar.getWidth() * p), bar.getY(), bar.getBottom());
        }
        g.setColour (clip[c] ? Colour (0xffe74c3c) : ui::panel2);
        g.fillRoundedRectangle (light, 2.0f);
    }
}

// ---------------------------------------------------------------- the EQ's curve
void EqCurve::refresh()
{
    static const char* ids[12] = { "meqOn", "meqCut", "meqLowF", "meqLowG", "meqB1F", "meqB1G", "meqB1Q", "meqB2F", "meqB2G", "meqB2Q", "meqHighF", "meqHighG" };
    std::array<float, 12> now {};
    for (int i = 0; i < 12; ++i) now[(size_t) i] = proc.params.getRawParameterValue (ids[i])->load();
    if (now != seen) { seen = now; repaint(); }
}

void EqCurve::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (ui::chassis);
    g.fillRoundedRectangle (r, 4.0f);
    r = r.reduced (2);
    auto xOf = [&] (double f) { return r.getX() + r.getWidth() * (float) (std::log10 (f / 20.0) / 3.0); };
    auto yOf = [&] (double db) { return r.getCentreY() - (float) (db / 12.0) * r.getHeight() * 0.45f; };
    g.setColour (ui::line.withAlpha (0.5f));
    for (double f : { 100.0, 1000.0, 10000.0 }) g.drawVerticalLine (roundToInt (xOf (f)), r.getY(), r.getBottom());
    g.drawHorizontalLine (roundToInt (yOf (0)), r.getX(), r.getRight());
    g.setColour (ui::muted);
    g.setFont (ui::sans (9.5f));
    g.drawText ("100", Rectangle<float> (xOf (100) + 2, r.getBottom() - 11, 30, 10), Justification::left);
    g.drawText ("1k", Rectangle<float> (xOf (1000) + 2, r.getBottom() - 11, 30, 10), Justification::left);
    g.drawText ("10k", Rectangle<float> (xOf (10000) + 2, r.getBottom() - 11, 30, 10), Justification::left);
    static const float cuts[6] = { 0, 20, 30, 40, 60, 80 };
    evk::EqSettings es;
    es.lowCut = cuts[jlimit (0, 5, roundToInt (seen[1]))];
    es.lowFreq = seen[2]; es.lowGain = seen[3]; es.bell1Freq = seen[4]; es.bell1Gain = seen[5]; es.bell1Q = seen[6];
    es.bell2Freq = seen[7]; es.bell2Gain = seen[8]; es.bell2Q = seen[9]; es.highFreq = seen[10]; es.highGain = seen[11];
    Path p;
    for (int i = 0; i <= 120; ++i)
    {
        const double f = 20.0 * std::pow (1000.0, i / 120.0);
        const float y = jlimit (r.getY(), r.getBottom(), yOf (evk::MasterEq::responseDb (es, f, 48000.0)));
        if (i == 0) p.startNewSubPath (xOf (f), y); else p.lineTo (xOf (f), y);
    }
    g.setColour (seen[0] > 0.5f ? ui::acc : ui::muted.withAlpha (0.6f));
    g.strokePath (p, PathStrokeType (1.8f));
}

// ---------------------------------------------------------------- the strip
MasterStrip::MasterStrip (EvenkeelProcessor& p) : proc (p), meter (p, true), curve (p)
{
    setTitle ("Master");
    title.setText ("Master", dontSendNotification);
    title.setFont (ui::sans (15.0f, true));
    readout.setFont (ui::mono (11.0f));
    readout.setJustificationType (Justification::topLeft);
    readout.setColour (Label::textColourId, ui::ink);
    for (auto* l : { &volL, &satH, &stH, &refH })
    {
        l->setFont (ui::sans (12.0f, true));
        l->setColour (Label::textColourId, ui::ink);
    }
    volL.setText ("Volume", dontSendNotification);
    volL.setFont (ui::sans (11.5f, true));
    volL.setColour (Label::textColourId, ui::muted);
    volL.setJustificationType (Justification::centred);
    stH.setText ("Stereo", dontSendNotification);
    refH.setText ("Reference (A/B)", dontSendNotification);
    volume.setRange (0.0, 100.0, 1.0);
    volume.setTitle ("Master volume");
    volume.setTooltip ("The master volume: everything, before the limiter (the same as Volume on the keyboard's Play strip)");
    volume.setTextBoxStyle (Slider::TextBoxBelow, false, 56, 18);
    volume.textFromValueFunction = [] (double v) { return v <= 0 ? String ("-inf") : String (20.0 * std::log10 (v / 100.0), 1) + " dB"; };
    volume.setValue (proc.masterGain.load() * 100.0, dontSendNotification);
    volume.onValueChange = [this] { proc.masterGain.store ((float) volume.getValue() / 100.0f); };
    volume.setDoubleClickReturnValue (true, 70.0);
    // loudness, mono, correlation
    corrL.setFont (ui::sans (10.5f));
    corrL.setColour (Label::textColourId, ui::muted);
    corrL.setTooltip ("Correlation: how alike left and right are. +1 is mono, around +0.3 to +0.9 a healthy stereo mix; under 0, parts cancel when it's played in mono");
    mono.setClickingTogglesState (true);
    mono.setColour (TextButton::buttonOnColourId, ui::acc);
    mono.setTooltip ("Listen in mono, the way a phone speaker or a club plays it (only what you hear: not saved, not in bounces)");
    mono.onClick = [this] { proc.monoListen.store (mono.getToggleState()); };
    resetLoud.setTooltip ("Start the integrated loudness, the range and the true peak again (they also start again when the song plays from the top)");
    resetLoud.onClick = [this] { proc.masterMeter.resetLoudness = true; };
    target.setTitle ("Loudness target");
    target.setTooltip ("The loudness to aim for; the readout says how far the song is from it");
    if (auto* tp = dynamic_cast<AudioParameterChoice*> (proc.params.getParameter ("mlTarget"))) target.addItemList (tp->choices, 1);
    targetA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "mlTarget", target);
    // the EQ
    eqOn.setTooltip ("The master EQ: a low cut for the rumble you can't hear, low and high shelves, two bells");
    eqA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "meqOn", eqOn);
    lowCut.addItemList ({ "Low cut: off", "Low cut: 20 Hz", "Low cut: 30 Hz", "Low cut: 40 Hz", "Low cut: 60 Hz", "Low cut: 80 Hz" }, 1);
    lowCut.setTitle ("Master EQ low cut");
    cutA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "meqCut", lowCut);
    addKnob (eqKnobs, "meqLowF", "Low", "EQ");
    addKnob (eqKnobs, "meqLowG", "Low gain", "EQ");
    addKnob (eqKnobs, "meqB1F", "Bell 1", "EQ");
    addKnob (eqKnobs, "meqB1G", "Gain", "EQ");
    addKnob (eqKnobs, "meqB1Q", "Width", "EQ");
    addKnob (eqKnobs, "meqB2F", "Bell 2", "EQ");
    addKnob (eqKnobs, "meqB2G", "Gain", "EQ");
    addKnob (eqKnobs, "meqB2Q", "Width", "EQ");
    addKnob (eqKnobs, "meqHighF", "High", "EQ");
    addKnob (eqKnobs, "meqHighG", "High gain", "EQ");
    // the compressor
    compOn.setTooltip ("A compressor on everything: evens out the level and glues the parts together");
    compA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "mcOn", compOn);
    addKnob (compKnobs, "mcThresh", "Threshold", "Compressor");
    addKnob (compKnobs, "mcRatio", "Ratio", "Compressor");
    addKnob (compKnobs, "mcAttack", "Attack", "Compressor");
    addKnob (compKnobs, "mcRelease", "Release", "Compressor");
    addKnob (compKnobs, "mcKnee", "Knee", "Compressor");
    addKnob (compKnobs, "mcMakeup", "Makeup", "Compressor");
    addKnob (compKnobs, "mcMix", "Mix", "Compressor");
    // saturation and stereo
    satOn.setTooltip ("Saturation: tape (soft, the highs rounder) or tube (warmer, even harmonics); loudness that doesn't sound squashed");
    satA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "msatOn", satOn);
    satType.addItemList ({ "Tape", "Tube" }, 1);
    satType.setTitle ("Saturation kind");
    satTypeA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "msatType", satType);
    addKnob (satKnobs, "msatDrive", "Drive", "Saturation");
    addKnob (satKnobs, "msatMix", "Mix", "Saturation");
    addKnob (stKnobs, "mstWidth", "Width", "Stereo");
    bassMono.addItemList ({ "Bass in mono: off", "Bass in mono under 80 Hz", "Bass in mono under 120 Hz", "Bass in mono under 160 Hz", "Bass in mono under 200 Hz" }, 1);
    bassMono.setTitle ("Bass in mono");
    bassMono.setTooltip ("Keeps the lows in the middle (what clubs' subs and vinyl want); the width above it is yours");
    bassMonoA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "mstBassMono", bassMono);
    // the limiter
    limOn.setTooltip ("A brickwall limiter, last: nothing goes out louder than its ceiling. Drive pushes the level up into it");
    limA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "mlOn", limOn);
    truePeak.setTooltip ("The ceiling in true peak: the peaks between the samples kept under it too (streaming services ask for under -1 dBTP)");
    tpA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.params, "mlTp", truePeak);
    addKnob (limKnobs, "mlDrive", "Drive", "Limiter");
    addKnob (limKnobs, "mlCeiling", "Ceiling", "Limiter");
    addKnob (limKnobs, "mlRelease", "Release", "Limiter");
    // the reference
    loadRef.setTooltip ("A finished song you like (WAV, AIFF, FLAC, Ogg), to switch to and compare");
    loadRef.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> ("A reference song to compare with", File::getSpecialLocation (File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.ogg");
        SafePointer<MasterStrip> safe (this);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [safe] (const FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == File()) return;
            String why;
            if (! safe->proc.loadReference (fc.getResult(), why)) AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't load the reference", why);
            safe->showRef();
        });
    };
    for (auto* b : { &hearMine, &hearRef })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (7101);
        b->setColour (TextButton::buttonOnColourId, ui::acc);
    }
    hearMine.setToggleState (true, dontSendNotification);
    hearMine.onClick = [this] { proc.hearReference.store (false); };
    hearRef.onClick = [this] { proc.hearReference.store (hearRef.getToggleState() && proc.getReference() != nullptr); };
    hearRef.setTooltip ("Hear the reference instead of the mix (it follows the song's position while it plays)");
    matchRef.setToggleState (true, dontSendNotification);
    matchRef.setTooltip ("Play the reference as loud as the mix, so it's the sound you compare, not the level (louder always sounds better)");
    matchRef.onClick = [this] { proc.matchReference.store (matchRef.getToggleState()); };
    for (auto* l : { &refName, &refInfo }) { l->setFont (ui::sans (11.0f)); l->setColour (Label::textColourId, ui::muted); }
    for (auto* l : { &compL, &limL }) { l->setFont (ui::mono (11.0f)); l->setColour (Label::textColourId, ui::muted); l->setJustificationType (Justification::centredRight); }
    for (Component* c : std::initializer_list<Component*> { &meter, &curve, &title, &readout, &volL, &volume, &corrL, &mono, &resetLoud, &target,
                                                            &eqOn, &lowCut, &compOn, &compL, &satOn, &satType, &stH, &bassMono, &limOn, &limL, &truePeak,
                                                            &refH, &loadRef, &refName, &hearMine, &hearRef, &matchRef, &refInfo })
        addAndMakeVisible (c);
    showRef();
    startTimerHz (30);
}

MasterStrip::~MasterStrip() { for (auto* a : { &eqKnobs, &compKnobs, &satKnobs, &stKnobs, &limKnobs }) a->clear(); }

void MasterStrip::addKnob (OwnedArray<Knob>& to, const String& id, const String& name, const String& section)
{
    auto* k = to.add (new Knob());
    k->s.setTextBoxStyle (Slider::TextBoxBelow, false, 60, 16);
    if (auto* prm = proc.params.getParameter (id)) { k->s.setTitle (prm->getName (80)); k->s.setTooltip (prm->getName (80)); }
    else k->s.setTitle (section + " " + name.toLowerCase());
    k->a = live::attach (proc.params, id, k->s);
    k->l.setText (name, dontSendNotification);
    k->l.setFont (ui::sans (10.5f));
    k->l.setColour (Label::textColourId, ui::muted);
    k->l.setJustificationType (Justification::centred);
    addAndMakeVisible (k->s);
    addAndMakeVisible (k->l);
}

void MasterStrip::showRef()
{
    const auto ref = proc.getReference();
    refName.setText (ref != nullptr ? ref->name : String ("None loaded"), dontSendNotification);
    refInfo.setText (ref != nullptr ? String (ref->loudness, 1) + " LUFS, true peak " + String (ref->truePeak, 1) + " dBTP, range " + String (ref->range, 1) + " LU"
                                    : String ("Load a finished song you like, then switch between A and B."), dontSendNotification);
    hearRef.setEnabled (ref != nullptr);
    if (ref == nullptr) { hearMine.setToggleState (true, dontSendNotification); proc.hearReference.store (false); }
}

void MasterStrip::timerCallback()
{
    if (! isVisible() || getParentComponent() == nullptr || ! getParentComponent()->isVisible()) return;
    update();
}

void MasterStrip::update()
{
    meter.tick();
    curve.refresh();
    const auto& m = proc.masterMeter;
    const float pl = toDb (m.peak[0].load()), pr = toDb (m.peak[1].load()), rl = toDb (m.rms[0].load()), rr = toDb (m.rms[1].load());
    const float tl = toDb (m.truePeak[0].load()), tr = toDb (m.truePeak[1].load()), tmax = toDb (m.truePeakMax.load());
    const float mo = m.momentary.load(), st = m.shortTerm.load(), in = m.integrated.load();
    auto lufs = [] (float v) { return v <= -69.9f ? String ("-inf") : String (v, 1); };
    static const float targets[6] = { 0, -9, -11, -14, -16, -23 };
    const float tg = targets[jlimit (0, 5, roundToInt (proc.params.getRawParameterValue ("mlTarget")->load()))];
    String t = "         L      R\n"
               "Peak  " + dbText (pl).paddedLeft (' ', 6) + " " + dbText (pr).paddedLeft (' ', 6) + "\n"
               "True  " + dbText (tl).paddedLeft (' ', 6) + " " + dbText (tr).paddedLeft (' ', 6) + "\n"
               "RMS   " + dbText (rl).paddedLeft (' ', 6) + " " + dbText (rr).paddedLeft (' ', 6) + "\n\n"
               "LUFS now   " + lufs (mo) + "\n"
               "LUFS 3 s   " + lufs (st) + "\n"
               "Integrated " + lufs (in) + "\n"
               "Range      " + String (m.range.load(), 1) + " LU\n"
               "Max true   " + dbText (tmax) + " dBTP";
    if (tg < 0 && in > -69.0f) t << "\n" << (in > tg ? String (in - tg, 1) + " over " : String (tg - in, 1) + " under ") << String (tg, 0);
    if (readout.getText() != t) readout.setText (t, dontSendNotification);
    readout.setColour (Label::textColourId, tmax > -1.0f && m.truePeakMax.load() > 0 ? Colour (0xfff1c40f) : ui::ink);
    corr = corr * 0.8f + m.correlation.load() * 0.2f;
    corrL.setText ("Correlation " + String (corr, 2), dontSendNotification);
    const float cg = proc.masterCompGr.load(), lg = proc.masterLimGr.load();
    compGr = cg > compGr ? cg : compGr * 0.85f + cg * 0.15f;
    limGr = lg > limGr ? lg : limGr * 0.85f + lg * 0.15f;
    compL.setText (compOn.getToggleState() ? "-" + String (compGr, 1) + " dB" : String(), dontSendNotification);
    limL.setText (limOn.getToggleState() ? "-" + String (limGr, 1) + " dB" : String(), dontSendNotification);
    if (! volume.isMouseButtonDown() && std::abs (volume.getValue() - proc.masterGain.load() * 100.0) > 0.5)
        volume.setValue (proc.masterGain.load() * 100.0, dontSendNotification);
    for (auto* k : eqKnobs) k->s.setEnabled (eqOn.getToggleState());
    lowCut.setEnabled (eqOn.getToggleState());
    for (auto* k : compKnobs) k->s.setEnabled (compOn.getToggleState());
    for (auto* k : satKnobs) k->s.setEnabled (satOn.getToggleState());
    satType.setEnabled (satOn.getToggleState());
    for (auto* k : limKnobs) k->s.setEnabled (limOn.getToggleState());
    if (mono.getToggleState() != proc.monoListen.load()) mono.setToggleState (proc.monoListen.load(), dontSendNotification);
    repaint (compGrArea.expanded (2)); repaint (limGrArea.expanded (2)); repaint (corrArea.expanded (2));
}

void MasterStrip::paint (Graphics& g)
{
    g.setColour (ui::panel2);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
    for (auto b : { eqBox, compBox, satBox, stBox, limBox, refBox })
    {
        g.setColour (ui::panel);
        g.fillRoundedRectangle (b.toFloat(), 6.0f);
    }
    // gain reduction: a bar growing from the right, up to 20 dB
    for (auto [area, gr, on] : { std::tuple<Rectangle<int>, float, bool> { compGrArea, compGr, compOn.getToggleState() },
                                 std::tuple<Rectangle<int>, float, bool> { limGrArea, limGr, limOn.getToggleState() } })
    {
        g.setColour (ui::chassis);
        g.fillRect (area);
        if (on && gr > 0.05f)
        {
            const float w = (float) area.getWidth() * jlimit (0.0f, 1.0f, gr / 20.0f);
            g.setColour (ui::acc);
            g.fillRect (Rectangle<float> ((float) area.getRight() - w, (float) area.getY(), w, (float) area.getHeight()));
        }
    }
    // correlation: -1 at the left, +1 at the right; the needle red below 0
    if (! corrArea.isEmpty())
    {
        auto a = corrArea.toFloat();
        g.setColour (ui::chassis);
        g.fillRect (a);
        g.setColour (ui::muted.withAlpha (0.6f));
        g.drawVerticalLine (roundToInt (a.getCentreX()), a.getY(), a.getBottom());
        const float x = a.getX() + a.getWidth() * (jlimit (-1.0f, 1.0f, corr) + 1.0f) * 0.5f;
        g.setColour (corr < 0 ? Colour (0xffe74c3c) : Colour (0xff2ecc71));
        g.fillRect (Rectangle<float> (x - 2, a.getY(), 4, a.getHeight()));
    }
}

int MasterStrip::layout (int width, bool place) const
{
    auto* self = const_cast<MasterStrip*> (this);
    int y = 10;
    const int x = 10, w = width - 20;
    auto put = [&] (Component& c, Rectangle<int> r) { if (place) c.setBounds (r); };
    put (self->title, { x, y, w, 24 }); y += 26;
    // meters, the volume fader and the numbers
    {
        const int h = 196;
        put (self->meter, { x, y, 46, h });
        put (self->volL, { x + 54, y, 64, 16 });
        put (self->volume, { x + 54, y + 16, 64, h - 16 });
        put (self->readout, { x + 124, y, w - 124, h });
        y += h + 6;
        if (place) self->corrArea = { x, y + 2, w - 160, 10 };
        put (self->corrL, { x + w - 156, y - 3, 156, 18 });
        y += 18;
        put (self->mono, { x, y, 64, 24 });
        put (self->resetLoud, { x + 70, y, 64, 24 });
        put (self->target, { x + 140, y, w - 140, 24 });
        y += 32;
    }
    auto knobs = [&] (const OwnedArray<Knob>& ks, int perRow, int startY) {
        const int kw = (w - 16) / perRow;
        for (int i = 0; i < ks.size(); ++i)
        {
            auto cell = Rectangle<int> (x + 8 + (i % perRow) * kw, startY + (i / perRow) * 74, kw, 72);
            if (place) { ks[i]->l.setBounds (cell.removeFromTop (14)); ks[i]->s.setBounds (cell.reduced (3, 0)); }
        }
        return ((ks.size() + perRow - 1) / perRow) * 74;
    };
    // the EQ
    {
        const int top = y;
        put (self->eqOn, { x + 8, y + 6, 70, 24 });
        put (self->lowCut, { x + 84, y + 6, w - 92, 24 });
        y += 34;
        put (self->curve, { x + 8, y, w - 16, 70 });
        y += 76;
        y += knobs (eqKnobs, 5, y) + 4;
        if (place) self->eqBox = { x, top, w, y - top };
        y += 8;
    }
    // the compressor
    {
        const int top = y;
        put (self->compOn, { x + 8, y + 6, 110, 24 });
        put (self->compL, { x + w - 72, y + 6, 64, 24 });
        if (place) self->compGrArea = { x + 124, y + 14, w - 124 - 80, 8 };
        y += 34;
        y += knobs (compKnobs, 4, y) + 4;
        if (place) self->compBox = { x, top, w, y - top };
        y += 8;
    }
    // saturation
    {
        const int top = y;
        put (self->satOn, { x + 8, y + 6, 110, 24 });
        put (self->satType, { x + 124, y + 6, w - 132, 24 });
        y += 34;
        y += knobs (satKnobs, 4, y) + 4;
        if (place) self->satBox = { x, top, w, y - top };
        y += 8;
    }
    // stereo
    {
        const int top = y;
        put (self->stH, { x + 8, y + 6, 60, 24 });
        put (self->bassMono, { x + 70, y + 6, w - 78, 24 });
        y += 34;
        y += knobs (stKnobs, 4, y) + 4;
        if (place) self->stBox = { x, top, w, y - top };
        y += 8;
    }
    // the limiter
    {
        const int top = y;
        put (self->limOn, { x + 8, y + 6, 90, 24 });
        put (self->truePeak, { x + 100, y + 6, 96, 24 });
        put (self->limL, { x + w - 72, y + 6, 64, 24 });
        if (place) self->limGrArea = { x + 200, y + 14, w - 200 - 80, 8 };
        y += 34;
        y += knobs (limKnobs, 4, y) + 4;
        if (place) self->limBox = { x, top, w, y - top };
        y += 8;
    }
    // the reference
    {
        const int top = y;
        put (self->refH, { x + 8, y + 6, w - 16, 20 });
        y += 28;
        put (self->loadRef, { x + 8, y, 140, 24 });
        put (self->refName, { x + 154, y, w - 162, 24 });
        y += 30;
        put (self->hearMine, { x + 8, y, (w - 24) / 2, 26 });
        put (self->hearRef, { x + 16 + (w - 24) / 2, y, (w - 24) / 2, 26 });
        y += 32;
        put (self->matchRef, { x + 8, y, w - 16, 22 });
        y += 24;
        put (self->refInfo, { x + 8, y, w - 16, 34 });
        y += 40;
        if (place) self->refBox = { x, top, w, y - top };
        y += 10;
    }
    return y;
}

void MasterStrip::resized() { layout (getWidth(), true); }
