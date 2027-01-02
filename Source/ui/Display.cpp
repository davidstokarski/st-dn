#include "Display.h"

namespace stdn
{

using style::u;
using style::type;

namespace
{
    // The drawing, from this component's top left: it starts at the left edge of the window, right under the header.
    constexpr float shiftY = 37.0f;                                          // the component's y in the window
    constexpr float liveX = u (1096.0f);                                     // the live edge
    constexpr float plotTop = u (88.0f) - shiftY, plotBottom = u (612.0f) - shiftY;   // 0 dB and -96 dB
    constexpr float pxPerDb = (plotBottom - plotTop) / LevelView::rangeDb;
    constexpr float leftFade = 0.09f, rightFade = 0.04f;                     // of the plot's width
    constexpr float scaleRight = u (1130.0f);                                // the dB numbers end here
    constexpr float pillX = liveX - u (74.0f), pillWidth = u (60.0f), pillHeight = u (22.0f), valueFromPill = u (19.0f);
    constexpr float noteX = u (30.0f), noteHeight = u (22.0f);               // the noise floor's label

    /** Pill handle: dark, outlined and faintly filled in warm white, with a light dash. `lit` 0..1 = pointed at or dragged. */
    void paintPill (juce::Graphics& g, juce::Rectangle<float> r, float lit)
    {
        const auto& t = st::Theme::get();
        const float rad = r.getHeight() * 0.5f;
        st::paint::softShadow (g, r.translated (0.0f, 1.6f), rad, 4.5f, 0.5f);
        g.setColour (t.bg1.interpolatedWith (t.bg2, 0.6f));
        g.fillRoundedRectangle (r, rad);
        g.setColour (t.accent.withAlpha (0.24f + 0.14f * lit));
        g.fillRoundedRectangle (r, rad);
        g.setColour (style::accentInk (0.4f * lit));
        g.drawRoundedRectangle (r, rad, u (1.8f));
        g.setColour (t.curve);
        g.fillRoundedRectangle (juce::Rectangle<float> (u (22.0f), u (2.0f)).withCentre (r.getCentre()), u (1.0f));
    }
}

//==============================================================================
LiveReadout::LiveReadout (StDnProcessor& p) : proc (p), live (p.getDenoiser().history)
{
}

void LiveReadout::tick (double dt)
{
    live.update (dt, 0.12f);
    const bool bypassed = proc.isBypassed(), lampOn = ! bypassed && live.detDb >= proc.getThresholdDb();
    lamp.setTarget (lampOn ? 1.0f : 0.0f);
    lamp.tick (dt, lampOn ? 60.0f : 14.0f);
    reductionDb = bypassed ? 0.0f : live.grDb;

    // "Playing" comes with the light and stays across the short gaps between two notes; each stays long enough to be read
    const bool heard = lamp.current > 0.5f;
    sincePlaying = heard ? 0.0 : sincePlaying + dt;
    sinceSwitch += dt;
    const bool wanted = heard || (playing && sincePlaying < 0.12);
    if (wanted != playing && (sinceSwitch >= 0.3 || ! started))
    {
        playing = wanted;
        sinceSwitch = 0.0;
    }
    const bool removing = reductionDb < -0.05f;
    sinceAnything = playing || removing ? 0.0 : sinceAnything + dt;
    idle = bypassed || sinceAnything > 0.25;
    word.setTarget (playing ? 1.0f : 0.0f);
    ink.setTarget (removing ? 1.0f : 0.0f);
    if (! started) { word.snap (word.target); ink.snap (ink.target); started = true; }
    word.tick (dt, 16.0f);
    ink.tick (dt, 14.0f);

    // the number changes 12 times a second at most, so it can be read
    sinceNumber += dt;
    if (sinceNumber >= 1.0 / 12.0)
    {
        const auto now = st::params::formatDb (removing ? reductionDb : 0.0f, 1, true, false);
        if (now != text.number) { text.number = now; sinceNumber = 0.0; }
    }
    light = std::round (lamp.current * 100.0f) * 0.01f;
    text.word = juce::roundToInt (word.current * 50.0f);
    text.purple = juce::roundToInt (ink.current * 50.0f);
}

//==============================================================================
LevelView::LevelView (StDnProcessor& p) : proc (p), reader (p.getDenoiser().history, 4096, 600.0f)
{
    setTooltip ("White is what you hear, purple is the noise that is taken away. Drag the threshold just above the noise, below your quietest note. Double-click it to type a value, "
                + juce::String (st::platform::kCmdKey) + "-click to reset, right-click for its menu.");
    threshold.snap (proc.getThresholdDb());
    valueBelow.snap (dbToY (threshold.current) < plotTop + u (12.0f) ? 1.0f : 0.0f);
}

void LevelView::repaintPlot() { repaint (getLocalBounds().withWidth ((int) std::ceil (liveX) + 1)); }   // the numbers beside it stay

void LevelView::tick (double dt)
{
    const int arrived = juce::jmin (reader.update(), reader.size());
    for (int ago = 0; ago < arrived; ++ago)
        if (LevelRaster::shows (reader.get (ago), rangeDb)) { lastShown = (juce::int64) reader.end() - 1 - ago; break; }
    const double before = scroll.getPosition(), position = scroll.update (dt, reader.end(), reader.getFrameRate());

    // an empty history looks the same wherever it is: in silence the water calms down and the display rests
    const bool scrolls = lastShown >= 0 && (double) lastShown > position - ((double) seconds + 0.2) * reader.getFrameRate();
    flow.setTarget (scrolls ? 1.0f : 0.0f);
    if (! started) { flow.snap (flow.target); flowed = before; started = true; }
    flow.tick (dt, scrolls ? 8.0f : 3.0f);
    if (! scrolls && flow.current < 0.01f) flow.snap (0.0f);
    flowed += (position - before) * (double) flow.current;
    bool dirty = std::abs (position - before) > 1.0e-3 && flow.current > 0.0f;
    threshold.setTarget (proc.getThresholdDb());
    if (dragging) threshold.snap (proc.getThresholdDb());
    dirty |= ! juce::approximatelyEqual (threshold.current, threshold.target);
    threshold.tick (dt, 22.0f);
    const float floor = proc.getDenoiser().getNoiseFloorDb();
    if (floor > -119.0f && std::abs (floor - floorDb) > 0.05f)
    {
        floorDb = floorDb < -119.0f ? floor : floorDb + (floor - floorDb) * juce::jmin (1.0f, 8.0f * (float) dt);
        dirty = true;
    }
    noiseShown.setTarget (floor > -rangeDb ? 1.0f : 0.0f);
    dirty |= noiseShown.tick (dt, 10.0f);
    noiseAbove.setTarget (noiseLabelCrossed() ? 1.0f : 0.0f);
    if (noiseShown.current < 0.02f) noiseAbove.snap (noiseAbove.target);
    dirty |= noiseAbove.tick (dt, 14.0f);
    valueBelow.setTarget (dbToY (threshold.current) < plotTop + u (valueBelow.target > 0.5f ? 16.0f : 12.0f) ? 1.0f : 0.0f);
    dirty |= valueBelow.tick (dt, 18.0f);
    lit.setTarget (hover || dragging ? 1.0f : 0.0f);
    dirty |= lit.tick (dt, 18.0f);
    if (dirty) repaintPlot();
}

float LevelView::dbToY (float db) const { return plotTop - juce::jlimit (-rangeDb, 0.0f, db) * pxPerDb; }

juce::Rectangle<float> LevelView::handleBounds() const
{
    return juce::Rectangle<float> (pillWidth, pillHeight).withCentre ({ pillX, dbToY (threshold.current) });
}

bool LevelView::hits (juce::Point<float> p) const
{
    return p.x >= 0.0f && p.x < liveX && std::abs (p.y - dbToY (threshold.current)) < 9.0f;
}

juce::ColourGradient LevelView::acrossPlot (juce::Colour c) const
{
    juce::ColourGradient fade (c.withAlpha (0.0f), 0.0f, 0.0f, c.withAlpha (0.0f), liveX, 0.0f, false);
    fade.addColour (leftFade, c);
    fade.addColour (1.0 - rightFade, c);
    return fade;
}

void LevelView::paint (juce::Graphics& g)
{
    LevelRaster::Layout l;
    l.area = { 0.0f, 0.0f, liveX, plotBottom };
    l.zeroY = plotTop;
    l.pxPerDb = pxPerDb;
    l.rangeDb = rangeDb;
    l.fadeFrom = plotTop + 0.72f * (plotBottom - plotTop);
    l.waterY = dbToY (threshold.current);
    l.leftFade = leftFade * liveX;
    l.rightFade = rightFade * liveX;
    l.unit = u (1.0f);
    l.noise = style::noiseColour();
    raster.set (reader, scroll.getPosition(), flowed, juce::jmax (0.05, (double) seconds * reader.getFrameRate() / (double) liveX), l);
    raster.draw (g, *this);

    // what stands still: the dB scale beside the live edge, the noise floor and the threshold
    const auto all = getLocalBounds();
    auto still = [&] (auto& picture, juce::Rectangle<int> area, auto state, auto&& paint)
    {
        if (g.clipRegionIntersects (area)) picture.draw (g, *this, area, state, paint);
    };
    auto around = [&all] (float y, float reach) { return juce::Rectangle<float> (0.0f, y - reach, (float) all.getWidth(), 2.0f * reach).getSmallestIntegerContainer(); };
    still (stillScale, all.withLeft ((int) liveX), scaleRight, [this] (juce::Graphics& to) { paintScale (to); });
    still (stillFloor, around (dbToY (floorDb), 26.0f), std::array { floorDb, noiseShown.current, noiseAbove.current }, [this] (juce::Graphics& to) { paintNoiseFloor (to); });
    still (stillThreshold, around (dbToY (threshold.current), 34.0f), std::array { threshold.current, proc.getThresholdDb(), lit.current, valueBelow.current + (entry.isOpen() ? 2.0f : 0.0f) },
           [this] (juce::Graphics& to) { paintThreshold (to); });
}

void LevelView::paintScale (juce::Graphics& g) const
{
    const auto font = st::fonts::medium (type (12.0f));
    g.setColour (st::Theme::get().textFaint);
    for (float db = -12.0f; db > -rangeDb; db -= 12.0f)
        style::textOn (g, juce::String ((int) db), font, scaleRight, dbToY (db) + u (4.0f), juce::Justification::right);
}

/** Whether the threshold runs through the noise floor's label where it normally is, below its line. */
bool LevelView::noiseLabelCrossed() const
{
    const float from = dbToY (floorDb) + u (8.0f), y = dbToY (threshold.current);
    const float slack = noiseAbove.target > 0.5f ? 5.0f : 2.0f;   // no to and fro at the edge
    return y > from - slack && y < from + noteHeight + slack;
}

void LevelView::paintNoiseFloor (juce::Graphics& g)
{
    if (noiseShown.current < 0.01f) return;
    const auto& t = st::Theme::get();
    const float y = dbToY (floorDb);
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    constexpr float stripHeight = 4.0f;
    if (floorDots.isNull() || std::abs (scale - floorDotsScale) > 0.01f)   // 180 dots: far cheaper as a picture
    {
        floorDotsScale = scale;
        floorDots = juce::Image (juce::Image::ARGB, juce::roundToInt (std::ceil (liveX) * scale), juce::roundToInt (stripHeight * scale), true);
        juce::Graphics dots (floorDots);
        dots.addTransform (juce::AffineTransform::scale (scale));
        dots.setGradientFill (acrossPlot (style::noiseColour().withAlpha (0.7f)));
        for (float x = u (3.0f); x < liveX; x += u (6.0f))
            dots.fillRoundedRectangle (x - u (1.05f), 0.5f * stripHeight - u (0.55f), u (2.1f), u (1.1f), u (0.55f));
    }
    g.setOpacity (noiseShown.current);
    g.drawImage (floorDots, juce::Rectangle<float> (0.0f, y - 0.5f * stripHeight, std::ceil (liveX), stripHeight));

    const auto font = st::fonts::semibold (type (12.3f));
    const juce::String name ("Noise "), value (st::params::formatDb (floorDb));
    const float nameW = st::fonts::stringWidth (font, name), pad = u (11.0f);
    const bool above = noiseAbove.current > 0.5f;
    const float alpha = std::abs (2.0f * noiseAbove.current - 1.0f) * noiseShown.current;   // it fades from one side to the other
    const float top = above ? y - u (8.0f) - noteHeight : juce::jmin (y + u (8.0f), plotBottom + u (20.0f) - noteHeight);
    const auto box = juce::Rectangle<float> (noteX, top, nameW + st::fonts::stringWidth (font, value) + 2.0f * pad, noteHeight);
    g.setColour (t.bg1.withAlpha (0.8f * alpha));
    g.fillRoundedRectangle (box, u (8.0f));
    g.setColour (style::noiseColour().interpolatedWith (juce::Colours::white, 0.35f).withAlpha (alpha));
    style::textOn (g, name, font, noteX + pad, top + u (15.5f), juce::Justification::left);
    g.setColour (t.silkInk.withAlpha (alpha));
    style::textOn (g, value, font, noteX + pad + nameW, top + u (15.5f), juce::Justification::left);
}

void LevelView::paintThreshold (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const float y = dbToY (threshold.current), thick = u (1.5f) + 0.3f * lit;
    g.setGradientFill (acrossPlot (style::accentInk (0.25f).withAlpha (0.75f + 0.25f * lit)));
    g.fillRect (juce::Rectangle<float> (0.0f, y - 0.5f * thick, liveX, thick));
    paintPill (g, handleBounds(), lit);
    if (entry.isOpen()) return;         // the value is being typed there

    const auto text = st::params::formatDb (proc.getThresholdDb(), 1, true, false);
    if (text != valueText)
    {
        valueText = text;
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (st::fonts::semibold (type (12.5f)), text, 0.0f, 0.0f);
        valueGlyphs.clear();
        glyphs.createPath (valueGlyphs);
        valueGlyphs.applyTransform (juce::AffineTransform::translation (-glyphs.getBoundingBox (0, -1, true).getCentreX(), 0.0f));
        valueEdge.clear();
        juce::PathStrokeType (u (4.0f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (valueEdge, valueGlyphs);
    }
    const float alpha = std::abs (2.0f * valueBelow.current - 1.0f);
    const auto place = juce::AffineTransform::translation (pillX, valueBelow.current > 0.5f ? y + valueFromPill + u (9.0f) : y - valueFromPill);
    g.setColour (t.bg1.withAlpha (alpha));
    g.fillPath (valueEdge, place);
    g.setColour (t.silkInk.interpolatedWith (juce::Colours::white, 0.6f * lit).withAlpha (alpha));
    g.fillPath (valueGlyphs, place);
}

/** Where the value stands, beside the pill. */
juce::Rectangle<int> LevelView::valueArea() const
{
    const float away = valueFromPill + u (6.0f);
    return juce::Rectangle<float> (62.0f, 18.0f).withCentre ({ pillX, dbToY (threshold.current) + (valueBelow.target > 0.5f ? away : -away) }).toNearestInt();
}

void LevelView::typeThreshold()
{
    auto& p = proc.param (ids::threshold);
    entry.open (*this, valueArea(), p.getCurrentValueAsText(), [this, &p] (const juce::String& text)
    {
        if (const auto v = st::params::readValue (p, text)) setAsStep (p.convertFrom0to1 (*v));
    });
    repaintPlot();
}

void LevelView::beginThreshold()
{
    st::WheelTurn::endAny();
    st::ValueEntry::closeAny();
    proc.undoManager.takeValues();      // what changed until now belongs to the step before
    proc.undoManager.beginNewTransaction();
    proc.param (ids::threshold).beginChangeGesture();
}

void LevelView::setThreshold (float db)
{
    auto& p = proc.param (ids::threshold);
    p.setValueNotifyingHost (p.convertTo0to1 (juce::jlimit (limits::thresholdMin, limits::thresholdMax, db)));
    showThreshold();
}

void LevelView::endThreshold()
{
    auto& p = proc.param (ids::threshold);
    p.endChangeGesture();
    st::gesture::nameStep (p, &proc.undoManager);
}

/** A reset or a typed value. */
void LevelView::setAsStep (float db)
{
    beginThreshold();
    setThreshold (db);
    endThreshold();
}

void LevelView::mouseMove (const juce::MouseEvent& e)
{
    hover = hits (e.position);   // tick() eases to it
    setMouseCursor (hover ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void LevelView::mouseExit (const juce::MouseEvent&) { hover = false; }

void LevelView::mouseDown (const juce::MouseEvent& e)
{
    if (! hits (e.position) || (entry.isOpen() && e.getNumberOfClicks() > 2)) return;     // (the double-click that opened the field goes on)
    if (e.mods.isPopupMenu())
    {
        st::showParameterMenu (*this, proc.param (ids::threshold), [this] { setAsStep (limits::thresholdDefault); },
                               [this] (juce::PopupMenu& m) { m.addItem ("Enter value...", [this] { typeThreshold(); }); });
        return;
    }
    if (e.mods.isAltDown() || e.mods.isCommandDown()) { setAsStep (limits::thresholdDefault); return; }   // the knobs' reset
    beginThreshold();
    dragging = true;
    dragStartDb = proc.getThresholdDb();
    trail.begin (e);
}

void LevelView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging) setThreshold (dragStartDb - trail.move (e).y / pxPerDb);
}

void LevelView::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    endThreshold();
}

void LevelView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || e.mods.isCommandDown() || e.mods.isAltDown() || ! hits (e.position)) return;
    typeThreshold();
}

