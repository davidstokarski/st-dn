#include "Panels.h"

namespace stdn
{

using style::u;
using style::type;

//==============================================================================
PanelKnob::PanelKnob (juce::RangedAudioParameter& p, juce::UndoManager* um, const juce::String& label)
    : st::Knob (p, um, label), caption (label)
{
}

void PanelKnob::place (juce::Point<float> middle)
{
    constexpr int width = 76;
    const int top = (int) std::floor (middle.y - radius - 2.0f), x = juce::roundToInt (middle.x) - width / 2;
    centre = middle - juce::Point<int> (x, top).toFloat();
    setBounds (x, top, width, (int) std::ceil (centre.y + captionDrop + 4.0f));
    repaint();
}

void PanelKnob::childBoundsChanged (juce::Component* child)
{
    // the text field for typing a value opens over the caption, clear of the bar's edge
    const auto field = juce::Rectangle<int> (58, 16).withCentre ({ juce::roundToInt (centre.x), juce::roundToInt (centre.y + captionDrop - u (5.0f)) });
    if (child != nullptr && child->getBounds() != field) child->setBounds (field);
}

void PanelKnob::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const bool hot = isShowingValue();
    style::paintKnobFace (g, centre, radius, hot ? 0.045f : 0.0f);
    g.setColour (t.accent);
    style::strokeArc (g, centre, u (25.0f), -style::knobTravel, style::knobAngle (getNormalised()), u (2.9f));
    g.setColour (hot ? t.text : t.silkInk);
    style::textOn (g, hot ? getParameter().getCurrentValueAsText() : caption, st::fonts::semibold (type (13.0f)), centre.x, centre.y + captionDrop);
}

//==============================================================================
ThresholdDial::ThresholdDial (StDnProcessor& p, const LiveReadout& l)
    : st::Knob (p.param (ids::threshold), &p.undoManager, "Threshold"), live (l)
{
    setTooltip ("Anything quieter than this is treated as noise. Set it just above the noise, so the pick attack and your quietest notes pass. The ring shows how much is taken away right now.");
}

bool ThresholdDial::hitTest (int x, int y)
{
    return middle().getDistanceFrom ({ (float) x, (float) y }) <= outerRadius;
}

void ThresholdDial::childBoundsChanged (juce::Component* child)
{
    // the text field for typing a value opens over the number (st::Knob puts it at the bottom edge)
    const auto place = juce::Rectangle<int> (70, 22).withCentre ({ juce::roundToInt (middleX), juce::roundToInt (middleY - u (4.0f)) });
    if (child != nullptr && child->getBounds() != place) child->setBounds (place);
}

void ThresholdDial::addTick (juce::Path& p, int i) const
{
    style::addRadial (p, middle(), style::knobAngle ((float) i / (float) (numTicks - 1)), u (72.0f), u (i % 12 == 0 ? 85.0f : 80.0f));
}

juce::Rectangle<int> ThresholdDial::tickArea (int first, int last) const
{
    juce::Path p;
    for (int i = juce::jmax (0, first); i <= juce::jmin (numTicks - 1, last); ++i) addTick (p, i);
    return p.getBounds().expanded (2.0f).getSmallestIntegerContainer();
}

void ThresholdDial::tick()
{
    // tick i lights at i / 72 of the scale; none at rest
    const float db = -live.reductionDb, scaled = juce::jlimit (0.0f, 1.0f, db / fullScaleDb) * (float) (numTicks - 1);
    const float now = juce::jmin ((float) numTicks, scaled + juce::jlimit (0.0f, 1.0f, (db - 0.3f) / 0.4f));
    const float before = lit;
    if (db < 0.3f ? lit > 0.0f : std::abs (now - lit) > 0.04f)
    {
        lit = db < 0.3f ? 0.0f : now;
        repaint (tickArea ((int) std::floor (juce::jmin (lit, before)), (int) std::ceil (juce::jmax (lit, before))));
    }
    if (live.getText() == shown) return;
    shown = live.getText();
    repaint (juce::Rectangle<int> (70, 16).withCentre ({ juce::roundToInt (middleX), juce::roundToInt (middleY + u (66.0f)) }));
}

