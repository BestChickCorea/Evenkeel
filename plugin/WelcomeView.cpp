// SPDX-License-Identifier: AGPL-3.0-or-later
#include "WelcomeView.h"

using namespace juce;

WelcomeView::WelcomeView (EvenkeelProcessor& p) : proc (p)
{
    setTitle ("Start");
    title.setFont (ui::sans (22.0f, true));
    addAndMakeVisible (title);
    intro.setFont (ui::sans (14.0f));
    intro.setText ("Open a disk (.T01 or .J01) or a saved session, or start a new song.", dontSendNotification);
    intro.setJustificationType (Justification::topLeft);
    intro.setMinimumHorizontalScale (1.0f);              // wrap, never squash the text
    addAndMakeVisible (intro);
    openDisk.setTitle ("Open disk");
    openDisk.setTooltip ("Open a disk file (Cmd+O)");
    openDisk.onClick = [this] { if (onOpenDisk) onOpenDisk(); };
    newSong.setTitle ("New song");
    newSong.setTooltip ("An empty song with starter sounds from your most recent disk (Cmd+N)");
    newSong.onClick = [this] { if (onNewSong) onNewSong(); };
    generate.setTooltip ("A whole arranged song in a genre, with your most recent disk's voices (Cmd+G)");
    generate.onClick = [this] { if (onGenerate) onGenerate(); };
    openSession.setTitle ("Open session");
    openSession.setTooltip ("Open a saved Evenkeel session (Cmd+Shift+O)");
    openSession.onClick = [this] { if (onOpenSession) onOpenSession(); };
    recoveryText.setFont (ui::sans (14.0f));
    recoveryText.setJustificationType (Justification::topLeft);
    recoveryText.setMinimumHorizontalScale (1.0f);
    recover.setTitle ("Recover the unsaved edits from last time");
    recover.onClick = [this] {
        proc.recoverLastSession();
        AccessibilityHandler::postAnnouncement ("Recovered your edits", AccessibilityHandler::AnnouncementPriority::high);
        if (onRecovered) onRecovered();
    };
    discard.setTitle ("Discard the unsaved edits from last time");
    discard.onClick = [this] {
        proc.discardRecovery();
        AccessibilityHandler::postAnnouncement ("Discarded", AccessibilityHandler::AnnouncementPriority::medium);
    };
    for (auto* b : { &openDisk, &openSession, &newSong, &generate, &recover, &discard }) { b->setHasFocusOutline (true); addAndMakeVisible (b); }
    addAndMakeVisible (recoveryText);
    recentHeading.setFont (ui::sans (12.0f, true));
    addAndMakeVisible (recentHeading);
    // (the license's "appropriate legal notices", AGPL section 0 and 5d)
    legal.setFont (ui::sans (12.0f));
    legal.setJustificationType (Justification::bottomLeft);
    legal.setMinimumHorizontalScale (1.0f);
    legal.setText ("Evenkeel " + String (JucePlugin_VersionString) + ". Copyright (C) 2026 The Evenkeel authors. Free software under the GNU Affero "
                   "General Public License, version 3 or later (the LICENSE file that comes with it), with no warranty; you may share and "
                   "change it under that license, and its source comes with it. Not affiliated with or endorsed by Yamaha: SY77 is Yamaha's "
                   "trademark, named only for the files Evenkeel reads.", dontSendNotification);
    addAndMakeVisible (legal);
    refresh();
}

void WelcomeView::refresh()
{
    for (auto* l : { &intro, &recoveryText, &recentHeading, &legal }) l->setColour (Label::textColourId, ui::muted);
    title.setColour (Label::textColourId, ui::ink);
    const bool rec = proc.hasRecovery();
    recoveryText.setText (rec ? proc.recoveryDescription() + " Recover them, or discard them and start empty?" : String(), dontSendNotification);
    for (auto* c : std::initializer_list<Component*> { &recoveryText, &recover, &discard }) c->setVisible (rec);
    const auto bank = proc.internalBankName();
    newSong.setTooltip (bank.isNotEmpty() ? "An empty song with the internal bank's voices (Cmd+N)" : "An empty song with starter sounds from your most recent disk (Cmd+N)");
    newSong.setTitle (bank.isNotEmpty() ? "New song with the internal bank's voices: " + bank : String ("New song"));

    recentButtons.clear();
    for (auto& path : proc.recentFiles())
    {
        const File f (path);
        const bool session = f.hasFileExtension ("evksession");
        auto* b = recentButtons.add (new TextButton (f.getFileName() + (session ? "  (session)" : "")));
        b->setTitle ("Open " + f.getFileName() + (session ? ", a session," : "") + " from " + f.getParentDirectory().getFileName());
        b->setTooltip (f.getFullPathName());
        b->setHasFocusOutline (true);
        b->onClick = [this, f] { if (onOpenFile) onOpenFile (f); };
        addAndMakeVisible (b);
    }
    recentHeading.setVisible (! recentButtons.isEmpty());
    resized();
    repaint();
}

void WelcomeView::resized()
{
    auto r = getLocalBounds().reduced (28, 24);
    r = r.withWidth (jmin (620, r.getWidth()));
    legal.setBounds (r.removeFromBottom (64));
    title.setBounds (r.removeFromTop (34));
    intro.setBounds (r.removeFromTop (44));
    r.removeFromTop (10);
    {
        auto row = r.removeFromTop (32);
        openDisk.setBounds (row.removeFromLeft (140));
        row.removeFromLeft (10);
        openSession.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (10);
        newSong.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (10);
        generate.setBounds (row.removeFromLeft (160));
    }
    r.removeFromTop (18);
    recoveryBox = {};
    if (proc.hasRecovery())
    {
        recoveryBox = r.removeFromTop (100);
        auto b = recoveryBox.reduced (14, 10);
        recoveryText.setBounds (b.removeFromTop (44));
        b.removeFromTop (6);
        recover.setBounds (b.removeFromLeft (140).withHeight (30));
        b.removeFromLeft (10);
        discard.setBounds (b.removeFromLeft (100).withHeight (30));
        r.removeFromTop (18);
    }
    recentHeading.setBounds (r.removeFromTop (22));
    for (auto* b : recentButtons)
    {
        b->setBounds (r.removeFromTop (28).withWidth (jmin (420, r.getWidth())));
        r.removeFromTop (4);
    }
}

void WelcomeView::paint (Graphics& g)
{
    g.fillAll (ui::panel);
    if (! recoveryBox.isEmpty())
    {
        g.setColour (ui::signal.withAlpha (0.12f));
        g.fillRoundedRectangle (recoveryBox.toFloat(), 8.0f);
        g.setColour (ui::signal);
        g.drawRoundedRectangle (recoveryBox.toFloat().reduced (0.5f), 8.0f, 1.0f);
    }
}