void LevelView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (dragging) return;
    if (! wheel.goesOn (e)) wheelOnLine = hits (e.position);
    if (wheelOnLine && wheel.turn (proc.param (ids::threshold), &proc.undoManager, e, w)) showThreshold();
}

//==============================================================================
MeterView::MeterView (StDnProcessor& p) : proc (p)
{
    setTooltip ("Input and output peaks. Click to reset the held values.");
}

void MeterView::mouseDown (const juce::MouseEvent&) { in.hold = out.hold = -120.0f; repaint(); }

void MeterView::advance (Column& c, st::MeterSource& source, double dt)
{
    const auto reading = source.read();
    c.channels = juce::jlimit (1, 2, reading.numChannels);
    c.held += dt;
    for (int i = 0; i < c.channels; ++i)
    {
        auto& db = c.db[(size_t) i];
        db = juce::jmax (st::dsp::gainToDb (reading.peak[(size_t) i]), juce::jmax (-120.0f, db - (float) dt * 40.0f));
        if (db >= c.hold || c.held > 2.0) { c.hold = db; c.held = 0.0; }
    }
}

juce::Rectangle<float> MeterView::barArea() const { return { 0.0f, u (92.0f) - (float) getY(), (float) getWidth(), u (498.0f) }; }

/** Bar ends in quarter px, numbers as they are written. */
std::array<int, 8> MeterView::visible() const
{
    const float perDb = barArea().getHeight() / LevelView::rangeDb * 4.0f;
    std::array<int, 8> v {};
    size_t i = 0;
    for (auto* c : { &in, &out })
    {
        for (float db : c->db) v[i++] = db > 0.0f ? 1 : juce::roundToInt (juce::jmax (-LevelView::rangeDb, db) * perDb);
        v[i++] = juce::roundToInt (c->hold * 10.0f);
        v[i++] = c->channels;
    }
    return v;
}

