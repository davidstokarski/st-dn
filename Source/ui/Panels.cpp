#include "Panels.h"

namespace stdn
{

ControlBar::ControlBar (StDnProcessor& p)
    : threshold (p.param (ids::threshold), &p.undoManager, "Threshold"),
      strength (p.param (ids::strength), &p.undoManager, "Strength"),
      release (p.param (ids::release), &p.undoManager, "Release")
{
    strength.setSize (st::Knob::Size::large);
    strength.setLook (st::Knob::Look::ringed);
    for (auto* k : { &threshold, &strength, &release })
    {
        k->setColour (st::Theme::get().accent);
        addAndMakeVisible (*k);
    }
    threshold.setTooltip ("Anything quieter than this is treated as noise. Set it just above the noise, so the pick attack and your quietest notes pass.");
    strength.setTooltip ("How far the noise is turned down");
    release.setTooltip ("How fast the noise is turned down once a note has faded. Short for tight stops, long for notes that ring out.");
}

void ControlBar::resized()
{
    box = getLocalBounds().toFloat().withTrimmedTop (22.0f).withHeight (64.0f).reduced (6.0f, 0.0f);
    const int cx = getWidth() / 2;
    strength.setBounds (cx - 56, 2, 112, 132);
    threshold.setBounds (cx - 56 - 12 - 76, 34, 76, 84);
    release.setBounds (cx + 56 + 12, 34, 76, 84);
}

void ControlBar::paint (juce::Graphics& g)
{
    style::paintGlass (g, box, 12.0f);
    for (float x : { box.getX() + (float) sideWidth, box.getRight() - (float) sideWidth })
        st::paint::fadedLine (g, { x, box.getY() + 8.0f }, { x, box.getBottom() - 8.0f }, juce::Colours::white.withAlpha (0.10f), 1.0f, 0.35f);
}

//==============================================================================
FooterBar::FooterBar (StDnProcessor& p)
    : delta (p.param (ids::delta), &p.undoManager, "Delta", style::noiseColour()),
      bypass (p.param (ids::bypass), &p.undoManager, "Bypass", st::Theme::get().warning)
{
    delta.setFlatStyle (true);
    delta.setTooltip ("Hear only what is being removed. If you hear guitar in it, lower the threshold.");
    bypass.setFlatStyle (true);
    bypass.setTooltip ("Bypass (click-free)");
    speed.setDropdownArrow (true);
    speed.onClick = [this]
    {
        juce::PopupMenu m;
        for (float s : { 2.0f, 4.0f, 8.0f, 16.0f })
            m.addItem (juce::PopupMenu::Item (juce::String ((int) s) + " s").setTicked (std::abs (s - seconds) < 0.1f)
                           .setAction ([this, s] { setSeconds (s); if (onSecondsChanged) onSecondsChanged (s); }));
        st::showMenu (m, &speed);
    };
    for (juce::Component* c : { (juce::Component*) &speed, (juce::Component*) &delta, (juce::Component*) &bypass }) addAndMakeVisible (c);
    setSeconds (seconds);
}

void FooterBar::setSeconds (float s)
{
    seconds = s;
    speed.setButtonText (juce::String ((int) s) + " s");
    speed.setDimmedText ("Time  ");
    repaint();
}

void FooterBar::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    style::paintTray (g, r);
    for (float x : dividers)
        st::paint::fadedLine (g, { x, r.getY() + 8.0f }, { x, r.getBottom() - 8.0f }, juce::Colours::white.withAlpha (0.10f), 1.0f, 0.5f);
}

void FooterBar::resized()
{
    auto r = getLocalBounds().reduced (28, 0);
    speed.setBounds (r.removeFromLeft (90));
    bypass.setBounds (r.removeFromRight (84));
    dividers = { (float) r.getRight() - 10.0f };
    r.removeFromRight (20);
    delta.setBounds (r.removeFromRight (70));
}

} // namespace stdn
