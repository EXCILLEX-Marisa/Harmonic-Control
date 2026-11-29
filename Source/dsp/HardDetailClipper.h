#pragma once

#include "ResidualAdaa2Core.h"
#include "ResidualAdaaCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

namespace amplab
{

/**
 * 全信号、固定上限削波器，用于Harmonic Control "Hard Detail"产品模式。这刻意不是残差波形塑造器。驱动是一个真正的预削波水平控制：低电平斜率是driveGain，
 * 末端保持在±1。膝部移动一个共同的单调C2过渡；不对称性将两个半波膝部以相反方向从一个双极控制耦合。在100%膝部和0%不对称性时，传输是一个普通的硬削波。Detail分配器是
 * AmplitudeLab的隔离饱和detail_clipper实验的生产形式：一个3 kHz高通细节观察，一个2毫秒峰值包络，链接的立体声头空间和终端幅度内的有界载波/细节再分配。它不声称
 * 关于商业产品的私有实现。过采样由PluginProcessor提供。Extended-P1-D0和ADAA2-D1评估相同的分析不对称传输；宿主速率的上限保护级在重建后仍保持为最终的公共真峰值所有者。
 */
struct HardDetailClipperParameters
{
    bool adaaEnabled = false;
    ResidualAdaaQuality adaaQuality = ResidualAdaaQuality::ExtendedP1D0;
    std::size_t adaa2AlignmentSamples = 1;
    double driveGain = 1.0;
    double knee = 0.9536;
    double asymmetry = 0.0;
    double detailPreservationAmount = 0.0;
};

class HardDetailClipper final
{
public:
    void prepare(double sampleRate, std::size_t channels)
    {
        sampleRate_ = sanitise(sampleRate, 1.0, 1536000.0, 48000.0);
        channels_.assign(std::max<std::size_t>(1, channels), ChannelState {});

        const auto cutoff = std::min(detailPivotHz, 0.45 * sampleRate_);
        const auto omega = 2.0 * pi * cutoff / sampleRate_;
        const auto cosine = std::cos(omega);
        const auto alpha = std::sin(omega) / std::sqrt(2.0);
        const auto normalisation = 1.0 / (1.0 + alpha);
        detailB0_ = 0.5 * (1.0 + cosine) * normalisation;
        detailB1_ = -(1.0 + cosine) * normalisation;
        detailB2_ = detailB0_;
        detailA1_ = -2.0 * cosine * normalisation;
        detailA2_ = (1.0 - alpha) * normalisation;
        detailEnvelopeReleaseCoefficient_ = std::exp(
            -1.0 / std::max(1.0, detailEnvelopeReleaseSeconds * sampleRate_));
        rampSamples_ = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::llround(0.005 * sampleRate_)));

