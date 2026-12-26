#pragma once
#include "Display.h"

namespace stdn
{

/** A knob of the glass bar: st::Knob with every gesture, drawn as a dark face in a thin open outline with a warm white
    value arc. The caption turns into the value while the knob is hovered or dragged. */
class PanelKnob : public st::Knob
{
public:
    PanelKnob (juce::RangedAudioParameter&, juce::UndoManager*, const juce::String& label);
    /** Puts the middle of the face here (parent coordinates); the caption follows below. */
    void place (juce::Point<float> middle);
    void paint (juce::Graphics&) override;
    void childBoundsChanged (juce::Component*) override;

private:
    const juce::String caption;
    juce::Point<float> centre;
    static constexpr float radius = style::u (30.0f), captionDrop = style::u (54.0f);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PanelKnob)
};

//==============================================================================
/** The large Threshold dial on the middle of the bar: an st::Knob in every gesture, with the value written in it. The
    73 ticks around it are a meter (0..60 dB), lit in purple by the live reduction, which is also written in the open
    bottom ("Playing" while the guitar is). Only the ticks and the words that change are repainted. */
class ThresholdDial : public st::Knob
{
public:
    ThresholdDial (StDnProcessor&, const LiveReadout&);
    static constexpr int size = 164;
    static constexpr float middleX = 82.0f, middleY = 81.2f, outerRadius = style::u (92.0f);

    void tick();
    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void childBoundsChanged (juce::Component*) override;

private:
    const LiveReadout& live;
    LiveReadout::Text shown;
    static constexpr int numTicks = 73;
    static constexpr float fullScaleDb = 60.0f;
    float lit = 0.0f;                // ticks lit, with a fraction for the one that is fading in
    juce::Image base;                // shadow, disc, unlit ticks and face for one pixel scale
    float baseScale = 0.0f;
    st::StillPicture<std::array<float, 3>> stillDial;
    st::StillPicture<std::pair<float, LiveReadout::Text>> stillLive;

    juce::Point<float> middle() const { return { middleX, middleY }; }
    void renderBase (float scale);
    void paintStill (juce::Graphics&);
    void paintLive (juce::Graphics&) const;
    void addTick (juce::Path&, int index) const;
    juce::Rectangle<int> tickArea (int first, int last) const;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ThresholdDial)
};

//==============================================================================
/** What stands still on the glass bar: Strength and Release, the divider and the scale of the response pane. The glass
    below it and the live views on it (detection, response, centre dial) belong to the editor: they animate, this is
    cached. */
class ControlBar : public juce::Component
{
public:
    explicit ControlBar (StDnProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    st::Knob& getStrength() noexcept { return strength; }
    st::Knob& getRelease() noexcept { return release; }

private:
    PanelKnob strength, release;
};

//==============================================================================
/** Bottom strip: display time, Delta (listen to what is removed), bypass. */
class FooterBar : public juce::Component
{
public:
    explicit FooterBar (StDnProcessor&);
    std::function<void (float seconds)> onSecondsChanged;
    void setSeconds (float);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    /** Plain text; a small light comes on in front of it while it is on. */
    struct Switch : public st::ToggleChip
    {
        Switch (juce::RangedAudioParameter&, juce::UndoManager*, const juce::String& name, juce::Colour restingInk);
        void paint (juce::Graphics&) override;
        const juce::String name;
        const juce::Colour resting;
    };
    st::FlatButton speed { "", "How much time the display shows" };
    Switch delta, bypass;
    float seconds = 4.0f;
};

} // namespace stdn
