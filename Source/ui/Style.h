#pragma once
#include <st_shell/st_shell.h>

namespace stdn::style
{

/** ST DN's identity: the shared ST tokens recoloured cool graphite, with an electric lime accent (the guitar that stays,
    rims, the detection light) and a muted ember for the noise that goes. Called once from the processor constructor. */
void applyTheme();

void paintBackdrop (juce::Graphics&, juce::Rectangle<float> area);
/** Footer tray: dark, rounded top corners, faded top edge light. */
void paintTray (juce::Graphics&, juce::Rectangle<float> area);
/** Translucent glass box for the control bar, with a tapered top-edge light. */
void paintGlass (juce::Graphics&, juce::Rectangle<float> box, float radius);

juce::Colour noiseColour();   // what is being removed

} // namespace stdn::style