        driveGain_ = driveTarget_ = parameters_.driveGain;
        knee_ = kneeTarget_ = parameters_.knee;
        asymmetry_ = asymmetryTarget_ = parameters_.asymmetry;
        detailAmount_ = detailTarget_ = parameters_.detailPreservationAmount;
        clearRamps();
        reset();
    }

    void reset() noexcept
    {
        for (auto& state : channels_)
            state = {};
        driveGain_ = driveTarget_ = parameters_.driveGain;
        knee_ = kneeTarget_ = parameters_.knee;
        asymmetry_ = asymmetryTarget_ = parameters_.asymmetry;
        detailAmount_ = detailTarget_ = parameters_.detailPreservationAmount;
        clearRamps();
    }

    void setParameters(const HardDetailClipperParameters& parameters) noexcept
    {
        const auto previousEnabled = parameters_.adaaEnabled;
        const auto previousQuality = parameters_.adaaQuality;
        const auto previousAlignment = parameters_.adaa2AlignmentSamples;

        parameters_.adaaEnabled = parameters.adaaEnabled;
        parameters_.adaaQuality = parameters.adaaQuality;
        parameters_.adaa2AlignmentSamples = std::clamp<std::size_t>(
            parameters.adaa2AlignmentSamples, 1, maximumAlignmentSamples);
        parameters_.driveGain = sanitise(parameters.driveGain, 0.01, 64.0, 1.0);
        parameters_.knee = sanitise(parameters.knee, 0.0, 1.0, 0.9536);
        parameters_.asymmetry = sanitise(
            parameters.asymmetry, -1.0, 1.0, 0.0);
        parameters_.detailPreservationAmount = sanitise(
            parameters.detailPreservationAmount, 0.0, 1.0, 0.0);

        if (parameters_.adaaEnabled != previousEnabled
            || parameters_.adaaQuality != previousQuality
            || parameters_.adaa2AlignmentSamples != previousAlignment)
        {
            for (auto& state : channels_)
                state = {};
        }

        schedule(driveGain_, driveTarget_, driveStep_, driveRampRemaining_,
                 parameters_.driveGain);
        schedule(knee_, kneeTarget_, kneeStep_, kneeRampRemaining_,
                 parameters_.knee);
        schedule(asymmetry_, asymmetryTarget_, asymmetryStep_,
                 asymmetryRampRemaining_, parameters_.asymmetry);
        schedule(detailAmount_, detailTarget_, detailStep_, detailRampRemaining_,
                 parameters_.detailPreservationAmount);
    }

    [[nodiscard]] std::size_t getLatencySamples() const noexcept
    {
        return parameters_.adaaEnabled
                && parameters_.adaaQuality == ResidualAdaaQuality::Adaa2D1
            ? parameters_.adaa2AlignmentSamples : 0;
    }

    template <typename Sample>
    void processFrame(Sample* samples, std::size_t numChannels) noexcept
    {
        static_assert(std::is_floating_point_v<Sample>,
                      "HardDetailClipper needs floating-point samples");
        if (samples == nullptr || channels_.empty() || numChannels == 0)
            return;

        advanceRamps();
        const auto activeChannels = std::min(numChannels, channels_.size());
        std::array<Evaluation, maximumChannels> evaluations {};
        std::array<double, maximumChannels> details {};
        auto linkedEnvelope = 0.0;

        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            auto input = static_cast<double>(samples[channel]);
            if (!std::isfinite(input))
                input = 0.0;
            auto& state = channels_[channel];
            evaluations[channel] = evaluate(state, input);
            details[channel] = processDetailFilter(
                state, evaluations[channel].drivenReference);
            state.detailEnvelope = std::max(
                std::abs(details[channel]),
                detailEnvelopeReleaseCoefficient_ * state.detailEnvelope);
            if (!std::isfinite(state.detailEnvelope))
                state.detailEnvelope = 0.0;
            linkedEnvelope = std::max(linkedEnvelope, state.detailEnvelope);
        }

        auto framePeak = 0.0;
        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            const auto& evaluation = evaluations[channel];
            auto candidate = applyDetailPreservation(
                evaluation.drivenReference, evaluation.output,
                details[channel], linkedEnvelope);
            if (!std::isfinite(candidate))
                candidate = evaluation.output;
            samples[channel] = static_cast<Sample>(candidate);
            channels_[channel].lastResidual = candidate
                - evaluation.sourceReference;
            framePeak = std::max(framePeak, std::abs(candidate));
        }

        // ADAA可以放松瞬时采样终端。在重建前保持链接的
        // 高采样率帧有界，而不改变所选的非对称传输低于上限
        // 。
        if (framePeak > 1.0)
        {
            const auto scale = 1.0 / framePeak;
            for (std::size_t channel = 0; channel < activeChannels; ++channel)
            {
                const auto output = static_cast<double>(samples[channel]) * scale;
                samples[channel] = static_cast<Sample>(output);
                channels_[channel].lastResidual = output
                    - evaluations[channel].sourceReference;
            }
        }
        for (std::size_t channel = activeChannels;
             channel < numChannels; ++channel)
            samples[channel] = Sample {};
    }

    template <typename Sample>
    void processFrameDelayOnly(Sample* samples,
                               std::size_t numChannels) noexcept
    {
        static_assert(std::is_floating_point_v<Sample>,
                      "HardDetailClipper needs floating-point samples");
        if (samples == nullptr || channels_.empty() || numChannels == 0)
            return;
        advanceRamps();
        const auto activeChannels = std::min(numChannels, channels_.size());
        const auto delay = getLatencySamples();
        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            auto input = static_cast<double>(samples[channel]);
            if (!std::isfinite(input))
                input = 0.0;
            auto& state = channels_[channel];
            const auto output = delaySample(
                state.delayOnly, state.delayOnlyWrite, input, delay);
            state.lastResidual = 0.0;
            samples[channel] = static_cast<Sample>(output);
        }
        for (std::size_t channel = activeChannels;
             channel < numChannels; ++channel)
            samples[channel] = Sample {};
    }

    [[nodiscard]] double getLastResidual(std::size_t channel) const noexcept
    {
        return channel < channels_.size()
            ? channels_[channel].lastResidual : 0.0;
    }

    [[nodiscard]] static double evaluateStaticTransfer(
        double input, double driveGain,
        double knee, double asymmetry) noexcept
    {
        const auto gain = sanitise(driveGain, 0.01, 64.0, 1.0);
        const auto driven = gain * (std::isfinite(input) ? input : 0.0);
        const auto effective = effectiveKnee(
            knee, asymmetry, driven >= 0.0);
        return std::copysign(
            transferMagnitude(std::abs(driven), effective), driven);
    }

