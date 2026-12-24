#pragma once
#include "../PluginProcessor.h"

namespace stdn
{

/** ST DN's card in the multiview: the level of the last seconds. What stands above the threshold stays (warm white), what
    lies below it is the noise that goes (purple). The threshold line is there to drag when the card is open. */
class DnStrip : public st::CardView
{
public:
    explicit DnStrip (StDnProcessor&);

private:
    StDnProcessor& proc;
    st::card::History history;
    mutable std::vector<float> level, change;

    static constexpr float rangeDb = 86.0f;
    static float yOf (float db, juce::Rectangle<float> r) { return r.getY() + 30.0f - db / rangeDb * (r.getHeight() - 32.0f); }
    void paintPicture (juce::Graphics&, juce::Rectangle<float>, Mode) override;
    bool advance (double dt) override { return history.update (dt); }
    Heading getHeading() const override;
    std::vector<Handle> getHandles (juce::Rectangle<float>) const override;
    std::vector<KnobSpec> getKnobs() const override;
};

} // namespace stdn