void ThresholdDial::renderBase (float scale)
{
    baseScale = scale;
    const int px = juce::roundToInt ((float) size * scale);
    base = juce::Image (juce::Image::ARGB, px, px, true);
    juce::Graphics g (base);
    g.addTransform (juce::AffineTransform::scale (scale));

    // a soft round shadow on the bar, the disc, the unlit ticks and the face
    const auto c = middle(), below = c.translated (0.0f, u (3.0f));
    const float reach = u (112.0f);
    juce::ColourGradient shadow (juce::Colours::black.withAlpha (0.55f), below.x, below.y, juce::Colours::black.withAlpha (0.0f), below.x + reach, below.y, true);
    shadow.addColour (0.72, juce::Colours::black.withAlpha (0.55f));
    shadow.addColour (0.86, juce::Colours::black.withAlpha (0.2f));
    g.setGradientFill (shadow);
    g.fillEllipse (juce::Rectangle<float> (2.0f * reach, 2.0f * reach).withCentre (below));

    const auto disc = juce::Rectangle<float> (2.0f * outerRadius, 2.0f * outerRadius).withCentre (c);
    g.setColour (style::dialWell());
    g.fillEllipse (disc);
    g.setColour (juce::Colours::white.withAlpha (0.14f));
    g.drawEllipse (disc, u (1.0f));

    juce::Path ticks;
    for (int i = 0; i < numTicks; ++i) addTick (ticks, i);
    g.setColour (style::dialTick());
    g.strokePath (ticks, juce::PathStrokeType (u (2.0f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    style::paintKnobFace (g, c, u (66.0f));
}

void ThresholdDial::paint (juce::Graphics& g)
{
    // (the parameter's own value too: its text may change while the arc stands at an end)
    stillDial.draw (g, *this, getLocalBounds(), { getNormalised(), getParameter().getValue(), (isShowingValue() ? 1.0f : 0.0f) + (getNumChildComponents() == 0 ? 2.0f : 0.0f) },
                    [this] (juce::Graphics& to) { paintStill (to); });
    stillLive.draw (g, *this, getLocalBounds(), { lit, shown }, [this] (juce::Graphics& to) { paintLive (to); });
}

/** The dial with its value. */
void ThresholdDial::paintStill (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (base.isNull() || std::abs (scale - baseScale) > 0.01f) renderBase (scale);
    g.setOpacity (1.0f);
    g.drawImage (base, getLocalBounds().toFloat());

    const auto c = middle();
    if (isShowingValue())
    {
        g.setColour (juce::Colours::white.withAlpha (0.03f));
        g.fillEllipse (juce::Rectangle<float> (u (130.0f), u (130.0f)).withCentre (c));
    }
    const float angle = style::knobAngle (getNormalised());
    g.setColour (t.accent);
    style::strokeArc (g, c, u (57.0f), -style::knobTravel, angle, u (4.4f));
    juce::Path mark;
    style::addRadial (mark, c, angle, u (52.0f), u (62.0f));
    g.setColour (t.silkMark);
    g.strokePath (mark, juce::PathStrokeType (u (2.6f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (getNumChildComponents() == 0)   // not while a value is being typed
    {
        g.setColour (t.text);
        style::textOn (g, getParameter().getCurrentValueAsText().upToFirstOccurrenceOf (" ", false, false), st::fonts::semibold (type (28.0f)), c.x, c.y + u (6.0f));
    }
    g.setColour (t.textDim);
    style::textOn (g, "Threshold", st::fonts::medium (type (12.5f)), c.x, c.y + u (26.0f));
}

/** The ticks lit by the reduction, and the words. */
void ThresholdDial::paintLive (juce::Graphics& g) const
{
    const auto c = middle();
    const auto purple = style::noiseColour();
    if (lit > 0.0f)
    {
        const juce::PathStrokeType stroke (u (2.0f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const int whole = (int) lit;
        juce::Path on;
        for (int i = 0; i < whole; ++i) addTick (on, i);
        g.setColour (purple);
        g.strokePath (on, stroke);
        if (whole < numTicks)
        {
            juce::Path next;
            addTick (next, whole);
            g.setColour (purple.withAlpha (lit - (float) whole));
            g.strokePath (next, stroke);
        }
    }

    const auto font = st::fonts::semibold (type (12.0f));
    if (const float a = shown.wordAlpha(); a > 0.0f)
    {
        g.setColour (st::Theme::get().accent.withAlpha (a));
        style::textOn (g, "Playing", font, c.x, c.y + u (70.0f));
    }
    if (const float a = shown.numberAlpha(); a > 0.0f)
    {
        g.setColour (shown.numberInk (purple).withAlpha (a));
        style::textOn (g, shown.number, font, c.x, c.y + u (70.0f));
    }
}

//==============================================================================
ControlBar::ControlBar (StDnProcessor& p)
    : strength (p.param (ids::strength), &p.undoManager, "Strength"),
      release (p.param (ids::release), &p.undoManager, "Release")
{
    strength.setTooltip ("How far the noise is turned down");
    release.setTooltip ("How fast the noise is turned down once a note has faded. Short for tight stops, long for notes that ring out.");
    addAndMakeVisible (strength);
    addAndMakeVisible (release);
    setInterceptsMouseClicks (false, true);
}

void ControlBar::resized()
{
    const auto at = getPosition().toFloat();
    strength.place (juce::Point<float> (u (336.0f), u (680.0f)) - at);
    release.place (juce::Point<float> (u (458.0f), u (680.0f)) - at);
}

void ControlBar::paint (juce::Graphics& g)
{
    g.setOrigin (-getPosition());   // the window's coordinates, as in the drawing
    const float x = u (236.0f);
    st::paint::fadedLine (g, { x, u (658.0f) }, { x, u (724.0f) }, juce::Colours::white.withAlpha (0.10f), u (1.0f), 0.2f);
    ResponseView::paintScale (g, { u (784.0f), u (660.0f) });
}

//==============================================================================
FooterBar::Switch::Switch (juce::RangedAudioParameter& p, juce::UndoManager* um, const juce::String& text, juce::Colour ink)
    : st::ToggleChip (p, um, text), name (text), resting (ink)
{
    setFlatStyle (true);
}

void FooterBar::Switch::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto font = st::fonts::semibold (type (14.5f));
    const float x = (float) getWidth() * 0.5f, baseline = (float) getHeight() * 0.5f + u (5.5f);
    if (isOn())
    {
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (4.2f, 4.2f).withCentre ({ x - st::fonts::stringWidth (font, name) * 0.5f - 7.5f, baseline - u (5.0f) }));
    }
    g.setColour (isOn() ? style::accentInk (0.45f) : isMouseOver() ? t.text : resting);
    style::textOn (g, name, font, x, baseline);
}

FooterBar::FooterBar (StDnProcessor& p)
    : delta (p.param (ids::delta), &p.undoManager, "Delta", st::Theme::get().silkInk),
      bypass (p.param (ids::bypass), &p.undoManager, "Bypass", st::Theme::get().silkInkQuiet)
{
    delta.setPressAndHold (true);
    delta.setTooltip ("Hear only what is being removed. If you hear guitar in it, lower the threshold. Click to switch it, or press and hold to listen until you let go.");
    bypass.setTooltip ("Bypass (click-free)");
    speed.setDropdownArrow (true);
    speed.setFontHeight (type (14.5f));
    speed.onClick = [this]
    {
        juce::PopupMenu m;
        for (float s : { 2.0f, 4.0f, 8.0f, 16.0f })
            m.addItem (juce::PopupMenu::Item (juce::String ((int) s) + " s").setTicked (std::abs (s - seconds) < 0.1f)
                           .setAction ([this, s] { setSeconds (s); if (onSecondsChanged) onSecondsChanged (s); }));
        st::showMenu (m, &speed);
    };
    for (juce::Component* c : { (juce::Component*) &speed, (juce::Component*) &delta, (juce::Component*) &bypass }) addAndMakeVisible (c);
    setSeconds (seconds);
}

void FooterBar::setSeconds (float s)
{
    seconds = s;
    speed.setButtonText (juce::String ((int) s) + " s");
    speed.setDimmedText ("Time  ");
    resized();
}

void FooterBar::paint (juce::Graphics& g)
{
    const float x = u (1162.0f), y = (float) getY();
    st::paint::fadedLine (g, { x, u (774.0f) - y }, { x, u (798.0f) - y }, juce::Colours::white.withAlpha (0.09f), u (1.0f), 0.2f);
}

void FooterBar::resized()
{
    const int h = getHeight();
    // the button centres its text: as wide as that, so "Time" starts at the same place for every value
    const float height = type (14.5f), width = st::fonts::stringWidth (st::fonts::medium (height), "Time  ")
                                              + st::fonts::stringWidth (st::fonts::semibold (height), speed.getButtonText()) + 15.0f;
    speed.setBounds (juce::roundToInt (u (48.0f)) - 10, 0, juce::roundToInt (width) + 20, h);
    delta.setBounds (juce::Rectangle<int> (72, h).withX (juce::roundToInt (u (1106.0f)) - 36));
    bypass.setBounds (juce::Rectangle<int> (76, h).withX (juce::roundToInt (u (1220.0f)) - 38));
}

} // namespace stdn