void MeterView::tick (double dt)
{
    advance (in, proc.inputMeter, dt);
    advance (out, proc.outputMeter, dt);
    if (const auto v = visible(); v != shown) { shown = v; repaint(); }
}

template <typename Fn>
void MeterView::forEachBar (Fn&& fn) const
{
    const auto bars = barArea();
    const float width = u (6.0f);
    for (auto* c : { &in, &out })
    {
        const float x = u (c == &in ? 1180.0f : 1244.0f) - (float) getX();
        for (int i = 0; i < c->channels; ++i)
            fn (*c, (size_t) i, bars.withX (c->channels > 1 ? x + u (i == 0 ? -8.0f : 2.0f) : x - 0.5f * width).withWidth (width));
    }
}

static float meterY (float db, juce::Rectangle<float> slot)
{
    return juce::jmap (juce::jlimit (-LevelView::rangeDb, 0.0f, db), -LevelView::rangeDb, 0.0f, slot.getBottom(), slot.getY());
}

void MeterView::paintSlots (juce::Graphics& g) const
{
    g.setColour (juce::Colours::black.withAlpha (0.42f));
    forEachBar ([&] (const Column&, size_t, juce::Rectangle<float> slot) { g.fillRoundedRectangle (slot, 0.5f * slot.getWidth()); });
    g.setColour (st::Theme::get().textFaint);
    for (auto* c : { &in, &out })
        style::textOn (g, c == &in ? "In" : "Out", st::fonts::semibold (type (12.0f)), u (c == &in ? 1180.0f : 1244.0f) - (float) getX(), barArea().getBottom() + u (21.0f));
}

