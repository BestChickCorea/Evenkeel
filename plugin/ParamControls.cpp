// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ParamControls.h"
#include "LiveControls.h"

using namespace juce;

static String shortName (const evk::ParamDef& d) { return String (d.label); }   // the card or section says which operator

ParamControl::ParamControl (EvenkeelProcessor& p, int i, int width)
    : proc (p), index (i), def (evk::allParams()[(size_t) i]), isChoice (def.show == evk::ParamDef::Show::Choice)
{
    boxWidth = width;
    name.setText (shortName (def), dontSendNotification);
    name.setFont (ui::sans (11.0f, true));
    name.setJustificationType (Justification::centred);
    name.setInterceptsMouseClicks (false, false);
    name.setAccessible (false);                   // the control itself carries the full name
    addAndMakeVisible (name);

    const auto id = EvenkeelProcessor::paramId (def);
    if (isChoice)
    {
        for (int c = 0; c < (int) def.choices.size(); ++c) menu.addItem (def.choices[(size_t) c], c + 1);
        comboAttach = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, id, menu);
        menu.setTitle (def.name);
        menu.setHasFocusOutline (true);
        addAndMakeVisible (menu);
    }
    else
    {
        knob.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        knob.getProperties().set ("evkOwnStyle", true);          // setStyle() switches it (ui::styleKnobs leaves it alone)
        knob.setTextBoxStyle (Slider::TextBoxBelow, true, boxWidth, 16);
        knob.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
        knob.setMouseDragSensitivity (220);
        knob.setVelocityModeParameters (1.0, 1, 0.0, true, ModifierKeys::shiftModifier);   // Shift-drag = fine
        sliderAttach = live::attach (proc.params, id, knob);
        knob.setTitle (def.name);
        knob.setWantsKeyboardFocus (true);        // JUCE sliders don't take focus by default: Tab must reach every knob
        knob.setHasFocusOutline (true);
        addAndMakeVisible (knob);
    }
    refreshFromVoice();
}

ParamControl::~ParamControl() = default;

void ParamControl::setStyle (bool sliders)
{
    sliderStyle = sliders;
    if (! isChoice)
    {
        knob.setSliderStyle (sliders ? Slider::LinearBar : Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle (sliders ? Slider::TextBoxLeft : Slider::TextBoxBelow, true, sliders ? jmin (boxWidth, 88) : boxWidth, 16);
    }
    resized();
}

void ParamControl::updateName()
{
    const int cc = proc.ccForParam (index);
    const String learnText = proc.learningParam() == index ? " (move a controller...)" : (cc >= 0 ? " (CC " + String (cc) + ")" : String());
    name.setText (proc.labelFor (index) + (cc >= 0 ? String::fromUTF8 (" \xc2\xb7 ") + String (cc) : String()), dontSendNotification);
    const String fullName = proc.nameFor (index);
    knob.setTitle (fullName);
    menu.setTitle (fullName);
    const String help = fullName + learnText
                      + ". Drag or use arrow keys; double-click resets to the disk value; right-click or Shift+F10 for MIDI learn.";
    knob.setTooltip (help);
    menu.setTooltip (help);
    knob.setHelpText (help);
    menu.setHelpText (help);
}

void ParamControl::refreshFromVoice()
{
    if (isChoice && (def.id == "sWave" || def.id == "dWave"))   // the wave menu lists card waves when the source is a card
    {
        int src = 0;
        const int si = evk::findParam (def.id == "sWave" ? "sSource" : "dSource");
        const auto* disk = proc.getEditDisk();
        const bool card = si >= 0 && disk && proc.getEditIndex() >= 0
                          && evk::getParam (*disk, proc.getEditIndex(), proc.getEditElement(), evk::allParams()[(size_t) si], src) && src == 1;
        if (card != cardNames)
        {
            cardNames = card;
            const int id = menu.getSelectedId();
            for (int c = 0; c < menu.getNumItems(); ++c)
                menu.changeItemText (c + 1, card ? "Card " + String (c + 1) : String (def.choices[(size_t) c]));
            menu.setSelectedId (0, dontSendNotification);       // re-select so the shown text follows the new names
            menu.setSelectedId (id, dontSendNotification);
        }
    }
    int orig = 0;
    if (! isChoice && proc.originalValue (index, orig))
        knob.setDoubleClickReturnValue (true, (double) orig);
    if (! isChoice && def.fx >= 0)                // an effect parameter's useful range depends on the effect type
        knob.setRange ((double) def.min, (double) jmax (def.min + 1, proc.maxFor (index)), 1.0);
    if (! isChoice) knob.updateText();            // e.g. Coarse reads in Hz once the operator is in fixed mode
    if (def.fx >= 0)                               // this effect type doesn't use it: disabled, and looks it
    {
        const bool used = proc.labelFor (index) != "(not used)";
        knob.setEnabled (used);
        setAlpha (used ? 1.0f : 0.4f);
    }
    updateName();
    repaint();
}

bool ParamControl::wantsWide() const
{
    if (! isChoice) return false;
    for (auto& c : def.choices) if (c.size() > 5) return true;
    return def.fx >= 0 || def.show == evk::ParamDef::Show::Controller;
}

void ParamControl::resized()
{
    auto r = getLocalBounds();
    r.removeFromBottom (8);                      // breathing room before the next row's labels
    name.setBounds (r.removeFromTop (14));
    if (isChoice) menu.setBounds (r.withSizeKeepingCentre (r.getWidth(), 24));
    else if (sliderStyle) knob.setBounds (r.withSizeKeepingCentre (r.getWidth(), 24));
    else knob.setBounds (r);
}

void ParamControl::paint (Graphics& g)
{
    // a small dot marks a value that differs from the disk
    int orig = 0;
    if (proc.originalValue (index, orig))
    {
        int now = 0;
        if (auto* p = proc.params.getParameter (EvenkeelProcessor::paramId (def)))
            now = (int) std::round (p->convertFrom0to1 (p->getValue())) + (isChoice ? def.min : 0);
        if (now != orig)
        {
            g.setColour (ui::signal);
            g.fillEllipse (2.0f, 3.0f, 6.0f, 6.0f);
        }
    }
}

void ParamControl::mouseDown (const MouseEvent& e) { if (e.mods.isPopupMenu()) showMenu(); }

void ParamControl::Knob::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { owner.showMenu(); return; }
    // the knob you touch is the one the arrow keys then change (and the one a screen reader reports)
    if (getWantsKeyboardFocus() && ! hasKeyboardFocus (true)) grabKeyboardFocus();
    Slider::mouseDown (e);
}

