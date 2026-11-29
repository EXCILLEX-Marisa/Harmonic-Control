#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace amplab
{
inline constexpr auto orderSaturationTypeId = "hc_orders_sat_type";
inline constexpr auto orderSaturationDriveId = "hc_orders_sat_drive";
inline constexpr auto orderSaturationMixId = "hc_orders_sat_mix";
inline constexpr auto orderSaturationPositiveId = "hc_orders_sat_positive";
inline constexpr auto orderSaturationNegativeId = "hc_orders_sat_negative";

enum class OrderSaturationType { off, tanh, cubic, sine, hard, custom };

struct OrderSaturationSettings
{
    OrderSaturationType type = OrderSaturationType::off;
    float driveDb = 0.0f, mix = 1.0f, positive = 0.55f, negative = 0.55f;
};

class HarmonicOrderSaturation
{
public:
    void prepare(double processingRate) noexcept
    {
        slew_ = -std::expm1(-1.0/(0.010*processingRate));
        reset();
    }

    void reset() noexcept
    {
        initialized_ = false;
        wet_ = {};
        targetWet_ = {};
    }

    void set(OrderSaturationSettings settings) noexcept
    {
        const auto driveDb = bounded(settings.driveDb,-18.0,24.0,0.0);
        if (!initialized_ || driveDb != lastDriveDb_)
        {
            lastDriveDb_ = driveDb;
            target_[0] = std::pow(10.0,driveDb/20.0);
        }
        target_[1] = bounded(settings.positive,0.05,0.95,0.55);
        target_[2] = bounded(settings.negative,0.05,0.95,0.55);
        targetWet_ = {};
        if (settings.type != OrderSaturationType::off)
            targetWet_[static_cast<std::size_t>(settings.type)-1] = bounded(settings.mix,0.0,1.0,1.0);
        if (!initialized_)
        {
            live_ = target_;
            wet_ = targetWet_;
            initialized_ = true;
        }
    }

    bool active() const noexcept
    {
        for (std::size_t i = 0; i < wet_.size(); ++i)
            if (targetWet_[i] != 0.0 || wet_[i] > 1.0e-12)
                return true;
        return false;
    }

    void advance() noexcept
    {
        for (std::size_t i = 0; i < live_.size(); ++i)
            live_[i] += slew_*(target_[i]-live_[i]);
        for (std::size_t i = 0; i < wet_.size(); ++i)
            wet_[i] += slew_*(targetWet_[i]-wet_[i]);
    }

    double process(double input, double driveMultiplier = 1.0) const noexcept
    {
        const auto x = input*live_[0]*driveMultiplier;
        const auto u = std::clamp(x,-1.0,1.0);
        double output = input;
        if (wet_[0] != 0.0)
            output += wet_[0]*(std::tanh(x)-input);
        if (wet_[1] != 0.0)
            output += wet_[1]*(u*(1.5-0.5*u*u)-input);
        if (wet_[2] != 0.0)
            output += wet_[2]*(std::sin(1.57079632679489661923*u)-input);
        if (wet_[3] != 0.0)
            output += wet_[3]*(u-input);
        if (wet_[4] != 0.0)
            output += wet_[4]*(std::copysign(customCurve(std::abs(u),u >= 0 ? live_[1] : live_[2]),u)-input);
        return output;
    }

    static double customCurve(double x, double midpoint) noexcept
    {
        // Monotone Hermite segments through (0,0), (0.5,midpoint), and (1,1).
        // Limiting the endpoint slopes to the adjacent secants keeps both halves bounded.
        const auto first = 2.0*midpoint;
        const auto second = 2.0*(1.0-midpoint);
        const auto middleSlope = 2.0*first*second/(first+second);
        if (x <= 0.5)
            return segment(2.0*x,0.0,midpoint,0.5*std::min(1.0,first),0.5*middleSlope);
        return segment(2.0*x-1.0,midpoint,1.0,0.5*middleSlope,0.0);
    }

private:
    static double bounded(float value, double lo, double hi, double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(static_cast<double>(value),lo,hi) : fallback;
    }

    static double segment(double t, double a, double b, double derivativeA, double derivativeB) noexcept
    {
        const auto arc = t*t*(3.0-2.0*t);
        const auto remaining = 1.0-t;
        return a+(b-a)*arc+derivativeA*t*remaining*remaining-derivativeB*t*t*remaining;
    }

    std::array<double,3> live_ {}, target_ {};
    std::array<double,5> wet_ {}, targetWet_ {};
    double slew_ = 1.0, lastDriveDb_ = 0.0;
    bool initialized_ = false;
};
} // namespace amplab
