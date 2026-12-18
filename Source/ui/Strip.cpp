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
        k->setLook (st::Knob::Look::arc);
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
    scroll.update (1.0 / 30.0, reader.end(), reader.getFrameRate());
    reduction += 0.4f * ((proc.isBypassed() ? 0.0f : peak.grDb) - reduction);
    repaint (historyArea.expanded (2));
    repaint (nameArea);
}

void DnStrip::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    g.setColour (t.bg1);
    g.fillRect (getLocalBounds());
    const auto name = nameArea.toFloat();
    g.setGradientFill (juce::ColourGradient (t.displayGlow.withAlpha (0.42f), name.getCentreX(), name.getY() + name.getHeight() * 0.3f,
                                             t.displayGlow.withAlpha (0.0f), name.getRight() + 10.0f, name.getBottom(), true));
    g.fillRect (name);
    st::paint::fadedLine (g, { name.getRight() - 0.5f, 6.0f }, { name.getRight() - 0.5f, (float) getHeight() - 6.0f }, juce::Colours::white.withAlpha (0.08f), 1.0f, 0.3f);
    st::icons::draw (g, st::icons::Icon::power, powerArea.toFloat().reduced (3.0f), proc.isBypassed() ? t.warning : t.textDim.withAlpha (0.7f), 1.4f);

    auto text = name.withSizeKeepingCentre (name.getWidth() - 8.0f, 34.0f);
    g.setFont (st::fonts::semibold (13.0f));
    g.setColour (t.text);
    g.drawText ("Denoise", text.removeFromTop (17.0f), juce::Justification::centred, false);
    g.setFont (st::fonts::semibold (12.0f));
    g.setColour (reduction < -0.05f ? style::noiseColour() : t.textFaint);
    g.drawText (st::params::formatDb (reduction, 1, true, false), text, juce::Justification::centred, false);

    const auto h = historyArea.toFloat();
    g.setColour (juce::Colours::black.withAlpha (0.3f));
    g.fillRoundedRectangle (h, 5.0f);
    constexpr float range = LevelView::rangeDb;
    auto yOf = [&] (float db) { return juce::jmap (juce::jlimit (-range, 0.0f, db), -range, 0.0f, h.getBottom() - 2.0f, h.getY() + 3.0f); };
    st::HistoryPaths paths;
    paths.build (reader, scroll.getPosition(), h.getX() - 2.0f, h.getRight(), 3.0 * reader.getFrameRate() / (double) juce::jmax (1.0f, h.getWidth()),
                 yOf, [] (float) { return 0.0f; }, h.getBottom(), h.getY());
    juce::Graphics::ScopedSaveState save (g);
    juce::Path clip;
    clip.addRoundedRectangle (h, 5.0f);
    g.reduceClipRegion (clip);
    g.setColour (style::noiseColour().withAlpha (0.45f));
    g.fillPath (paths.inFill);
    g.setColour (t.accent.interpolatedWith (t.bg0, 0.55f));
    g.fillPath (paths.outFill);
    g.setColour (t.accent2.withAlpha (0.8f));
    g.strokePath (paths.outLine, juce::PathStrokeType (0.9f));
    const float y = yOf (proc.getThresholdDb());
    const float dashes[] = { 3.0f, 3.0f };
    g.setColour (t.text.withAlpha (0.6f));
    g.drawDashedLine ({ h.getX() + 4.0f, y, h.getRight() - 4.0f, y }, dashes, 2, 1.0f);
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
