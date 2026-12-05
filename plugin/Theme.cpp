// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Theme.h"

using namespace juce;

namespace ui
{
static bool highContrast = false;
static int accent = 0;

namespace
{
    struct Accent { const char* name; uint32 normal, contrast; };
    const Accent accents[] = {
        { "Amber",    0xfff2a64e, 0xffffc400 },
        { "Teal",     0xff4fd1c5, 0xff00f0d8 },
        { "Blue",     0xff5aa9ff, 0xff59c8ff },
        { "Violet",   0xffa894ff, 0xffd2c4ff },
        { "Rose",     0xfff27aa6, 0xffff8fc0 },
        { "Lime",     0xffa6d35a, 0xffc6ff4d },
        { "Red",      0xffef6a5a, 0xffff6b6b },
        { "Silver",   0xffd5dbe3, 0xffffffff },
    };
}

StringArray accentNames() { StringArray a; for (auto& x : accents) a.add (x.name); return a; }
int getAccent() { return accent; }
void setAccent (int index) { accent = jlimit (0, (int) std::size (accents) - 1, index); setHighContrast (highContrast); }

// ---------------------------------------------------------------- skins
namespace
{
    Skin make (const char* name, uint32 chassis, uint32 panel, uint32 panel2, uint32 line, uint32 ink, uint32 muted, uint32 lcdBg, uint32 lcdInk,
               uint32 signal, uint32 fb, uint32 reg, uint32 acc, uint32 focus, bool followsAccent, bool hardware)
    {
        Skin k;
        k.name = name; k.author = "Evenkeel";
        k.chassis = Colour (chassis); k.panel = Colour (panel); k.panel2 = Colour (panel2); k.line = Colour (line);
        k.ink = Colour (ink); k.muted = Colour (muted); k.lcdBg = Colour (lcdBg); k.lcdInk = Colour (lcdInk);
        k.signal = Colour (signal); k.fb = Colour (fb); k.reg = Colour (reg); k.acc = Colour (acc); k.focus = Colour (focus);
        k.followsAccent = followsAccent; k.hardwareKnobs = hardware;
        return k;
    }
    Skin& current() { static Skin s = builtInSkins().front(); return s; }
}

const std::vector<Skin>& builtInSkins()
{
    static const std::vector<Skin> skins = []
    {
        std::vector<Skin> v {
            // graphite panel, amber signal: the look Evenkeel has had (it follows the accent colour)
            make ("Evenkeel", 0xff171b21, 0xff1f252d, 0xff272e38, 0xff4a5462, 0xffe7eaef, 0xffa3adba, 0xffbfcb8c, 0xff1d2810,
                  0xfff2a64e, 0xffef7a6c, 0xff6db3da, 0xffb79cf0, 0xffffd27a, true, false),
            // charcoal hardware with a green backlit display, in the spirit of the original synth (no maker's marks)
            make ("Backlit green", 0xff1a1c1d, 0xff25282a, 0xff2f3335, 0xff575c5f, 0xffe8ebe4, 0xffb0b7ae, 0xffa8d064, 0xff102208,
                  0xff9fd36a, 0xffe88a6a, 0xff7fbfd8, 0xffc3a8f0, 0xffe8f2a0, false, true),
            // warm brown-black with an amber glow on a dark display
            make ("Amber glow", 0xff15110d, 0xff1e1914, 0xff28211a, 0xff55493c, 0xfff3e6d2, 0xffc8b398, 0xff1c1208, 0xffffb347,
                  0xffffa733, 0xffff7a5c, 0xff7fb6d6, 0xffd4a8e8, 0xffffe08a, false, false),
            // light: warm paper, ink-dark text, burnt orange
            make ("Paper", 0xffe4ded2, 0xfff4f1ea, 0xffe9e4d9, 0xffaaa292, 0xff23201b, 0xff55503f, 0xffd5ddc2, 0xff1d2410,
                  0xffc0521a, 0xffb23a2e, 0xff2a6f9e, 0xff6b4fb3, 0xff1f6fd1, false, false),
            // dimmed for a dark room: low glare, still readable
            make ("Night", 0xff0b0c0e, 0xff111317, 0xff171a1f, 0xff3a404a, 0xffbcc1ca, 0xff949ba6, 0xff2a2f22, 0xffa9ba82,
                  0xffb57d3c, 0xffa85d55, 0xff54849f, 0xff8473ad, 0xffd0a85e, false, false),
        };
        v[4].keys = Colour (0xffa9aeb6);                  // Night: dimmed keys too
        v[2].keys = Colour (0xfff1e4cf);                  // Amber: warm keys
        for (size_t i = 0; i < v.size(); ++i) { v[i].id = "builtin:" + String ((int) i); makeReadable (v[i]); }
        return v;
    }();
    return skins;
}

const Skin& getSkin() { return current(); }
void setSkin (const Skin& k) { current() = k; }

float contrastRatio (Colour a, Colour b)
{
    auto lum = [] (Colour c)
    {
        auto ch = [] (float v) { return v <= 0.03928f ? v / 12.92f : std::pow ((v + 0.055f) / 1.055f, 2.4f); };
        return 0.2126f * ch (c.getFloatRed()) + 0.7152f * ch (c.getFloatGreen()) + 0.0722f * ch (c.getFloatBlue());
    };
    const float x = lum (a), y = lum (b);
    return (jmax (x, y) + 0.05f) / (jmin (x, y) + 0.05f);
}

void makeReadable (Skin& k)
{
    // move a colour towards white or black (whichever reads better on these grounds) until it reaches the ratio
    auto fix = [&] (Colour& c, std::initializer_list<Colour> grounds, float need, const char* what)
    {
        auto worst = [&] (Colour x) { float m = 100; for (auto g : grounds) m = jmin (m, contrastRatio (x, g)); return m; };
        if (worst (c) >= need) return;
        float avg = 0; for (auto g : grounds) avg += g.getPerceivedBrightness(); avg /= (float) grounds.size();
        const Colour target = avg < 0.5f ? Colours::white : Colours::black;
        const Colour was = c;
        for (int i = 1; i <= 20 && worst (c) < need; ++i) c = was.interpolatedWith (target, (float) i / 20.0f);
        k.fixes.add (String (what) + (avg < 0.5f ? " made lighter" : " made darker") + " to read on the panels ("
                     + String (worst (was), 1) + ":1 was too low)");
    };
    fix (k.ink, { k.chassis, k.panel, k.panel2 }, 4.5f, "Text");
    fix (k.muted, { k.chassis, k.panel, k.panel2 }, 4.5f, "Quieter text");
    fix (k.lcdInk, { k.lcdBg }, 4.5f, "The LCD's characters");
    fix (k.signal, { k.panel, k.panel2 }, 3.0f, "The signal colour");
    fix (k.focus, { k.panel, k.panel2 }, 3.0f, "The focus ring");
    fix (k.line, { k.panel }, 1.5f, "Lines");
}

static Colour parseColour (const var& v, Colour fallback)
{
    String t = v.toString().trim();
    if (t.startsWithChar ('#')) t = t.substring (1);
    if (t.length() == 6) return Colour ((uint32) (0xff000000u | (uint32) t.getHexValue32()));
    if (t.length() == 8) return Colour ((uint32) t.getHexValue64());
    return fallback;
}

bool loadSkin (const File& from, Skin& out, String& error)
{
    // the skin's text and images: from a folder, a zip, or a lone .json
    String json;
    std::function<Image (const String&)> image = [] (const String&) { return Image(); };
    std::unique_ptr<ZipFile> zip;
    File folder;
    if (from.isDirectory()) { folder = from; json = from.getChildFile ("skin.json").loadFileAsString(); }
    else if (from.hasFileExtension ("zip"))
    {
        zip = std::make_unique<ZipFile> (from);
        int idx = -1;
        for (int i = 0; i < zip->getNumEntries(); ++i) if (zip->getEntry (i)->filename.endsWithIgnoreCase ("skin.json")) { idx = i; break; }
        if (idx < 0) { error = from.getFileName() + " has no skin.json in it."; return false; }
        const String base = zip->getEntry (idx)->filename.upToLastOccurrenceOf ("/", true, false);
        if (auto in = std::unique_ptr<InputStream> (zip->createStreamForEntry (idx))) json = in->readEntireStreamAsString();
        auto* z = zip.get();
        image = [z, base] (const String& name) -> Image
        {
            const int i = z->getIndexOfFileName (base + name);
            if (i < 0) return {};
            std::unique_ptr<InputStream> in (z->createStreamForEntry (i));
            return in != nullptr ? ImageFileFormat::loadFrom (*in) : Image();
        };
    }
    else json = from.loadFileAsString();
    if (folder != File()) image = [folder] (const String& name) { return name.isEmpty() ? Image() : ImageFileFormat::loadFrom (folder.getChildFile (name)); };
    const var v = JSON::parse (json);
    if (! v.isObject()) { error = "The skin's settings (skin.json) couldn't be read: is it JSON?"; return false; }
    Skin k = builtInSkins().front();
    k.fixes.clear();
    k.name = v.getProperty ("name", from.getFileNameWithoutExtension()).toString().substring (0, 40);
    k.author = v.getProperty ("author", "").toString().substring (0, 60);
    k.id = from.getFileNameWithoutExtension();
    const var c = v.getProperty ("colours", var());
    if (c.isObject())
    {
        const std::pair<const char*, Colour*> fields[] = { { "chassis", &k.chassis }, { "panel", &k.panel }, { "panel2", &k.panel2 }, { "line", &k.line },
                                                           { "text", &k.ink }, { "quietText", &k.muted }, { "lcd", &k.lcdBg }, { "lcdText", &k.lcdInk },
                                                           { "signal", &k.signal }, { "feedback", &k.fb }, { "register", &k.reg }, { "accent2", &k.acc },
                                                           { "focus", &k.focus }, { "keys", &k.keys } };
        for (auto& [key, dst] : fields) if (c.hasProperty (key)) *dst = parseColour (c.getProperty (key, var()), *dst);
        k.followsAccent = ! c.hasProperty ("signal");
    }
    if (v.getProperty ("accent", "").toString() == "yours") k.followsAccent = true;
    const var f = v.getProperty ("fonts", var());
    if (f.isObject()) { k.sansFont = f.getProperty ("sans", "").toString(); k.monoFont = f.getProperty ("mono", "").toString(); }
    k.hardwareKnobs = v.getProperty ("knobs", "fine").toString() == "hardware";
    k.topImage = image (v.getProperty ("topImage", "").toString());
    k.lcdImage = image (v.getProperty ("lcdImage", "").toString());
    makeReadable (k);
    out = k;
    return true;
}

String skinJson (const Skin& k)
{
    auto hex = [] (Colour c) { return "#" + c.toDisplayString (false); };
    DynamicObject::Ptr colours = new DynamicObject();
    const std::pair<const char*, Colour> fields[] = { { "chassis", k.chassis }, { "panel", k.panel }, { "panel2", k.panel2 }, { "line", k.line },
                                                      { "text", k.ink }, { "quietText", k.muted }, { "lcd", k.lcdBg }, { "lcdText", k.lcdInk },
                                                      { "signal", k.signal }, { "feedback", k.fb }, { "register", k.reg }, { "accent2", k.acc },
                                                      { "focus", k.focus }, { "keys", k.keys } };
    for (auto& [key, col] : fields) colours->setProperty (key, hex (col));
    DynamicObject::Ptr fonts = new DynamicObject();
    fonts->setProperty ("sans", k.sansFont); fonts->setProperty ("mono", k.monoFont);
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("name", k.name); o->setProperty ("author", k.author);
    o->setProperty ("colours", var (colours.get()));
    if (k.followsAccent) o->setProperty ("accent", "yours");
    o->setProperty ("fonts", var (fonts.get()));
    o->setProperty ("knobs", k.hardwareKnobs ? "hardware" : "fine");
    o->setProperty ("topImage", ""); o->setProperty ("lcdImage", "");
    return JSON::toString (var (o.get()), false);
}

static struct Init { Init() { setHighContrast (false); } } init;

void setHighContrast (bool on)
{
    highContrast = on;
    if (! on)
    {
        // the skin's palette (Evenkeel's own by default: graphite panel, amber signal); its text reads at 4.5:1 or more
        const auto& k = current();
        chassis = k.chassis; panel = k.panel; panel2 = k.panel2; line = k.line;
        ink = k.ink; muted = k.muted;
        lcdBg = k.lcdBg; lcdInk = k.lcdInk;
        signal = k.signal; fb = k.fb; reg = k.reg; acc = k.acc;
        focus = k.focus;
        if (k.followsAccent) signal = Colour (accents[accent].normal);
    }
    else
    {
        // high contrast: black ground, white text, saturated accents, bright focus ring
        chassis = Colour (0xff000000); panel = Colour (0xff000000); panel2 = Colour (0xff101010); line = Colour (0xffbdbdbd);
        ink = Colour (0xffffffff); muted = Colour (0xffe6e6e6);
        lcdBg = Colour (0xffffffff); lcdInk = Colour (0xff000000);
        signal = Colour (0xffffc400); fb = Colour (0xffff7b7b); reg = Colour (0xff59d0ff); acc = Colour (0xffe2b8ff);
        focus = Colour (0xff00e5ff);
        signal = Colour (accents[accent].contrast);
    }
}

bool isHighContrast() { return highContrast; }

bool liveSweep (Slider& s, float& lo, float& hi, float& own)
{
    const auto& pr = s.getProperties();
    if (! pr.contains ("evkLive")) return false;
    lo = 1.0f; hi = 0.0f;
    if (const auto* t = pr["evkTrail"].getArray())
        for (const auto& x : *t) { lo = jmin (lo, (float) x); hi = jmax (hi, (float) x); }
    if (lo > hi) lo = hi = (float) s.valueToProportionOfLength (s.getValue());
    own = jlimit (0.0f, 1.0f, (float) (double) pr["evkOwn"]);
    return true;
}

void drawLiveBar (Graphics& g, int x, int y, int w, int h, Slider& s)
{
    float lo, hi, own;
    if (! liveSweep (s, lo, hi, own)) return;
    const auto st = s.getSliderStyle();
    const bool vertical = st == Slider::LinearVertical || st == Slider::LinearBarVertical;
    const bool bar = st == Slider::LinearBar || st == Slider::LinearBarVertical;
    auto r = Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
    const auto fill = s.findColour (bar ? Slider::trackColourId : Slider::thumbColourId);
    // the sweep: across the whole bar, or a band along a slider's track
    const float thick = bar ? (vertical ? r.getWidth() : r.getHeight()) : 8.0f;
    Rectangle<float> band = vertical ? Rectangle<float> (r.getCentreX() - thick / 2, r.getBottom() - hi * r.getHeight(), thick, jmax (2.0f, (hi - lo) * r.getHeight()))
                                     : Rectangle<float> (r.getX() + lo * r.getWidth(), r.getCentreY() - thick / 2, jmax (2.0f, (hi - lo) * r.getWidth()), thick);
    g.setColour (fill.withAlpha (0.30f));
    g.fillRoundedRectangle (band, bar ? 0.0f : 3.0f);
    // where you left it: a short mark in the ink colour
    g.setColour (ink.withAlpha (0.85f));
    if (vertical) { const float yy = r.getBottom() - own * r.getHeight(); g.fillRect (r.getCentreX() - thick / 2 - 2, yy - 1, thick + 4, 2.0f); }
    else { const float xx = r.getX() + own * r.getWidth(); g.fillRect (xx - 1, r.getCentreY() - thick / 2 - 2, 2.0f, thick + 4); }
}

void drawKnob (Graphics& g, Rectangle<float> area, float pos, float a0, float a1, Slider& s)
{
    const float r = jmin (area.getWidth(), area.getHeight()) * 0.5f - 1.0f;
    if (r < 4.0f) return;
    const auto c = area.getCentre();
    const float arcW = jlimit (1.8f, 3.0f, r * 0.10f);          // the value arc
    const float trackW = jlimit (1.0f, 1.6f, r * 0.05f);        // the track under it: a hairline
    const float ar = r - arcW * 0.5f;
    const bool on = s.isEnabled();
    const auto fill = s.findColour (Slider::rotarySliderFillColourId);
    const float angle = a0 + pos * (a1 - a0);

    Path track;
    track.addCentredArc (c.x, c.y, ar, ar, 0.0f, a0, a1, true);
    g.setColour (s.findColour (Slider::rotarySliderOutlineColourId));
    g.strokePath (track, PathStrokeType (trackW, PathStrokeType::curved, PathStrokeType::rounded));
    float lo = 0, hi = 0, own = 0;
    const bool moving = liveSweep (s, lo, hi, own);
    if (moving)                                     // something's moving it: the stretch it has swept lately, wide and soft
    {
        Path band;
        band.addCentredArc (c.x, c.y, ar, ar, 0.0f, a0 + lo * (a1 - a0), a0 + jmax (hi, lo + 0.01f) * (a1 - a0), true);
        g.setColour (fill.withAlpha (0.30f));
        g.strokePath (band, PathStrokeType (arcW * 2.6f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    if (pos > 0.001f)
    {
        Path value;
        value.addCentredArc (c.x, c.y, ar, ar, 0.0f, a0, angle, true);
        g.setColour (on ? fill : fill.withAlpha (0.35f));
        g.strokePath (value, PathStrokeType (arcW, PathStrokeType::curved, PathStrokeType::rounded));
    }
    if (moving)                                     // and where you left it: a short tick across the track
    {
        const float oa = a0 + own * (a1 - a0);
        const auto d = Point<float> (std::sin (oa), -std::cos (oa));
        g.setColour (ink.withAlpha (0.85f));
        g.drawLine (Line<float> (c + d * (ar - arcW * 1.8f), c + d * jmin (r, ar + arcW)), 1.6f);
    }
    if (current().hardwareKnobs && ! highContrast)
    {
        // a solid knob: a shaded cap with a ridge, and a dot in the signal colour for the pointer
        const float br = r * 0.72f;
        g.setGradientFill (ColourGradient (panel2.brighter (0.25f), c.x - br * 0.4f, c.y - br * 0.6f, chassis, c.x + br * 0.5f, c.y + br, true));
        g.fillEllipse (c.x - br, c.y - br, br * 2, br * 2);
        g.setColour (line.brighter (0.2f));
        g.drawEllipse (c.x - br, c.y - br, br * 2, br * 2, 1.2f);
        g.setColour (chassis.withAlpha (0.6f));
        g.drawEllipse (c.x - br * 0.78f, c.y - br * 0.78f, br * 1.56f, br * 1.56f, 1.0f);
        const auto dir = Point<float> (std::sin (angle), -std::cos (angle));
        const auto dot = c + dir * (br * 0.62f);
        const float dr = jlimit (1.6f, 3.2f, r * 0.11f);
        g.setColour (on ? fill : muted);
        g.fillEllipse (dot.x - dr, dot.y - dr, dr * 2, dr * 2);
        return;
    }
    // the body: a small disc with a fine edge, and a pointer from near its middle out to the arc
    const float br = r * 0.58f;
    g.setColour (panel2);
    g.fillEllipse (c.x - br, c.y - br, br * 2, br * 2);
    g.setColour (line);
    g.drawEllipse (c.x - br, c.y - br, br * 2, br * 2, 1.0f);
    const auto dir = Point<float> (std::sin (angle), -std::cos (angle));
    g.setColour (on ? ink : muted);
    g.drawLine (Line<float> (c + dir * (br * 0.25f), c + dir * (ar - arcW)), jlimit (1.2f, 2.0f, r * 0.07f));
}

Font mono (float h, bool bold)
{
    const auto& f = current().monoFont;
    return Font (FontOptions (f.isNotEmpty() && ! highContrast ? f : Font::getDefaultMonospacedFontName(), h, bold ? Font::bold : Font::plain));
}
Font sans (float h, bool bold)
{
    const auto& f = current().sansFont;
    return Font (FontOptions (f.isNotEmpty() && ! highContrast ? f : Font::getDefaultSansSerifFontName(), h, bold ? Font::bold : Font::plain));
}

void styleLookAndFeel (LookAndFeel_V4& lf)
{
    auto scheme = LookAndFeel_V4::getDarkColourScheme();
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::windowBackground, panel);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::widgetBackground, panel2);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::menuBackground, panel2);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::outline, line);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::defaultText, ink);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::defaultFill, signal.withAlpha (0.8f));
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::highlightedText, Colours::black);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::highlightedFill, signal);
    scheme.setUIColour (LookAndFeel_V4::ColourScheme::menuText, ink);
    lf.setColourScheme (scheme);

    lf.setColour (ComboBox::backgroundColourId, panel2);
    lf.setColour (ComboBox::outlineColourId, line);
    lf.setColour (ComboBox::textColourId, ink);
    lf.setColour (ComboBox::arrowColourId, ink);
    lf.setColour (ComboBox::focusedOutlineColourId, focus);
    lf.setColour (TextButton::buttonColourId, panel2);
    lf.setColour (TextButton::buttonOnColourId, signal.withAlpha (highContrast ? 1.0f : 0.45f));
    lf.setColour (TextButton::textColourOffId, ink);
    lf.setColour (TextButton::textColourOnId, highContrast ? Colours::black : ink);
    lf.setColour (ToggleButton::textColourId, ink);
    lf.setColour (ToggleButton::tickColourId, signal);
    lf.setColour (ToggleButton::tickDisabledColourId, muted);
    lf.setColour (Slider::thumbColourId, signal);
    lf.setColour (Slider::trackColourId, signal.withAlpha (0.6f));
    lf.setColour (Slider::backgroundColourId, line);
    lf.setColour (Slider::rotarySliderOutlineColourId, muted.withAlpha (0.45f));   // the knob's track must be visible
    lf.setColour (Slider::rotarySliderFillColourId, signal);
    lf.setColour (Slider::textBoxTextColourId, ink);
    lf.setColour (Slider::textBoxOutlineColourId, line);
    lf.setColour (Label::textColourId, ink);
    lf.setColour (ListBox::backgroundColourId, chassis);
    lf.setColour (ListBox::outlineColourId, Colours::transparentBlack);
    lf.setColour (ScrollBar::thumbColourId, line);
    lf.setColour (TabbedComponent::backgroundColourId, panel);
    lf.setColour (TabbedComponent::outlineColourId, line);
    lf.setColour (TabbedButtonBar::tabOutlineColourId, line);
    lf.setColour (TabbedButtonBar::frontOutlineColourId, signal);
    lf.setColour (TabbedButtonBar::tabTextColourId, muted);
    lf.setColour (TabbedButtonBar::frontTextColourId, ink);
    lf.setColour (PopupMenu::backgroundColourId, panel2);
    lf.setColour (PopupMenu::textColourId, ink);
    lf.setColour (PopupMenu::highlightedBackgroundColourId, signal);
    lf.setColour (PopupMenu::highlightedTextColourId, Colours::black);
    lf.setColour (TooltipWindow::backgroundColourId, panel2);
    lf.setColour (TooltipWindow::textColourId, ink);
    lf.setColour (TooltipWindow::outlineColourId, line);
}
} // namespace ui

