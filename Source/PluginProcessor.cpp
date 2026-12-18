#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "FactoryPresets.h"
#include "ui/Strip.h"
#include "ui/Style.h"

using namespace stdn;

namespace
{
    constexpr int kChunk = 64;   // parameter update granularity (samples)
    const juce::Identifier kProfile ("noiseProfile");
}

StDnProcessor::StDnProcessor()
    : ProcessorBase (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true),
                     createParameterLayout())
{
    refs.threshold.bind (apvts, ids::threshold);
    refs.strength.bind (apvts, ids::strength);
    refs.release.bind (apvts, ids::release);
    refs.delta.bind (apvts, ids::delta);
    refs.bypass.bind (apvts, ids::bypass);

    registerFactoryPresets (presets);
    style::applyTheme();                         // cool graphite with an electric lime accent
    st::Knob::setDoubleClickEntersValue (true);  // Pro-style: double-click types a value, Cmd-click resets
    ab.keepParameters = getSessionParameters();
    presets.keepParameters = getSessionParameters();
}

StDnProcessor::~StDnProcessor() { unregisterInstance(); }

void StDnProcessor::updateSettings() noexcept
{
    dsp::Settings s;
    s.thresholdDb = refs.threshold.get();
    s.strength = refs.strength.get() * 0.01f;
    s.releaseMs = refs.release.get();
    s.delta = refs.delta.getBool();
    s.bypass = refs.bypass.getBool();
    denoiser.setSettings (s);
}

void StDnProcessor::prepareToPlay (double sampleRate, int)
{
    prepareShell (sampleRate);
    updateSettings();
    denoiser.prepare (sampleRate, juce::jlimit (1, 2, getMainBusNumOutputChannels()));
    setLatencySamples (0);
}

void StDnProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int total = buffer.getNumSamples();
    auto main = getBusBuffer (buffer, false, 0);
    const int channels = juce::jmin (2, main.getNumChannels());
    if (channels == 0) return;

    inputMeter.push (main.getArrayOfReadPointers(), channels, total);
    for (int start = 0; start < total; start += kChunk)
    {
        float* io[2] = { main.getWritePointer (0, start), channels > 1 ? main.getWritePointer (1, start) : nullptr };
        updateSettings();
        denoiser.process (io, channels, juce::jmin (kChunk, total - start));
    }
    outputMeter.push (main.getArrayOfReadPointers(), channels, total);
}

//==============================================================================
void StDnProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    uiState.setProperty (kProfile, denoiser.getProfile(), nullptr);
    ProcessorBase::getStateInformation (dest);
}

void StDnProcessor::setStateInformation (const void* data, int size)
{
    ProcessorBase::setStateInformation (data, size);
    const auto profile = uiState.getProperty (kProfile).toString();
    if (profile.isNotEmpty()) denoiser.setProfile (profile);
}

//==============================================================================
juce::AudioProcessorEditor* StDnProcessor::createEditor() { return new StDnEditor (*this); }
std::unique_ptr<juce::Component> StDnProcessor::createStripView() { return std::make_unique<DnStrip> (*this); }
int StDnProcessor::getStripWidth (int height) const { return DnStrip::widthFor (height); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new StDnProcessor(); }
