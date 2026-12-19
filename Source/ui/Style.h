#pragma once
#include <st_shell/st_shell.h>

namespace stdn::style
{

/** ST DN's identity: the family's near-black graphite in the silk style. Two hues only: warm white (Theme::accent) for
    everything you set, purple (noiseColour) for the noise that is taken away. Called once from the processor constructor. */
void applyTheme();

juce::Colour noiseColour();

/** The design was drawn 1300 px wide, the window is 900: lengths and text sizes in the UI code are the drawing's. */
constexpr float u (float drawn) { return drawn * (900.0f / 1300.0f); }
/** Font height for a text size of the drawing (Inter's line is 1.21 times its size). */
constexpr float type (float drawn) { return u (drawn) * 1.21f; }

/** The whole window behind everything: neutral graphite, lighter at the top, with the header and footer strips. */
void paintBackdrop (juce::Graphics&, juce::Rectangle<float> window, float headerBottom, float footerTop);

/** Face of a knob on glass: dark, with a thin outline that is open at the bottom. `lift` lightens it (hover, drag). */
void paintKnobFace (juce::Graphics&, juce::Point<float> centre, float radius, float lift = 0.0f);

/** Knob travel: -140..+140 degrees from 12 o'clock. */
constexpr float knobTravel = 140.0f * juce::MathConstants<float>::pi / 180.0f;
inline float knobAngle (float normalised) { return knobTravel * (2.0f * normalised - 1.0f); }
/** An arc with round ends (angles from 12 o'clock); a dot when both ends meet. */
void strokeArc (juce::Graphics&, juce::Point<float> centre, float radius, float from, float to, float width);
/** A short radial mark with round ends. */
void addRadial (juce::Path&, juce::Point<float> centre, float angle, float r0, float r1);

/** Writes one line standing on `baseline`: centred on x, or starting / ending there. */
void textOn (juce::Graphics&, const juce::String&, const juce::Font&, float x, float baseline,
             juce::Justification = juce::Justification::horizontallyCentred);

/** Warm white a little lighter: lines and words on the dark display. */
juce::Colour accentInk (float white);
/** The darkest round surface (around the centre dial) and its unlit ticks. */
juce::Colour dialWell();
juce::Colour dialTick();

} // namespace stdn::style
