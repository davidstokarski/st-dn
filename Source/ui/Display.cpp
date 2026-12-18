#include "Display.h"

namespace stdn
{

namespace
{
    void dashedLine (juce::Graphics& g, juce::Line<float> l, juce::Colour c)
    {
        const float dashes[] = { 4.0f, 4.0f };
        g.setColour (c);
        g.drawDashedLine (l, dashes, 2, 1.0f);
    }
    constexpr float kScaleWidth = 34.0f;   // dB labels right of the data
}

//==============================================================================
LevelView::LevelView (StDnProcessor& p) : proc (p), reader (p.getDenoiser().history, 4096, 600.0f)
{
    setTooltip ("Lime is what you keep, ember is what is removed. Drag the threshold just above the noise, below your quietest note.");
    threshold.snap (proc.getThresholdDb());
}

void LevelView::tick (double dt)
{
    reader.update();
    const double before = scroll.getPosition();
    bool dirty = std::abs (scroll.update (dt, reader.end(), reader.getFrameRate()) - before) > 1.0e-3;
    threshold.setTarget (proc.getThresholdDb());
    if (dragging) threshold.snap (proc.getThresholdDb());
    dirty |= ! juce::approximatelyEqual (threshold.current, threshold.target);
    threshold.tick (dt, 22.0f);
    const float floor = proc.getDenoiser().getNoiseFloorDb();
    if (std::abs (floor - shownFloor) > 0.05f)
    {
        shownFloor = shownFloor < -119.0f || floor < -119.0f ? floor : shownFloor + (floor - shownFloor) * juce::jmin (1.0f, 8.0f * (float) dt);
        dirty = true;
    }
    if (dirty) repaint();
}

juce::Rectangle<float> LevelView::plot() const { return getLocalBounds().toFloat().withTrimmedRight (kScaleWidth); }

float LevelView::dbToY (float db) const
{
    const auto r = plot().withTrimmedTop (10.0f);
    return juce::jmap (juce::jlimit (-rangeDb, 0.0f, db), -rangeDb, 0.0f, r.getBottom(), r.getY());
}

juce::Rectangle<float> LevelView::handleBounds() const
{
    return juce::Rectangle<float> (36.0f, 14.0f).withCentre ({ plot().getRight() - 34.0f, dbToY (threshold.current) });
}

bool LevelView::hits (juce::Point<float> p) const
{
    return plot().contains (p.x, juce::jmax (0.0f, p.y)) && std::abs (p.y - dbToY (threshold.current)) < 9.0f;
}

void LevelView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto r = plot();

