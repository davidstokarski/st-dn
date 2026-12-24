#include "Params.h"

namespace stdn
{

using namespace st::params;

juce::StringArray getSessionParameters() { return { ids::delta, ids::bypass }; }

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    // Levels below 0 dBFS only: typing "46" into the threshold means -46 dB.
    const auto thresholdText = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction ([] (float v, int) { return formatDb (v, 1, false, false); })
        .withValueFromStringFunction ([] (const juce::String& s) { return -std::abs (parseDb (s.trim())); })
        .withLabel ("dB");
    const auto percentText = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; })
        .withValueFromStringFunction ([] (const juce::String& s) { return plainNumbers (s).retainCharacters (".0123456789").getFloatValue(); })
        .withLabel ("%");

    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (makeFloat (ids::threshold, "Threshold", linear (limits::thresholdMin, limits::thresholdMax, 0.1f), limits::thresholdDefault, thresholdText));
    layout.add (makeFloat (ids::strength, "Strength", linear (0.0f, 100.0f, 0.1f), limits::strengthDefault, percentText));
    layout.add (makeFloat (ids::release, "Release", logarithmic (limits::releaseMin, limits::releaseMax), limits::releaseDefault, msAttributes()));
    layout.add (makeBool (ids::delta, "Listen to Removed", false));
    layout.add (makeBool (ids::bypass, "Bypass", false));
    return layout;
}

} // namespace stdn
