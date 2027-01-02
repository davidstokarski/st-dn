#pragma once
#include "../PluginProcessor.h"
#include "LevelRaster.h"
#include "Style.h"

namespace stdn
{

//==============================================================================
/** What the detector says right now, for the light, the words beside it and the centre dial: one state, so they always
    agree. "Playing" while the guitar is above the threshold, otherwise the live reduction in dB. Word and number stay
    for a moment before they change, and fade into each other. */
class LiveReadout
{
public:
    explicit LiveReadout (StDnProcessor&);
    void tick (double dt);

    float light = 0.0f;             // the detection light, 0..1
    float reductionDb = 0.0f;       // <= 0
    bool idle = true;               // for a moment now, nothing has been heard or taken away (silence, bypass)

    /** The word and the number, as they should be drawn (compare to see whether anything moved). */
    struct Text
    {
        juce::String number { "0.0 dB" };
        int word = 0, purple = 0;           // in 1/50: "Playing" (50) or the number (0); the number's ink, faint to purple

        bool operator== (const Text&) const = default;
        float wordAlpha() const noexcept { return juce::jlimit (0.0f, 1.0f, (float) word * 0.04f - 1.0f); }
        float numberAlpha() const noexcept { return juce::jlimit (0.0f, 1.0f, 1.0f - (float) word * 0.04f); }
        juce::Colour numberInk (juce::Colour removing) const { return st::Theme::get().textFaint.interpolatedWith (removing, (float) purple * 0.02f); }
    };
    const Text& getText() const noexcept { return text; }

private:
    StDnProcessor& proc;
    st::LiveLevels live;
    st::Animated lamp, word, ink;
    Text text;
    bool playing = false, started = false;
    double sincePlaying = 0.0, sinceSwitch = 1.0, sinceNumber = 1.0, sinceAnything = 1.0;
};

//==============================================================================
/** The main display (see LevelRaster): the DI scrolling by on a dB scale. White above the threshold is what you hear,
    purple below it is the noise that is taken away. The threshold is a line you drag (anywhere along it, or by its
    pill handle): Shift drags finely, the wheel turns it, double-click types a value, Cmd / Ctrl / Alt-click resets, like
    a knob. The learned noise floor is a dotted line. The background is transparent. */
class LevelView : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr float rangeDb = 96.0f;

    explicit LevelView (StDnProcessor&);
    ~LevelView() override { if (dragging) endThreshold(); }     // (the window can close in the middle of a drag)

    void tick (double dt);
    void setSeconds (float s) { seconds = s; repaintPlot(); }

    /** The threshold's pill handle. */
    juce::Rectangle<float> handleBounds() const;

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    StDnProcessor& proc;
    st::HistoryReader reader;
    st::SmoothScroll scroll;
    LevelRaster raster;
    juce::int64 lastShown = -1;         // the newest frame of the history that can be seen: without any on screen nothing moves
    st::Animated flow;                  // the waves of the water travel with the history, and come to rest in silence
    double flowed = 0.0;
    bool started = false;
    st::Animated threshold;             // glides when a preset or automation moves it
    st::Animated lit, valueBelow, noiseAbove, noiseShown;
    float seconds = 4.0f, floorDb = -120.0f;
    bool hover = false, dragging = false, wheelOnLine = false;
    float dragStartDb = 0.0f;
    st::PointerTrail trail;
    st::WheelTurn wheel;
    st::ValueEntry entry;

    juce::String valueText;             // the threshold's value as outlines (it has a dark edge, so it reads on anything)
    juce::Path valueGlyphs, valueEdge;
    juce::Image floorDots;              // the noise floor's line, for one pixel scale
    float floorDotsScale = 0.0f;
    st::StillPicture<float> stillScale;                         // what stands still under and over the moving history, with all it depends on
    st::StillPicture<std::array<float, 3>> stillFloor;
    st::StillPicture<std::array<float, 4>> stillThreshold;

    float dbToY (float db) const;
    bool hits (juce::Point<float>) const;
    juce::Rectangle<int> valueArea() const;
    void typeThreshold();
    void beginThreshold();
    void setThreshold (float db);
    void setAsStep (float db);
    void showThreshold() { threshold.snap (proc.getThresholdDb()); repaintPlot(); }
    void endThreshold();
    void repaintPlot();
    juce::ColourGradient acrossPlot (juce::Colour) const;
    bool noiseLabelCrossed() const;
    void paintScale (juce::Graphics&) const;
    void paintNoiseFloor (juce::Graphics&);
    void paintThreshold (juce::Graphics&);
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
    std::array<int, 8> shown {};        // what the picture depends on, so meters that stand still cost nothing
    st::StillPicture<std::array<int, 2>> stillSlots;
    st::StillPicture<std::array<float, 4>> stillHolds;
    static void advance (Column&, st::MeterSource&, double dt);
    std::array<int, 8> visible() const;
    juce::Rectangle<float> barArea() const;
    /** Calls back for each bar: the column, which of its channels, and the slot the bar moves in. */
    template <typename Fn> void forEachBar (Fn&&) const;
    void paintSlots (juce::Graphics&) const;
    void paintBars (juce::Graphics&) const;
    void paintHolds (juce::Graphics&) const;
};

//==============================================================================
/** The detection light: lit while the detector hears guitar, dim while it hears noise, with the reduction in dB. */
class DetectionView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit DetectionView (const LiveReadout&);
    void tick();
    void paint (juce::Graphics&) override;

private:
    const LiveReadout& live;
    LiveReadout::Text shown;
    float light = 0.0f;
    st::StillPicture<std::pair<float, LiveReadout::Text>> still;
    void paintAll (juce::Graphics&) const;
};

//==============================================================================
/** What the dampening does to the spectrum right now: the live response of the six stages, 60 Hz to 12 kHz, hanging
    from 0 dB in purple; empty while there is nothing to take away. Its scale never changes, so it is painted by what lies below (paintScale). */
class ResponseView : public juce::Component, public juce::SettableTooltipClient
{
public:
    ResponseView (StDnProcessor&, const LiveReadout&);
    void tick (double dt);
    void paint (juce::Graphics&) override;

    static constexpr float plotWidth = style::u (426.0f), plotHeight = style::u (56.0f), margin = 4.0f;
    /** Grid and numbers around a plot whose top left is here. */
    static void paintScale (juce::Graphics&, juce::Point<float> plot);

private:
    static constexpr int numPoints = 64;
    static constexpr float minHz = 60.0f, maxHz = 12000.0f, floorDb = -60.0f, depthDb = 64.0f;   // exact down to -60 dB
    StDnProcessor& proc;
    const LiveReadout& live;
    std::array<float, numPoints> shown {};
    st::StillPicture<std::array<float, numPoints>> still;
    void paintAll (juce::Graphics&) const;
};

} // namespace stdn
