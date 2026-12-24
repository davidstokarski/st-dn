#include "Strip.h"
#include "Style.h"

namespace stdn
{

DnStrip::DnStrip (StDnProcessor& p) : CardView (p), proc (p), history (p.getDenoiser().history) {}

void DnStrip::paintPicture (juce::Graphics& g, juce::Rectangle<float> r, Mode mode)
{
    const auto& t = st::Theme::get();
    const bool small = mode == Mode::small, open = mode == Mode::open;
    const auto noise = style::noiseColour();
    const float line = juce::jmin (r.getBottom() - 8.0f, yOf (proc.getThresholdDb(), r));

    // the level on its way in, cut in two by the threshold
    const int n = juce::jlimit (30, 240, juce::roundToInt (r.getWidth() / 2.0f));
    history.steps (n, level, change);
    const auto curve = st::card::line (n - 1, [&] (float x)
    {
        const auto i = (size_t) juce::roundToInt (x * (float) (n - 1));
        return juce::Point<float> (r.getX() + x * r.getWidth(), juce::jlimit (r.getY() + 26.0f, r.getBottom() + 3.0f, yOf (level[i] - change[i], r)));
    });
    auto part = [&] (juce::Rectangle<float> where, juce::Colour ink, float top, float bottom, bool above, float width)
    {
        const juce::Graphics::ScopedSaveState state (g);
        if (! g.reduceClipRegion (where.getSmallestIntegerContainer())) return;
        auto body = above ? st::card::filled (curve, line) : st::card::filled (curve, r.getBottom() + 4.0f);
        g.setGradientFill (juce::ColourGradient (ink.withAlpha (top), 0.0f, where.getY(), ink.withAlpha (bottom), 0.0f, where.getBottom(), false));
        g.fillPath (body);
        g.setColour (above ? t.curve : ink);
        g.strokePath (curve, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    part (r.withBottom (line), t.spectrum, 0.42f, 0.06f, true, small ? 1.8f : 1.5f);
    part (r.withTop (line), noise, 0.6f, 0.08f, false, 1.8f);

    st::paint::fadedLine (g, { r.getX(), line }, { r.getRight(), line }, t.accent.withAlpha (0.8f), 1.2f, 0.12f);
    if (small) return;
    st::card::pill (g, { r.getRight() - (open ? 52.0f : 26.0f), line }, t.accent, open, open, activeHandle() == 0);
    if (const float floorDb = proc.getDenoiser().getNoiseFloorDb(); floorDb > -119.0f && floorDb < 0.0f && r.getWidth() > 190.0f)
        st::card::text (g, "Noise " + st::card::signedText (floorDb, 0) + " dB", r.getRight() - (open ? 30.0f : 36.0f), r.getY() + 20.0f, 12.0f, noise.interpolatedWith (juce::Colours::white, 0.35f),
                        juce::Justification::right);
}

st::CardView::Heading DnStrip::getHeading() const
{
    const bool listens = proc.param (ids::delta).getValue() > 0.5f;
    return { listens ? "Noise Only" : "Clean", {}, st::Theme::get().accent, [this, listens]
    {
        // listen to what is taken away, or to the result
        const_cast<DnStrip*> (this)->setValue (proc.param (ids::delta), listens ? 0.0f : 1.0f);
        const_cast<DnStrip*> (this)->tick (0.0);
    } };
}

std::vector<st::CardView::Handle> DnStrip::getHandles (juce::Rectangle<float> r) const
{
    Handle h;
    h.area = juce::Rectangle<float> (42.0f, 22.0f).withCentre ({ r.getRight() - 52.0f, juce::jmin (r.getBottom() - 8.0f, yOf (proc.getThresholdDb(), r)) });
    h.name = "Threshold";
    h.y = &proc.param (ids::threshold);
    h.yValue = [r] (float y) { return (r.getY() + 30.0f - y) / (r.getHeight() - 32.0f) * rangeDb; };
    return { h };
}

std::vector<st::CardView::KnobSpec> DnStrip::getKnobs() const
{
    return { { &proc.param (ids::threshold), "Threshold", {}, false, [] (float v) { return st::card::signedText (v); } }, { &proc.param (ids::strength), "Strength" }, { &proc.param (ids::release), "Release" } };
}

} // namespace stdn
