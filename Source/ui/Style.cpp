#include "Style.h"

namespace stdn::style
{

void applyTheme()
{
    // Cool graphite, lime like a live wire: what you keep is lime, what is taken away is ember.
    auto& t = st::Theme::get();
    t.bg0 = juce::Colour (0xff08090a);
    t.bg1 = juce::Colour (0xff0e1012);
    t.bg2 = juce::Colour (0xff15181a);
    t.bg3 = juce::Colour (0xff1e2225);
    t.bg4 = juce::Colour (0xff2a2f33);
    t.stroke = juce::Colour (0xff282d30);
    t.strokeSoft = juce::Colour (0xff171a1c);
    t.highlight = juce::Colour (0x12ffffff);
    t.displayTop = juce::Colour (0xff14181a);
    t.displayGlow = juce::Colour (0xff3a4a24);   // moss light
    t.glassPanel = juce::Colour (0xb8171b1c);
    t.knobLight = juce::Colour (0xffb8bcbd);
    t.knobDark = juce::Colour (0xff676c6e);
    t.buttonTop = juce::Colour (0xff525759);
    t.buttonBottom = juce::Colour (0xff3a3f41);
    t.text = juce::Colour (0xffecf0ee);
    t.textDim = juce::Colour (0xffa1a9a8);
    t.textFaint = juce::Colour (0xff666e6e);
    t.accent = juce::Colour (0xffa9cf45);        // electric lime
    t.accent2 = juce::Colour (0xffd6ee93);       // pale lime
    t.spectrum = juce::Colour (0xffb9c2b4);
    t.curve = juce::Colour (0xfff0f6dc);
    t.danger = juce::Colour (0xffff5f4a);
    t.warning = juce::Colour (0xffffc857);
}

juce::Colour noiseColour() { return juce::Colour (0xffe0703f); }

void paintBackdrop (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& t = st::Theme::get();
    juce::ColourGradient base (t.bg0, r.getCentreX(), r.getY(), t.displayTop, r.getCentreX(), r.getBottom(), false);
    base.addColour (0.55, t.bg1);
    g.setGradientFill (base);
    g.fillRect (r);

    auto pool = [&] (juce::Point<float> c, float radius, juce::Colour col, float alpha)
    {
        juce::ColourGradient rg (col.withAlpha (alpha), c.x, c.y, col.withAlpha (0.0f), c.x + radius, c.y, true);
        g.setGradientFill (rg);
        g.fillRect (r);
    };
    pool ({ r.getCentreX(), r.getBottom() + r.getHeight() * 0.08f }, r.getWidth() * 0.55f, t.displayGlow, 0.30f);
    pool ({ r.getX() + r.getWidth() * 0.12f, r.getY() + r.getHeight() * 0.1f }, r.getWidth() * 0.34f, t.displayGlow, 0.10f);

    juce::ColourGradient vignette (juce::Colours::transparentBlack, r.getCentreX(), r.getY() + r.getHeight() * 0.5f,
                                   juce::Colours::black.withAlpha (0.4f), r.getX() - r.getWidth() * 0.05f, r.getY() + r.getHeight() * 0.5f, true);
    g.setGradientFill (vignette);
    g.fillRect (r);
}

void paintTray (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& t = st::Theme::get();
    juce::Path bar;
    bar.addRoundedRectangle (r.getX() + 6.0f, r.getY(), r.getWidth() - 12.0f, r.getHeight() + 20.0f, 16.0f, 16.0f, true, true, false, false);
    g.setGradientFill (juce::ColourGradient (t.bg2.withAlpha (0.94f), 0.0f, r.getY(), t.bg0.withAlpha (0.97f), 0.0f, r.getBottom(), false));
    g.fillPath (bar);
    g.saveState();
    g.reduceClipRegion (bar);
    g.setGradientFill (juce::ColourGradient (t.displayGlow.withAlpha (0.16f), r.getCentreX(), r.getY(),
                                             t.displayGlow.withAlpha (0.0f), r.getCentreX() + r.getWidth() * 0.45f, r.getY(), true));
    g.fillRect (r);
    g.restoreState();
    st::paint::fadedLine (g, { r.getX() + 24.0f, r.getY() + 0.5f }, { r.getRight() - 24.0f, r.getY() + 0.5f },
                          juce::Colours::white.withAlpha (0.10f), 1.0f, 0.18f);
}

void paintGlass (juce::Graphics& g, juce::Rectangle<float> box, float radius)
{
    st::paint::softShadow (g, box, radius, 10.0f, 0.45f);
    g.setColour (st::Theme::get().glassPanel);
    g.fillRoundedRectangle (box, radius);
    g.setColour (juce::Colours::white.withAlpha (0.04f));
    g.drawRoundedRectangle (box.reduced (0.5f), radius, 1.0f);
    juce::ColourGradient edge (juce::Colours::white.withAlpha (0.0f), box.getX(), 0.0f, juce::Colours::white.withAlpha (0.0f), box.getRight(), 0.0f, false);
    edge.addColour (0.3, juce::Colours::white.withAlpha (0.13f));
    edge.addColour (0.7, juce::Colours::white.withAlpha (0.13f));
    g.setGradientFill (edge);
    g.fillRect (box.getX() + radius, box.getY() + 0.5f, box.getWidth() - 2.0f * radius, 1.0f);
}

} // namespace stdn::style
