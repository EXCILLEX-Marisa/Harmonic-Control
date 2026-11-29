#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace amplab
{

/**
 * 共享的、有界限的节目状态坐标用于Round 10候选者。检测器故意是一个通用的AmplitudeLab基本模块。它不命名或重建商业插件
 * 的内部特性。所有时间常数均以秒为单位表示，并在传递给prepare()的实际速率下进行转换。processSample()是无分配的。
 */
struct ProgramStateSnapshot
{
    double fastEnergy = 0.0;
    double slowEnergy = 0.0;
    double peak = 0.0;
    double crestRatio = 1.0;
    double peakDuty = 0.0;
    double historyRatio = 1.0;
    double gainState = 1.0;
};

struct ProgramStateParameters
{
    double fastAttackSeconds = 0.010;
    double fastReleaseSeconds = 0.100;
    double slowAttackSeconds = 0.050;
    double slowReleaseSeconds = 0.500;
    double peakReleaseSeconds = 0.020;
    double dutySeconds = 0.100;
};

class ProgramStateFeatures
{
public:
    void prepare(double sampleRate) noexcept
    {
        sampleRate_ = finite(sampleRate) && sampleRate > 1000.0
                        ? sampleRate : 48000.0;
        setParameters(parameters_);
        reset();
    }

    void reset() noexcept
    {
        snapshot_ = {};
        snapshot_.crestRatio = 1.0;
        snapshot_.historyRatio = 1.0;
    }

    void setParameters(const ProgramStateParameters& parameters) noexcept
    {
        parameters_.fastAttackSeconds = boundedTime(parameters.fastAttackSeconds, 0.010);
        parameters_.fastReleaseSeconds = boundedTime(parameters.fastReleaseSeconds, 0.100);
        parameters_.slowAttackSeconds = boundedTime(parameters.slowAttackSeconds, 0.050);
        parameters_.slowReleaseSeconds = boundedTime(parameters.slowReleaseSeconds, 0.500);
        parameters_.peakReleaseSeconds = boundedTime(parameters.peakReleaseSeconds, 0.020);
        parameters_.dutySeconds = boundedTime(parameters.dutySeconds, 0.100);
        fastAttack_ = coefficient(parameters_.fastAttackSeconds);
        fastRelease_ = coefficient(parameters_.fastReleaseSeconds);
        slowAttack_ = coefficient(parameters_.slowAttackSeconds);
        slowRelease_ = coefficient(parameters_.slowReleaseSeconds);
        peakRelease_ = coefficient(parameters_.peakReleaseSeconds);
        duty_ = coefficient(parameters_.dutySeconds);
    }

    [[nodiscard]] ProgramStateSnapshot processSample(double input) noexcept
    {
        if (!finite(input))
        {
            reset();
            return snapshot_;
        }

        constexpr double detectorLimit = 1.0e6;
        constexpr double epsilon = 1.0e-12;
        const auto magnitude = std::min(std::abs(input), detectorLimit);
        const auto power = magnitude * magnitude;

        const auto fast = power > snapshot_.fastEnergy ? fastAttack_ : fastRelease_;
        const auto slow = power > snapshot_.slowEnergy ? slowAttack_ : slowRelease_;
        snapshot_.fastEnergy = fast * snapshot_.fastEnergy + (1.0 - fast) * power;
        snapshot_.slowEnergy = slow * snapshot_.slowEnergy + (1.0 - slow) * power;
        snapshot_.peak = std::max(magnitude, peakRelease_ * snapshot_.peak);

        const auto slowRms = std::sqrt(std::max(0.0, snapshot_.slowEnergy));
        const auto fastRms = std::sqrt(std::max(0.0, snapshot_.fastEnergy));
        snapshot_.crestRatio = std::clamp(
            snapshot_.peak / (slowRms + epsilon), 1.0, 64.0);
        snapshot_.historyRatio = std::clamp(
            fastRms / (slowRms + epsilon), 0.0, 8.0);

        // D_p 是一个冻结峰值邻域指示器的指数平均值，而不
        // 是峰值保持。因此，其物理时间常数因此是可以审计的。
        const auto active = magnitude >= 0.5 * std::max(snapshot_.peak, epsilon)
                            ? 1.0 : 0.0;
        snapshot_.peakDuty = duty_ * snapshot_.peakDuty
                           + (1.0 - duty_) * active;

        if (!finite(snapshot_.fastEnergy) || !finite(snapshot_.slowEnergy)
            || !finite(snapshot_.peak) || !finite(snapshot_.crestRatio)
            || !finite(snapshot_.peakDuty) || !finite(snapshot_.historyRatio)
            || !finite(snapshot_.gainState))
        {
            reset();
        }
        return snapshot_;
    }

    /**
 * 完成动态增益更新后的七维状态。拆分API防止当前采样点的增益状态反馈到其自身的检测器。该值是一个有界的线性增益。
 */
    void completeGainState(double linearGain) noexcept
    {
        snapshot_.gainState = finite(linearGain)
            ? std::clamp(linearGain, 0.0, 16.0) : 1.0;
    }

    [[nodiscard]] const ProgramStateSnapshot& getSnapshot() const noexcept
    {
        return snapshot_;
    }

private:
    [[nodiscard]] static bool finite(double value) noexcept
    {
        return std::isfinite(value);
    }

    [[nodiscard]] static double boundedTime(double seconds, double fallback) noexcept
    {
        return finite(seconds) ? std::clamp(seconds, 1.0e-5, 60.0) : fallback;
    }

    [[nodiscard]] double coefficient(double seconds) const noexcept
    {
        return std::exp(-1.0 / (seconds * sampleRate_));
    }

    double sampleRate_ = 48000.0;
    double fastAttack_ = 0.0;
    double fastRelease_ = 0.0;
    double slowAttack_ = 0.0;
    double slowRelease_ = 0.0;
    double peakRelease_ = 0.0;
    double duty_ = 0.0;
    ProgramStateParameters parameters_ {};
    ProgramStateSnapshot snapshot_ {};
};

} // 命名空间 amplab
