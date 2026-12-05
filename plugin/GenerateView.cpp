// SPDX-License-Identifier: AGPL-3.0-or-later
#include "GenerateView.h"
#include <algorithm>

using namespace juce;

GenerateView::GenerateView (EvenkeelProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    title.setText ("Generate a song", dontSendNotification);
    title.setFont (ui::sans (20.0f, true));
    addAndMakeVisible (title);
    intro.setText ("A whole arranged song in a genre, played by the open disk's voices: drums, bass, chords, pads, lead and more as "
                   "blocks in sections, each part at a level of its own; the FX buses, sends, FX LFOs and lanes set up to suit it; "
                   "Clockwork sequencers playing parts of it where the genre suits them (switched on and off by automation lanes), "
                   "and humanize where it's played by people. Everything it makes can be edited like any song. Undo brings back what was there.",
                   dontSendNotification);
    for (auto* l : { &intro, &genreDesc })
    {
        l->setFont (ui::sans (13.0f));
        l->setColour (Label::textColourId, ui::muted);
        l->setJustificationType (Justification::topLeft);
        l->setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (*l);
    }
    for (auto* l : { &genreL, &lengthL, &tempoL, &keyL, &densityL, &weirdL, &movementL, &expressionL, &toneL, &keepL })
    {
        l->setFont (ui::sans (13.0f, true));
        l->setColour (Label::textColourId, ui::ink);
        l->setAccessible (false);
        addAndMakeVisible (*l);
    }
    const auto& gs = evk::genGenres();
    for (const auto& grp : evk::genGroups())                 // in groups, each alphabetical
    {
        std::vector<int> in;
        for (int i = 0; i < (int) gs.size(); ++i) if (gs[(size_t) i].group == grp) in.push_back (i);
        std::sort (in.begin(), in.end(), [&] (int a, int b) { return gs[(size_t) a].name < gs[(size_t) b].name; });
        if (in.empty()) continue;
        genre.addSectionHeading (grp);
        for (int i : in) genre.addItem (gs[(size_t) i].name, i + 1);
    }
    genre.setTitle ("Genre");
    genre.onChange = [this]
    {
        const int g = genre.getSelectedId() - 1;
        if (g < 0) return;
        const auto& gg = evk::genGenres()[(size_t) g];
        genreDesc.setText (String (gg.description) + "  (" + String (gg.tempoLo) + "-" + String (gg.tempoHi) + " bpm)", dontSendNotification);
    };
    genre.setSelectedId (4, sendNotificationSync);       // Synthwave
    addAndMakeVisible (genre);
    length.addItemList ({ "Short (about a minute and a half)", "Medium (2 to 3 minutes)", "Long (4 to 5 minutes)" }, 1);
    length.setSelectedId (2, dontSendNotification);
    length.setTitle ("Length");
    addAndMakeVisible (length);
    key.addItem ("Any key", 1);
    for (int k = 0; k < 12; ++k) key.addItem (evk::genKeyName (k), k + 2);
    key.setSelectedId (1, dontSendNotification);
    key.setTitle ("Key");
    addAndMakeVisible (key);
    tempo.setRange (29, 250, 1);
    tempo.setValue (29, dontSendNotification);
    tempo.textFromValueFunction = [] (double v) { return v < 30 ? String ("The genre's") : String (roundToInt (v)) + " bpm"; };
    tempo.valueFromTextFunction = [] (const String& t) { const int v = t.getIntValue(); return v < 30 ? 29.0 : (double) v; };
    tempo.setTextBoxStyle (Slider::TextBoxRight, false, 96, 20);
    tempo.setTitle ("Tempo (all the way left: the genre's own)");
    tempo.setDoubleClickReturnValue (true, 29);
    tempo.updateText();
    density.setRange (0, 100, 1); density.setValue (50, dontSendNotification); density.setTextValueSuffix ("%");
    weird.setRange (0, 100, 1); weird.setValue (30, dontSendNotification); weird.setTextValueSuffix ("%");
    density.setTooltip ("How busy: sparse grooves and fewer parts at the left, every part playing and busy hi-hats at the right");
    weird.setTooltip ("How strange: notes that play only sometimes, ratchets, odd leaps, unusual modes, and the FX lanes throwing "
                      "echoes and freezing the reverb in stutters");
    movement.setRange (0, 100, 1); movement.setValue (50, dontSendNotification); movement.setTextValueSuffix ("%");
    expression.setRange (0, 100, 1); expression.setValue (50, dontSendNotification); expression.setTextValueSuffix ("%");
    tone.setRange (-50, 50, 1); tone.setValue (0, dontSendNotification);
    tone.textFromValueFunction = [] (double v) { const int i = roundToInt (v); return i == 0 ? String ("As voiced") : i < 0 ? "Darker " + String (-i) : "Brighter " + String (i); };
    tone.valueFromTextFunction = [] (const String& t) { const int v = t.retainCharacters ("0123456789").getIntValue(); return t.containsIgnoreCase ("dark") ? (double) -v : (double) v; };
    tone.setDoubleClickReturnValue (true, 0);
    tone.updateText();
    movement.setTooltip ("How much the sounds move: the filters follow the song (darker in the intro and breaks, opening through each "
                         "build), and each part's voice gets mod matrix routes that suit it: a pad that breathes, a wobble bass, a trance "
                         "gate, a stepped filter on the arpeggio. Only voices with an empty matrix get routes; Undo takes them off");
    expression.setTooltip ("How played it sounds: accents on the bass and arpeggio, a crescendo through each build, and in the lines "
                           "scoops up into notes, falls off the ends of phrases, slides into the next note and vibrato coming in on long notes");
    tone.setTooltip ("Darker or brighter: every note's filter closed or opened (and FM feedback lowered or raised), without changing the voices");
    for (auto* s : { &tempo, &density, &weird, &movement, &expression, &tone })
    {
        if (s == &tone) s->setTextBoxStyle (Slider::TextBoxRight, false, 96, 20);
        else if (s != &tempo) s->setTextBoxStyle (Slider::TextBoxRight, false, 54, 20);
        addAndMakeVisible (*s);
    }
    density.setTitle ("Density"); weird.setTitle ("Weirdness");
    movement.setTitle ("Movement"); expression.setTitle ("Expression"); tone.setTitle ("Tone");
    for (int r = 0; r < evk::GenNumRoles; ++r)
    {
        const String nm (evk::genRoleName (r)), low = nm.toLowerCase();
        roleL[(size_t) r].setText (nm, dontSendNotification);
        roleL[(size_t) r].setFont (ui::sans (12.5f));
        makeNew[(size_t) r].setButtonText ("New");
        makeNew[(size_t) r].setTitle ("Make the " + low + " new");
        makeNew[(size_t) r].setTooltip ("Make the " + low + " new. Untick it (and Keep) to leave the " + low + " out");
        makeNew[(size_t) r].setToggleState (true, dontSendNotification);
        keep[(size_t) r].setButtonText ("Keep");
        keep[(size_t) r].setTitle ("Keep the " + low);
        keep[(size_t) r].setTooltip ("Keep the " + low + " that's in the song now (its notes and its voice) when generating again");
        makeNew[(size_t) r].onClick = [this] { partsChanged(); };
        keep[(size_t) r].onClick = [this] { partsChanged(); };
        for (Component* c : std::initializer_list<Component*> { &roleL[(size_t) r], &makeNew[(size_t) r], &keep[(size_t) r] }) addAndMakeVisible (c);
    }
    keepL.setTooltip ("For each part: New makes it new, Keep keeps it as it is in the song now, neither leaves it out. "
                      "So only a drum beat: just Drums on New; a chord progression: just Chords (and Pad)");
    allParts.setTooltip ("Every part new");
    noParts.setTooltip ("No parts: then tick the ones you want");
    allParts.onClick = [this] { for (int r = 0; r < evk::GenNumRoles; ++r) { makeNew[(size_t) r].setToggleState (true, dontSendNotification); keep[(size_t) r].setToggleState (false, dontSendNotification); } partsChanged(); };
    noParts.onClick = [this] { for (int r = 0; r < evk::GenNumRoles; ++r) { makeNew[(size_t) r].setToggleState (false, dontSendNotification); keep[(size_t) r].setToggleState (false, dontSendNotification); } partsChanged(); };
    for (auto* b : { &allParts, &noParts }) addAndMakeVisible (*b);
    partsChanged();
    playAfter.setToggleState (true, dontSendNotification);
    playAfter.setTooltip ("Start playing the song from the top as soon as it's made");
    addAndMakeVisible (playAfter);
    generate.setTooltip ("A new song with these settings (Return)");
    generate.onClick = [this] { run (false); };
    mutate.setTooltip ("The same song (tempo, key, sections, chords and sounds) with new notes: new grooves, melodies and fills");
    mutate.onClick = [this] { run (true); };
    mutate.setEnabled (false);
    close.setTooltip ("Close (Escape)");
    close.onClick = [this] { setVisible (false); };
    for (auto* b : { &generate, &mutate, &close }) addAndMakeVisible (*b);
    summary.setMultiLine (true, true);
    summary.setReadOnly (true);
    summary.setScrollbarsShown (true);
    summary.setCaretVisible (false);
    summary.setFont (ui::sans (13.0f));
    summary.setTitle ("What it made");
    summary.setColour (TextEditor::backgroundColourId, ui::panel2);
    summary.setColour (TextEditor::textColourId, ui::ink);
    summary.setColour (TextEditor::outlineColourId, ui::line);
    summary.setText ("Pick a genre and press Generate.", dontSendNotification);
    addAndMakeVisible (summary);
}

