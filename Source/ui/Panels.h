#pragma once
#include "Display.h"

namespace stdn
{

/** The controls: a translucent bar with Threshold, the Strength hero knob and Release hanging from it. The live
    detection and response views sit on its ends (placed by the editor: they animate, the bar is cached). */
class ControlBar : public juce::Component
{
public:
    static constexpr int height = 136;
    static constexpr int sideWidth = 236;   // room for the live views at each end

    explicit ControlBar (StDnProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    /** The glass box the knobs hang from. */
    juce::Rectangle<int> getBox() const { return box.toNearestInt(); }

private:
    st::Knob threshold, strength, release;
    juce::Rectangle<float> box;
};

//==============================================================================
/** Bottom tray: display speed, Delta (listen to what is removed), bypass. */
class FooterBar : public juce::Component
{
public:
    explicit FooterBar (StDnProcessor&);
    std::function<void (float seconds)> onSecondsChanged;
    void setSeconds (float);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    st::FlatButton speed { "", "How much time the display shows" };
    st::ToggleChip delta, bypass;
    float seconds = 4.0f;
    std::vector<float> dividers;
};

} // namespace stdn
