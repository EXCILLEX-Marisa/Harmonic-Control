#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace amplab
{

/**
 * 仅用于Round 62屏幕的直接因果残差处理类。干净路径从不进入此类。从输入及其一阶差分形成一个有界的RMS-频率估计值，然后用于缩放一个八
 * 阶Butterworth低通滤波器，该滤波器仅应用于已生成的非线性残差。该类拥有固定大小的状态，不进行任何过程分配，并在输入非有限时关闭。
 */
class AdaptiveResidualBandlimit
{
public:
    void prepare(double sampleRate) noexcept
    {
        sampleRate_ = std::isfinite(sampleRate) && sampleRate > 1000.0
                        ? sampleRate : 48000.0;
        energyPole_ = std::exp(-1.0 / (0.020 * sampleRate_));
        reset();
    }

    void reset() noexcept
    {
        previousInput_ = 0.0;
        signalEnergy_ = 0.0;
        differenceEnergy_ = 0.0;
        estimatedFrequencyHz_ = 1000.0;
        cutoffHz_ = 0.0;
        coefficientCutoffHz_ = -1.0;
        for (auto& section : sections_)
            section.reset();
        updateCoefficients(5500.0);
    }

    [[nodiscard]] double processSample(double input, double residual,
                                       double cutoffRatio) noexcept
    {
        if (! std::isfinite(input) || ! std::isfinite(residual)
            || ! std::isfinite(cutoffRatio))
        {
            reset();
            return 0.0;
        }

        constexpr auto inputLimit = 1.0e6;
        constexpr auto residualLimit = 4096.0;
        const auto boundedInput = std::clamp(input, -inputLimit, inputLimit);
        const auto boundedResidual = std::clamp(
            residual, -residualLimit, residualLimit);
        const auto difference = boundedInput - previousInput_;
        previousInput_ = boundedInput;

        const auto injection = 1.0 - energyPole_;
        signalEnergy_ = energyPole_ * signalEnergy_
                      + injection * boundedInput * boundedInput;
        differenceEnergy_ = energyPole_ * differenceEnergy_
                          + injection * difference * difference;
        if (! std::isfinite(signalEnergy_)
            || ! std::isfinite(differenceEnergy_))
        {
            reset();
            return 0.0;
        }

        constexpr auto minimumSignalEnergy = 1.0e-24;
        if (signalEnergy_ > minimumSignalEnergy)
        {
            const auto differenceRatio = std::sqrt(std::max(
                0.0, differenceEnergy_ / signalEnergy_));
            const auto halfRatio = std::clamp(0.5 * differenceRatio,
                                              0.0, 1.0);
            const auto estimate = sampleRate_ / pi * std::asin(halfRatio);
            if (std::isfinite(estimate))
                estimatedFrequencyHz_ = std::clamp(
                    estimate, 20.0, 0.20 * sampleRate_);
        }

        const auto ratio = std::clamp(cutoffRatio, 5.0, 6.5);
        const auto desiredCutoff = std::clamp(
            ratio * estimatedFrequencyHz_, 20.0, 0.45 * sampleRate_);
        updateCoefficients(desiredCutoff);

        auto output = boundedResidual;
        for (auto& section : sections_)
            output = section.process(output);
        if (! std::isfinite(output))
        {
            reset();
            return 0.0;
        }
        return std::clamp(output, -residualLimit, residualLimit);
    }

    [[nodiscard]] double getEstimatedFrequencyHz() const noexcept
    {
        return estimatedFrequencyHz_;
    }

    [[nodiscard]] double getCutoffHz() const noexcept
    {
        return cutoffHz_;
    }

    [[nodiscard]] double getSampleRate() const noexcept
    {
        return sampleRate_;
    }

private:
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr std::array<double, 4> butterworthQ_ {
        0.5097955791041592,
        0.6013448869350453,
        0.8999762231364156,
        2.5629154477415055
    };

    struct Biquad
    {
        void reset() noexcept
        {
            state1 = 0.0;
            state2 = 0.0;
        }

        void setLowPass(double cosine, double sine, double q) noexcept
        {
            const auto alpha = sine / (2.0 * q);
            const auto inverseA0 = 1.0 / (1.0 + alpha);
            b0 = 0.5 * (1.0 - cosine) * inverseA0;
            b1 = (1.0 - cosine) * inverseA0;
            b2 = b0;
            a1 = -2.0 * cosine * inverseA0;
            a2 = (1.0 - alpha) * inverseA0;
        }

        [[nodiscard]] double process(double input) noexcept
        {
            const auto output = b0 * input + state1;
            state1 = b1 * input - a1 * output + state2;
            state2 = b2 * input - a2 * output;
            return output;
        }

        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        double state1 = 0.0;
        double state2 = 0.0;
    };

    void updateCoefficients(double cutoffHz) noexcept
    {
        cutoffHz_ = std::clamp(cutoffHz, 20.0, 0.45 * sampleRate_);
        const auto tolerance = 1.0e-7
                             * std::max(1.0, std::abs(coefficientCutoffHz_));
        if (std::abs(cutoffHz_ - coefficientCutoffHz_) <= tolerance)
            return;

        const auto angle = 2.0 * pi * cutoffHz_ / sampleRate_;
        const auto cosine = std::cos(angle);
        const auto sine = std::sin(angle);
        if (! std::isfinite(cosine) || ! std::isfinite(sine))
        {
            cutoffHz_ = std::min(5500.0, 0.45 * sampleRate_);
            coefficientCutoffHz_ = -1.0;
            return;
        }
        for (std::size_t index = 0; index < sections_.size(); ++index)
            sections_[index].setLowPass(cosine, sine, butterworthQ_[index]);
        coefficientCutoffHz_ = cutoffHz_;
    }

    double sampleRate_ = 48000.0;
    double energyPole_ = 0.0;
    double previousInput_ = 0.0;
    double signalEnergy_ = 0.0;
    double differenceEnergy_ = 0.0;
    double estimatedFrequencyHz_ = 1000.0;
    double cutoffHz_ = 5500.0;
    double coefficientCutoffHz_ = -1.0;
    std::array<Biquad, 4> sections_ {};
};

} // 命名空间 amplab
