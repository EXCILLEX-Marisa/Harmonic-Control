#pragma once

#include "NonlinearityAntiderivativeBank.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace amplab
{

enum class AntialiasedResidualCandidate : std::uint8_t
{
    Traditional = 0,
    ResidualSimpleD0 = 1,
    ExtendedP1D0 = 2
};

enum class AntialiasedResidualState : std::uint8_t
{
    ResetSilence = 0,
    Primed,
    Stable,
    Crossfading
};

struct AntialiasedResidualResult
{
    double residual = 0.0;
    double throughTimeTagSamples = 0.0;
    double residualStencilTimeTagSamples = 0.0;
    bool valid = false;
};

/**
 * 运行时选择器用于一个普通和一个ADAA1残差评估。两个候选人都仅返回残差：精确的干净信号通过外信号路径添加。传统方法评估r(x[n])；ResidualSimpleD0
 * 评估R的两点ADAA1除法差分，其中R' = r。因此，简单的干净路径是D0，并且故意位于此类之外。该D0通过标签必须不与残差网格中心混淆：传统方法以n为中心，而两点
 * ADAA残差则以n - 0.5为中心。在明确的残差对齐/直接切换门存在之前，运行时在这些候选人之间切换将关闭。driveGain是一个由调用者提供的、已经平滑的快照。
 * process()捕获一次并使用ADAA网格的两个节点相同的值。此类不进行参数插值。它仅包含标量；process()、切换、初始化和重置都是分配自由、锁自由且无异常的。
 */
class AntialiasedResidualPrimitive final
{
public:
    static constexpr double traditionalThroughTimeTagSamples = 0.0;
    static constexpr double residualSimpleD0ThroughTimeTagSamples = 0.0;
    static constexpr double traditionalResidualStencilTimeTagSamples = 0.0;
    static constexpr double residualSimpleD0ResidualStencilTimeTagSamples
        = -0.5;
    static constexpr double extendedP1D0ThroughTimeTagSamples = 0.0;
    static constexpr double extendedP1D0ResidualStencilTimeTagSamples = 0.0;
    static constexpr double defaultSampleRate = 48000.0;
    static constexpr double defaultCrossfadeSeconds = 0.002;

    void prepare(double sampleRate,
                 double crossfadeSeconds = defaultCrossfadeSeconds) noexcept
    {
        sampleRate_ = std::isfinite(sampleRate) && sampleRate > 1000.0
                    ? sampleRate : defaultSampleRate;
        setCrossfadeTimeSeconds(crossfadeSeconds);
        resetSilence();
    }

    void setCrossfadeTimeSeconds(double seconds) noexcept
    {
        const auto bounded = std::clamp(
            std::isfinite(seconds) ? seconds : defaultCrossfadeSeconds,
            0.0, 1.0);
        crossfadeSeconds_ = bounded;
        const auto exactSamples = bounded * sampleRate_;
        const auto rounded = static_cast<std::size_t>(
            std::max(1.0, std::floor(exactSamples + 0.5)));
        crossfadeSampleCount_ = rounded;

        // 在过渡期间的持续时间变化会从最近发出的混音开始一
        // 个新的确定性斜坡；它从不跳跃或重置。
        if (state_ == AntialiasedResidualState::Crossfading)
        {
            fadeStartWeights_ = candidateWeights_;
            fadeSamplesElapsed_ = 0;
        }
    }

    /**
 * 清除采样历史而不改变请求的选择器。
 */
    void resetSilence() noexcept
    {
        historyValid_ = false;
        previousInput_ = 0.0;
        olderInput_ = 0.0;
        previousDrive_ = 1.0;
        olderDrive_ = 1.0;
        settleAt(requestedCandidate_);
        state_ = AntialiasedResidualState::ResetSilence;
    }

    /**
 * 在流边界处种子前一个 stencil 节点。 priming 不发出任何采样点。下一次 process() 调用使用提供的输入作为 x[n-1]，不使用零填充或遗留的第一个采样点启动。
 */
    [[nodiscard]] bool prime(double input, double driveGain) noexcept
    {
        if (!validArguments(input, driveGain))
        {
            resetSilence();
            return false;
        }

        previousInput_ = NonlinearityAntiderivativeBank::sanitiseInput(input);
        olderInput_ = previousInput_;
        previousDrive_ = NonlinearityAntiderivativeBank::sanitiseDrive(driveGain);
        olderDrive_ = previousDrive_;
        historyValid_ = true;
        settleAt(requestedCandidate_);
        state_ = AntialiasedResidualState::Primed;
        return true;
    }

    /**
 * 为选定的候选者进行显式状态交接。这适用于流边界处上游所有者有一个真实的前一个采样点的情况。这是在流边界建立之后，更改已注册的、时间对齐残差候选的唯一允许方式。
 */
    [[nodiscard]] bool handoff(AntialiasedResidualCandidate candidate,
                               double input, double driveGain) noexcept
    {
        if (!isCandidate(candidate) || !validArguments(input, driveGain))
        {
            resetSilence();
            return false;
        }

        requestedCandidate_ = candidate;
        settleAt(candidate);
        previousInput_ = NonlinearityAntiderivativeBank::sanitiseInput(input);
        olderInput_ = previousInput_;
        previousDrive_ = NonlinearityAntiderivativeBank::sanitiseDrive(driveGain);
        olderDrive_ = previousDrive_;
        historyValid_ = true;
        state_ = AntialiasedResidualState::Primed;
        return true;
    }

    /**
 * 开始或重新定位一个对齐残差的运行时过渡。对当前目标的请求是一个严格的无操作。在淡入淡出过程中重新定位时，从最近发出的混音开始，因此其结果是确定性的，并且不包含
 * 零状态重启。仅通过标签相等是不够的：只有当两个残差网格标签也匹配时，过渡才被允许。传统方法和ResidualSimpleD0因此在此第一代原语中均失败关闭。
 */
    [[nodiscard]] bool requestCandidate(
        AntialiasedResidualCandidate candidate) noexcept
    {
        if (!isCandidate(candidate) || candidate == requestedCandidate_)
            return false;

        if (state_ == AntialiasedResidualState::ResetSilence
            && !historyValid_)
        {
            const auto preservedState = state_;
            settleAt(candidate);
            state_ = preservedState;
            return true;
        }

        if (!haveAlignedResidualStencilTags(requestedCandidate_, candidate))
            return false;

        requestedCandidate_ = candidate;
        fadeStartWeights_ = candidateWeights_;
        fadeSamplesElapsed_ = 0;
        state_ = AntialiasedResidualState::Crossfading;
        return true;
    }

    /**
 * 为那些控制表面显示为crossfade的调用者明确指定拼写。
 */
    [[nodiscard]] bool crossfade(
        AntialiasedResidualCandidate candidate) noexcept
    {
        return requestCandidate(candidate);
    }

    [[nodiscard]] bool canCrossfadeTo(
        AntialiasedResidualCandidate candidate) const noexcept
    {
        return isCandidate(candidate)
            && candidate != requestedCandidate_
            && haveAlignedResidualStencilTags(requestedCandidate_, candidate);
    }

    [[nodiscard]] AntialiasedResidualResult process(
        double input, double driveGain) noexcept
    {
        if (!validArguments(input, driveGain))
        {
            resetSilence();
            return { 0.0, 0.0,
                     residualStencilTimeTag(requestedCandidate_), false };
        }

        const auto current =
            NonlinearityAntiderivativeBank::sanitiseInput(input);
        // 一个不可变的、已平滑的驱动快照服务于整个两个节点的
        // stencil，并且服务于该输出采样的两个候选者。
        const auto driveSnapshot =
            NonlinearityAntiderivativeBank::sanitiseDrive(driveGain);

        const auto previous = historyValid_ ? previousInput_ : current;
        const auto older = historyValid_ ? olderInput_ : previous;
        const auto traditional = NonlinearityAntiderivativeBank::residual(
            current, driveSnapshot);
        const auto simple =
            NonlinearityAntiderivativeBank::firstOrderResidual(
                current, previous, driveSnapshot);
        const auto extended =
            NonlinearityAntiderivativeBank::extendedFirstOrderResidualD0(
                current, previous, older, driveSnapshot);

        if (state_ == AntialiasedResidualState::Crossfading)
            advanceCrossfade();

        const std::array<double, candidateCount> values {
            traditional, simple, extended
        };
        auto mixed = 0.0;
        for (std::size_t index = 0; index < candidateCount; ++index)
            mixed += candidateWeights_[index] * values[index];
        if (!std::isfinite(mixed))
        {
            resetSilence();
            return { 0.0, 0.0,
                     residualStencilTimeTag(requestedCandidate_), false };
        }

        // 历史在每个有效的采样点上都被加热，包括在选择传统
        // 候选时。previousDrive_ 用于状态审
        // 计/切换；它不被插值到当前的模板中。在重置后的第
        // 一个采样点，`previous` 是当前输入。将
        // 有效的节点向前传递，使得第二个输出使用重复的真实
        // 边界节点，而不是重置的哨兵零。
        olderInput_ = previous;
        olderDrive_ = historyValid_ ? previousDrive_ : driveSnapshot;
        previousInput_ = current;
        previousDrive_ = driveSnapshot;
        historyValid_ = true;

        if (state_ == AntialiasedResidualState::ResetSilence)
            state_ = AntialiasedResidualState::Primed;
        else if (state_ == AntialiasedResidualState::Primed)
            state_ = AntialiasedResidualState::Stable;

        return { mixed, throughTimeTag(requestedCandidate_),
                 residualStencilTimeTag(requestedCandidate_), true };
    }

    [[nodiscard]] static constexpr double throughTimeTag(
        AntialiasedResidualCandidate candidate) noexcept
    {
        if (candidate == AntialiasedResidualCandidate::ResidualSimpleD0)
            return residualSimpleD0ThroughTimeTagSamples;
        if (candidate == AntialiasedResidualCandidate::ExtendedP1D0)
            return extendedP1D0ThroughTimeTagSamples;
        return traditionalThroughTimeTagSamples;
    }

    [[nodiscard]] static constexpr double residualStencilTimeTag(
        AntialiasedResidualCandidate candidate) noexcept
    {
        if (candidate == AntialiasedResidualCandidate::ResidualSimpleD0)
            return residualSimpleD0ResidualStencilTimeTagSamples;
        if (candidate == AntialiasedResidualCandidate::ExtendedP1D0)
            return extendedP1D0ResidualStencilTimeTagSamples;
        return traditionalResidualStencilTimeTagSamples;
    }

    [[nodiscard]] static constexpr bool haveAlignedResidualStencilTags(
        AntialiasedResidualCandidate left,
        AntialiasedResidualCandidate right) noexcept
    {
        return throughTimeTag(left) == throughTimeTag(right)
            && residualStencilTimeTag(left) == residualStencilTimeTag(right);
    }

    [[nodiscard]] AntialiasedResidualState getState() const noexcept
    {
        return state_;
    }

    [[nodiscard]] AntialiasedResidualCandidate getActiveCandidate() const noexcept
    {
        return activeCandidate_;
    }

    [[nodiscard]] AntialiasedResidualCandidate getRequestedCandidate() const noexcept
    {
        return requestedCandidate_;
    }

    [[nodiscard]] double getTraditionalWeight() const noexcept
    {
        return candidateWeights_[candidateIndex(
            AntialiasedResidualCandidate::Traditional)];
    }

    [[nodiscard]] double getCandidateWeight(
        AntialiasedResidualCandidate candidate) const noexcept
    {
        return isCandidate(candidate) ? candidateWeights_[candidateIndex(candidate)]
                                      : 0.0;
    }

    [[nodiscard]] double getCrossfadeProgress() const noexcept
    {
        if (state_ != AntialiasedResidualState::Crossfading)
            return 1.0;
        return static_cast<double>(fadeSamplesElapsed_)
             / static_cast<double>(crossfadeSampleCount_);
    }

    [[nodiscard]] std::size_t getCrossfadeSampleCount() const noexcept
    {
        return crossfadeSampleCount_;
    }

    [[nodiscard]] double getCrossfadeTimeSeconds() const noexcept
    {
        return crossfadeSeconds_;
    }

    [[nodiscard]] double getSampleRate() const noexcept
    {
        return sampleRate_;
    }

    [[nodiscard]] bool hasHistory() const noexcept
    {
        return historyValid_;
    }

    [[nodiscard]] double getPreviousInput() const noexcept
    {
        return previousInput_;
    }

    [[nodiscard]] double getPreviousDrive() const noexcept
    {
        return previousDrive_;
    }

    [[nodiscard]] double getOlderInput() const noexcept
    {
        return olderInput_;
    }

private:
    [[nodiscard]] static bool isCandidate(
        AntialiasedResidualCandidate candidate) noexcept
    {
        return candidate == AntialiasedResidualCandidate::Traditional
            || candidate == AntialiasedResidualCandidate::ResidualSimpleD0
            || candidate == AntialiasedResidualCandidate::ExtendedP1D0;
    }

    [[nodiscard]] static bool validArguments(double input,
                                              double driveGain) noexcept
    {
        return std::isfinite(input) && std::isfinite(driveGain);
    }

    [[nodiscard]] static constexpr std::size_t candidateIndex(
        AntialiasedResidualCandidate candidate) noexcept
    {
        return static_cast<std::size_t>(candidate);
    }

    void settleAt(AntialiasedResidualCandidate candidate) noexcept
    {
        activeCandidate_ = candidate;
        requestedCandidate_ = candidate;
        candidateWeights_.fill(0.0);
        candidateWeights_[candidateIndex(candidate)] = 1.0;
        fadeStartWeights_ = candidateWeights_;
        fadeSamplesElapsed_ = 0;
    }

    void advanceCrossfade() noexcept
    {
        ++fadeSamplesElapsed_;
        const auto progress = std::min(
            1.0, static_cast<double>(fadeSamplesElapsed_)
               / static_cast<double>(crossfadeSampleCount_));
        for (std::size_t index = 0; index < candidateCount; ++index)
        {
            const auto target = index == candidateIndex(requestedCandidate_)
                ? 1.0 : 0.0;
            candidateWeights_[index] = fadeStartWeights_[index]
                + progress * (target - fadeStartWeights_[index]);
        }

        if (fadeSamplesElapsed_ >= crossfadeSampleCount_)
        {
            candidateWeights_.fill(0.0);
            candidateWeights_[candidateIndex(requestedCandidate_)] = 1.0;
            activeCandidate_ = requestedCandidate_;
            fadeStartWeights_ = candidateWeights_;
            fadeSamplesElapsed_ = 0;
            state_ = AntialiasedResidualState::Stable;
        }
    }

    static constexpr std::size_t candidateCount = 3;
    double sampleRate_ = defaultSampleRate;
    double crossfadeSeconds_ = defaultCrossfadeSeconds;
    double previousInput_ = 0.0;
    double olderInput_ = 0.0;
    double previousDrive_ = 1.0;
    double olderDrive_ = 1.0;
    std::array<double, candidateCount> candidateWeights_ { 1.0, 0.0, 0.0 };
    std::array<double, candidateCount> fadeStartWeights_ { 1.0, 0.0, 0.0 };
    std::size_t crossfadeSampleCount_ = 96;
    std::size_t fadeSamplesElapsed_ = 0;
    AntialiasedResidualCandidate activeCandidate_
        = AntialiasedResidualCandidate::Traditional;
    AntialiasedResidualCandidate requestedCandidate_
        = AntialiasedResidualCandidate::Traditional;
    AntialiasedResidualState state_ = AntialiasedResidualState::ResetSilence;
    bool historyValid_ = false;
};

static_assert(
    AntialiasedResidualPrimitive::traditionalThroughTimeTagSamples
        == AntialiasedResidualPrimitive::residualSimpleD0ThroughTimeTagSamples,
    "both complete simple-through candidates are D0");
static_assert(
    AntialiasedResidualPrimitive::traditionalResidualStencilTimeTagSamples
        != AntialiasedResidualPrimitive::
               residualSimpleD0ResidualStencilTimeTagSamples,
    "through time and residual stencil time are distinct contracts");
static_assert(
    !AntialiasedResidualPrimitive::haveAlignedResidualStencilTags(
        AntialiasedResidualCandidate::Traditional,
        AntialiasedResidualCandidate::ResidualSimpleD0),
    "unaligned residual stencils must fail closed at runtime");
static_assert(
    AntialiasedResidualPrimitive::haveAlignedResidualStencilTags(
        AntialiasedResidualCandidate::Traditional,
        AntialiasedResidualCandidate::ExtendedP1D0),
    "extended P1 D0 must be runtime-aligned with Traditional");

} // 命名空间 amplab
