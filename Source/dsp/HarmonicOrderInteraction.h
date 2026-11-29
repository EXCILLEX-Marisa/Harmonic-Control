#pragma once

#include "dsp/HarmonicOrderShaping.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>

namespace amplab
{
struct OrderInteractionSettings
{
    bool enabled = false;
    float splitHz = 1200.0f;
    float sum = 0.0f;
    float difference = 0.0f;
    float cubic = 0.0f;
    float focusHz = 1000.0f, focusDb = 0.0f, focusQ = 1.0f;
};

inline constexpr auto orderInteractionEnableId = "hc_orders_interaction";
inline constexpr auto orderInteractionSplitId = "hc_orders_interaction_split";
inline constexpr auto orderInteractionSumId = "hc_orders_interaction_sum";
inline constexpr auto orderInteractionDifferenceId = "hc_orders_interaction_difference";
inline constexpr auto orderInteractionCubicId = "hc_orders_interaction_cubic";
inline constexpr auto orderInteractionFocusHzId = "hc_orders_interaction_focus_hz";
inline constexpr auto orderInteractionFocusDbId = "hc_orders_interaction_focus_db";
inline constexpr auto orderInteractionFocusQId = "hc_orders_interaction_focus_q";

// Operates on the oversampled analytic signal. Each output is a real, wet-only residual.
class HarmonicOrderInteraction final
{
public:
    void prepare(double processingRate) noexcept
    {
        rate_ = std::isfinite(processingRate) ? std::clamp(processingRate, 1000.0, 4000000.0) : 48000.0;
        rampLength_ = static_cast<int>(0.010 * rate_);
        dcLeak_ = -std::expm1(-2.0 * pi * 15.0 / rate_);
        reset();
    }

    void reset() noexcept
    {
        channels_ = {};
        remaining_ = 0;
        ready_ = false;
        active_ = false;
        focus_ = {};
        previousFocus_ = {};
    }

    void set(const OrderInteractionSettings& settings) noexcept
    {
        const auto split = finiteRange(settings.splitHz, 80.0, std::min(8000.0, 0.45 * rate_), 1200.0);
        const OrderEqSettings focus {OrderEqType::bell,settings.focusHz,settings.focusDb,settings.focusQ};
        if (!(focus == previousFocus_))
        {
            focus_.set(HarmonicOrderShaping::coefficients(focus,rate_),ready_ ? rampLength_ : 0);
            previousFocus_ = focus;
        }
        const RampValues next {
            std::tan(pi * split / rate_),
            settings.enabled ? finiteRange(settings.sum, -1.0, 1.0, 0.0) : 0.0,
            settings.enabled ? finiteRange(settings.difference, -1.0, 1.0, 0.0) : 0.0,
            settings.enabled ? finiteRange(settings.cubic, -1.0, 1.0, 0.0) : 0.0
        };
        active_ = active_ || (next[1] != 0.0 || next[2] != 0.0 || next[3] != 0.0);

        if (!ready_ || !active_)
        {
            live_ = target_ = next;
            updateFilter();
            ready_ = true;
        }
        else if (next != target_)
        {
            target_ = next;
            remaining_ = rampLength_;
            for (std::size_t i = 0; i < step_.size(); ++i)
                step_[i] = (target_[i] - live_[i]) / static_cast<double>(rampLength_);
        }
    }

    // Advance once per sample, before processing any channels.
    void advance() noexcept
    {
        focus_.advance();
        if (remaining_ == 0)
            return;
        --remaining_;
        if (remaining_ == 0)
        {
            live_ = target_;
            if (live_[1] == 0.0 && live_[2] == 0.0 && live_[3] == 0.0)
            {
                active_ = false;
                channels_ = {};
            }
        }
        else
        {
            for (std::size_t i = 0; i < live_.size(); ++i)
                live_[i] += step_[i];
        }
        if (step_[0] != 0.0)
            updateFilter();
    }