namespace ui
{
InfoButton::InfoButton() : juce::Button ("About")
{
    setTitle ("More about this");
    setWantsKeyboardFocus (true);
    setHasFocusOutline (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setVisible (false);
}

void InfoButton::setInfo (const juce::String& t, const juce::String& about)
{
    text = t.trim();
    setTooltip (text);
    setDescription (text);
    setTitle (about.isNotEmpty() ? "About " + about : juce::String ("More about this"));
    setVisible (text.isNotEmpty());
}

void InfoButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto r = getLocalBounds().toFloat().withSizeKeepingCentre ((float) size - 4, (float) size - 4);
    g.setColour ((over || down ? ink : muted).withAlpha (down ? 0.9f : 1.0f));
    g.drawEllipse (r, 1.4f);
    g.setFont (sans (12.0f, true));
    g.drawText ("i", r, juce::Justification::centred);
}

juce::TextLayout wrapText (const juce::String& text, float width, juce::Colour colour)
{
    juce::AttributedString as;
    as.setWordWrap (juce::AttributedString::byWord);
    as.append (text, sans (14.0f), colour);
    juce::TextLayout tl;
    tl.createLayout (as, width);
    return tl;
}

void InfoButton::clicked()
{
    if (text.isEmpty()) return;
    struct Body : juce::Component
    {
        explicit Body (const juce::String& t) : text (t)
        {
            const auto tl = wrapText (text, tipWidth, ink);
            setSize ((int) std::ceil (tipWidth + 2 * tipPad), (int) std::ceil (tl.getHeight() + 2 * tipPad) + 2);
            setTitle ("About"); setDescription (text);
        }
        void paint (juce::Graphics& g) override
        {
            wrapText (text, tipWidth, ink).draw (g, getLocalBounds().toFloat().reduced (tipPad));
        }
        juce::String text;
    };
    juce::CallOutBox::launchAsynchronously (std::make_unique<Body> (text), getScreenBounds(), nullptr);
}