    g.setFont (st::fonts::regular (10.0f));
    for (float db = -12.0f; db > -rangeDb; db -= 12.0f)
    {
        const float y = dbToY (db);
        st::paint::fadedLine (g, { r.getX(), y }, { r.getRight(), y }, juce::Colours::white.withAlpha (0.045f), 1.0f, 0.08f);
        g.setColour (t.textFaint.withAlpha (0.85f));
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (r.getRight() + 4.0f, y - 7.0f, kScaleWidth - 8.0f, 14.0f), juce::Justification::centredRight, false);
    }

    const double fpp = juce::jmax (0.05, (double) seconds * reader.getFrameRate() / (double) juce::jmax (1.0f, r.getWidth()));
    st::HistoryPaths paths;
    paths.build (reader, scroll.getPosition(), r.getX() - 4.0f, r.getRight(), fpp,
                 [this] (float db) { return dbToY (db); }, [] (float) { return 0.0f; }, r.getBottom(), 0.0f);
    if (paths.any)
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (r.toNearestInt());
        const auto noise = style::noiseColour();
        // the data fades in from the left edge; the output covers the input, so what stays ember is what was removed
        auto vertical = [&] (juce::Colour top, juce::Colour bottom) { return juce::ColourGradient (top, 0.0f, r.getY(), bottom, 0.0f, r.getBottom(), false); };
        g.setGradientFill (juce::ColourGradient (noise.withAlpha (0.62f), 0.0f, dbToY (-50.0f), noise.withAlpha (0.0f), 0.0f, r.getBottom(), false));
        g.fillPath (paths.inFill);
        g.setColour (t.bg0);
        g.fillPath (paths.outFill);
        g.setGradientFill (vertical (t.accent.interpolatedWith (t.bg0, 0.28f), t.accent.interpolatedWith (t.bg0, 0.30f).withAlpha (0.0f)));
        g.fillPath (paths.outFill);
        g.setColour (t.accent2.withAlpha (0.9f));
        g.strokePath (paths.outLine, juce::PathStrokeType (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setGradientFill (juce::ColourGradient (t.bg0.withAlpha (0.9f), r.getX(), 0.0f, t.bg0.withAlpha (0.0f), r.getX() + 90.0f, 0.0f, false));
        g.fillRect (r.withWidth (90.0f));
    }

    // the learned noise floor
    if (shownFloor > -rangeDb)
    {
        const float y = dbToY (shownFloor);
        st::paint::fadedLine (g, { r.getX(), y }, { r.getRight(), y }, style::noiseColour().withAlpha (0.8f), 1.0f, 0.25f);
        const auto text = "Noise " + st::params::formatDb (shownFloor);
        const auto font = st::fonts::medium (10.5f);
        const bool above = std::abs (dbToY (threshold.current) - (y + 11.0f)) < 16.0f || y + 22.0f > r.getBottom();
        auto box = juce::Rectangle<float> (st::fonts::stringWidth (font, text) + 12.0f, 16.0f).withPosition (r.getX() + 24.0f, above ? y - 19.0f : y + 3.0f);
        g.setColour (t.bg0.withAlpha (0.72f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setFont (font);
        g.setColour (style::noiseColour().interpolatedWith (t.text, 0.35f));
        g.drawText (text, box, juce::Justification::centred, false);
    }

    // threshold
    {
        const float y = dbToY (threshold.current);
        const bool lit = hover || dragging;
        const auto hb = handleBounds();
        const auto font = st::fonts::medium (11.0f);
        const auto label = st::params::formatDb (proc.getThresholdDb(), 1, true, false);
        const auto box = juce::Rectangle<float> (st::fonts::stringWidth (font, label) + 12.0f, 16.0f).withRightX (hb.getX() - 8.0f).withCentre ({ 0.0f, y });
        const auto placed = box.withRightX (hb.getX() - 8.0f);
        st::paint::fadedLine (g, { r.getX(), y }, { r.getX() + 48.0f, y }, t.text.withAlpha (0.35f), 1.0f, 0.5f);
        dashedLine (g, { r.getX() + 48.0f, y, placed.getX() - 6.0f, y }, t.text.withAlpha (lit ? 0.95f : 0.65f));
        st::paint::pillHandle (g, hb, hover, dragging);
        g.setColour (t.bg0.withAlpha (0.78f));
        g.fillRoundedRectangle (placed, 4.0f);
        g.setFont (font);
        g.setColour (lit ? t.text : t.text.withAlpha (0.85f));
        g.drawText (label, placed, juce::Justification::centred, false);
    }
}

void LevelView::setThreshold (float db)
{
    auto& p = proc.param (ids::threshold);
    p.setValueNotifyingHost (p.convertTo0to1 (juce::jlimit (limits::thresholdMin, limits::thresholdMax, db)));
    threshold.snap (proc.getThresholdDb());
    repaint();
}

void LevelView::mouseMove (const juce::MouseEvent& e)
{
    const bool h = hits (e.position);
    if (h != hover) { hover = h; repaint(); }
    setMouseCursor (h ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void LevelView::mouseExit (const juce::MouseEvent&) { hover = false; repaint(); }

void LevelView::mouseDown (const juce::MouseEvent& e)
{
    if (! hits (e.position) || e.mods.isPopupMenu()) return;
    auto& p = proc.param (ids::threshold);
    proc.undoManager.beginNewTransaction ("Threshold");
    p.beginChangeGesture();
    if (e.mods.isAltDown() || e.mods.isCommandDown() || e.getNumberOfClicks() == 2)
    {
        setThreshold (limits::thresholdDefault);
        p.endChangeGesture();
        return;
    }
    dragging = true;
    dragDb = proc.getThresholdDb();
    lastY = e.position.y;
}

void LevelView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    const float dbPerPixel = rangeDb / juce::jmax (1.0f, plot().getHeight() - 10.0f) * (e.mods.isShiftDown() ? 0.2f : 1.0f);
    dragDb = juce::jlimit (limits::thresholdMin, limits::thresholdMax, dragDb - (e.position.y - lastY) * dbPerPixel);
    lastY = e.position.y;
    setThreshold (dragDb);
}

void LevelView::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    proc.param (ids::threshold).endChangeGesture();
    proc.undoManager.setCurrentTransactionName ("Threshold  " + st::params::formatDb (proc.getThresholdDb(), 1, true, false));
    repaint();
}

void LevelView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! hits (e.position) || dragging) return;
    auto& p = proc.param (ids::threshold);
    p.beginChangeGesture();
    setThreshold (proc.getThresholdDb() + (w.deltaY > 0.0f ? 0.5f : -0.5f));
    p.endChangeGesture();
}