void GenerateView::partsChanged()
{
    bool any = false;
    for (int r = 0; r < evk::GenNumRoles; ++r)
    {
        auto& k = keep[(size_t) r];
        k.setEnabled (made);                                 // something to keep once a song's been made
        const bool kept = made && k.getToggleState();
        makeNew[(size_t) r].setEnabled (! kept);
        roleL[(size_t) r].setColour (Label::textColourId, kept || makeNew[(size_t) r].getToggleState() ? ui::ink : ui::muted);
        any = any || kept || makeNew[(size_t) r].getToggleState();
    }
    generate.setEnabled (any);
    mutate.setEnabled (any && made);
}

// The palette's colours, set again each time the window opens (a skin or high contrast chosen since it was built), and
// applied to the summary's text already there: a text box keeps each piece of text in the colour it was written in, so
// after a switch its old ink could sit on a background of the same shade (or be no colour at all, if it was written
// before the palette was set) and only show when selected.
void GenerateView::restyle()
{
    for (auto* l : { &intro, &genreDesc }) l->setColour (Label::textColourId, ui::muted);
    for (auto* l : { &genreL, &lengthL, &tempoL, &keyL, &densityL, &weirdL, &movementL, &expressionL, &toneL, &keepL }) l->setColour (Label::textColourId, ui::ink);
    summary.setColour (TextEditor::backgroundColourId, ui::panel2);
    summary.setColour (TextEditor::textColourId, ui::ink);
    summary.setColour (TextEditor::outlineColourId, ui::line);
    summary.setColour (TextEditor::focusedOutlineColourId, ui::focus);
    summary.setColour (TextEditor::highlightColourId, ui::signal.withAlpha (0.35f));
    summary.setColour (TextEditor::highlightedTextColourId, ui::ink);
    summary.applyColourToAllText (ui::ink, true);
    partsChanged();
    repaint();
}

