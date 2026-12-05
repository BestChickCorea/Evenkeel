// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the "Voice" view: display, scope, signal-flow diagram and operator cards.
// Every custom-drawn view exposes a text equivalent to screen readers (title + description).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "ParamControls.h"
#include <functional>
#include <vector>

namespace evk_ui
{
    juce::String freqLabel (const evk::Operator& o);
    juce::String describeOperator (const evk::Operator& o, bool carrier);   // one sentence for screen readers
    juce::String describeRouting (const evk::FmElement& e);                 // the whole signal flow in words
    juce::String controllerName (int assign);                                // "Mod wheel (CC 1)", "Aftertouch", ...
}

// Lays editable controls out in a grid; returns the height used.
int layoutControlGrid (const std::vector<ParamControl*>& controls, juce::Rectangle<int> area);
int controlGridHeight (const std::vector<ParamControl*>& controls, int width);

class LcdView : public juce::Component
{
public:
    LcdView();
    void set (juce::String l1, juce::String l2);
    const juce::String& secondLine() const { return line2; }
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
private:
    juce::String line1 { "No disk loaded" }, line2 { "Load a disk file (.T01 ... .T05)" };
};

class ScopeView : public juce::Component
{
public:
    explicit ScopeView (EvenkeelProcessor& p) : proc (p) { setAccessible (false); }   // decorative
    void paint (juce::Graphics&) override;
    bool frozen = false;          // reduce-motion: draw a flat line
private:
    EvenkeelProcessor& proc;
};

class FlowView : public juce::Component
{
public:
    FlowView();
    void setElement (const evk::Element* e);
    void setMeters (const std::array<float, 6>& m) { meters = m; repaint(); }
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
private:
    const evk::Element* element = nullptr;
    evk::Routing routing;
    std::array<float, 6> meters {};
};

// The signal flow strip: pinned above the Voice and Edit tabs' content (it moves between them, like the voice list),
// so the wiring stays in view while you edit. The element tabs pick the element both tabs show; for an FM element the
// diagram follows, for a sample element or a drum set one line says what plays. The diagram can be hidden.
class SignalStrip : public juce::Component
{
public:
    SignalStrip();
    juce::OwnedArray<juce::TextButton> elementTabs;
    juce::Label note;                             // one short line: "Algorithm 42", "Sample element 2: P026 Strings"
    ui::InfoButton info;                          // the full description (hover / click)
    juce::TextButton toggle;
    FlowView flow;
    std::function<void()> onToggle;
    void setDiagramShown (bool shown);
    bool diagramShown() const { return shown; }
    void setFm (bool fm);                         // an FM element is showing (the diagram applies)
    int preferredHeight (int width) const;
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    bool shown = true, isFm = false;
    int noteLines (int width) const;
    static constexpr int headH = 30, pad = 10;
};

class OpCard : public juce::Component
{
public:
    OpCard();
    void set (const evk::Operator* o, bool carrier);
    void setMeter (float m) { if (std::abs (m - meter) > 0.002f) { meter = m; repaint(); } }
    void paint (juce::Graphics&) override;
    void resized() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    void setControls (std::vector<ParamControl*> c);
    int preferredHeight (int width) const;
private:
    static constexpr int prefix = 96, textRows = 7;
    std::vector<ParamControl*> controls;
    int controlsHeight = 0;
    const evk::Operator* op = nullptr;
    bool isCarrier = false;
    float meter = 0.0f;
};

// A small titled card: a picture plus label/value rows. Read as one sentence by screen readers.
class InfoCard : public juce::Component
{
public:
    using Painter = std::function<void (juce::Graphics&, juce::Rectangle<float>)>;
    InfoCard() { setTitle ("Card"); }
    void set (juce::String title, juce::String tag, std::vector<std::pair<juce::String, juce::String>> rows, Painter picture, bool active);
    void paint (juce::Graphics&) override;
    void resized() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    void setControls (std::vector<ParamControl*> c);
    int preferredHeight (int width) const;
private:
    static constexpr int prefix = 86;
    std::vector<ParamControl*> controls;
    int controlsHeight = 0;
    juce::String heading, tagText;
    std::vector<std::pair<juce::String, juce::String>> items;
    Painter pic;
    bool on = false;
};

// Everything in the Voice tab. Lives inside a Viewport so a short screen scrolls instead of clipping.
class VoicePanel : public juce::Component
{
public:
    explicit VoicePanel (EvenkeelProcessor& p);
    int layoutFor (int width);                    // positions children, returns the height needed
    void paint (juce::Graphics&) override;
    void resized() override { layoutFor (getWidth()); }

    LcdView lcd;
    ScopeView scopeView;
    std::array<OpCard, 6> cards;                 // OP6 .. OP1
    std::array<InfoCard, 4> modCards;            // controllers, main LFO, sub LFO, pitch EG (they act on the operators)
    std::array<InfoCard, 2> filterCards;         // filter 1, filter 2 (after the operators)
    InfoCard outCard;                            // element pans, output groups and the effect chain (after the filters)
    void showOutput (const evk::Voice* v, const evk::DiskImage* d);
    // fills modCards and filterCards (e == nullptr hides them)
    void showModulation (const evk::FmElement* e, const evk::Voice* v);
    std::vector<std::unique_ptr<ParamControl>> paramControls;   // the editable core controls, placed on the cards
    void refreshControls();                                    // after voice / element / learn changes
    void setControlStyle (bool sliders);
private:
    bool drumOutput = false;                     // the output card is a drum set's (pans are per key)
    ui::InfoButton modInfo, opsInfo, filterInfo, outInfo;   // what each section is (hover / click)
    void placeInfo (ui::InfoButton& b, juce::Rectangle<int> heading, const juce::String& title, bool show);
    juce::Rectangle<int> modHeading, opsHeading, filterHeading, outHeading;
};