void MeterView::paintBars (juce::Graphics& g) const
{
    const auto& t = st::Theme::get();
    forEachBar ([&] (const Column& c, size_t i, juce::Rectangle<float> slot)
    {
        const float db = c.db[i];
        const auto fill = slot.withTop (meterY (db, slot));
        if (fill.getHeight() < 1.0f) return;
        if (db > 0.0f) g.setColour (t.danger);
        else g.setGradientFill (juce::ColourGradient (t.spectrum.interpolatedWith (juce::Colours::white, 0.4f).withAlpha (0.9f), 0.0f, slot.getY(),
                                                      t.textFaint.withAlpha (0.4f), 0.0f, slot.getBottom(), false));
        g.fillRoundedRectangle (fill, juce::jmin (0.5f * slot.getWidth(), 0.5f * fill.getHeight()));
    });
}

void MeterView::paintHolds (juce::Graphics& g) const
{
    const auto& t = st::Theme::get();
    forEachBar ([&] (const Column& c, size_t, juce::Rectangle<float> slot)
    {
        if (c.hold <= -LevelView::rangeDb) return;
        g.setColour (c.hold > 0.0f ? t.danger : t.curve);
        g.fillRoundedRectangle (juce::Rectangle<float> (slot.getWidth() + u (2.0f), u (2.0f)).withCentre ({ slot.getCentreX(), meterY (c.hold, slot) }), u (1.0f));
    });
    for (auto* c : { &in, &out })
    {
        g.setColour (c->hold > 0.0f ? t.danger : t.silkInk);
        style::textOn (g, c->hold > -99.0f ? juce::String (c->hold, 1) : juce::String ("-inf"), st::fonts::semibold (type (11.5f)),
                       u (c == &in ? 1180.0f : 1244.0f) - (float) getX(), barArea().getY() - u (13.0f));
    }
}

