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
    /** The strips at the top and bottom, as drawn. */
    static constexpr float headerBottom = stdn::style::u (54.0f), footerTop = stdn::style::u (760.0f);

    void openMultiView() { if (multiView == nullptr) toggleMultiView(); }   // tests / snapshots
    stdn::LevelView& getLevelView() noexcept { return levels; }
    stdn::ThresholdDial& getDial() noexcept { return dial; }
    std::array<st::Knob*, 3> getKnobs() noexcept { return { &dial, &controls.getStrength(), &controls.getRelease() }; }
    /** Tests: stops the display clock; frames are then advanced with stepFrame. */
    void driveFramesManually() { clock.reset(); }
    void stepFrame (double dt) { onFrame (dt); }

private:
    StDnProcessor& proc;
    stdn::LiveReadout live;
    stdn::LevelView levels;
    st::FrostPane glass;
    stdn::MeterView meters;
    stdn::ControlBar controls;
    stdn::DetectionView detection;
    stdn::ResponseView response;
    stdn::ThresholdDial dial;
    stdn::FooterBar footer;
    juce::Component headerLayer;   // the shell's header (and what opens from it) at the size it is drawn here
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
