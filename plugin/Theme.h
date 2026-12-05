// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - colours and fonts. Two palettes: standard and high contrast (switchable at runtime).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace ui
{
    // Current palette. Read these at paint time (never cache them) so a theme switch shows everywhere.
    inline juce::Colour chassis, panel, panel2, line, ink, muted;
    inline juce::Colour lcdBg, lcdInk;
    inline juce::Colour signal, fb, reg, acc, focus;

    void setHighContrast (bool on);
    bool isHighContrast();

    // ---- skins: the look as a file you can choose, share and add to ----
    // A skin sets the palette, the fonts, how knobs are drawn and, if it likes, images for the top bar and the LCD.
    // Only the look: nothing about the sound or the layout. High contrast, when on, replaces any skin's colours; the
    // accent colour applies on top of a skin that follows it.
    struct Skin
    {
        juce::String name, author, id;                 // id: "builtin:N" or the skin's folder name
        juce::Colour chassis, panel, panel2, line, ink, muted, lcdBg, lcdInk, signal, fb, reg, acc, focus;
        juce::Colour keys { 0xffffffff };             // the keyboard's white keys
        bool followsAccent = true;                      // the accent colour choice sets its signal colour
        juce::String sansFont, monoFont;                // "" = the system's
        bool hardwareKnobs = false;                     // false: fine knobs; true: solid knobs with a pointer dot
        juce::Image topImage, lcdImage;
        juce::StringArray fixes;                        // what was changed so its text reads (makeReadable)
    };
    const std::vector<Skin>& builtInSkins();
    void setSkin (const Skin& skin);                     // then setHighContrast() (or styleLookAndFeel) to apply
    const Skin& getSkin();
    // A skin from a folder or a .zip holding "skin.json" (and its images), or a .json file. False with a reason.
    bool loadSkin (const juce::File& from, Skin& out, juce::String& error);
    juce::String skinJson (const Skin& s);               // the file a skin is (images apart), to start your own from
    void makeReadable (Skin& s);                         // text >= 4.5:1 on every panel, marks >= 3:1; notes in fixes
    float contrastRatio (juce::Colour a, juce::Colour b);
    // The accent colour (knobs, selections, the keyboard's lit keys): one of a few, each with a high-contrast twin
    juce::StringArray accentNames();
    void setAccent (int index);                          // then setHighContrast() or styleLookAndFeel() to apply
    int  getAccent();
    // A knob drawn fine: a thin track, a value arc in its colour and a pointer, scaled to its size
    void drawKnob (juce::Graphics&, juce::Rectangle<float> area, float pos, float a0, float a1, juce::Slider&);
    // A control something is moving (live::follow marks it): whether it is, the stretch of its travel (0-1) it has swept
    // in the last second or so, and where you left it. drawKnob shows these; drawLiveBar adds them to a slider or bar.
    bool liveSweep (juce::Slider&, float& lo, float& hi, float& own);
    void drawLiveBar (juce::Graphics&, int x, int y, int w, int h, juce::Slider&);
    juce::Font mono (float h, bool bold = false);
    juce::Font sans (float h, bool bold = false);

    // Applies the palette to JUCE's stock widgets (combo boxes, sliders, buttons, tabs, list boxes, popups).
    void styleLookAndFeel (juce::LookAndFeel_V4& lf);

    // Every knob under root (sliders built as rotary) follows the "sliders instead of knobs" preference, and a colour set
    // on it from the palette follows a palette switch (high contrast). Cheap when nothing changed: call it often.
    // Knobs that manage their own style (ParamControl) are marked with the property "evkOwnStyle" and left alone.
    void styleKnobs (juce::Component& root, bool sliders);

    // Wrapped text for tooltips and info pop-ups: measured and drawn with the same layout, so the box always fits all of it.
    juce::TextLayout wrapText (const juce::String& text, float width, juce::Colour colour);
    constexpr float tipWidth = 380.0f, tipPad = 10.0f;

    // A small "i" in a circle that carries an explanation instead of printing it as a paragraph: hovering shows it as a
    // tooltip, clicking it (or Space / Return when it has focus) shows it in a pop-up, and screen readers read it as the
    // button's description. Hidden while it has no text.
    class InfoButton : public juce::Button
    {
    public:
        InfoButton();
        void setInfo (const juce::String& text, const juce::String& about = {});   // about: "Job 1" -> "About job 1"
        const juce::String& info() const { return text; }
        void paintButton (juce::Graphics&, bool over, bool down) override;
        void clicked() override;
        static constexpr int size = 20;
    private:
        juce::String text;
    };
}
