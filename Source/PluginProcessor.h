#pragma once
#include "Params.h"
#include "dsp/Denoiser.h"

class StDnProcessor : public st::ProcessorBase
{
public:
    StDnProcessor();
    ~StDnProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    bool isBusesLayoutSupported (const BusesLayout&) const override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    std::unique_ptr<juce::Component> createStripView() override;
    int getStripWidth (int height) const override;
    st::InstanceRegistry::Card getCard() const override;

    /** The learned noise profile is saved with the session, so a bounce starts with it. */
    void addToSession (juce::ValueTree& window) const override;
    void setStateInformation (const void*, int) override;

    stdn::dsp::Denoiser& getDenoiser() noexcept { return denoiser; }
    float getThresholdDb() const noexcept { return refs.threshold.get(); }
    bool isBypassed() const noexcept { return refs.bypass.getBool(); }

private:
    stdn::dsp::Denoiser denoiser;
    struct Refs { st::params::Ref threshold, strength, release, delta, bypass; } refs;
    st::params::ChangeWatcher watcher { apvts };
    std::atomic<bool> prepared { false };

    void updateSettings() noexcept;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StDnProcessor)
};
