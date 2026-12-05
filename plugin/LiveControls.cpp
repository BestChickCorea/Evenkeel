// SPDX-License-Identifier: AGPL-3.0-or-later
#include "LiveControls.h"

using namespace juce;

namespace live
{
namespace
{
constexpr int kTrail = 36;                               // about 1.2 seconds at 30 a second

void step (Slider& s, const EvenkeelProcessor& p)
{
    auto& pr = s.getProperties();
    const var& id = pr["evkParam"];
    if (id.isVoid()) return;
    auto* par = p.params.getParameter (id.toString());
    if (par == nullptr) return;
    const float v = p.liveValue (id.toString());
    if (v >= 0.0f)
    {
        const double val = par->convertFrom0to1 (jlimit (0.0f, 1.0f, v));
        if (! s.isMouseButtonDown() && std::abs (s.getValue() - val) > 1e-9) s.setValue (val, dontSendNotification);
        const float pos = (float) s.valueToProportionOfLength (jlimit (s.getMinimum(), s.getMaximum(), val));
        Array<var> trail;
        if (const auto* old = pr["evkTrail"].getArray()) trail = *old;
        trail.add (pos);
        if (p.reduceMotion) trail = { pos };              // "Reduce motion": just where it is, no sweep
        while (trail.size() > kTrail) trail.remove (0);
        pr.set ("evkTrail", trail);
        pr.set ("evkOwn", s.valueToProportionOfLength (jlimit (s.getMinimum(), s.getMaximum(), (double) par->convertFrom0to1 (par->getValue()))));
        pr.set ("evkLive", true);
        s.repaint();
    }
    else if (pr.contains ("evkLive"))                   // let go: back where you left it
    {
        pr.remove ("evkLive"); pr.remove ("evkTrail"); pr.remove ("evkOwn");
        if (! s.isMouseButtonDown()) s.setValue (par->convertFrom0to1 (par->getValue()), dontSendNotification);
        s.repaint();
    }
}

void visit (Component& c, const EvenkeelProcessor& p)
{
    if (! c.isVisible()) return;
    if (auto* s = dynamic_cast<Slider*> (&c)) step (*s, p);
    for (auto* ch : c.getChildren()) visit (*ch, p);
}
}

std::unique_ptr<SA> attach (AudioProcessorValueTreeState& state, const String& paramId, Slider& slider)
{
    slider.getProperties().set ("evkParam", paramId);
    return std::make_unique<SA> (state, paramId, slider);
}

void follow (Component& root, const EvenkeelProcessor& p)
{
    if (auto* s = dynamic_cast<Slider*> (&root)) step (*s, p);
    for (auto* ch : root.getChildren()) visit (*ch, p);       // (the window itself may not be on screen: a picture of it)
}
}
