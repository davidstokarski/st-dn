#include "PluginEditor.h"

using namespace stdn;

StDnEditor::StDnEditor (StDnProcessor& p)
    : EditorBase (p, designWidth, designHeight), proc (p), levels (p), meters (p), controls (p), detection (p), response (p), footer (p)
{
    header.setProductName ("DN");
    header.setMultiViewCallback ([this] { toggleMultiView(); });

    auto& content = getContent();
    for (juce::Component* c : { (juce::Component*) &levels, (juce::Component*) &meters, (juce::Component*) &controls,
                                (juce::Component*) &detection, (juce::Component*) &response, (juce::Component*) &footer })
        content.addAndMakeVisible (c);
    controls.setBufferedToImage (true);
    footer.setBufferedToImage (true);
    header.setBufferedToImage (true);
    header.toFront (false);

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
    levels.tick (dt);
    meters.tick (dt);
    detection.tick (dt);
    response.tick (dt);
    dim.setTarget (proc.isBypassed() ? 1.0f : 0.0f);
    if (dim.tick (dt, 10.0f)) getContent().repaint (0, headerHeight, designWidth, designHeight - headerHeight - footerHeight);
}

void StDnEditor::layout (juce::Rectangle<int>)
{
    const auto all = getContent().getLocalBounds();
    footer.setBounds (all.withTop (designHeight - footerHeight));
    controls.setBounds (12, footer.getY() - ControlBar::height - 4, designWidth - 24, ControlBar::height);
    const auto display = juce::Rectangle<int> (0, headerHeight, designWidth, controls.getY() - headerHeight + 8);
    meters.setBounds (designWidth - 104, display.getY() + 8, 88, display.getHeight() - 14);
    levels.setBounds (display.withRight (meters.getX() - 8));

    const auto box = controls.getBox().translated (controls.getX(), controls.getY());
    detection.setBounds (box.withWidth (ControlBar::sideWidth).reduced (12, 4));
    response.setBounds (box.withLeft (box.getRight() - ControlBar::sideWidth).reduced (14, 4));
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
                                juce::roundToInt ((float) full.getHeight() * pixelScale), false);
        juce::Graphics bg (backdrop);
        bg.addTransform (juce::AffineTransform::scale (pixelScale));
        style::paintBackdrop (bg, full.toFloat());
    }
    g.drawImage (backdrop, area.toFloat(), juce::RectanglePlacement::stretchToFit);
}

void StDnEditor::paintOverlay (juce::Graphics& g, juce::Rectangle<int>)
{
    // bypassed: the window dims (the footer stays bright, so Bypass is easy to find again)
    if (dim.current < 0.001f || multiView != nullptr) return;
    g.setColour (juce::Colours::black.withAlpha (0.42f * dim.current));
    g.fillRect (0, headerHeight, designWidth, designHeight - headerHeight - footerHeight);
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
