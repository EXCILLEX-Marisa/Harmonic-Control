#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace amplab
{
struct HostRateCeilingGuardResult
{
    double appliedGain { 1.0 };
    bool active { false };
};

/**
 * 短前瞻，完全链接的保护级，用于宿主速率和过采样限制器处理后重建的峰值。在采样峰值模式下，延迟的输出帧在本地进行投影，并且仅在该确切帧超过上限时才进行立体声链接；它没有释放记忆，并且不能成
 * 为普通的节目增益阶段。真峰值模式将一个因果三次估计与一个中心化的16阶、八相窗的加窗 sinc 重建相结合，该重建保护级得益于固定的八采样前瞻。该重建保护级使用瞬时攻击和公共限制器的快速
 * 释放时间。该类仅拥有固定大小的存储，并且在processFrame()过程中不进行任何分配、锁定或产生异常的工作。它故意被设计为一个保守的产品安全阶段，而不是一个符合标准的测量阶段。
 */
class HostRateCeilingGuard
{
public:
    void prepare(double sampleRate) noexcept
    {
        sampleRate_ = sanitise(sampleRate, 1.0, 1536000.0, 48000.0);
        for (std::size_t phase = 0; phase < truePeakPhases; ++phase)
        {
            const auto fraction = static_cast<double>(phase)
                                / static_cast<double>(truePeakPhases);
            auto sum = 0.0;
            for (std::size_t tap = 0; tap < reconstructionTaps; ++tap)
            {
                const auto offset = static_cast<double>(tap)
                                  - reconstructionLeftTaps;
                const auto distance = fraction - offset;
                const auto coefficient = sinc(distance)
                    * sinc(distance / reconstructionHalfWidth);
                reconstructionCoefficients_[phase][tap] = coefficient;
                sum += coefficient;
            }
            if (std::abs(sum) > 1.0e-15)
                for (auto& coefficient : reconstructionCoefficients_[phase])
                    coefficient /= sum;
        }
        updateReleaseCoefficient();
        reset();
    }

    void reset() noexcept
    {
        currentGain_ = 1.0;
        for (auto& channel : delay_)
            channel.fill(0.0);
        previous_.fill(0.0);
        secondPrevious_.fill(0.0);
        thirdPrevious_.fill(0.0);
        historyCount_.fill(0);
        peakHistory_.fill(0.0);
        writeIndex_ = 0;
        processedFrames_ = 0;
    }

    void setParameters(double ceilingLinear, double releaseMs,
                       bool truePeak = false,
                       double reconstructionReserveDb = 0.06,
                       bool adaptiveReconstructionReserve = false) noexcept
    {
        ceilingLinear_ = sanitise(ceilingLinear, 1.0e-12, 1.0e6, 1.0);
        const auto requestedReleaseMs = sanitise(
            releaseMs, 0.01, 10000.0, 30.0);
        truePeak_ = truePeak;
        const auto reserveDb = sanitise(
            reconstructionReserveDb, 0.0, 6.0, 0.06);
        reconstructionReserveDb_ = reserveDb;
        adaptiveReconstructionReserve_ = adaptiveReconstructionReserve;
        // Smart Limit 的 host 速率重建阶段是
        // 一个最终的数值安全保护级，而不是公共节目释放包络。让
        // 一个罕见的 ISP 校正继承一个 30-10000
        // ms 的公共释放，使整个输出在危险事件发生后长时间保
        // 持在 Ceiling 之下，并作为额外的瞬态抑制变得
        // 可听。五毫秒仍相对于八采样点的前瞻保持平滑，但让这个
        // 终端保护级能够迅速将控制权返回到已经平滑过的限制器。
        releaseMs_ = adaptiveReconstructionReserve_
            ? std::min(requestedReleaseMs, adaptiveReleaseCapMs_)
            : requestedReleaseMs;
        updateReleaseCoefficient();
        if (! std::isfinite(currentGain_))
            reset();
    }

    template <typename Sample>
    HostRateCeilingGuardResult processFrame(Sample* samples,
                                            std::size_t numChannels) noexcept
    {
        HostRateCeilingGuardResult result;
        if (samples == nullptr || numChannels == 0)
            return result;

        const auto typedCeiling = static_cast<Sample>(ceilingLinear_);
        const auto typedSafeCeiling = std::nextafter(typedCeiling, Sample {});
        // 中心化的16阶检测器拥有重建精度。其调用者提供测
        // 量的有限窗口储备：Smart Limit有一个单
        // 独的上游降采样储备，而Post Hard
        // Clip需要在此处提供完整的重建裕量。零储备的
        // True-Peak路线针对精确的公共铁路。不要将
        // 每一个精确限制的采样点都转换为一个一ULP增益事
        // 件；最终的采样点投影仍拥有浮点数安全性。要求真实
        // 重建裕量的路线保留nextafter。
        const auto reconstructionCeiling
            = truePeak_ && reconstructionReserveDb_ > 0.0
            ? static_cast<double>(typedSafeCeiling)
            : static_cast<double>(typedCeiling);

        const auto activeChannels = std::min(numChannels, maximumChannels);
        double framePeak = 0.0;
        double reconstructionRiskPeak = 0.0;
        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            if (! std::isfinite(static_cast<double>(samples[channel])))
                samples[channel] = Sample {};
            delay_[channel][writeIndex_]
                = static_cast<double>(samples[channel]);
            framePeak = std::max(
                framePeak, std::abs(static_cast<double>(samples[channel])));
            if (truePeak_ && historyCount_[channel] >= 3)
            {
                const auto p0 = thirdPrevious_[channel];
                const auto p1 = secondPrevious_[channel];
                const auto p2 = previous_[channel];
                const auto p3 = static_cast<double>(samples[channel]);
                for (std::size_t phase = 0; phase <= truePeakPhases; ++phase)
                {
                    const auto t = static_cast<double>(phase)
                                 / static_cast<double>(truePeakPhases);
                    const auto t2 = t * t;
                    const auto t3 = t2 * t;
                    const auto estimate = 0.5 * (
                        2.0 * p1 + (-p0 + p2) * t
                        + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
                        + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
                    framePeak = std::max(framePeak, std::abs(estimate));
                }
            }
            if (truePeak_
                && processedFrames_ + 1 >= reconstructionTaps)
            {
                // 在第n帧时，输出为n-8。因此，从n-15到n的
                // 16个输入采样点可用于对随后的七个分数相位进行中
                // 心加窗的 sinc 重建。这可以捕捉到四点三次插
                // 值可能遗漏的高频振铃。
                //
                const auto centreIndex = (writeIndex_ + storageCapacity
                                        - lookaheadSamples) % storageCapacity;
                const auto nextIndex = (centreIndex + 1) % storageCapacity;
                const auto endpointPeak = std::max(
                    std::abs(delay_[channel][centreIndex]),
                    std::abs(delay_[channel][nextIndex]));
                // Round178：nearRail/liftThreshold 为相位循环不变量，
                // 提升到循环外（原每相各算两次 pow）。
                constexpr double nearRailDb = 0.20;
                constexpr double minimumLiftDb = 0.05;
                const auto nearRail = ceilingLinear_
                    * std::pow(10.0, -nearRailDb / 20.0);
                const auto liftThreshold = endpointPeak
                    * std::pow(10.0, minimumLiftDb / 20.0);
                for (std::size_t phase = 1;
                     phase < truePeakPhases; ++phase)
                {
                    auto estimate = 0.0;
                    for (std::size_t tap = 0;
                         tap < reconstructionTaps; ++tap)
                    {
                        const auto age = reconstructionTaps - 1 - tap;
                        const auto index = (writeIndex_ + storageCapacity
                                          - age) % storageCapacity;
                        estimate += delay_[channel][index]
                            * reconstructionCoefficients_[phase][tap];
                    }
                    const auto estimatePeak = std::abs(estimate);
                    framePeak = std::max(framePeak, estimatePeak);

                    // 一个有限的16阶估计可能在Ceiling之下几个
                    // 百分点时，仍能暴露比其周围的两个宿主采样点大得多
                    // 的采样点提升。等待该估计跨越轨道会错过那些独立的
                    // 、更长的资格重建后来发现ISP的精确情况。
                    // Smart Limit的自适应路线将一个接近轨道
                    // 的估计，如果其端点提升是真实的（>0.05 dB
                    // ），则视为风险触发。这并不是一个永久的储备：轨道
                    // 上的稳定或低频采样点基本上没有端点提升，并继续填
                    // 充所请求的Ceiling。
                    //
                    //
                    if (adaptiveReconstructionReserve_
                        && estimatePeak >= nearRail
                        && estimatePeak > liftThreshold)
                    {
                        reconstructionRiskPeak = std::max(
                            reconstructionRiskPeak, estimatePeak);
                    }
                }
            }
            thirdPrevious_[channel] = secondPrevious_[channel];
            secondPrevious_[channel] = previous_[channel];
            previous_[channel] = static_cast<double>(samples[channel]);
            historyCount_[channel] = static_cast<unsigned char>(
                std::min<int>(3, static_cast<int>(historyCount_[channel]) + 1));
        }

        if (! truePeak_)
        {
            // 终端允许恰好落在公共采样上限上。存在一个一ULP
            // 的保留区，这是为了重建真峰值运算；在这里使用它会
            // 导致每个恰好削波的采样点都被错误地报告为保护级活
            // 动。
            const auto sampleCeiling = std::max(
                0.0, static_cast<double>(typedCeiling));
            const auto readIndex = (writeIndex_ + storageCapacity
                                  - lookaheadSamples) % storageCapacity;
            auto delayedPeak = 0.0;
            if (processedFrames_ >= lookaheadSamples)
                for (std::size_t channel = 0;
                     channel < activeChannels; ++channel)
                    delayedPeak = std::max(
                        delayedPeak, std::abs(delay_[channel][readIndex]));

            currentGain_ = delayedPeak > sampleCeiling && delayedPeak > 0.0
                ? std::clamp(sampleCeiling / delayedPeak, 0.0, 1.0)
                : 1.0;
            for (std::size_t channel = 0;
                 channel < activeChannels; ++channel)
            {
                const auto delayed = processedFrames_ >= lookaheadSamples
                    ? delay_[channel][readIndex] : 0.0;
                const auto output = static_cast<Sample>(
                    delayed * currentGain_);
                samples[channel] = std::isfinite(
                    static_cast<double>(output)) ? output : Sample {};
            }
            for (std::size_t channel = activeChannels;
                 channel < numChannels; ++channel)
                samples[channel] = Sample {};

            writeIndex_ = (writeIndex_ + 1) % storageCapacity;
            ++processedFrames_;
            result.appliedGain = currentGain_;
            result.active = currentGain_ < 1.0;
            return result;
        }

        peakHistory_[writeIndex_] = framePeak;
        auto protectedPeak = framePeak;
        const auto available = std::min<std::size_t>(
            processedFrames_ + 1, detectorWindowSamples);
        for (std::size_t age = 1; age < available; ++age)
        {
            const auto index = (writeIndex_ + storageCapacity - age)
                             % storageCapacity;
            protectedPeak = std::max(protectedPeak, peakHistory_[index]);
        }

        const auto releasedGain = std::clamp(
            releaseCoefficient_ * currentGain_ + (1.0 - releaseCoefficient_),
            0.0, 1.0);
        // 重建储备是一个用于检测采样点过量的误差余量，而不
        // 是永久的输出削波。将其作为活动阈值应用，使一个正
        // 确落在公共轨道上的采样点在整个释放过程中保持保护
        // 级激活。在精确的轨道上触发，然后仅将余量用于校正
        // 增益。
        const auto reconstructionTrigger = ceilingLinear_
            * (1.0 + 8.0 * std::numeric_limits<double>::epsilon());
        const auto detectedExcess = protectedPeak > reconstructionTrigger;
        const auto reconstructionRisk = adaptiveReconstructionReserve_
            && reconstructionRiskPeak > 0.0;
        const auto detectedExcessDb = detectedExcess
            ? 20.0 * std::log10(
                protectedPeak / std::max(ceilingLinear_, 1.0e-300))
            : 0.0;
        // 更大的修正步长本身会在八采样前瞻的边缘产生更多的重建
        // 能量。Smart Limit 使用这种有界的缩放，因
        // 此即使观察到的小幅过量仅获得小的余量，而宽带冲击则可
        // 以使用全部合格的因数相关允许量。其他保护级用户通过将
        //
        // adaptiveReconstructionReserve_ 设为 false 保留其固定的储备。
        auto appliedReserveDb = adaptiveReconstructionReserve_
            ? std::min(reconstructionReserveDb_,
                       0.02 + 0.35 * detectedExcessDb)
            : reconstructionReserveDb_;
        if (reconstructionRisk)
        {
            constexpr double riskReserveDb = 0.15;
            appliedReserveDb = std::max(
                appliedReserveDb,
                std::min(reconstructionReserveDb_, riskReserveDb));
        }
        const auto appliedReserveGain = truePeak_
            ? std::pow(10.0, -appliedReserveDb / 20.0) : 1.0;
        const auto safeCeiling = std::max(0.0, reconstructionCeiling)
            * appliedReserveGain;
        const auto correctionPeak = std::max(
            protectedPeak, reconstructionRiskPeak);
        const auto requiredGain = (detectedExcess || reconstructionRisk)
                && correctionPeak > 0.0
            ? std::clamp(safeCeiling / correctionPeak, 0.0, 1.0)
            : 1.0;
        currentGain_ = std::min(releasedGain, requiredGain);

        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            const auto readIndex = (writeIndex_ + storageCapacity
                                  - lookaheadSamples) % storageCapacity;
            const auto delayed = processedFrames_ >= lookaheadSamples
                ? delay_[channel][readIndex] : 0.0;
            const auto output = static_cast<Sample>(
                delayed * currentGain_);
            samples[channel] = std::isfinite(static_cast<double>(output))
                ? output : Sample {};
        }
        for (std::size_t channel = activeChannels; channel < numChannels; ++channel)
            samples[channel] = Sample {};

        writeIndex_ = (writeIndex_ + 1) % storageCapacity;
        ++processedFrames_;

        result.appliedGain = currentGain_;
        result.active = currentGain_ < 1.0;
        return result;
    }

    template <typename Sample>
    void processFrameDelayOnly(Sample* samples,
                               std::size_t numChannels) noexcept
    {
        if (samples == nullptr || numChannels == 0)
            return;
        const auto activeChannels = std::min(numChannels, maximumChannels);
        for (std::size_t channel = 0; channel < activeChannels; ++channel)
        {
            auto input = static_cast<double>(samples[channel]);
            if (!std::isfinite(input))
                input = 0.0;
            delay_[channel][writeIndex_] = input;
            const auto readIndex = (writeIndex_ + storageCapacity
                                  - lookaheadSamples) % storageCapacity;
            const auto delayed = processedFrames_ >= lookaheadSamples
                ? delay_[channel][readIndex] : 0.0;
            samples[channel] = static_cast<Sample>(delayed);
        }
        for (std::size_t channel = activeChannels; channel < numChannels; ++channel)
            samples[channel] = Sample {};
        writeIndex_ = (writeIndex_ + 1) % storageCapacity;
        ++processedFrames_;
        currentGain_ = 1.0;
    }

    [[nodiscard]] double getCurrentGain() const noexcept { return currentGain_; }
    [[nodiscard]] double getReleaseCoefficient() const noexcept
    {
        return releaseCoefficient_;
    }
    [[nodiscard]] double getCeilingLinear() const noexcept
    {
        return ceilingLinear_;
    }
    [[nodiscard]] static constexpr std::size_t getLatencySamples() noexcept
    {
        return lookaheadSamples;
    }

private:
    static double sinc(double value) noexcept
    {
        if (std::abs(value) <= 1.0e-12)
            return 1.0;
        constexpr double pi = 3.1415926535897932384626433832795;
        const auto argument = pi * value;
        return std::sin(argument) / argument;
    }

    static double sanitise(double value,
                           double minimum,
                           double maximum,
                           double fallback) noexcept
    {
        return std::isfinite(value)
            ? std::clamp(value, minimum, maximum) : fallback;
    }

public:
    // Round131 G1研究轴。五毫秒是合格值。
    void setAdaptiveReleaseCapMs(double milliseconds) noexcept
    {
        adaptiveReleaseCapMs_ = sanitise(milliseconds, 1.0, 100.0, 5.0);
    }

private:
    void updateReleaseCoefficient() noexcept
    {
        const auto seconds = std::max(1.0e-5, releaseMs_ * 0.001);
        releaseCoefficient_ = std::exp(-1.0 / (sampleRate_ * seconds));
    }

    double sampleRate_ { 48000.0 };
    double ceilingLinear_ { 1.0 };
    double releaseMs_ { 30.0 };
    double adaptiveReleaseCapMs_ { 5.0 };
    double releaseCoefficient_ { 0.0 };
    double currentGain_ { 1.0 };
    bool truePeak_ { false };
    bool adaptiveReconstructionReserve_ { false };
    double reconstructionReserveDb_ { 0.06 };
    static constexpr std::size_t maximumChannels = 8;
    static constexpr std::size_t lookaheadSamples = 8;
    static constexpr std::size_t detectorWindowSamples = lookaheadSamples + 4;
    static constexpr std::size_t storageCapacity = 32;
    static constexpr std::size_t truePeakPhases = 8;
    static constexpr std::size_t reconstructionTaps = 16;
    static constexpr double reconstructionLeftTaps = 7.0;
    static constexpr double reconstructionHalfWidth = 8.0;
    std::array<std::array<double, storageCapacity>, maximumChannels> delay_ {};
    std::array<double, maximumChannels> previous_ {};
    std::array<double, maximumChannels> secondPrevious_ {};
    std::array<double, maximumChannels> thirdPrevious_ {};
    std::array<unsigned char, maximumChannels> historyCount_ {};
    std::array<double, storageCapacity> peakHistory_ {};
    std::array<std::array<double, reconstructionTaps>, truePeakPhases>
        reconstructionCoefficients_ {};
    std::size_t writeIndex_ { 0 };
    std::size_t processedFrames_ { 0 };
};
} // 命名空间 amplab