    namespace
    {
        juce::Colour roleColour (int r)
        {
            switch (r) { case 1: return signal; case 2: return fb; case 3: return reg; case 4: return acc; case 5: return focus; case 6: return ink; default: return {}; }
        }
        int roleOf (juce::Colour c)
        {
            for (int r = 1; r <= 6; ++r) if (roleColour (r) == c) return r;
            return 0;
        }
        void styleOne (juce::Slider& s, bool sliders)
        {
            auto& p = s.getProperties();
            if (p.contains ("evkOwnStyle")) return;
            if (! p.contains ("evkKnob"))
            {
                if (! s.isRotary()) return;
                p.set ("evkKnob", true);
                p.set ("evkBox", (int) s.getTextBoxPosition());
                p.set ("evkBoxW", s.getTextBoxWidth());
                p.set ("evkBoxH", s.getTextBoxHeight());
                p.set ("evkBoxRO", s.isTextBoxEditable() ? 0 : 1);
            }
            // a palette colour set on the knob: keep it the current palette's
            if (s.isColourSpecified (juce::Slider::rotarySliderFillColourId))
            {
                const auto c = s.findColour (juce::Slider::rotarySliderFillColourId);
                int role = (int) p.getWithDefault ("evkRole", 0);
                if (role == 0 || (roleColour (role) != c && roleOf (c) != 0)) { role = roleOf (c); p.set ("evkRole", role); }
                if (role != 0)
                {
                    const auto now = roleColour (role);
                    if (c != now) s.setColour (juce::Slider::rotarySliderFillColourId, now);
                    if (s.findColour (juce::Slider::trackColourId) != now.withAlpha (0.6f)) s.setColour (juce::Slider::trackColourId, now.withAlpha (0.6f));
                }
            }
            const auto want = sliders ? juce::Slider::LinearBar : juce::Slider::RotaryHorizontalVerticalDrag;
            // a bar shows its value inside it, unless it is too narrow for the text (the fill shows the amount, and
            // dragging shows the value); a knob gets its own text box back
            const bool narrow = s.getWidth() > 0 && s.getWidth() < 60;
            const auto box = sliders ? (narrow ? juce::Slider::NoTextBox : juce::Slider::TextBoxLeft)
                                     : (juce::Slider::TextEntryBoxPosition) (int) p["evkBox"];
            if (s.getSliderStyle() == want && s.getTextBoxPosition() == box) return;
            const bool restyled = s.getSliderStyle() != want;
            s.setSliderStyle (want);
            if (sliders) s.setTextBoxStyle (box, true, juce::jmax (40, (int) p["evkBoxW"]), juce::jmax (14, (int) p["evkBoxH"]));
            else s.setTextBoxStyle (box, (int) p["evkBoxRO"] != 0, (int) p["evkBoxW"], (int) p["evkBoxH"]);
            if (sliders && box == juce::Slider::NoTextBox) s.setPopupDisplayEnabled (true, true, nullptr, 1500);
            if (restyled)
                if (auto* parent = s.getParentComponent()) parent->resized();   // a layout that places bars differently
        }
        void walk (juce::Component& c, bool sliders)
        {
            if (auto* s = dynamic_cast<juce::Slider*> (&c)) { styleOne (*s, sliders); return; }
            for (auto* ch : c.getChildren()) walk (*ch, sliders);
        }
    }

    void styleKnobs (juce::Component& root, bool sliders) { walk (root, sliders); }
}
