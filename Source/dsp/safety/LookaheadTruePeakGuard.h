#pragma once

#include "dsp/HostRateCeilingGuard.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
/**
 * Round132 G2: 一个链接前瞻真峰值保护阶段，用于过采样限制器的宿主速率输出。现有的HostRateCeilingGuard对一个八采样、十六阶估计施加一个瞬
 * 时增益步长。这些步长本身是16-20 kHz残差和新的采样间峰值的来源。该阶段相反：1. 用一个中心化的32阶、16相位Kaiser（beta 8）窗的sinc函数重
 * 建每个采样间间隔（该函数在16个采样后可用）；2. 将其转换为每个间隔的增益上限，该上限为Ceiling减去一个小的余量；3. 在W + 2 = 34个最近的上限中取
 * 最小值，然后对一个三角形（两个级联的17采样矩形窗）平均值进行处理，其支持范围W + 1从不离开这些窗口，因此平均后的增益仍能限制延迟输出采样周围的间隔；4. 以请求
 * 的时间常数向该上限释放。总延迟为16 + 32 = 48个宿主采样。最后的采样投影保持对采样网格的精确公共上限。processFrame()中没有分配或锁定发生。
 */
class LookaheadTruePeakGuard
{
public:
    static constexpr std::size_t taps = 32;
    static constexpr std::size_t halfTaps = taps / 2;
    static constexpr std::size_t phases = 16;
    static constexpr std::size_t window = 32;
    static constexpr std::size_t latency = halfTaps + window;
    static constexpr std::size_t boxcarA = window / 2 + 1;
    static constexpr std::size_t boxcarB = window + 2 - boxcarA;
    static constexpr std::size_t capacity = 128;
    static constexpr std::size_t maximumChannels = 2;