void GenerateView::open()
{
    restyle();
    setVisible (true);
    toFront (true);
    genre.grabKeyboardFocus();
}

void GenerateView::run (bool mut)
{
    if (ensureDisk && ! ensureDisk())
    {
        restyle();
        summary.setText ("A song needs voices to play: open a disk first (File > Open disk).", dontSendNotification);
        return;
    }
    evk::GenSettings s = made ? last : evk::GenSettings();
    if (! mut || ! made)
    {
        s.genre = genre.getSelectedId() - 1;
        s.length = length.getSelectedId() - 1;
        s.tempo = tempo.getValue() < 30 ? 0 : roundToInt (tempo.getValue());
        s.key = key.getSelectedId() - 2;
        s.seed = (uint32_t) Random::getSystemRandom().nextInt (1 << 30) + 1;
    }
    s.density = roundToInt (density.getValue());
    s.weirdness = roundToInt (weird.getValue());
    s.movement = roundToInt (movement.getValue());
    s.expression = roundToInt (expression.getValue());
    s.tone = roundToInt (tone.getValue());
    s.detailSeed = (uint32_t) Random::getSystemRandom().nextInt (1 << 30) + 1;
    for (int r = 0; r < evk::GenNumRoles; ++r)
    {
        s.keep[(size_t) r] = made && keep[(size_t) r].getToggleState();
        s.make[(size_t) r] = makeNew[(size_t) r].getToggleState();
    }
    const auto said = proc.generateSong (s);
    if (said.isEmpty()) return;
    last = s;
    made = true;
    partsChanged();
    restyle();
    summary.setText ((mut ? "Mutated: same song, new notes.\n" : String()) + said.replace ("; ", "\n  ").replace ("\nParts: ", "\n\nParts:\n  ")
                         .replace ("\nFX: ", "\n\nFX:\n  ").replace ("\nPlay with it: ", "\n\nPlay with it (Perform tab):\n  "), dontSendNotification);
    if (onGenerated) onGenerated();
    if (playAfter.getToggleState()) { proc.songRewind(); proc.songPlay(); }
    AccessibilityHandler::postAnnouncement (said.upToFirstOccurrenceOf ("\n", false, false), AccessibilityHandler::AnnouncementPriority::high);
}

