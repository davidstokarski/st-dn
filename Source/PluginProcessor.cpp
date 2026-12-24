#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "FactoryPresets.h"
#include "ui/Strip.h"
#include "ui/Style.h"

using namespace stdn;

namespace
{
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
    style::applyTheme();                         // graphite, warm white and purple
    st::Knob::setDoubleClickEntersValue (true);  // the family's way; Cmd-click (Ctrl on Windows) resets
    ab.keepParameters = getSessionParameters();
    presets.keepParameters = getSessionParameters();
}

StDnProcessor::~StDnProcessor() { unregisterInstance(); }

bool StDnProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return in == out;
}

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
    watcher.mark();
    denoiser.prepare (sampleRate, juce::jlimit (1, 2, getMainBusNumOutputChannels()));
    prepared.store (true, std::memory_order_release);
    setLatencySamples (0);
}

void StDnProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    st::dsp::FastNoDenormals noDenormals;
    if (! prepared.load (std::memory_order_acquire)) return;
    const int total = buffer.getNumSamples();
    if (total <= 0) return;

    auto main = getBusBuffer (buffer, false, 0);
    for (int c = getMainBusNumInputChannels(); c < main.getNumChannels(); ++c) main.clear (c, 0, total);
    const int channels = juce::jmin (2, main.getNumChannels());
    if (channels == 0) return;

    inputMeter.push (main.getArrayOfReadPointers(), channels, total);
    if (watcher.take()) updateSettings();

    float* io[2] = { main.getWritePointer (0), channels > 1 ? main.getWritePointer (1) : nullptr };
    denoiser.process (io, channels, total);

    outputMeter.push (main.getArrayOfReadPointers(), channels, total);
}

//==============================================================================
void StDnProcessor::addToSession (juce::ValueTree& window) const
{
    window.setProperty (kProfile, denoiser.getProfile(), nullptr);
}

void StDnProcessor::setStateInformation (const void* data, int size)
{
    ProcessorBase::setStateInformation (data, size);
    const auto profile = copyUiState().getProperty (kProfile).toString();     // (uiState itself follows later if this is the host's thread)
    if (profile.isNotEmpty()) denoiser.setProfile (profile);
}

//==============================================================================
juce::AudioProcessorEditor* StDnProcessor::createEditor() { return new StDnEditor (*this); }
std::unique_ptr<juce::Component> StDnProcessor::createStripView() { return std::make_unique<DnStrip> (*this); }
int StDnProcessor::getStripWidth (int height) const { return st::CardView::widthFor (height, 1.0f, 3); }

st::InstanceRegistry::Card StDnProcessor::getCard() const
{
    return { "DN", "M1.5 4C5 5 6.5 7 7.5 9.5M1.5 9.5H16.5M7.5 13H9M11 13H12.5M14.5 13H16", "denoise noise gate" };
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new StDnProcessor(); }