void MeterView::paint (juce::Graphics& g)
{
    stillSlots.draw (g, *this, getLocalBounds(), { in.channels, out.channels }, [this] (juce::Graphics& to) { paintSlots (to); });
    paintBars (g);
    stillHolds.draw (g, *this, getLocalBounds(), { in.hold, out.hold, (float) in.channels, (float) out.channels }, [this] (juce::Graphics& to) { paintHolds (to); });
}

//==============================================================================
DetectionView::DetectionView (const LiveReadout& l) : live (l)
{
    setTooltip ("Lit while the input is above the threshold. Set the threshold so every note lights it and the noise never does.");
}

void DetectionView::tick()
{
    if (juce::exactlyEqual (live.light, light) && live.getText() == shown) return;
    light = live.light;
    shown = live.getText();
    repaint();
}

void DetectionView::paint (juce::Graphics& g)
{
    still.draw (g, *this, getLocalBounds(), { light, shown }, [this] (juce::Graphics& to) { paintAll (to); });
}

void DetectionView::paintAll (juce::Graphics& g) const
{
    const auto& t = st::Theme::get();
    const auto c = juce::Point<float> (u (76.0f), u (690.0f)) - getPosition().toFloat();
    auto disc = [&] (float drawnRadius) { return juce::Rectangle<float> (u (2.0f * drawnRadius), u (2.0f * drawnRadius)).withCentre (c); };
    if (light > 0.0f)
    {
        g.setColour (t.accent.withAlpha (0.2f * light));
        g.fillEllipse (disc (13.0f));
        g.setColour (t.accent.withAlpha (0.25f * light));
        g.fillEllipse (disc (9.0f));
    }
    g.setColour (t.silkFaceTop.interpolatedWith (t.accent, light));
    g.fillEllipse (disc (5.5f));
    g.setColour (t.silkOutline.interpolatedWith (style::accentInk (0.35f), light));
    g.drawEllipse (disc (5.5f), u (1.3f));

    const float x = c.x + u (24.0f);
    g.setColour (t.silkInkQuiet.interpolatedWith (t.text, light));
    style::textOn (g, "Detection", st::fonts::semibold (type (13.0f)), x, c.y - u (5.0f), juce::Justification::left);
    if (const float a = shown.wordAlpha(); a > 0.0f)
    {
        g.setColour (style::accentInk (0.15f).withAlpha (a));
        style::textOn (g, "Playing", st::fonts::semibold (type (14.0f)), x, c.y + u (16.0f), juce::Justification::left);
    }
    if (const float a = shown.numberAlpha(); a > 0.0f)
    {
        g.setColour (shown.numberInk (style::noiseColour().interpolatedWith (juce::Colours::white, 0.2f)).withAlpha (a));
        style::textOn (g, shown.number, st::fonts::semibold (type (15.0f)), x, c.y + u (16.0f), juce::Justification::left);
    }
}

