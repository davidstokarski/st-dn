#include "PluginEditor.h"

using namespace stdn;

static constexpr int displayY = 37;                        // the level display starts right under the header
static constexpr float headerScale = StDnEditor::headerBottom / (float) st::EditorBase::headerHeight;

StDnEditor::StDnEditor (StDnProcessor& p)
    : EditorBase (p, designWidth, designHeight), proc (p), live (p), levels (p),
      glass (levels, [this] (juce::Graphics& g, juce::Rectangle<int>)
      {
          g.setOrigin (0, -displayY);   // the pane paints in the display's coordinates
          paintBackground (g, { 0, 0, designWidth, designHeight });
      }),
      meters (p), controls (p), detection (live), response (p, live), dial (p, live), footer (p)
{
    header.setProductName ("DN");
    header.setLogoColour (st::Theme::get().silkMark);
    header.setMultiViewCallback ([this] { toggleMultiView(); });

    auto& content = getContent();
    for (juce::Component* c : { (juce::Component*) &levels, (juce::Component*) &glass, (juce::Component*) &meters, (juce::Component*) &controls,
                                (juce::Component*) &detection, (juce::Component*) &response, (juce::Component*) &dial, (juce::Component*) &footer,
                                (juce::Component*) &headerLayer })
        content.addAndMakeVisible (c);
    headerLayer.setInterceptsMouseClicks (false, true);
    headerLayer.addAndMakeVisible (header);

    // The display has faded out where the bar begins, so nothing moves behind the glass: one picture does.
    glass.setBehindPainter ([] (juce::Graphics&) {});
    glass.setRadius (style::u (22.0f));
    glass.setBufferedToImage (true);
    controls.setBufferedToImage (true);
    footer.setBufferedToImage (true);
    header.setBufferedToImage (true);

    levels.onTypeThreshold = [this] { dial.showTextEntry(); };

    const auto seconds = (float) (double) proc.uiState.getProperty ("displaySeconds", 4.0);
    levels.setSeconds (seconds);
    footer.setSeconds (seconds);
    footer.onSecondsChanged = [this] (float s)
    {
        proc.uiState.setProperty ("displaySeconds", s, nullptr);
        levels.setSeconds (s);
    };

    dim.snap (proc.isBypassed() ? 1.0f : 0.0f);
    clock = std::make_unique<st::FrameClock> (levels, [this] (double dt) { onFrame (dt); });
    relayout();
}

StDnEditor::~StDnEditor()
{
    clock.reset();
    multiView.reset();
}

void StDnEditor::onFrame (double dt)
{
    live.tick (dt);
    levels.tick (dt);
    meters.tick (dt);
    detection.tick();
    response.tick (dt);
    dial.tick();
    dim.setTarget (proc.isBypassed() ? 1.0f : 0.0f);
    if (dim.tick (dt, 10.0f)) getContent().repaint (0, displayY, designWidth, (int) std::ceil (footerTop) - displayY);
}

void StDnEditor::layout (juce::Rectangle<int>)
{
    using style::u;
    const auto all = getContent().getLocalBounds();
    headerLayer.setTransform (juce::AffineTransform::scale (headerScale));
    headerLayer.setBounds (0, 0, juce::roundToInt ((float) designWidth / headerScale), juce::roundToInt ((float) designHeight / headerScale));
    header.setBounds (0, 0, headerLayer.getWidth(), headerHeight);

    levels.setBounds (0, displayY, 786, 424 - displayY);
    meters.setBounds (795, 43, 88, 386);
    footer.setBounds (all.withTop ((int) footerTop));

    const juce::Rectangle<int> bar (14, 442, 872, 73);
    glass.setGlassBounds (bar);
    controls.setBounds (bar);
    detection.setBounds (40, 450, 120, 58);
    constexpr int m = (int) ResponseView::margin;
    response.setBounds (juce::roundToInt (u (784.0f)) - m, juce::roundToInt (u (660.0f)) - m,
                        (int) std::ceil (ResponseView::plotWidth) + 2 * m, (int) std::ceil (ResponseView::plotHeight) + 2 * m);
    dial.setBounds (juce::roundToInt (u (650.0f) - ThresholdDial::middleX), juce::roundToInt (u (646.0f) - ThresholdDial::middleY),
                    ThresholdDial::size, ThresholdDial::size);
    if (multiView != nullptr) multiView->setBounds (all);
}

void StDnEditor::paintBackground (juce::Graphics& g, juce::Rectangle<int> area)
{
    // static: render once per physical scale, blit afterwards
    const float pixelScale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto full = getContent().getLocalBounds();
    if (backdrop.isNull() || std::abs (pixelScale - backdropScale) > 0.01f)
    {
        backdropScale = pixelScale;
        backdrop = juce::Image (juce::Image::RGB, juce::roundToInt ((float) full.getWidth() * pixelScale),
                                juce::roundToInt ((float) full.getHeight() * pixelScale), true);   // (its last row may be half covered)
        {
            juce::Graphics bg (backdrop);
            bg.addTransform (juce::AffineTransform::scale (pixelScale));
            style::paintBackdrop (bg, full.toFloat(), headerBottom, footerTop);
        }
        // a trace of noise, so the long dark gradient shows no bands
        juce::Random rng (0x5717);
        juce::Image::BitmapData bd (backdrop, juce::Image::BitmapData::readWrite);
        for (int y = 0; y < bd.height; ++y)
            for (int x = 0; x < bd.width; ++x)
            {
                auto* p = bd.getPixelPointer (x, y);
                const float n = rng.nextFloat() + rng.nextFloat() - 0.5f;
                for (int c = 0; c < 3; ++c) p[c] = (juce::uint8) juce::jlimit (0, 255, (int) std::floor ((float) p[c] + n));
            }
    }
    g.setOpacity (1.0f);
    g.drawImage (backdrop, area.toFloat(), juce::RectanglePlacement::stretchToFit);
}

void StDnEditor::paintOverlay (juce::Graphics& g, juce::Rectangle<int>)
{
    // bypassed: the window dims (the footer stays bright, so Bypass is easy to find again)
    if (dim.current < 0.001f || multiView != nullptr) return;
    g.setColour (juce::Colours::black.withAlpha (0.42f * dim.current));
    g.fillRect (juce::Rectangle<float> (0.0f, headerBottom, (float) designWidth, footerTop - headerBottom));
}

void StDnEditor::toggleMultiView()
{
    if (multiView != nullptr) { multiView.reset(); return; }
    multiView = std::make_unique<st::MultiView> (proc, st::MultiView::Options { .leftmostKind = "ST DN" });
    multiView->onClose = [this]
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<StDnEditor> (this)]
        {
            if (safe != nullptr && safe->multiView != nullptr) safe->toggleMultiView();
        });
    };
    getContent().addAndMakeVisible (*multiView);
    multiView->setBounds (getContent().getLocalBounds());
    multiView->toFront (true);
}
