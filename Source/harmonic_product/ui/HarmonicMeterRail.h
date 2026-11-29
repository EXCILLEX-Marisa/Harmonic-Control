#pragma once

#include <JuceHeader.h>
#include "../../limiter_product/ui/Theme.h"

namespace harmonicui
{
class HarmonicMeterRail final : public juce::Component
{
public:
    struct State
    {
        float inDb { -100.0f };
        float outDb { -100.0f };
        float inHoldDb { -100.0f };
        float outHoldDb { -100.0f };
        int latencySamples { 0 };
        int oversamplingFactor { 1 };
        bool isLinearPhase { false };
        bool guardActive { false };
        int routeIndex { 0 };
    };

    HarmonicMeterRail();
    ~HarmonicMeterRail() override = default;

    void update(const State& state);
    void paint(juce::Graphics&) override;

private:
    void drawMeter(juce::Graphics& g, juce::Rectangle<float> bounds, float levelDb, float holdDb);

    State state_;
    float displayInDb_ { -100.0f };
    float displayOutDb_ { -100.0f };
    float inputHoldDb_ { -100.0f }, outputHoldDb_ { -100.0f };
    juce::uint32 inputHoldUntil_ { 0 }, outputHoldUntil_ { 0 };
    juce::uint32 lastUpdateTimeMs_ { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicMeterRail)
};
} // namespace harmonicui