private:
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr double epsilon = 1.0e-15;
    static constexpr std::size_t maximumChannels = 8;
    static constexpr std::size_t maximumAlignmentSamples = 16;
    static constexpr double detailPivotHz = 3000.0;
    static constexpr double detailEnvelopeReleaseSeconds = 0.002;
    static constexpr double detailMaximumHeadroomFraction = 0.125;
    static constexpr double detailActivationRangeFraction = 0.025;
    static constexpr double asymmetryKneeSpan = 0.15;
    static constexpr double minimumKneeThreshold = 0.40;

    struct ChannelState
    {
        double previous = 0.0;
        double older = 0.0;
        std::uint8_t historyCount = 0;
        std::array<double, maximumAlignmentSamples> outputDelay {};
        std::array<double, maximumAlignmentSamples> sourceReferenceDelay {};
        std::array<double, maximumAlignmentSamples> drivenReferenceDelay {};
        std::array<double, maximumAlignmentSamples> delayOnly {};
        std::size_t outputWrite = 0;
        std::size_t sourceReferenceWrite = 0;
        std::size_t drivenReferenceWrite = 0;
        std::size_t delayOnlyWrite = 0;
        double detailX1 = 0.0;
        double detailX2 = 0.0;
        double detailY1 = 0.0;
        double detailY2 = 0.0;
        double detailEnvelope = 0.0;
        double lastResidual = 0.0;
    };

    struct Evaluation
    {
        double output = 0.0;
        double sourceReference = 0.0;
        double drivenReference = 0.0;
    };

    [[nodiscard]] static double sanitise(double value, double low,
                                         double high, double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    }

    [[nodiscard]] static double smootherstep(double value) noexcept
    {
        const auto t = std::clamp(value, 0.0, 1.0);
        const auto t2 = t * t;
        return t2 * t * (10.0 + t * (-15.0 + 6.0 * t));
    }

    [[nodiscard]] static double kneeControlToThreshold(double knee) noexcept
    {
        // 前瞻式饱和方向：100% 是最新的/最硬的膝部。
        // 因此，95.36% 的公共参考设置已经实际上是一
        // 个硬削波，而整个下部范围仍可听地进行调整。
        return 0.55 + 0.45 * smootherstep(knee);
    }

    [[nodiscard]] static double effectiveKnee(
        double knee, double asymmetry, bool positive) noexcept
    {
        const auto base = kneeControlToThreshold(
            sanitise(knee, 0.0, 1.0, 0.9536));
        const auto signedOffset = asymmetryKneeSpan
            * sanitise(asymmetry, -1.0, 1.0, 0.0)
            * (positive ? 1.0 : -1.0);
        return std::clamp(base + signedOffset, minimumKneeThreshold, 1.0);
    }

    [[nodiscard]] static double slopeFirstIntegral(double position) noexcept
    {
        const auto t = std::clamp(position, 0.0, 1.0);
        const auto t2 = t * t;
        const auto t4 = t2 * t2;
        const auto t5 = t4 * t;
        const auto t6 = t5 * t;
        return t - t6 + 3.0 * t5 - 2.5 * t4;
    }

    [[nodiscard]] static double slopeSecondIntegral(double position) noexcept
    {
        const auto t = std::clamp(position, 0.0, 1.0);
        const auto t2 = t * t;
        const auto t5 = t2 * t2 * t;
        const auto t6 = t5 * t;
        const auto t7 = t6 * t;
        return 0.5 * t2 - t7 / 7.0 + 0.5 * t6 - 0.5 * t5;
    }

    [[nodiscard]] static double slopeThirdIntegral(double position) noexcept
    {
        const auto t = std::clamp(position, 0.0, 1.0);
        const auto t2 = t * t;
        const auto t3 = t2 * t;
        const auto t6 = t3 * t3;
        const auto t7 = t6 * t;
        const auto t8 = t7 * t;
        return t3 / 6.0 - t8 / 56.0 + t7 / 14.0 - t6 / 12.0;
    }

    [[nodiscard]] static double transferMagnitude(double magnitude,
                                                  double knee) noexcept
    {
        const auto m = std::max(0.0, magnitude);
        const auto k = std::clamp(knee, 0.0, 1.0);
        if (m <= k)
            return m;
        const auto span = 2.0 * (1.0 - k);
        if (span <= std::numeric_limits<double>::epsilon()
            || m >= k + span)
            return 1.0;
        return k + span * slopeFirstIntegral((m - k) / span);
    }

    [[nodiscard]] static double transferMagnitudePrimitive(
        double magnitude, double knee) noexcept
    {
        const auto m = std::max(0.0, magnitude);
        const auto k = std::clamp(knee, 0.0, 1.0);
        if (m <= k)
            return 0.5 * m * m;
        const auto span = 2.0 * (1.0 - k);
        if (span <= std::numeric_limits<double>::epsilon())
            return m - 0.5;
        const auto terminal = k + span;
        const auto bounded = std::min(m, terminal);
        const auto distance = bounded - k;
        auto primitive = 0.5 * k * k + k * distance
            + span * span * slopeSecondIntegral(distance / span);
        if (m > terminal)
            primitive += m - terminal;
        return primitive;
    }

    [[nodiscard]] static double transferMagnitudeSecondPrimitive(
        double magnitude, double knee) noexcept
    {
        const auto m = std::max(0.0, magnitude);
        const auto k = std::clamp(knee, 0.0, 1.0);
        if (m <= k)
            return m * m * m / 6.0;
        const auto span = 2.0 * (1.0 - k);
        if (span <= std::numeric_limits<double>::epsilon())
        {
            const auto excess = m - 1.0;
            return 1.0 / 6.0 + 0.5 * excess + 0.5 * excess * excess;
        }
        const auto terminal = k + span;
        const auto bounded = std::min(m, terminal);
        const auto distance = bounded - k;
        auto second = k * k * k / 6.0
            + 0.5 * k * k * distance
            + 0.5 * k * distance * distance
            + span * span * span * slopeThirdIntegral(distance / span);
        if (m > terminal)
        {
            const auto excess = m - terminal;
            const auto primitiveAtTerminal = transferMagnitudePrimitive(
                terminal, k);
            second += primitiveAtTerminal * excess + 0.5 * excess * excess;
        }
        return second;
    }

    [[nodiscard]] double transfer(double input) const noexcept
    {
        const auto driven = driveGain_ * input;
        const auto knee = effectiveKnee(knee_, asymmetry_, driven >= 0.0);
        return std::copysign(
            transferMagnitude(std::abs(driven), knee), driven);
    }

    [[nodiscard]] double residual(double input) const noexcept
    {
        return transfer(input) - input;
    }

    [[nodiscard]] double residualPrimitive(double input) const noexcept
    {
        const auto gain = std::max(driveGain_, 0.01);
        const auto driven = gain * input;
        const auto knee = effectiveKnee(knee_, asymmetry_, driven >= 0.0);
        return transferMagnitudePrimitive(std::abs(driven), knee) / gain
            - 0.5 * input * input;
    }

    [[nodiscard]] double residualSecondPrimitive(double input) const noexcept
    {
        const auto gain = std::max(driveGain_, 0.01);
        const auto driven = gain * input;
        const auto knee = effectiveKnee(knee_, asymmetry_, driven >= 0.0);
        const auto transferSecond = std::copysign(
            transferMagnitudeSecondPrimitive(std::abs(driven), knee), driven)
            / (gain * gain);
        return transferSecond - input * input * input / 6.0;
    }

    [[nodiscard]] Evaluation evaluate(ChannelState& state,
                                      double input) const noexcept
    {
        const auto residualAt = [this] (double value) noexcept
        {
            return residual(value);
        };
        const auto primitiveAt = [this] (double value) noexcept
        {
            return residualPrimitive(value);
        };
        const auto secondPrimitiveAt = [this] (double value) noexcept
        {
            return residualSecondPrimitive(value);
        };

        auto output = transfer(input);
        auto sourceReference = input;
        auto drivenReference = driveGain_ * input;
        if (parameters_.adaaEnabled)
        {
            if (parameters_.adaaQuality == ResidualAdaaQuality::Adaa2D1)
            {
                const auto full = ResidualAdaa2Core::evaluate(
                    input, state.previous, state.older, state.historyCount,
                    residualAt, primitiveAt, secondPrimitiveAt);
                const auto extra = parameters_.adaa2AlignmentSamples - 1;
                output = delaySample(
                    state.outputDelay, state.outputWrite, full, extra);
                sourceReference = delaySample(
                    state.sourceReferenceDelay, state.sourceReferenceWrite,
                    state.previous, extra);
                drivenReference = delaySample(
                    state.drivenReferenceDelay, state.drivenReferenceWrite,
                    driveGain_ * state.previous, extra);
            }
            else
            {
                const auto selectedResidual = ResidualAdaaCore::evaluate(
                    input, state.previous, state.older, state.historyCount,
                    residualAt, primitiveAt);
                output = input + selectedResidual;
            }
        }

        state.older = state.previous;
        state.previous = input;
        state.historyCount = static_cast<std::uint8_t>(
            std::min<int>(2, static_cast<int>(state.historyCount) + 1));
        if (!std::isfinite(output))
            output = 0.0;
        if (!std::isfinite(sourceReference))
            sourceReference = 0.0;
        if (!std::isfinite(drivenReference))
            drivenReference = 0.0;
        return { output, sourceReference, drivenReference };
    }

    [[nodiscard]] double processDetailFilter(ChannelState& state,
                                             double value) const noexcept
    {
        auto detail = detailB0_ * value
            + detailB1_ * state.detailX1
            + detailB2_ * state.detailX2
            - detailA1_ * state.detailY1
            - detailA2_ * state.detailY2;
        if (!std::isfinite(detail))
            detail = 0.0;
        state.detailX2 = state.detailX1;
        state.detailX1 = value;
        state.detailY2 = state.detailY1;
        state.detailY1 = detail;
        return detail;
    }

    [[nodiscard]] double applyDetailPreservation(
        double reference, double terminalOutput, double detail,
        double linkedEnvelope) const noexcept
    {
        const auto amount = std::clamp(detailAmount_, 0.0, 1.0);
        if (amount <= 0.0)
            return terminalOutput;
        const auto loss = std::abs(terminalOutput - reference);
        if (loss <= epsilon)
            return terminalOutput;

        auto activity = std::clamp(
            loss / detailActivationRangeFraction, 0.0, 1.0);
        activity = activity * activity * (3.0 - 2.0 * activity);
        const auto requestedEnvelope = amount * std::max(0.0, linkedEnvelope);
        if (requestedEnvelope <= epsilon || activity <= 0.0)
            return terminalOutput;

        const auto headroom = std::min(
            requestedEnvelope, detailMaximumHeadroomFraction);
        const auto protectedDetail = amount * detail
            * (headroom / requestedEnvelope);
        const auto activeHeadroom = activity * headroom;
        const auto terminalMagnitude = std::abs(terminalOutput);
        const auto carrier = std::copysign(
            std::max(0.0, terminalMagnitude - activeHeadroom),
            terminalMagnitude > epsilon ? terminalOutput : reference);
        auto candidate = carrier + activity * protectedDetail;
        candidate = std::clamp(
            candidate, -terminalMagnitude, terminalMagnitude);
        return std::isfinite(candidate) ? candidate : terminalOutput;
    }

    [[nodiscard]] static double delaySample(
        std::array<double, maximumAlignmentSamples>& delay,
        std::size_t& write, double input, std::size_t samples) noexcept
    {
        if (samples == 0)
            return std::isfinite(input) ? input : 0.0;
        const auto bounded = std::min(samples, delay.size() - 1);
        const auto read = (write + delay.size() - bounded) % delay.size();
        const auto output = delay[read];
        delay[write] = std::isfinite(input) ? input : 0.0;
        write = (write + 1) % delay.size();
        return output;
    }

    void schedule(double current, double& target, double& step,
                  std::size_t& remaining, double next) noexcept
    {
        if (std::abs(next - target) <= 1.0e-15)
            return;
        target = next;
        remaining = rampSamples_;
        step = (target - current) / static_cast<double>(remaining);
    }

    static void advance(double& current, double target, double step,
                        std::size_t& remaining) noexcept
    {
        if (remaining == 0)
            return;
        current += step;
        --remaining;
        if (remaining == 0)
            current = target;
    }

    void advanceRamps() noexcept
    {
        advance(driveGain_, driveTarget_, driveStep_, driveRampRemaining_);
        advance(knee_, kneeTarget_, kneeStep_, kneeRampRemaining_);
        advance(asymmetry_, asymmetryTarget_, asymmetryStep_,
                asymmetryRampRemaining_);
        advance(detailAmount_, detailTarget_, detailStep_, detailRampRemaining_);
    }

    void clearRamps() noexcept
    {
        driveStep_ = kneeStep_ = asymmetryStep_ = detailStep_ = 0.0;
        driveRampRemaining_ = kneeRampRemaining_
            = asymmetryRampRemaining_ = detailRampRemaining_ = 0;
    }

    HardDetailClipperParameters parameters_ {};
    std::vector<ChannelState> channels_;
    double sampleRate_ = 48000.0;
    std::size_t rampSamples_ = 240;

    double driveGain_ = 1.0;
    double driveTarget_ = 1.0;
    double driveStep_ = 0.0;
    std::size_t driveRampRemaining_ = 0;
    double knee_ = 0.9536;
    double kneeTarget_ = 0.9536;
    double kneeStep_ = 0.0;
    std::size_t kneeRampRemaining_ = 0;
    double asymmetry_ = 0.0;
    double asymmetryTarget_ = 0.0;
    double asymmetryStep_ = 0.0;
    std::size_t asymmetryRampRemaining_ = 0;
    double detailAmount_ = 0.0;
    double detailTarget_ = 0.0;
    double detailStep_ = 0.0;
    std::size_t detailRampRemaining_ = 0;

    double detailB0_ = 1.0;
    double detailB1_ = -2.0;
    double detailB2_ = 1.0;
    double detailA1_ = 0.0;
    double detailA2_ = 0.0;
    double detailEnvelopeReleaseCoefficient_ = 0.0;
};

} // 命名空间 amplab
