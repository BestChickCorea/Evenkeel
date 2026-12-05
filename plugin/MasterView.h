// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the master: what goes out, and the last steps on the way. Left and right meters (peak, falling back,
// with a hold line; RMS inside it; a clip light that stays lit until you click it), the numbers (peak, true peak, RMS,
// loudness now, over 3 s, integrated over the song and its range, as EBU R128 measures them, and how far from a target),
// correlation and a mono switch, the master volume, then the chain: EQ (with its curve), compressor, saturation, stereo
// width with the bass kept in mono, and a brickwall limiter (true peak if you like); and a reference song to A/B with,
// loudness matched. The Mixer tab has the whole strip; the top bar has a small stereo meter so the level is always in sight.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// Left and right level meters: vertical (the strip) or horizontal (the top bar).
class StereoMeter : public juce::Component, public juce::SettableTooltipClient
{
public:
    StereoMeter (EvenkeelProcessor& p, bool vertical);
    void tick();                                  // ~30 Hz
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;     // clears the clip lights
    std::function<void()> onClick;                // (the top bar's: go to the Mixer)
    static float dbToPos (float db);              // -60..+3 dB along the meter, 0..1
private:
    EvenkeelProcessor& proc;
    bool vertical;
    float peak[2] {}, rms[2] {}, hold[2] {};
    double holdAt[2] {};
    int seenOvers[2] {};
    bool clip[2] {};
};

// The EQ's curve, drawn from its settings (20 Hz - 20 kHz, +-12 dB).
class EqCurve : public juce::Component
{
public:
    explicit EqCurve (EvenkeelProcessor& p) : proc (p) { setTitle ("Master EQ curve"); }
    void paint (juce::Graphics&) override;
    void refresh();                               // when a setting moved
private:
    EvenkeelProcessor& proc;
    std::array<float, 12> seen {};
};

class MasterStrip : public juce::Component, private juce::Timer
{
public:
    explicit MasterStrip (EvenkeelProcessor& p);
    ~MasterStrip() override;
    void resized() override;
    void paint (juce::Graphics&) override;
    void tick() { update(); }
    int preferredHeight() const { return layout (getWidth() > 0 ? getWidth() : 330, false); }
private:
    void timerCallback() override;
    void update();
    int layout (int width, bool place) const;     // places everything (or only measures); the height it needs
    EvenkeelProcessor& proc;
    StereoMeter meter;
    EqCurve curve;
    juce::Label title, readout, compL, limL, volL, corrL, refName, refInfo, satH, stH, refH;
    juce::Slider volume { juce::Slider::LinearVertical, juce::Slider::TextBoxBelow };
    juce::ToggleButton eqOn { "EQ" }, compOn { "Compressor" }, satOn { "Saturation" }, limOn { "Limiter" }, truePeak { "True peak" },
                       matchRef { "Match loudness" };
    juce::TextButton mono { "Mono" }, resetLoud { "Reset" }, loadRef { "Load a reference..." }, hearMine { "A: the mix" }, hearRef { "B: the reference" };
    juce::ComboBox target, lowCut, satType, bassMono;
    struct Knob { juce::Slider s { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow }; juce::Label l; std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> a; };
    juce::OwnedArray<Knob> eqKnobs, compKnobs, satKnobs, stKnobs, limKnobs;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> eqA, compA, satA, limA, tpA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> targetA, cutA, satTypeA, bassMonoA;
    std::unique_ptr<juce::FileChooser> chooser;
    float compGr = 0, limGr = 0, corr = 1;
    juce::Rectangle<int> compGrArea, limGrArea, corrArea, eqBox, compBox, satBox, stBox, limBox, refBox;
    void addKnob (juce::OwnedArray<Knob>& to, const juce::String& id, const juce::String& name, const juce::String& section);
    void showRef();
};