//==============================================================================
ResponseView::ResponseView (StDnProcessor& p, const LiveReadout& l) : proc (p), live (l)
{
    setTooltip ("How much each part of the spectrum is turned down right now. A ringing note keeps the range it needs.");
}

void ResponseView::tick (double dt)
{
    const float ease = 1.0f - std::exp (-22.0f * (float) dt);
    bool dirty = false;
    for (int i = 0; i < numPoints; ++i)
    {
        const float hz = minHz * std::pow (maxHz / minHz, (float) i / (float) (numPoints - 1));
        const float db = live.idle ? 0.0f : proc.getDenoiser().getResponseDb (hz);   // in silence the stages rest closed: nothing to show
        const float target = db > floorDb ? db : floorDb - (depthDb + floorDb) * std::tanh ((floorDb - db) / (depthDb + floorDb));   // rounds off below the scale
        auto& s = shown[(size_t) i];
        if (std::abs (target - s) > 0.02f) { s += (target - s) * ease; dirty = true; }
    }
    if (dirty) repaint();
}

void ResponseView::paintScale (juce::Graphics& g, juce::Point<float> p)
{
    const auto& t = st::Theme::get();
    const auto font = st::fonts::medium (type (11.0f));
    const float hair = u (1.0f);
    for (float hz : { 100.0f, 1000.0f, 10000.0f })
    {
        const float x = p.x + plotWidth * std::log (hz / minHz) / std::log (maxHz / minHz);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.fillRect (juce::Rectangle<float> (x - 0.5f * hair, p.y, hair, plotHeight));
        g.setColour (t.textFaint);
        style::textOn (g, hz >= 1000.0f ? juce::String ((int) hz / 1000) + "k" : juce::String ((int) hz), font, x, p.y + plotHeight + u (15.0f));
    }
    const float right = p.x + u (464.0f);
    for (float db : { 0.0f, -30.0f, -60.0f })
        style::textOn (g, juce::String ((int) db), font, right, p.y + u (4.0f) - plotHeight * db / depthDb, juce::Justification::right);
    style::textOn (g, "dB", font, right, p.y + plotHeight + u (15.0f), juce::Justification::right);
    const float y30 = p.y + plotHeight * 30.0f / depthDb;
    st::paint::fadedLine (g, { p.x, y30 }, { p.x + plotWidth, y30 }, juce::Colours::white.withAlpha (0.05f), hair, 0.07f);
    st::paint::fadedLine (g, p, { p.x + plotWidth, p.y }, juce::Colours::white.withAlpha (0.14f), hair, 0.07f);
}

