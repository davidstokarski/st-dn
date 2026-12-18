#pragma once
#include "Display.h"

namespace stdn
{

/** ST DN's module in the multiview: a bypass switch, the level history with the threshold, the reduction and the three
    knobs. Other ST plug-ins render it off screen and forward the mouse, so it is knobs and self-handled clicks only. */
class DnStrip : public juce::Component, private juce::Timer
{
public:
    explicit DnStrip (StDnProcessor&);
    ~DnStrip() override { stopTimer(); }
    static int widthFor (int height);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    StDnProcessor& proc;
    st::HistoryReader reader;
    st::SmoothScroll scroll;
    std::vector<std::unique_ptr<st::Knob>> knobs;
    juce::Rectangle<int> nameArea, historyArea, powerArea;
    float reduction = 0.0f;

    void timerCallback() override;
};

} // namespace stdn
