#pragma once
#include "../PluginProcessor.h"
#include "Style.h"

namespace stdn
{

//==============================================================================
/** The main display: the DI scrolling by on a dB scale. Lime is what comes out, ember is what is taken away between the
    input and the output. The threshold is a dashed line with a pill handle (drag it anywhere along the line); the
    learned noise floor is a faint line under it. */
class LevelView : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr float rangeDb = 96.0f;

    explicit LevelView (StDnProcessor&);

    void tick (double dt);
    void setSeconds (float s) { seconds = s; repaint(); }

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    StDnProcessor& proc;
    st::HistoryReader reader;
    st::SmoothScroll scroll;
    st::Animated threshold;   // glides when a preset or automation moves it
    float seconds = 4.0f, shownFloor = -120.0f;
    bool hover = false, dragging = false;
    float dragDb = 0.0f, lastY = 0.0f;

    juce::Rectangle<float> plot() const;
    float dbToY (float db) const;
    juce::Rectangle<float> handleBounds() const;
    bool hits (juce::Point<float>) const;
    void setThreshold (float db);
};

//==============================================================================
/** Input and output peak meters with held readouts. Click to reset. */
class MeterView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MeterView (StDnProcessor&);
    void tick (double dt);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    struct Column { std::array<float, 2> db { -120.0f, -120.0f }; float hold = -120.0f; double held = 0.0; int channels = 2; };
    StDnProcessor& proc;
    Column in, out;
    static bool advance (Column&, st::MeterSource&, double dt);
};

//==============================================================================
/** The detection light: lit while the detector hears guitar, dim while it hears noise, with the reduction in dB. */
class DetectionView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit DetectionView (StDnProcessor&);
    void tick (double dt);
    void paint (juce::Graphics&) override;

private:
    StDnProcessor& proc;
    st::LiveLevels live;
    st::Animated light;
    float reduction = 0.0f;
};

//==============================================================================
/** What the dampening does to the spectrum right now: the live response of the six stages, 60 Hz to 12 kHz. */
class ResponseView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit ResponseView (StDnProcessor&);
    void tick (double dt);
    void paint (juce::Graphics&) override;

private:
    static constexpr int numPoints = 48;
    static constexpr float minHz = 60.0f, maxHz = 12000.0f, depthDb = 60.0f;
    StDnProcessor& proc;
    std::array<float, numPoints> shown {};
};

} // namespace stdn