    void prepare(double sampleRate) noexcept
    {
        sampleRate_ = std::isfinite(sampleRate)
            ? std::clamp(sampleRate, 1.0, 1536000.0) : 48000.0;
        const auto besselI0 = [](double x) noexcept
        {
            auto sum = 1.0, term = 1.0;
            for (int k = 1; k < 40; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        constexpr double beta = 8.0;
        const auto normaliser = besselI0(beta);
        for (std::size_t phase = 1; phase < phases; ++phase)
        {
            const auto fraction = static_cast<double>(phase)
                                / static_cast<double>(phases);
            auto sum = 0.0;
            for (std::size_t tap = 0; tap < taps; ++tap)
            {
                // 第 k 个抽头保存采样点 centre - (halfTaps - 1) + k。
                const auto offset = static_cast<double>(tap)
                                  - static_cast<double>(halfTaps - 1);
                const auto distance = fraction - offset;
                const auto ratio = distance / static_cast<double>(halfTaps);
                const auto kaiser = std::abs(ratio) < 1.0
                    ? besselI0(beta * std::sqrt(1.0 - ratio * ratio))
                        / normaliser
                    : 0.0;
                const auto coefficient = sinc(distance) * kaiser;
                coefficients_[phase][tap] = coefficient;
                sum += coefficient;
            }
            for (auto& coefficient : coefficients_[phase])
                coefficient /= sum;
        }
        updateRelease();
        reset();
    }

    void reset() noexcept
    {
        for (auto& channel : delay_)
            channel.fill(0.0);
        bounds_.fill(1.0);
        stageA_.fill(1.0);
        stageB_.fill(1.0);
        sumA_ = static_cast<double>(boxcarA);
        sumB_ = static_cast<double>(boxcarB);
        gain_ = 1.0;
        write_ = 0;
        frames_ = 0;
    }

    void setParameters(double ceilingLinear, double releaseMs, bool truePeak,
                       double reserveDb) noexcept
    {
        ceilingLinear_ = std::isfinite(ceilingLinear)
            ? std::clamp(ceilingLinear, 1.0e-12, 1.0e6) : 1.0;
        releaseMs_ = std::isfinite(releaseMs)
            ? std::clamp(releaseMs, 0.1, 10000.0) : 20.0;
        truePeak_ = truePeak;
        reserveGain_ = std::pow(10.0, -std::clamp(reserveDb, 0.0, 3.0) / 20.0);
        updateRelease();
    }

    // Round133 G2C：双间隔界限封顶。开启后，施加增益被其乘到的输入
    // 区间（以及该样本同时参与的相邻区间）的原始界封顶，平滑只塑造
    // 释放路径，不能再在瞬态边沿低于所需界。
    void setBoundCap(bool enabled) noexcept
    {
        boundCap_ = enabled;
    }

    template <typename Sample>
    HostRateCeilingGuardResult processFrame(Sample* samples,
                                            std::size_t numChannels) noexcept
    {
        HostRateCeilingGuardResult result;
        if (samples == nullptr || numChannels == 0)
            return result;
        const auto channels = std::min(numChannels, maximumChannels);
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            const auto value = static_cast<double>(samples[channel]);
            delay_[channel][write_] = std::isfinite(value) ? value : 0.0;
        }

        // 区间 [s, s + 1] 的边界，s = t - halfTaps。
        const auto target = ceilingLinear_ * reserveGain_;
        auto peak = 0.0;
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            const auto& line = delay_[channel];
            const auto centre = at(line, halfTaps);
            const auto next = at(line, halfTaps - 1);
            peak = std::max({ peak, std::abs(centre), std::abs(next) });
            if (truePeak_ && frames_ + 1 >= taps)
            {
                for (std::size_t phase = 1; phase < phases; ++phase)
                {
                    auto estimate = 0.0;
                    for (std::size_t tap = 0; tap < taps; ++tap)
                        estimate += coefficients_[phase][tap]
                                  * at(line, taps - 1 - tap);
                    peak = std::max(peak, std::abs(estimate));
                }
            }
        }
        bounds_[write_] = peak > target ? target / peak : 1.0;

        // 最小过窗口 + 2区间边界。
        auto minimum = 1.0;
        for (std::size_t age = 0; age < window + 2; ++age)
            minimum = std::min(minimum,
                bounds_[(write_ + capacity - age) % capacity]);

        // 三角形平均（支持窗口 + 1）的极小值。
        sumA_ += minimum - stageA_[(write_ + capacity - boxcarA) % capacity];
        stageA_[write_] = minimum;
        const auto averageA = sumA_ / static_cast<double>(boxcarA);
        sumB_ += averageA - stageB_[(write_ + capacity - boxcarB) % capacity];
        stageB_[write_] = averageA;
        if ((frames_ & 4095u) == 4095u)
            refreshSums();
        auto smoothed = std::min(1.0, sumB_ / static_cast<double>(boxcarB));
        if (boundCap_)
        {
            // 输出帧 t 乘输入区间 [t-48, t-47]，其界 bounds[t-32] 在帧
            // t-16 已可见；样本 t 同时参与区间 [t-49, t-48]，因此对两个
            // 界取最小。界环在未填充时全为 1，无需边界分支。
            const auto cap = std::min(at(bounds_, 33), at(bounds_, 32));
            smoothed = std::min(smoothed, cap);
        }

        gain_ = smoothed < gain_
            ? smoothed
            : smoothed + releaseCoefficient_ * (gain_ - smoothed);
        gain_ = std::clamp(gain_, 0.0, smoothed);

        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            const auto delayed = frames_ >= latency
                ? at(delay_[channel], latency) : 0.0;
            auto output = delayed * gain_;
            // 精确采样网格投影；通常处于非激活状态。
            output = std::clamp(output, -ceilingLinear_, ceilingLinear_);
            samples[channel] = static_cast<Sample>(output);
        }
        for (std::size_t channel = channels; channel < numChannels; ++channel)
            samples[channel] = Sample {};
        write_ = (write_ + 1) % capacity;
        ++frames_;
        result.appliedGain = gain_;
        result.active = gain_ < 1.0;
        return result;
    }

    template <typename Sample>
    void processFrameDelayOnly(Sample* samples,
                               std::size_t numChannels) noexcept
    {
        if (samples == nullptr || numChannels == 0)
            return;
        const auto channels = std::min(numChannels, maximumChannels);
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            const auto value = static_cast<double>(samples[channel]);
            delay_[channel][write_] = std::isfinite(value) ? value : 0.0;
            samples[channel] = static_cast<Sample>(frames_ >= latency
                ? at(delay_[channel], latency) : 0.0);
        }
        for (std::size_t channel = channels; channel < numChannels; ++channel)
            samples[channel] = Sample {};
        write_ = (write_ + 1) % capacity;
        ++frames_;
        gain_ = 1.0;
    }

    [[nodiscard]] static constexpr std::size_t getLatencySamples() noexcept
    {
        return latency;
    }

private:
    [[nodiscard]] double at(const std::array<double, capacity>& line,
                            std::size_t age) const noexcept
    {
        return line[(write_ + capacity - age) % capacity];
    }

    static double sinc(double x) noexcept
    {
        constexpr double pi = 3.14159265358979323846;
        return std::abs(x) < 1.0e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
    }

    void refreshSums() noexcept
    {
        sumA_ = 0.0;
        for (std::size_t age = 0; age < boxcarA; ++age)
            sumA_ += stageA_[(write_ + capacity - age) % capacity];
        sumB_ = 0.0;
        for (std::size_t age = 0; age < boxcarB; ++age)
            sumB_ += stageB_[(write_ + capacity - age) % capacity];
    }

    void updateRelease() noexcept
    {
        releaseCoefficient_ = std::exp(
            -1.0 / (sampleRate_ * releaseMs_ * 0.001));
    }

    double sampleRate_ { 48000.0 };
    double ceilingLinear_ { 1.0 };
    double releaseMs_ { 20.0 };
    double releaseCoefficient_ { 0.0 };
    double reserveGain_ { 1.0 };
    bool truePeak_ { true };
    bool boundCap_ { false };
    std::array<std::array<double, taps>, phases> coefficients_ {};
    std::array<std::array<double, capacity>, maximumChannels> delay_ {};
    std::array<double, capacity> bounds_ {};
    std::array<double, capacity> stageA_ {};
    std::array<double, capacity> stageB_ {};
    double sumA_ { 0.0 };
    double sumB_ { 0.0 };
    double gain_ { 1.0 };
    std::size_t write_ { 0 };
    std::size_t frames_ { 0 };
};
} // 命名空间 amplab