void ResponseView::paint (juce::Graphics& g)
{
    still.draw (g, *this, getLocalBounds(), shown, [this] (juce::Graphics& to) { paintAll (to); });
}

void ResponseView::paintAll (juce::Graphics& g) const
{
    const auto a = getLocalBounds().toFloat().reduced (margin).withSize (plotWidth, plotHeight);
    auto trace = [&] (float part)
    {
        juce::Path p;
        for (int i = 0; i < numPoints; ++i)
        {
            const juce::Point<float> at (a.getX() + a.getWidth() * (float) i / (float) (numPoints - 1), a.getY() - shown[(size_t) i] * part * a.getHeight() / depthDb);
            if (i == 0) p.startNewSubPath (at); else p.lineTo (at);
        }
        return p;
    };
    auto ink = [&] (float alpha)
    {
        const auto c = style::noiseColour();
        juce::ColourGradient fade (c.withAlpha (0.0f), a.getX(), 0.0f, c.withAlpha (0.0f), a.getRight(), 0.0f, false);
        fade.addColour (0.07, c.withAlpha (alpha));
        fade.addColour (0.93, c.withAlpha (alpha));
        g.setGradientFill (fade);
    };
    const float deepest = -*std::min_element (shown.begin(), shown.end());
    const float depth = juce::jlimit (0.0f, 1.0f, deepest / 2.0f);   // no purple while nothing is turned down
    if (depth <= 0.01f) return;

    const auto line = trace (1.0f);
    auto area = line;
    area.lineTo (a.getTopRight());
    area.lineTo (a.getTopLeft());
    area.closeSubPath();
    ink (0.26f * depth);
    g.fillPath (area);
    ink (0.34f * depth);
    for (float part : { 0.25f, 0.5f, 0.75f }) g.strokePath (trace (part), juce::PathStrokeType (u (1.0f), juce::PathStrokeType::curved));
    ink (depth);
    g.strokePath (line, juce::PathStrokeType (u (1.7f), juce::PathStrokeType::curved));
}

} // namespace stdn
