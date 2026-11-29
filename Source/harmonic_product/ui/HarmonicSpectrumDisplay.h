#pragma once

#include <JuceHeader.h>
#include "../../limiter_product/ui/Theme.h"
#include "HarmonicProbeAnalysis.h"

namespace harmonicui
{
class HarmonicSpectrumDisplay final : public juce::Component
{
public:
    HarmonicSpectrumDisplay();
    ~HarmonicSpectrumDisplay() override = default;
    void setProbe(const HarmonicProbeResult&);
    void setPending();
    const HarmonicProbeResult& getProbe() const noexcept { return probe_; }
    static float barHeightFraction(float dbfs) noexcept
    {
        return std::clamp((dbfs + 120.0f) / 120.0f, 0.0f, 1.0f);
    }
    // Parameters alone cannot measure harmonics; kept for source compatibility.
    void updateParameters(int, float, float, float, float, float) {}
    void paint(juce::Graphics&) override;
    void resized() override {}
private:
    HarmonicProbeResult probe_;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicSpectrumDisplay)
};
} // namespace harmonicui
