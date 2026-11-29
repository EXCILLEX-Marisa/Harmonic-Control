#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace amplab
{
inline constexpr auto orderDetectorModeId = "hc_orders_detector_mode";
inline constexpr auto orderDetectorPeakAttackId = "hc_orders_detector_peak_attack_ms";
inline constexpr auto orderDetectorPeakReleaseId = "hc_orders_detector_peak_release_ms";
inline constexpr auto orderSensitivityPeakId = "hc_orders_detector_peak_sensitivity";
inline constexpr auto orderSensitivityRmsId = "hc_orders_detector_rms_sensitivity";
inline constexpr auto orderSensitivityCrestId = "hc_orders_detector_crest_sensitivity";
inline constexpr auto orderSensitivityReferenceId = "hc_orders_detector_sensitivity_reference";
inline constexpr auto orderSensitivityRangeId = "hc_orders_detector_sensitivity_range";
inline constexpr auto orderSensitivityTargetId = "hc_orders_sat_sensitivity_target";
inline constexpr auto orderSensitivityTiltId = "hc_orders_sensitivity_tilt";
inline constexpr auto orderSensitivityCurvatureId = "hc_orders_sensitivity_curvature";

enum class OrderDetectorMode { legacy, peak, rms, hybrid };
enum class OrderSensitivityTarget { harmonics, saturation, both };

struct OrderDetectorSettings
{
    OrderDetectorMode mode = OrderDetectorMode::legacy;
    float peakAttackMs = 0.25f, peakReleaseMs = 30.0f;
};

struct OrderSensitivitySettings
{
    OrderSensitivityTarget target = OrderSensitivityTarget::harmonics;
    float peak = 0.0f, rms = 0.0f, crest = 0.0f;
    float referenceDb = -18.0f, rangeDb = 12.0f;
    float tilt = 0.0f, curvature = 0.0f;
};

struct OrderDetectorReading
{
    double peak = 0.0, rmsPower = 0.0;

    double peakDb() const noexcept { return 20.0*std::log10(std::max(peak,1.0e-6)); }
    double rmsDb() const noexcept { return 10.0*std::log10(std::max(rmsPower,1.0e-12)); }
};

class HarmonicOrderSensitivity
{
public:
    void prepare(double rate) noexcept
    {
        slew_ = -std::expm1(-1.0/(0.010*rate));
        reset();
    }

    void reset() noexcept { drive_ = {}; }

    void set(const OrderSensitivitySettings& settings, OrderDetectorMode mode) noexcept
    {
        range_ = finite(settings.rangeDb,0.0,24.0,12.0);
        reference_ = finite(settings.referenceDb,-60.0,0.0,-18.0);
        peak_ = mode == OrderDetectorMode::peak || mode == OrderDetectorMode::hybrid
            ? finite(settings.peak,-1.0,1.0,0.0) : 0.0;
        rms_ = mode == OrderDetectorMode::rms || mode == OrderDetectorMode::hybrid
            ? finite(settings.rms,-1.0,1.0,0.0) : 0.0;
        crest_ = mode == OrderDetectorMode::legacy ? 0.0 : finite(settings.crest,-1.0,1.0,0.0);
        target_ = settings.target;
        const auto tilt = finite(settings.tilt,-1.0,1.0,0.0);
        const auto curvature = finite(settings.curvature,-1.0,1.0,0.0);
        for (std::size_t i = 0; i < orderWeights_.size(); ++i)
        {
            const auto u = static_cast<double>(i+1)/9.0;
            orderWeights_[i] = std::max(0.0,1.0 + tilt*u + curvature*u*u);
        }
        weighted_ = tilt != 0.0 || curvature != 0.0;
    }

    bool active() const noexcept
    {
        return responds() || std::any_of(drive_.begin(),drive_.end(),[](const auto& values)
        {
            return std::any_of(values.begin(),values.end(),[](double db) { return db != 0.0; });
        });
    }

    // H2-H10 followed by the separate saturation work-point gain.
    using Gains = std::array<double,10>;

    static Gains unity() noexcept
    {
        Gains gains;
        gains.fill(1.0);
        return gains;
    }

    Gains process(std::size_t channel, const OrderDetectorReading& reading) noexcept
    {
        double targetDb = 0.0;
        if (responds())
        {
            const auto p = peak_ != 0.0 || crest_ != 0.0 ? reading.peakDb() : 0.0;
            const auto r = rms_ != 0.0 || crest_ != 0.0 ? reading.rmsDb() : 0.0;
            // At silence the crest ratio is undefined. Gate its contribution
            // through the detector noise floor and centre it at a sine's crest.
            const auto crestAmount = std::clamp((p+96.0)/24.0,0.0,1.0);
            const auto crest = std::clamp(p-r,0.0,36.0)-3.010299956639812;
            targetDb = std::clamp(peak_*(p-reference_) + rms_*(r-reference_)
                                  + crest_*crestAmount*crest,-range_,range_);
        }

        const auto harmonicDb = target_ == OrderSensitivityTarget::saturation ? 0.0 : targetDb;
        const auto saturationDb = target_ == OrderSensitivityTarget::harmonics ? 0.0 : targetDb;
        auto& drive = drive_[channel];
        auto result = unity();
        double previous = 0.0;
        for (std::size_t i = 0; i < orderWeights_.size(); ++i)
        {
            const auto db = weighted_ ? std::clamp(harmonicDb*orderWeights_[i],-range_,range_) : harmonicDb;
            // Reuse the preceding gain for identical trajectories, including default tilt.
            const auto before = drive[i];
            if (i > 0 && !weighted_ && before == previous)
            {
                result[i] = result[i-1];
                drive[i] = drive[i-1];
            }
            else
                result[i] = follow(drive[i],db);
            previous = before;
        }
        result.back() = follow(drive.back(),saturationDb);
        return result;
    }

private:
    static double finite(float value, double lo, double hi, double fallback) noexcept
    {
        if (!std::isfinite(value))
            return fallback;
        return lo < 0.0 && hi > 0.0 && std::abs(value) < 1.0e-6f ? 0.0 : std::clamp(static_cast<double>(value),lo,hi);
    }

    bool responds() const noexcept { return range_ > 0.0 && (peak_ != 0.0 || rms_ != 0.0 || crest_ != 0.0); }

    double follow(double& current, double target) const noexcept
    {
        current += slew_*(target-current);
        if (std::abs(current-target) < 1.0e-9)
            current = target;
        return current == 0.0 ? 1.0 : std::exp(0.1151292546497022842*current);
    }

    std::array<Gains,2> drive_ {};
    std::array<double,9> orderWeights_ {};
    OrderSensitivityTarget target_ = OrderSensitivityTarget::harmonics;
    double peak_ = 0.0, rms_ = 0.0, crest_ = 0.0, reference_ = -18.0, range_ = 12.0, slew_ = 1.0;
    bool weighted_ = false;
};
} // namespace amplab
