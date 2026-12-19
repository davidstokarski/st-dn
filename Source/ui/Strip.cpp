#include "Strip.h"

namespace stdn
{

namespace
{
    constexpr int nameWidth = 88;
    int knobWidth (int h)    { return juce::jlimit (58, 72, juce::roundToInt ((float) h * 0.44f)); }
    int historyWidth (int h) { return juce::jlimit (100, 220, juce::roundToInt ((float) h * 1.1f)); }
}

DnStrip::DnStrip (StDnProcessor& p) : proc (p), reader (p.getDenoiser().history, 1024, 600.0f)
{
    for (auto [id, label] : { std::pair { &ids::threshold, "Thresh" }, { &ids::strength, "Strength" }, { &ids::release, "Release" } })
    {
        auto k = std::make_unique<st::Knob> (proc.param (*id), &proc.undoManager, label);
        k->setSize (st::Knob::Size::small);
        k->setColour (st::Theme::get().accent);
        addAndMakeVisible (*k);
        knobs.push_back (std::move (k));
    }
    startTimerHz (30);
}

int DnStrip::widthFor (int h) { return nameWidth + historyWidth (h) + 12 + 3 * knobWidth (h) + 14; }

void DnStrip::resized()
{
    auto r = getLocalBounds();
    nameArea = r.removeFromLeft (nameWidth);
    powerArea = { nameArea.getX() + 4, nameArea.getY() + 4, 20, 20 };
    historyArea = r.removeFromLeft (historyWidth (getHeight())).reduced (0, 6);
    r.removeFromLeft (12);
    const int kw = knobWidth (getHeight()), kh = juce::jmin (r.getHeight() - 8, kw + 18);
    auto row = r.withSizeKeepingCentre (kw * (int) knobs.size(), kh).withX (r.getX());
    for (auto& k : knobs) k->setBounds (row.removeFromLeft (kw));
}

void DnStrip::timerCallback()
{
    const auto peak = reader.peakOfNewest (reader.update());
    const double before = scroll.getPosition();
    const float threshold = proc.getThresholdDb();
    if (std::abs (scroll.update (1.0 / 30.0, reader.end(), reader.getFrameRate()) - before) > 1.0e-3 || ! juce::exactlyEqual (threshold, shownThreshold))
        repaint (historyArea.expanded (2));
    shownThreshold = threshold;

    const bool bypassed = proc.isBypassed();
    reduction += 0.4f * ((bypassed ? 0.0f : peak.grDb) - reduction);
    if (const int tenths = reduction < -0.05f ? juce::roundToInt (reduction * 10.0f) : 0; tenths != shownTenths || bypassed != shownBypassed)
    {
        shownTenths = tenths;
        shownBypassed = bypassed;
        repaint (nameArea);
    }
}

void DnStrip::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    g.setColour (t.bg1);
    g.fillRect (getLocalBounds());
    const auto name = nameArea.toFloat();
    st::icons::draw (g, st::icons::Icon::power, powerArea.toFloat().reduced (3.0f), proc.isBypassed() ? t.warning : t.silkInkQuiet, 1.4f);

    auto text = name.withSizeKeepingCentre (name.getWidth() - 8.0f, 34.0f);
    g.setFont (st::fonts::semibold (14.0f));
    g.setColour (style::accentInk (0.2f));
    g.drawText ("Denoise", text.removeFromTop (17.0f), juce::Justification::centred, false);
    g.setFont (st::fonts::semibold (12.0f));
    g.setColour (reduction < -0.05f ? style::noiseColour().interpolatedWith (juce::Colours::white, 0.2f) : t.textFaint);
    g.drawText (st::params::formatDb (reduction < -0.05f ? reduction : 0.0f, 1, true, false), text, juce::Justification::centred, false);

    // the window's display in small: three seconds
    const auto h = historyArea.toFloat();
    LevelRaster::Layout l;
    l.area = h;
    l.zeroY = h.getY() + 5.0f;
    l.rangeDb = LevelView::rangeDb;
    l.pxPerDb = (h.getHeight() - 5.0f) / l.rangeDb;
    l.fadeFrom = h.getY() + h.getHeight() * 0.72f;
    l.waterY = l.zeroY - l.pxPerDb * juce::jlimit (-l.rangeDb, 0.0f, proc.getThresholdDb());
    l.leftFade = h.getWidth() * 0.12f;
    l.rightFade = h.getWidth() * 0.06f;
    l.unit = 0.7f;
    l.outputThreads = 2;
    l.waterThreads = 4;
    l.noiseThreads = 2;
    l.gridStepDb = 24.0f;
    l.noise = style::noiseColour();
    raster.set (reader, scroll.getPosition(), 3.0 * reader.getFrameRate() / (double) juce::jmax (1.0f, h.getWidth()), l);
    raster.draw (g, *this);
    st::paint::fadedLine (g, { h.getX(), l.waterY }, { h.getRight(), l.waterY }, style::accentInk (0.25f).withAlpha (0.75f), 1.1f, 0.12f);
}

void DnStrip::mouseDown (const juce::MouseEvent& e)
{
    if (! powerArea.expanded (2).contains (e.getPosition())) return;
    auto& p = proc.param (ids::bypass);
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.getValue() > 0.5f ? 0.0f : 1.0f);
    p.endChangeGesture();
    repaint();
}

} // namespace stdn
