#pragma once
#include <st_shell/st_shell.h>

namespace stdn
{

/** Parameter IDs. Permanent: never rename them after a release (sessions and presets depend on them). */
namespace ids
{
    inline const juce::String threshold = "threshold";
    inline const juce::String strength  = "strength";
    inline const juce::String release   = "release";
    inline const juce::String delta     = "delta";      // listen to what is removed
    inline const juce::String bypass    = "bypass";
}

/** Limits shared by the DSP, the UI and the tests. */
namespace limits
{
    constexpr float thresholdMin = -90.0f, thresholdMax = 0.0f, thresholdDefault = -50.0f;   // dBFS peak
    constexpr float releaseMin = 1.0f, releaseMax = 300.0f, releaseDefault = 15.0f;          // ms
    constexpr float strengthDefault = 80.0f;                                                 // %
}

/** Parameters that belong to the session, never to a preset or an A/B slot. */
juce::StringArray getSessionParameters();

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace stdn