//==============================================================================
MeterView::MeterView (StDnProcessor& p) : proc (p)
{
    setTooltip ("Input and output peaks. Click to reset the held values.");
}

void MeterView::mouseDown (const juce::MouseEvent&) { in.hold = out.hold = -120.0f; repaint(); }

bool MeterView::advance (Column& c, st::MeterSource& source, double dt)
{
    const auto reading = source.read();
    c.channels = juce::jlimit (1, 2, reading.numChannels);
    const auto before = c.db;
    const float holdBefore = c.hold;
    c.held += dt;
    for (int i = 0; i < c.channels; ++i)
    {
        auto& db = c.db[(size_t) i];
        db = juce::jmax (st::dsp::gainToDb (reading.peak[(size_t) i]), juce::jmax (-120.0f, db - (float) dt * 40.0f));
        if (db >= c.hold || c.held > 2.0) { c.hold = db; c.held = 0.0; }
    }
    return before != c.db || ! juce::exactlyEqual (holdBefore, c.hold);
}

void MeterView::tick (double dt)
{
    const bool a = advance (in, proc.inputMeter, dt), b = advance (out, proc.outputMeter, dt);
    if (a || b) repaint();
}

void MeterView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    auto r = getLocalBounds().toFloat();
    const auto captions = r.removeFromBottom (18.0f), readouts = r.removeFromTop (18.0f);
    const auto bars = r.reduced (0.0f, 4.0f);
    const float half = r.getWidth() * 0.5f;

    auto draw = [&] (const Column& c, float x, const char* name, juce::Colour top, juce::Colour bottom)
    {
        const float width = c.channels > 1 ? 6.0f : 10.0f;
        float left = x + half * 0.5f - (c.channels > 1 ? 7.0f : 5.0f);
        for (int i = 0; i < c.channels; ++i, left += 8.0f)
        {
            const auto slot = juce::Rectangle<float> (left, bars.getY(), width, bars.getHeight());
            g.setColour (juce::Colours::black.withAlpha (0.42f));
            g.fillRoundedRectangle (slot, 2.0f);
            const float db = juce::jlimit (-LevelView::rangeDb, 0.0f, c.db[(size_t) i]);
            const auto fill = slot.withTop (juce::jmap (db, -LevelView::rangeDb, 0.0f, slot.getBottom(), slot.getY()));
            if (fill.getHeight() < 1.0f) continue;
            g.setGradientFill (juce::ColourGradient (top, 0.0f, bars.getY(), bottom, 0.0f, bars.getBottom(), false));
            if (c.db[(size_t) i] > 0.0f) g.setColour (t.danger);
            g.fillRoundedRectangle (fill, 2.0f);
        }
        g.setFont (st::fonts::medium (10.5f));
        g.setColour (c.hold > 0.0f ? t.danger : t.text.withAlpha (0.85f));
        g.drawText (c.hold > -99.0f ? juce::String (c.hold, 1) : juce::String ("-inf"), readouts.withX (x).withWidth (half), juce::Justification::centred, false);
        st::paint::caption (g, name, captions.withX (x).withWidth (half), t.textFaint, juce::Justification::centred, 9.5f);
    };
    draw (in, r.getX(), "In", t.textDim, t.textFaint);
    draw (out, r.getX() + half, "Out", t.accent2, t.accent.darker (0.7f));
}

//==============================================================================
DetectionView::DetectionView (StDnProcessor& p) : proc (p), live (p.getDenoiser().history)
{
    setTooltip ("Lit while the input is above the threshold. Set the threshold so every note lights it and the noise never does.");
}

void DetectionView::tick (double dt)
{
    live.update (dt, 0.12f);
    light.setTarget (! proc.isBypassed() && live.detDb >= proc.getThresholdDb() ? 1.0f : 0.0f);
    const bool moving = light.tick (dt, light.target > 0.5f ? 60.0f : 14.0f);
    const float now = proc.isBypassed() ? 0.0f : live.grDb;
    if (moving || std::abs (now - reduction) > 0.04f) { reduction = now; repaint(); }
}

