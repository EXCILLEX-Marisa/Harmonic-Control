#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>

namespace amplab
{
inline constexpr auto orderPhaseReferenceId = "hc_orders_phase_reference";
inline constexpr auto orderPhaseSlopeId = "hc_orders_phase_slope";
inline constexpr auto orderPhaseCurvatureId = "hc_orders_phase_curvature";
inline constexpr auto orderPhaseOddEvenId = "hc_orders_phase_odd_even";
inline constexpr auto orderPhaseModModeId = "hc_orders_phase_mod_mode";
inline constexpr auto orderPhaseModSourceId = "hc_orders_phase_mod_source";
inline constexpr auto orderPhaseModDepthId = "hc_orders_phase_mod_depth";
inline constexpr auto orderPhaseModTiltId = "hc_orders_phase_mod_tilt";
inline constexpr auto orderTransientPhaseId = "hc_orders_phase_transient_depth";

enum class OrderPhaseModMode { uniform, coherent, weighted };
enum class OrderPhaseModSource { off, memory, dynamics };

struct OrderPhaseSettings
{
    bool relative = false;
    float slope = 0.0f, curvature = 0.0f, oddEven = 0.0f;
    OrderPhaseModMode mode = OrderPhaseModMode::uniform;
    OrderPhaseModSource source = OrderPhaseModSource::off;
    float depth = 0.0f, tilt = 0.0f, transient = 0.0f;
};

inline constexpr double orderPi = 3.1415926535897932384626433832795;

inline double harmonicPhaseDegrees(std::size_t index, double h1, double trim,
                                   const OrderPhaseSettings& settings) noexcept
{
    if (!settings.relative || index == 0)
        return trim;
    const auto bounded = [](float value, double limit)
    {
        return std::isfinite(value) ? std::clamp(static_cast<double>(value),-limit,limit) : 0.0;
    };
    const auto offset = static_cast<double>(index);
    const auto parity = index % 2 == 0 ? -1.0 : 1.0;
    return std::remainder((offset+1.0)*h1 + trim + bounded(settings.slope,180.0)*offset
                          + bounded(settings.curvature,45.0)*offset*offset
                          + bounded(settings.oddEven,180.0)*parity,360.0);
}

// Double-precision unit rotation bounds drift during a ramp for both audio
// precisions. Trigonometry is needed only when the target or rate changes.
class HarmonicPhaseRamp
{
public:
    void setRate(double rate) noexcept
    {
        const auto length = std::max(1,static_cast<int>(std::lround(0.010*rate)));
        if (remaining_ != 0)
            start(std::max(1,static_cast<int>(std::lround(static_cast<double>(remaining_)*length/length_))));
        length_ = length;
    }

    void setTarget(double radians, bool snap) noexcept
    {
        if (!snap && std::abs(std::remainder(radians-target_,2.0*orderPi)) < 1.0e-12)
            return;
        target_ = radians;
        endpoint_ = unit(radians);
        if (snap)
        {
            current_ = endpoint_;
            remaining_ = 0;
            return;
        }
        start(length_);
    }

    std::complex<double> next() noexcept
    {
        if (remaining_ > 0)
        {
            --remaining_;
            current_ = remaining_ == 0 ? endpoint_ : current_*step_;
        }
        return current_;
    }

private:
    static std::complex<double> unit(double radians) noexcept { return {std::cos(radians),std::sin(radians)}; }

    void start(int samples) noexcept
    {
        auto delta = std::remainder(target_-std::arg(current_),2.0*orderPi);
        // Both representations of an exact half turn choose the positive arc.
        if (std::abs(std::abs(delta)-orderPi) < 1.0e-12)
            delta = orderPi;
        step_ = unit(delta/samples);
        remaining_ = samples;
    }

    std::complex<double> current_ {1.0,0.0}, endpoint_ {1.0,0.0}, step_ {1.0,0.0};
    double target_ = 0.0;
    int length_ = 480, remaining_ = 0;
};

template <std::size_t Orders>
class HarmonicPhaseModulator
{
public:
    using Rotations = std::array<std::complex<double>,Orders>;

    static Rotations unity() noexcept
    {
        Rotations rotations;
        rotations.fill({1.0,0.0});
        return rotations;
    }

    void prepare(double rate) noexcept
    {
        slew_ = -std::expm1(-1.0/(0.010*rate));
        reset();
    }

    void reset() noexcept
    {
        angle_ = {};
        initialized_ = false;
    }

    void set(const OrderPhaseSettings& settings, double routedMemoryDepth) noexcept
    {
        source_ = settings.source;
        depth_ = bounded(settings.depth,45.0);
        transient_ = bounded(settings.transient,45.0);
        memoryDepth_ = bounded(routedMemoryDepth,45.0);
        const auto span = static_cast<double>(Orders-1);
        const auto tilt = bounded(settings.tilt,1.0);
        switch (settings.mode)
        {
            case OrderPhaseModMode::uniform: weights_ = {0.0,1.0,0.0}; break;
            case OrderPhaseModMode::coherent: weights_ = {1.0,2.0,1.0}; break;
            case OrderPhaseModMode::weighted: weights_ = {1.0,1.0+tilt/span,tilt/span}; break;
        }
        if (!initialized_)
            liveWeights_ = weights_;
        initialized_ = true;
    }

    bool active() const noexcept
    {
        return memoryDepth_ != 0.0 || transient_ != 0.0 || (source_ != OrderPhaseModSource::off && depth_ != 0.0)
            || angle_[0] != 0.0 || angle_[1] != 0.0;
    }

    bool needsOnset() const noexcept
    {
        return transient_ != 0.0 || (source_ == OrderPhaseModSource::dynamics && depth_ != 0.0);
    }

    void advance() noexcept
    {
        for (std::size_t i = 0; i < weights_.size(); ++i)
            follow(liveWeights_[i],weights_[i]);
    }

    Rotations process(std::size_t channel, double memory, double sag, double onset) noexcept
    {
        const auto source = source_ == OrderPhaseModSource::memory ? memory
                          : source_ == OrderPhaseModSource::dynamics ? sag : 0.0;
        const auto target = std::clamp(source*depth_ + memory*memoryDepth_ + onset*transient_,-45.0,45.0);
        auto& angle = angle_[channel];
        follow(angle,target*(orderPi/180.0));
        if (angle == 0.0)
            return unity();
        Rotations rotations;
        rotations[0] = std::polar(1.0,angle*liveWeights_[0]);
        rotations[1] = std::polar(1.0,angle*liveWeights_[1]);
        const auto step = std::polar(1.0,angle*liveWeights_[2]);
        for (std::size_t i = 2; i < rotations.size(); ++i)
            rotations[i] = rotations[i-1]*step;
        return rotations;
    }

private:
    static double bounded(double value, double limit) noexcept
    {
        return std::isfinite(value) && std::abs(value) > 1.0e-6 ? std::clamp(value,-limit,limit) : 0.0;
    }

    void follow(double& current, double target) const noexcept
    {
        current += slew_*(target-current);
        if (std::abs(current-target) < 1.0e-9)
            current = target;
    }

    std::array<double,3> weights_ {}, liveWeights_ {};
    std::array<double,2> angle_ {};
    OrderPhaseModSource source_ = OrderPhaseModSource::off;
    double depth_ = 0.0, transient_ = 0.0, memoryDepth_ = 0.0, slew_ = 1.0;
    bool initialized_ = false;
};
} // namespace amplab
