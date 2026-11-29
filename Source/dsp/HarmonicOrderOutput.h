#pragma once

#include "dsp/safety/LookaheadTruePeakGuard.h"

namespace amplab
{
inline constexpr auto orderPeakEnableId = "hc_orders_peak_enable";
inline constexpr auto orderPeakCeilingId = "hc_orders_peak_ceiling";
inline constexpr auto orderPeakReleaseId = "hc_orders_peak_release";

struct OrderPeakSettings
{
    bool enabled = false;
    float ceilingDb = -1.0f;
    float releaseMs = 80.0f;
};

template <typename Sample>
class HarmonicOrderOutput
{
public:
    static constexpr int latency = static_cast<int>(LookaheadTruePeakGuard::latency);

    void prepare(double rate) noexcept
    {
        guard_.prepare(rate);
        guard_.setBoundCap(true);
        reset();
    }

    void reset() noexcept
    {
        guard_.reset();
        dry_ = {};
        position_ = 0;
        enabled_ = false;
    }

    void set(OrderPeakSettings settings, bool limit) noexcept
    {
        if ((settings.enabled && !enabled_) || limits_ != limit)
        {
            guard_.reset();
            dry_ = {};
            position_ = 0;
        }
        enabled_ = settings.enabled;
        limits_ = limit;
        if (enabled_ && (settings.ceilingDb != ceiling_ || settings.releaseMs != release_))
        {
            ceiling_ = settings.ceilingDb;
            release_ = settings.releaseMs;
            const auto db = std::isfinite(ceiling_) ? std::clamp(ceiling_, -12.0f, 0.0f) : -1.0f;
            guard_.setParameters(std::pow(10.0, static_cast<double>(db)/20.0), release_, true, 0.30);
        }
    }

    bool process(std::array<Sample,2>& values, const std::array<Sample,2>& reference,
                 std::size_t channels, bool subtractReference) noexcept
    {
        bool active = false;
        if (limits_)
            active = guard_.processFrame(values.data(),channels).active;
        else
            guard_.processFrameDelayOnly(values.data(),channels);
        for (std::size_t ch = 0; ch < channels; ++ch)
        {
            if (subtractReference)
                values[ch] -= dry_[position_][ch];
            dry_[position_][ch] = reference[ch];
        }
        if (++position_ == dry_.size())
            position_ = 0;
        return active;
    }

private:
    LookaheadTruePeakGuard guard_;
    std::array<std::array<Sample,2>,latency> dry_ {};
    std::size_t position_ = 0;
    float ceiling_ = 1.0f, release_ = 0.0f;
    bool enabled_ = false, limits_ = false;
};
} // namespace amplab
