#pragma once

#include <JuceHeader.h>
#include "../../limiter_product/ui/Theme.h"

namespace harmonicui
{
class HarmonicKnobCell final : public juce::Component
{
public:
    HarmonicKnobCell(juce::AudioProcessorValueTreeState& state,
                     const juce::String& parameterId,
                     const juce::String& displayName,
                     const juce::String& suffix = {},
                     bool bipolar = false,
                     int decimals = 1,
                     bool compact = false);

    ~HarmonicKnobCell() override = default;

    void resized() override;
    void refresh();

    juce::Slider slider;
    juce::Label value;
    juce::Label name;

private:
    juce::String parameterId_;
    bool compact_ { false };
    double lastValue_ { -999999.0 };
    bool lastEnabled_ { true };
    juce::AudioProcessorValueTreeState::SliderAttachment attachment_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicKnobCell)
};

class GroupPanel final : public juce::Component
{
public:
    explicit GroupPanel(juce::String titleText);
    void paint(juce::Graphics&) override;

    juce::String title;
    int maxHeight { 131 };

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GroupPanel)
};
} // namespace harmonicui
