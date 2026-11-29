#pragma once

#include "ResidualAdaa2Core.h"
#include "ResidualAdaaCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace amplab
{

/**
 * 固定上限的后削波器用于Harmonic Control之后。该阶段有意只拥有非线性操作。过采样由处理器提供，最终的宿主速率重建保护级保留在该类之外。Extended-P1-D0和ADAA2因
 * 此评估完全相同的硬削波残差，而ADAA2的D1标签通过adaa2AlignmentSamples扩展为一个完整的宿主采样。细节保留是对复合节目仅有的有界频谱再分布。一个陡峭的双带观察者需要一
 * 个主导的低带载波和一个独立存在的、较弱的上部成分；因此，单音信号保留精确的普通传输。在削波过程中，上部成分在已拥有的终端峰值内部与载波幅度进行交换。该阶段从宿主速率保护级中从不借入过冲。
 */
struct PostHardClipperParameters
{
    bool adaaEnabled = false;
    ResidualAdaaQuality adaaQuality = ResidualAdaaQuality::ExtendedP1D0;
    std::size_t adaa2AlignmentSamples = 1;
    double detailPreservationAmount = 0.0;
};

class PostHardClipper final
{
public:
    void prepare(double sampleRate, std::size_t channels)
    {
        sampleRate_ = sanitise(sampleRate, 1.0, 1536000.0, 48000.0);
        channels_.assign(std::max<std::size_t>(1, channels), ChannelState {});
        detailSignalAlpha_ = 1.0 - std::exp(
            -2.0 * pi * 1800.0 / sampleRate_);
        const auto detailGateG = std::tan(
            pi * std::min(2400.0, 0.45 * sampleRate_) / sampleRate_);
        detailFilterAlpha_ = detailGateG / (1.0 + detailGateG);
        detailEnvelopeAlpha_ = 1.0 - std::exp(
            -1.0 / (0.010 * sampleRate_));
        detailRampSamples_ = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::llround(0.005 * sampleRate_)));
        detailAmount_ = parameters_.detailPreservationAmount;
        detailTarget_ = detailAmount_;
        detailStep_ = 0.0;
        detailRampRemaining_ = 0;
        reset();
    }

    void reset() noexcept
    {
        for (auto& state : channels_)
            state = {};
        detailAmount_ = std::clamp(
            parameters_.detailPreservationAmount, 0.0, 1.0);
        detailTarget_ = detailAmount_;
        detailStep_ = 0.0;
        detailRampRemaining_ = 0;
    }

    void setParameters(const PostHardClipperParameters& parameters) noexcept
    {
        const auto previousQuality = parameters_.adaaQuality;
        const auto previousEnabled = parameters_.adaaEnabled;
        const auto previousAlignment = parameters_.adaa2AlignmentSamples;
        parameters_.adaaEnabled = parameters.adaaEnabled;
        parameters_.adaaQuality = parameters.adaaQuality;
        parameters_.adaa2AlignmentSamples = std::clamp<std::size_t>(
            parameters.adaa2AlignmentSamples, 1, maximumAlignmentSamples);
        parameters_.detailPreservationAmount = sanitise(
            parameters.detailPreservationAmount, 0.0, 1.0, 0.0);

        if (parameters_.adaaEnabled != previousEnabled
            || parameters_.adaaQuality != previousQuality
            || parameters_.adaa2AlignmentSamples != previousAlignment)
        {
            for (auto& state : channels_)
                state = {};
        }

        if (std::abs(parameters_.detailPreservationAmount - detailTarget_)
            > 1.0e-15)
        {
            detailTarget_ = parameters_.detailPreservationAmount;
            detailRampRemaining_ = detailRampSamples_;
            detailStep_ = (detailTarget_ - detailAmount_)
                        / static_cast<double>(detailRampRemaining_);
        }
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
                      "PostHardClipper needs floating-point samples");
        if (samples == nullptr || channels_.empty() || numChannels == 0)
            return;

        advanceDetailRamp();
        const auto activeChannels = std::min(numChannels, channels_.size());
        std::array<double, maximumChannels> terminals {};
        std::array<double, maximumChannels> references {};
        std::array<double, maximumChannels> candidates {};
        auto terminalFramePeak = 0.0;
        auto candidateFramePeak = 0.0;

        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            auto input = static_cast<double>(samples[channel]);
            if (!std::isfinite(input))
                input = 0.0;
            auto& state = channels_[channel];
            const auto evaluated = evaluate(state, input);
            terminals[channel] = evaluated.output;
            references[channel] = evaluated.reference;
            terminalFramePeak = std::max(
                terminalFramePeak, std::abs(evaluated.output));

            state.detailSignalLowpass += detailSignalAlpha_
                * (evaluated.reference - state.detailSignalLowpass);
            const auto detail = evaluated.reference
                - state.detailSignalLowpass;
            auto highObservation = evaluated.reference;
            for (auto& stage : state.detailHighpassLowpass)
            {
                const auto integrator = detailFilterAlpha_
                    * (highObservation - stage);
                const auto low = integrator + stage;
                stage = low + integrator;
                highObservation -= low;
            }
            auto lowObservation = evaluated.reference;
            for (auto& stage : state.detailLowpassCascade)
            {
                const auto integrator = detailFilterAlpha_
                    * (lowObservation - stage);
                const auto low = integrator + stage;
                stage = low + integrator;
                lowObservation = low;
            }
            state.detailHighEnergy += detailEnvelopeAlpha_
                * (highObservation * highObservation
                   - state.detailHighEnergy);
            state.detailSignalEnergy += detailEnvelopeAlpha_
                * (detail * detail - state.detailSignalEnergy);
            state.detailLowEnergy += detailEnvelopeAlpha_
                * (lowObservation * lowObservation - state.detailLowEnergy);
            state.detailHighEnergy = std::max(0.0, state.detailHighEnergy);
            state.detailSignalEnergy = std::max(0.0, state.detailSignalEnergy);
            state.detailLowEnergy = std::max(0.0, state.detailLowEnergy);
            const auto highEnvelope = std::sqrt(state.detailHighEnergy);
            const auto detailEnvelope = std::sqrt(state.detailSignalEnergy);
            const auto lowEnvelope = std::sqrt(state.detailLowEnergy);
            const auto detailRatio = highEnvelope
                / std::max(lowEnvelope, epsilon);
            auto programmeGate = 0.0;
            if (detailRatio > detailRatioMinimum
                && detailRatio < detailRatioMaximum)
            {
                const auto lower = std::clamp(
                    (detailRatio - detailRatioMinimum)
                        / detailRatioLowerTransition,
                    0.0, 1.0);
                const auto upper = std::clamp(
                    (detailRatioMaximum - detailRatio)
                        / detailRatioUpperTransition,
                    0.0, 1.0);
                const auto smoothLower = lower * lower * (3.0 - 2.0 * lower);
                const auto smoothUpper = upper * upper * (3.0 - 2.0 * upper);
                programmeGate = smoothLower * smoothUpper;
            }
            const auto referenceMagnitude = std::abs(evaluated.reference);
            const auto terminalMagnitude = std::abs(evaluated.output);
            const auto loss = std::max(0.0, referenceMagnitude
                                            - terminalMagnitude);
            const auto activity = referenceMagnitude > epsilon
                ? std::clamp(loss / referenceMagnitude, 0.0, 1.0)
                : 0.0;
            const auto preservation = detailAmount_ * programmeGate
                * std::sqrt(std::sqrt(activity));
            const auto protectedDetail = preservation * detail;
            const auto reserve = std::min(
                preservation * detailEnvelope,
                terminalMagnitude);
            const auto carrier = std::copysign(
                std::max(0.0, terminalMagnitude - reserve),
                terminalMagnitude > epsilon
                    ? evaluated.output : evaluated.reference);
            auto candidate = carrier + protectedDetail;
            candidate = std::clamp(
                candidate, -terminalMagnitude, terminalMagnitude);
            if (!std::isfinite(candidate) || activity <= 1.0e-15
                || programmeGate <= 0.0)
                candidate = evaluated.output;
            candidates[channel] = candidate;
            candidateFramePeak = std::max(
                candidateFramePeak, std::abs(candidate));
        }

        const auto allowedFramePeak = terminalFramePeak;
        const auto linkedScale = candidateFramePeak > allowedFramePeak
                && candidateFramePeak > epsilon
            ? allowedFramePeak / candidateFramePeak : 1.0;
        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            const auto output = candidates[channel] * linkedScale;
            samples[channel] = static_cast<Sample>(
                std::isfinite(output) ? output : terminals[channel]);
            channels_[channel].lastResidual =
                static_cast<double>(samples[channel]) - references[channel];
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
                      "PostHardClipper needs floating-point samples");
        if (samples == nullptr || channels_.empty() || numChannels == 0)
            return;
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

    [[nodiscard]] static double hardClipResidual(double input) noexcept
    {
        return std::clamp(input, -1.0, 1.0) - input;
    }

    [[nodiscard]] static double hardClipResidualPrimitive(double input) noexcept
    {
        if (input > 1.0)
            return input - 0.5 * input * input - 0.5;
        if (input < -1.0)
            return -input - 0.5 * input * input - 0.5;
        return 0.0;
    }

    [[nodiscard]] static double hardClipResidualSecondPrimitive(
        double input) noexcept
    {
        if (input > 1.0)
            return 0.5 * input * input - input * input * input / 6.0
                 - 0.5 * input + 1.0 / 6.0;
        if (input < -1.0)
            return -0.5 * input * input - input * input * input / 6.0
                 - 0.5 * input - 1.0 / 6.0;
        return 0.0;
    }

