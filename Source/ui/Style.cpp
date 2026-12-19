#include "Style.h"

namespace stdn::style
{

void applyTheme()
{
    // The same graphite as the rest of the family.
    auto& t = st::Theme::get();
    t.style = st::Theme::Style::silk;             // smoked glass, lifted tabs, open knob outlines, sentence case
    t.displayTop  = juce::Colour (0xff26242b);
    t.displayGlow = juce::Colour (0xff3b3a43);
    t.bg0 = juce::Colour (0xff111013);
    t.bg1 = juce::Colour (0xff18171b);
    t.bg2 = juce::Colour (0xff1f1e23);
    t.bg3 = juce::Colour (0xff29282e);
    t.bg4 = juce::Colour (0xff36353c);
    t.stroke = juce::Colour (0xff36353b);
    t.strokeSoft = juce::Colour (0xff201f24);
    t.highlight = juce::Colour (0x12ffffff);
    t.glassPanel = juce::Colour (0xa8292830);
    t.text = juce::Colour (0xffeeedf1);
    t.textDim = juce::Colour (0xffa3a1aa);
    t.textFaint = juce::Colour (0xff8f8d97);
    t.spectrum = juce::Colour (0xffd9d7e0);
    t.curve = juce::Colour (0xfff4f1f8);          // the output level
    t.accent = juce::Colour (0xffe6dccd);         // warm white: knobs, threshold, the detection light
    t.accent2 = juce::Colour (0xffe6dccd);
    t.danger = juce::Colour (0xffe9857c);         // clipping and destructive states only
    t.warning = juce::Colour (0xffd8d04f);
}

juce::Colour noiseColour() { return juce::Colour (0xffa873f2); }

juce::Colour accentInk (float white) { return st::Theme::get().accent.interpolatedWith (juce::Colours::white, white); }
juce::Colour dialWell() { const auto& t = st::Theme::get(); return t.bg0.interpolatedWith (t.bg1, 0.25f); }
juce::Colour dialTick() { const auto& t = st::Theme::get(); return t.silkTick.interpolatedWith (t.bg0, 0.15f); }

void paintBackdrop (juce::Graphics& g, juce::Rectangle<float> r, float top, float bottom)
{
    const auto& t = st::Theme::get();
    const float hair = u (1.0f);
    juce::ColourGradient base (t.displayTop, 0.0f, top, t.silkWell, 0.0f, bottom, false);
    base.addColour (0.42, t.bg1);
    base.addColour (0.75, t.bg0);
    g.setGradientFill (base);
    g.fillRect (r);

    const auto strip = t.bg0.interpolatedWith (t.bg1, 0.7f);
    g.setGradientFill (juce::ColourGradient (t.bg1.interpolatedWith (t.bg2, 0.4f), 0.0f, r.getY(), strip, 0.0f, top, false));
    g.fillRect (r.withBottom (top));
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.fillRect (r.getX(), top, r.getWidth(), hair);

    g.setColour (strip);
    g.fillRect (r.withTop (bottom));
    g.setColour (juce::Colours::white.withAlpha (0.07f));
    g.fillRect (r.getX(), bottom, r.getWidth(), hair);
}

void strokeArc (juce::Graphics& g, juce::Point<float> c, float radius, float from, float to, float width)
{
    if (to < from) std::swap (from, to);
    to = juce::jmax (to, from + 0.35f / radius);
    juce::Path p;
    p.addCentredArc (c.x, c.y, radius, radius, 0.0f, from, to, true);
    g.strokePath (p, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void addRadial (juce::Path& p, juce::Point<float> c, float angle, float r0, float r1)
{
    p.startNewSubPath (c.getPointOnCircumference (r0, angle));
    p.lineTo (c.getPointOnCircumference (r1, angle));
}

void paintKnobFace (juce::Graphics& g, juce::Point<float> c, float radius, float lift)
{
    const auto& t = st::Theme::get();
    const auto light = juce::Colours::white.withAlpha (lift);
    g.setGradientFill (juce::ColourGradient (t.silkFaceTop.withAlpha (0.96f).overlaidWith (light), c.x, c.y - radius,
                                             t.silkFace.withAlpha (0.96f).overlaidWith (light), c.x, c.y + radius, false));
    g.fillEllipse (juce::Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (c));
    g.setColour (t.silkOutline);
    strokeArc (g, c, radius, -knobTravel - 0.0175f, knobTravel + 0.0175f, u (1.3f));
}

void textOn (juce::Graphics& g, const juce::String& text, const juce::Font& font, float x, float baseline, juce::Justification where)
{
    if (text.isEmpty()) return;
    const float w = st::fonts::stringWidth (font, text);
    const float left = where.testFlags (juce::Justification::left) ? x : where.testFlags (juce::Justification::right) ? x - w : x - w * 0.5f;
    juce::GlyphArrangement ga;
    ga.addLineOfText (font, text, left, baseline);
    ga.draw (g);
}

} // namespace stdn::style
