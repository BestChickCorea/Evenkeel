// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the Perform tab's panel: the pieces you put together (core/PerformRig.h) on an 8-column grid. Add a
// piece (a control, a mover or a scene bank), drag it by its name to move it, and right-click it for its links (what
// it moves, and over what range), Learn (the next control you move gets linked), its settings, its size, renaming
// and deleting. Controls are played with the mouse or keys; movers show what they're doing as the song plays; a scene
// bank stores the panel (right-click a scene, or Shift-click) and goes back to it (click), gliding if you like.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"

namespace panelui { class PieceView; }

class RigPanel : public juce::Component, private juce::Timer
{
public:
    explicit RigPanel (EvenkeelProcessor& p);
    ~RigPanel() override;
    void refresh();                              // the panel changed (pieces added, moved, linked)
    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    // what a link's target is called ("FX 1 return", "Piece 3 Wobble: depth" ...)
    static juce::String targetName (const EvenkeelProcessor& p, const std::string& target);
    // a menu of everything a piece can move; `chosen` gets the target picked
    static void targetMenu (EvenkeelProcessor& p, int pieceId, juce::Component* near, std::function<void (const std::string&)> chosen);
    void openLinks (int pieceId, juce::Component* near);
    void openSettings (int pieceId, juce::Component* near);
    void pieceMenu (int pieceId, juce::Component* near);
    void movePiece (int pieceId, int col, int row);
    juce::Rectangle<int> cellBounds (int col, int row, int w, int h) const;
    juce::Point<int> cellAt (juce::Point<int> p) const;
    void tick() { timerCallback(); }
    int cellW() const { return cw; }
    int cellH() const { return ch; }
    EvenkeelProcessor& proc;
private:
    void timerCallback() override;
    juce::TextButton add { "Add a piece..." };
    juce::Label help, learnLine;
    juce::OwnedArray<panelui::PieceView> views;
    int seenSerial = -1;
    int cw = 100, ch = 100, top = 40;
};
