#pragma once

#include <JuceHeader.h>
#include "../../limiter_product/ui/Theme.h"
#include "HarmonicProbeAnalysis.h"

namespace harmonicui
{
class HarmonicTransferDisplay final : public juce::Component
{
public:
    HarmonicTransferDisplay();
    ~HarmonicTransferDisplay() override = default;
    void setProbe(const HarmonicProbeResult&);
    void setPending();
    const HarmonicProbeResult& getProbe() const noexcept { return probe_; }
    float getAxisExtent() const noexcept { return axisExtent_; }
    // Live peak is not a working point in this separate offline probe.
    void updateParameters(int, float, int, float, float, float) {}
    void paint(juce::Graphics&) override;
    void resized() override;
private:
    void rebuildCurve();
    HarmonicProbeResult probe_;
    juce::Rectangle<float> plotBounds_;
    juce::Path curvePath_;
    float axisExtent_ { 0.3f };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicTransferDisplay)
};
} // namespace harmonicui
