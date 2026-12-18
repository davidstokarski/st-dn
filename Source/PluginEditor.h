#pragma once
#include "PluginProcessor.h"
#include "ui/Display.h"
#include "ui/Panels.h"

class StDnEditor : public st::EditorBase
{
public:
    explicit StDnEditor (StDnProcessor&);
    ~StDnEditor() override;

    static constexpr int designWidth = 900, designHeight = 560;
    static constexpr int footerHeight = 40;

    void openMultiView() { if (multiView == nullptr) toggleMultiView(); }   // tests / snapshots

private:
    StDnProcessor& proc;
    stdn::LevelView levels;
    stdn::MeterView meters;
    stdn::ControlBar controls;
    stdn::DetectionView detection;
    stdn::ResponseView response;
    stdn::FooterBar footer;
    std::unique_ptr<st::MultiView> multiView;
    st::Animated dim;
    std::unique_ptr<st::FrameClock> clock;
    juce::Image backdrop;
    float backdropScale = 0.0f;

    void layout (juce::Rectangle<int> body) override;
    void paintBackground (juce::Graphics&, juce::Rectangle<int> area) override;
    void paintOverlay (juce::Graphics&, juce::Rectangle<int> area) override;
    void onFrame (double dt);
    void toggleMultiView();
};