Rectangle<int> GenerateView::box() const
{
    return getLocalBounds().withSizeKeepingCentre (jmin (getWidth() - 24, 900), jmin (getHeight() - 20, 720));
}

void GenerateView::resized()
{
    auto r = box().reduced (20, 16);
    {
        auto top = r.removeFromTop (30);
        close.setBounds (top.removeFromRight (80).reduced (0, 2));
        title.setBounds (top);
    }
    intro.setBounds (r.removeFromTop (54));
    r.removeFromTop (6);
    auto left = r.removeFromLeft (jmin (430, r.getWidth() / 2 + 20));
    r.removeFromLeft (16);
    auto row = [&] (Label& l, Component& c, int h = 30) { auto x = left.removeFromTop (h); l.setBounds (x.removeFromLeft (84)); c.setBounds (x.reduced (0, 3)); };
    row (genreL, genre);
    genreDesc.setBounds (left.removeFromTop (52).withTrimmedLeft (84));
    row (lengthL, length);
    row (tempoL, tempo);
    row (keyL, key);
    row (densityL, density);
    row (weirdL, weird);
    row (movementL, movement);
    row (expressionL, expression);
    row (toneL, tone);
    left.removeFromTop (8);
    {
        auto h = left.removeFromTop (24);
        keepL.setBounds (h.removeFromLeft (60));
        allParts.setBounds (h.removeFromLeft (52).reduced (0, 1));
        h.removeFromLeft (6);
        noParts.setBounds (h.removeFromLeft (60).reduced (0, 1));
    }
    for (int i = 0; i < evk::GenNumRoles; i += 2)
    {
        auto x = left.removeFromTop (26);
        for (int k = 0; k < 2; ++k)
        {
            auto cell = k == 0 ? x.removeFromLeft (x.getWidth() / 2) : x;
            const auto rr = (size_t) (i + k);
            roleL[rr].setBounds (cell.removeFromLeft (cell.getWidth() - 124));
            makeNew[rr].setBounds (cell.removeFromLeft (58));
            keep[rr].setBounds (cell.removeFromLeft (62));
        }
    }
    left.removeFromTop (10);
    {
        auto b = left.removeFromTop (36);
        generate.setBounds (b.removeFromLeft (130).reduced (0, 2));
        b.removeFromLeft (8);
        mutate.setBounds (b.removeFromLeft (110).reduced (0, 2));
        b.removeFromLeft (12);
        playAfter.setBounds (b);
    }
    summary.setBounds (r);
}

void GenerateView::paint (Graphics& g)
{
    g.fillAll (Colours::black.withAlpha (0.45f));
    const auto b = box().toFloat();
    g.setColour (ui::panel);
    g.fillRoundedRectangle (b, 10);
    g.setColour (ui::line);
    g.drawRoundedRectangle (b.reduced (0.5f), 10, 1.5f);
}

bool GenerateView::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey) { setVisible (false); return true; }
    if (k == KeyPress::returnKey) { run (false); return true; }
    return false;
}

void GenerateView::mouseDown (const MouseEvent& e)
{
    if (! box().contains (e.getPosition())) setVisible (false);
}