void DetectionView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    auto r = getLocalBounds().toFloat();
    const auto centre = juce::Point<float> (r.getX() + 20.0f, r.getCentreY());
    const float l = light.current;

    const auto dot = juce::Rectangle<float> (13.0f, 13.0f).withCentre (centre);
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.fillEllipse (dot.expanded (2.0f));
    if (l > 0.01f)
    {
        g.setGradientFill (juce::ColourGradient (t.accent.withAlpha (0.45f * l), centre.x, centre.y, t.accent.withAlpha (0.0f), centre.x + 19.0f, centre.y, true));
        g.fillEllipse (juce::Rectangle<float> (38.0f, 38.0f).withCentre (centre));
    }
    g.setGradientFill (juce::ColourGradient (t.bg4.interpolatedWith (t.accent2, l), centre.x, dot.getY(), t.bg3.interpolatedWith (t.accent, l), centre.x, dot.getBottom(), false));
    g.fillEllipse (dot);

    const auto text = r.withTrimmedLeft (44.0f);
    st::paint::caption (g, "Detection", text.withHeight (text.getHeight() * 0.5f).withTrimmedTop (8.0f), t.textDim.interpolatedWith (t.text, l), juce::Justification::centredLeft, 10.0f);
    g.setFont (st::fonts::semibold (15.0f));
    g.setColour (reduction < -0.05f ? style::noiseColour().interpolatedWith (t.text, 0.2f) : t.textFaint);
    g.drawText (st::params::formatDb (reduction, 1, true, false), text.withTrimmedTop (text.getHeight() * 0.5f - 2.0f).withTrimmedBottom (8.0f), juce::Justification::centredLeft, false);
}

//==============================================================================
ResponseView::ResponseView (StDnProcessor& p) : proc (p)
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
        const float target = proc.isBypassed() ? 0.0f : proc.getDenoiser().getResponseDb (hz);
        auto& s = shown[(size_t) i];
        if (std::abs (target - s) > 0.02f) { s += (target - s) * ease; dirty = true; }
    }
    if (dirty) repaint();
}

void ResponseView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    auto r = getLocalBounds().toFloat();
    const auto labels = r.removeFromBottom (12.0f);
    const auto a = r.withTrimmedTop (5.0f);
    auto x = [&] (float proportion) { return a.getX() + a.getWidth() * proportion; };
    auto y = [&] (float db) { return juce::jmap (juce::jlimit (-depthDb, 0.0f, db), -depthDb, 0.0f, a.getBottom(), a.getY()); };

    g.setFont (st::fonts::regular (9.0f));
    for (float hz : { 100.0f, 1000.0f, 10000.0f })
    {
        const float px = x (std::log (hz / minHz) / std::log (maxHz / minHz));
        st::paint::fadedLine (g, { px, a.getY() }, { px, a.getBottom() }, juce::Colours::white.withAlpha (0.07f), 1.0f, 0.3f);
        g.setColour (t.textFaint);
        g.drawText (hz >= 1000.0f ? juce::String ((int) hz / 1000) + "k" : juce::String ((int) hz), juce::Rectangle<float> (px - 16.0f, labels.getY(), 32.0f, labels.getHeight()), juce::Justification::centred, false);
    }
    st::paint::fadedLine (g, { a.getX(), y (0.0f) }, { a.getRight(), y (0.0f) }, juce::Colours::white.withAlpha (0.14f), 1.0f, 0.1f);

    juce::Path line;
    for (int i = 0; i < numPoints; ++i)
    {
        const juce::Point<float> p (x ((float) i / (float) (numPoints - 1)), y (shown[(size_t) i]));
        if (i == 0) line.startNewSubPath (p); else line.lineTo (p);
    }
    auto removed = line;
    removed.lineTo (a.getRight(), y (0.0f));
    removed.lineTo (a.getX(), y (0.0f));
    removed.closeSubPath();
    g.setColour (style::noiseColour().withAlpha (0.30f));
    g.fillPath (removed);
    juce::ColourGradient stroke (t.curve.withAlpha (0.0f), a.getX(), 0.0f, t.curve.withAlpha (0.0f), a.getRight(), 0.0f, false);
    stroke.addColour (0.08, t.curve.withAlpha (0.9f));
    stroke.addColour (0.92, t.curve.withAlpha (0.9f));
    g.setGradientFill (stroke);
    g.strokePath (line, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

} // namespace stdn
