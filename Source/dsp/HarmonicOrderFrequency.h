#pragma once

#include "dsp/HarmonicOrderShaping.h"
#include "dsp/HarmonicQuadrature.h"

namespace amplab
{
inline constexpr auto orderDriveFrequencyId = "hc_orders_frequency_drive_hz";
inline constexpr auto orderDriveStaticId = "hc_orders_frequency_drive_db";
inline constexpr auto orderDriveDynamicId = "hc_orders_frequency_dynamic_db";
inline constexpr auto orderBroadbandTypeId = "hc_orders_frequency_broadband_type";
inline constexpr auto orderBroadbandHzId = "hc_orders_frequency_broadband_hz";
inline constexpr auto orderBroadbandQId = "hc_orders_frequency_broadband_q";

inline constexpr std::array<OrderEqIds,harmonicOrderCount> orderBranchEqIds {{
    {"hc_order_h1_eq_type","hc_order_h1_eq_hz","hc_order_h1_eq_db","hc_order_h1_eq_q"},
    {"hc_order_h2_eq_type","hc_order_h2_eq_hz","hc_order_h2_eq_db","hc_order_h2_eq_q"},
    {"hc_order_h3_eq_type","hc_order_h3_eq_hz","hc_order_h3_eq_db","hc_order_h3_eq_q"},
    {"hc_order_h4_eq_type","hc_order_h4_eq_hz","hc_order_h4_eq_db","hc_order_h4_eq_q"},
    {"hc_order_h5_eq_type","hc_order_h5_eq_hz","hc_order_h5_eq_db","hc_order_h5_eq_q"},
    {"hc_order_h6_eq_type","hc_order_h6_eq_hz","hc_order_h6_eq_db","hc_order_h6_eq_q"},
    {"hc_order_h7_eq_type","hc_order_h7_eq_hz","hc_order_h7_eq_db","hc_order_h7_eq_q"},
    {"hc_order_h8_eq_type","hc_order_h8_eq_hz","hc_order_h8_eq_db","hc_order_h8_eq_q"},
    {"hc_order_h9_eq_type","hc_order_h9_eq_hz","hc_order_h9_eq_db","hc_order_h9_eq_q"},
    {"hc_order_h10_eq_type","hc_order_h10_eq_hz","hc_order_h10_eq_db","hc_order_h10_eq_q"}
}};

struct OrderFrequencySettings
{
    float crossoverHz = 1200.0f, driveDb = 0.0f, dynamicDb = 0.0f;
    std::array<OrderEqSettings,harmonicOrderCount> branches;
    OrderEqSettings broadband;
};

class HarmonicOrderFrequency final
{
public:
    void prepare(double rate, int wideFactor) noexcept
    {
        rate_ = rate;
        wideRate_ = rate*wideFactor;
        smoothing_ = -std::expm1(-1.0/(0.010*rate));
        wideRamp_ = std::max(1,static_cast<int>(0.010*wideRate_));
        nativeRamp_ = std::max(1,static_cast<int>(0.010*rate_));
        reset();
    }

    void reset() noexcept
    {
        filters_ = {};
        broadband_ = {};
        previous_ = {};
        low_ = {};
        live_ = {};
        targets_ = {};
        initialized_ = false;
    }

    void set(const OrderFrequencySettings& settings) noexcept
    {
        if (!(settings.broadband == previous_.broadband))
            broadband_.set(HarmonicOrderShaping::coefficients(settings.broadband,rate_),initialized_ ? nativeRamp_ : 0);
        if (!initialized_ || settings.crossoverHz != previous_.crossoverHz
            || settings.driveDb != previous_.driveDb || settings.dynamicDb != previous_.dynamicDb)
        {
            const auto hz = clamp(settings.crossoverHz,40.0,std::min(12000.0,rate_*0.45),1200.0);
            constexpr double pi = 3.14159265358979323846;
            targets_ = {-std::expm1(-2*pi*hz/rate_),
                        std::pow(10.0,clamp(settings.driveDb,-18.0,18.0,0.0)/20.0)-1.0,
                        std::pow(10.0,clamp(settings.dynamicDb,-12.0,12.0,0.0)/20.0)-1.0};
        }
        for (std::size_t k = 0; k < filters_.size(); ++k)
        {
            if (settings.branches[k] == previous_.branches[k])
                continue;
            auto section = settings.branches[k];
            section.frequencyHz = static_cast<float>(clamp(section.frequencyHz,20.0,std::min(20000.0,0.45*rate_),1000.0));
            filters_[k].set(HarmonicOrderShaping::coefficients(section,wideRate_),initialized_ ? wideRamp_ : 0);
        }
        if (!initialized_)
            live_ = targets_;
        previous_ = settings;
        initialized_ = true;
    }

    bool drivesInput() const noexcept
    {
        return broadband_.remaining != 0 || broadband_.current != HarmonicOrderShaping::identity
            || targets_[1] != 0.0 || targets_[2] != 0.0 || std::abs(live_[1])+std::abs(live_[2]) > 1.0e-10;
    }

    void advanceInput() noexcept
    {
        broadband_.advance();
        for (std::size_t i = 0; i < live_.size(); ++i)
            live_[i] += smoothing_*(targets_[i]-live_[i]);
    }

    double drive(double input, std::size_t channel, double sag) noexcept
    {
        if (broadband_.remaining != 0 || broadband_.current != HarmonicOrderShaping::identity)
            input = broadband_.process(input,channel);
        auto& low = low_[channel];
        low += live_[0]*(input-low);
        const auto change = (1.0+live_[1])*(1.0+live_[2]*sag)-1.0;
        return input+change*(input-low);
    }

    bool filtersOrder(std::size_t order) const noexcept
    {
        const auto& filter = filters_[order];
        return filter.remaining != 0 || filter.current != HarmonicOrderShaping::identity;
    }

    void advanceOrders() noexcept
    {
        for (auto& filter : filters_)
            filter.advance();
    }

    double filter(double input, std::size_t order, std::size_t channel) noexcept
    {
        return filters_[order].process(input,channel);
    }

private:
    static double clamp(float value, double lo, double hi, double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(static_cast<double>(value),lo,hi) : fallback;
    }

    std::array<HarmonicOrderShaping::Biquad,harmonicOrderCount> filters_;
    HarmonicOrderShaping::Biquad broadband_;
    OrderFrequencySettings previous_;
    std::array<double,3> live_ {}, targets_ {};
    std::array<double,2> low_ {};
    double rate_ = 48000, wideRate_ = 384000, smoothing_ = 0.0;
    int wideRamp_ = 0, nativeRamp_ = 0;
    bool initialized_ = false;
};
} // namespace amplab