bool ParamControl::Knob::keyPressed (const KeyPress& k)
{
    if ((k.isKeyCode (KeyPress::F10Key) && k.getModifiers().isShiftDown())) { owner.showMenu(); return true; }
    if (k.isKeyCode (KeyPress::homeKey)) { setValue (getMinimum(), sendNotificationSync); return true; }
    if (k.isKeyCode (KeyPress::endKey))  { setValue (getMaximum(), sendNotificationSync); return true; }
    const bool up = k.isKeyCode (KeyPress::upKey) || k.isKeyCode (KeyPress::rightKey);
    const bool down = k.isKeyCode (KeyPress::downKey) || k.isKeyCode (KeyPress::leftKey);
    if (up || down)
    {
        const double step = k.getModifiers().isShiftDown() ? 10.0 : 1.0;
        setValue (jlimit (getMinimum(), getMaximum(), getValue() + (up ? step : -step)), sendNotificationSync);
        return true;
    }
    return Slider::keyPressed (k);
}

void ParamControl::Menu::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { owner.showMenu(); return; }
    ComboBox::mouseDown (e);
}

bool ParamControl::Menu::keyPressed (const KeyPress& k)
{
    if (k.isKeyCode (KeyPress::F10Key) && k.getModifiers().isShiftDown()) { owner.showMenu(); return true; }
    return ComboBox::keyPressed (k);
}

bool ParamControl::keyPressed (const KeyPress& k)
{
    if (k.isKeyCode (KeyPress::F10Key) && k.getModifiers().isShiftDown()) { showMenu(); return true; }
    return false;
}

void ParamControl::showMenu()
{
    PopupMenu m;
    const int cc = proc.ccForParam (index);
    m.addSectionHeader (def.name);
    m.addItem (1, proc.learningParam() == index ? "Cancel MIDI learn" : "Learn MIDI controller (then move a knob or slider)");
    if (cc >= 0) m.addItem (2, "Forget controller CC " + String (cc));
    int orig = 0;
    if (proc.originalValue (index, orig))
        m.addItem (3, "Reset to the disk value (" + String (evk::formatParam (def, orig)) + ")");
    Component* target = isChoice ? static_cast<Component*> (&menu) : static_cast<Component*> (&knob);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target), [this, orig] (int r)
    {
        if (r == 1)
        {
            if (proc.learningParam() == index) proc.cancelLearn();
            else
            {
                proc.startLearn (index);
                AccessibilityHandler::postAnnouncement ("Move a controller on your MIDI keyboard to link it to " + String (def.name),
                                                        AccessibilityHandler::AnnouncementPriority::high);
            }
        }
        else if (r == 2) proc.forgetLearn (index);
        else if (r == 3)
        {
            if (auto* p = proc.params.getParameter (EvenkeelProcessor::paramId (def)))
                p->setValueNotifyingHost (p->convertTo0to1 ((float) (isChoice ? orig - def.min : orig)));
        }
        updateName();
    });
}