    double process(std::complex<double> analyticSignal, std::size_t channel, double modulation = 0.0) noexcept
    {
        if (!active_ || channel >= channels_.size())
            return 0.0;
        auto& state = channels_[channel];
        if (!std::isfinite(analyticSignal.real()) || !std::isfinite(analyticSignal.imag()))
        {
            state = {};
            return 0.0;
        }

        // Cascaded Butterworth sections form a fourth-order Linkwitz–Riley crossover.
        // The first section's high and low outputs share the same integrator state.
        const auto input = limitRadius(analyticSignal);
        const auto splitLow = state.split.lowPass(input, filter_);
        const auto splitHigh = input - rootTwo * state.split.band - splitLow;
        const auto low = limitRadius(state.low.lowPass(splitLow, filter_));
        const auto highLow = state.high.lowPass(splitHigh, filter_);
        const auto high = limitRadius(splitHigh - rootTwo * state.high.band - highLow);

        const double ll = low.real() * high.real();
        const double qq = low.imag() * high.imag();
        const double sum = ll - qq;
        const double difference = ll + qq;
        const double quadratureDifference = high.imag() * low.real() - high.real() * low.imag();
        const double cubic = difference * (high.real() + low.real())
                           + quadratureDifference * (low.imag() - high.imag());
        // Products can introduce DC. Remove it before applying the gain ramps so
        // the residual reaches exact zero at the end of a fade, even on sustained DC.
        auto result = 0.125 * (live_[1] * removeDc(sum, state.dc[0])
                             + live_[2] * removeDc(difference, state.dc[1])
                             + live_[3] * removeDc(cubic, state.dc[2]));
        if (modulation != 0.0)
            result *= 1.0+0.75*std::clamp(modulation,-1.0,1.0);
        if (focus_.remaining != 0 || focus_.current != HarmonicOrderShaping::identity)
            result = focus_.process(result,channel);
        return result;
    }

private:
    HarmonicOrderShaping::Biquad focus_;
    OrderEqSettings previousFocus_;
    using Complex = std::complex<double>;
    using RampValues = std::array<double, 4>;
    static constexpr double pi = 3.14159265358979323846;
    static constexpr double rootTwo = 1.41421356237309504880;

    struct Coefficients
    {
        double a1 = 1.0, a2 = 0.0, a3 = 0.0;
    };

    struct Section
    {
        Complex integrator1 {}, integrator2 {}, band {};

        Complex lowPass(Complex input, const Coefficients& c) noexcept
        {
            const auto v3 = input - integrator2;
            band = c.a1 * integrator1 + c.a2 * v3;
            const auto low = integrator2 + c.a2 * integrator1 + c.a3 * v3;
            integrator1 = 2.0 * band - integrator1;
            integrator2 = 2.0 * low - integrator2;
            return low;
        }
    };

    struct Channel
    {
        Section split, low, high;
        std::array<double, 3> dc {};
    };

    static double finiteRange(double value, double minimum, double maximum, double fallback) noexcept
    {
        return std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
    }

    static Complex limitRadius(Complex value) noexcept
    {
        // Scale first when necessary so the squared radius cannot overflow.
        const auto peak = std::max(std::abs(value.real()), std::abs(value.imag()));
        if (peak > 1.0)
            value = {value.real() / peak, value.imag() / peak};
        const auto radiusSquared = value.real() * value.real() + value.imag() * value.imag();
        if (radiusSquared > 1.0)
            value /= std::sqrt(radiusSquared);
        return value;
    }

    double removeDc(double sample, double& memory) const noexcept
    {
        memory += dcLeak_ * (sample - memory);
        return sample - memory;
    }

    void updateFilter() noexcept
    {
        const auto g = live_[0];
        const auto a1 = 1.0 / (1.0 + g * (g + rootTwo));
        const auto a2 = g * a1;
        filter_ = {a1, a2, g * a2};
    }

    double rate_ = 48000.0, dcLeak_ = 0.0;
    int rampLength_ = 480, remaining_ = 0;
    bool ready_ = false, active_ = false;
    RampValues live_ {}, target_ {}, step_ {};
    Coefficients filter_;
    std::array<Channel, 2> channels_ {};
};
}