private:
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr double epsilon = 1.0e-15;
    static constexpr std::size_t maximumChannels = 8;
    static constexpr std::size_t maximumAlignmentSamples = 16;
    static constexpr std::size_t detailFilterStages = 6;
    static constexpr double detailRatioMinimum = 0.008;
    static constexpr double detailRatioMaximum = 0.10;
    static constexpr double detailRatioLowerTransition = 0.006;
    static constexpr double detailRatioUpperTransition = 0.05;

    struct ChannelState
    {
        double previous = 0.0;
        double older = 0.0;
        std::uint8_t historyCount = 0;
        std::array<double, maximumAlignmentSamples> outputDelay {};
        std::array<double, maximumAlignmentSamples> referenceDelay {};
        std::array<double, maximumAlignmentSamples> delayOnly {};
        std::size_t outputWrite = 0;
        std::size_t referenceWrite = 0;
        std::size_t delayOnlyWrite = 0;
        std::array<double, detailFilterStages> detailHighpassLowpass {};
        std::array<double, detailFilterStages> detailLowpassCascade {};
        double detailSignalLowpass = 0.0;
        double detailHighEnergy = 0.0;
        double detailSignalEnergy = 0.0;
        double detailLowEnergy = 0.0;
        double lastResidual = 0.0;
    };

    struct Evaluation
    {
        double output = 0.0;
        double reference = 0.0;
    };

    [[nodiscard]] Evaluation evaluate(ChannelState& state,
                                      double input) const noexcept
    {
        const auto residualAt = [] (double value) noexcept
        {
            return hardClipResidual(value);
        };
        const auto primitiveAt = [] (double value) noexcept
        {
            return hardClipResidualPrimitive(value);
        };
        const auto secondPrimitiveAt = [] (double value) noexcept
        {
            return hardClipResidualSecondPrimitive(value);
        };

        auto output = std::clamp(input, -1.0, 1.0);
        auto reference = input;
        if (parameters_.adaaEnabled)
        {
            if (parameters_.adaaQuality == ResidualAdaaQuality::Adaa2D1)
            {
                const auto full = ResidualAdaa2Core::evaluate(
                    input, state.previous, state.older,
                    state.historyCount, residualAt, primitiveAt,
                    secondPrimitiveAt);
                const auto extra = parameters_.adaa2AlignmentSamples - 1;
                output = delaySample(state.outputDelay,
                                     state.outputWrite, full, extra);
                reference = delaySample(state.referenceDelay,
                                        state.referenceWrite,
                                        state.previous, extra);
            }
            else
            {
                const auto residual = ResidualAdaaCore::evaluate(
                    input, state.previous, state.older,
                    state.historyCount, residualAt, primitiveAt);
                output = input + residual;
            }
        }

        state.older = state.previous;
        state.previous = input;
        state.historyCount = static_cast<std::uint8_t>(
            std::min<int>(2, static_cast<int>(state.historyCount) + 1));
        if (!std::isfinite(output))
            output = 0.0;
        if (!std::isfinite(reference))
            reference = 0.0;
        return { output, reference };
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

    void advanceDetailRamp() noexcept
    {
        if (detailRampRemaining_ == 0)
            return;
        detailAmount_ += detailStep_;
        --detailRampRemaining_;
        if (detailRampRemaining_ == 0)
        {
            detailAmount_ = detailTarget_;
            detailStep_ = 0.0;
        }
        detailAmount_ = std::clamp(
            std::isfinite(detailAmount_) ? detailAmount_ : 0.0,
            0.0, 1.0);
    }

    [[nodiscard]] static double sanitise(double value, double low,
                                         double high,
                                         double fallback) noexcept
    {
        return std::isfinite(value)
            ? std::clamp(value, low, high) : fallback;
    }

    PostHardClipperParameters parameters_ {};
    std::vector<ChannelState> channels_;
    double sampleRate_ = 48000.0;
    double detailSignalAlpha_ = 0.0;
    double detailFilterAlpha_ = 0.0;
    double detailEnvelopeAlpha_ = 0.0;
    std::size_t detailRampSamples_ = 1;
    double detailAmount_ = 0.0;
    double detailTarget_ = 0.0;
    double detailStep_ = 0.0;
    std::size_t detailRampRemaining_ = 0;
};

} // 命名空间 amplab
