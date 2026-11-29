#pragma once

#include "AdaptiveResidualBandlimit.h"
#include "BoundedTaylorParityCore.h"
#include "DriveDecoupledParityCore.h"
#include "ParityResidualCore.h"
#include "ProgramStateFeatures.h"

#include <algorithm>
#include <cmath>

namespace amplab
{

/**
 * Round 10 R1/R2研究控制。这是一个原创的、低维的节目状态模型。增益计算器消耗七个有界的状态坐标，而颜色阶段是一个共享的奇数/偶数原始元素；此合同中不包含谐波阶数系数库。
 */
struct ProgramStateParityParameters
{
    // R1: 有限比率，软膝节目状态增益。
    double thresholdDb = -12.0;
    double ratio = 3.0;
    double kneeWidthDb = 6.0;
    double makeupDb = 0.0;
    double fastEnergyBlend = 0.65;
    double peakLevelBlend = 0.15;
    double crestWeightDb = 2.0;
    double dutyWeightDb = 1.5;
    double historyWeightDb = 2.0;
    double priorGainWeightDb = 1.0;
    double gainAttackSeconds = 0.010;
    double gainReleaseSeconds = 0.100;

    // R2: R1 增益后的共享奇偶残差。
    double parityDrive = 5.0;
    double parityBias = 0.12;
    double oddResidualAmount = 0.12;
    double evenResidualAmount = 0.08;
};

struct ProgramStateParityResult
{
    double gained = 0.0;
    double processed = 0.0;
    double linearGain = 1.0;
    double oddResidual = 0.0;
    double evenResidual = 0.0;
};

/**
 * 无分配的每通道R1/R2处理器。快照是在当前增益计算之前捕获的，因此其gainState成员是G_s[n-1]。所有者只有在该函数返
 * 回后才完成G_s[n]。prepare()将攻击和释放时间转换为实际的采样率；processSample()不进行任何分配或锁定。
 */
class ProgramStateParityCandidate
{
public:
    void prepare(double sampleRate) noexcept
    {
        sampleRate_ = finite(sampleRate) && sampleRate > 1000.0
                        ? sampleRate : 48000.0;
        adaptiveResidualBandlimit_.prepare(sampleRate_);
        setParameters(parameters_);
        reset();
    }

    void reset() noexcept
    {
        gainDb_ = 0.0;
        adaptiveResidualBandlimit_.reset();
    }

    void setParameters(const ProgramStateParityParameters& parameters) noexcept
    {
        parameters_ = sanitise(parameters);
        attack_ = timeCoefficient(parameters_.gainAttackSeconds);
        release_ = timeCoefficient(parameters_.gainReleaseSeconds);
        boundedTaylorParity_.setParameters(parameters_.parityDrive,
                                           parameters_.parityBias);
    }

    [[nodiscard]] const ProgramStateParityParameters& getParameters() const noexcept
    {
        return parameters_;
    }

    [[nodiscard]] ProgramStateParityResult processSample(
        double input, const ProgramStateSnapshot& rawState) noexcept
    {
        return processSampleInternal(input, rawState, ResidualRoute::Traditional,
                                     1.0);
    }

    /**
 * Round 43 仅直接路径研究。这个单独的入口点有意避免可变的运行时模式。产品负责人继续调用processSample()，其传统的共享奇偶性算术仍保持默认和精确路径。
 */
    [[nodiscard]] ProgramStateParityResult processSampleBoundedTaylor(
        double input, const ProgramStateSnapshot& rawState) noexcept
    {
        return processSampleInternal(input, rawState, ResidualRoute::BoundedTaylor,
                                     1.0);
    }

    /**
 * 第50轮仅直接驱动的非线性驱动实验。产品路径从未调用此入口点。它存在是为了在仅后增益共享残差接收较低有效驱动的情况下，能够逐位检查相同的节目状态增益轨迹。
 */
    [[nodiscard]] ProgramStateParityResult processSampleDriveDecoupled(
        double input, const ProgramStateSnapshot& rawState,
        double driveRatio) noexcept
    {
        return processSampleInternal(input, rawState,
                                     ResidualRoute::DriveDecoupled,
                                     driveRatio);
    }

    /**
 * Round 62 仅直接的频率感知残差实验。传统的共享奇偶残差保持不变，然后仅其结合的奇/偶残差通过因果自适应带限。获得的路径和增益计算器保持精确。
 */
    [[nodiscard]] ProgramStateParityResult
    processSampleAdaptiveResidualBandlimit(
        double input, const ProgramStateSnapshot& rawState,
        double cutoffRatio) noexcept
    {
        return processSampleInternal(input, rawState,
                                     ResidualRoute::AdaptiveBandlimited,
                                     cutoffRatio);
    }

    [[nodiscard]] const BoundedTaylorParityCore&
    getBoundedTaylorParityForTest() const noexcept
    {
        return boundedTaylorParity_;
    }

    [[nodiscard]] static ProgramStateParityParameters sanitise(
        const ProgramStateParityParameters& input) noexcept
    {
        ProgramStateParityParameters result;
        result.thresholdDb = bounded(input.thresholdDb, -96.0, 24.0, -12.0);
        result.ratio = bounded(input.ratio, 1.0, 20.0, 3.0);
        result.kneeWidthDb = bounded(input.kneeWidthDb, 0.01, 36.0, 6.0);
        result.makeupDb = bounded(input.makeupDb, -24.0, 24.0, 0.0);
        result.fastEnergyBlend = bounded(input.fastEnergyBlend, 0.0, 1.0, 0.65);
        result.peakLevelBlend = bounded(input.peakLevelBlend, 0.0, 1.0, 0.15);
        result.crestWeightDb = bounded(input.crestWeightDb, -24.0, 24.0, 2.0);
        result.dutyWeightDb = bounded(input.dutyWeightDb, -24.0, 24.0, 1.5);
        result.historyWeightDb = bounded(input.historyWeightDb, -24.0, 24.0, 2.0);
        result.priorGainWeightDb = bounded(
            input.priorGainWeightDb, -24.0, 24.0, 1.0);
        result.gainAttackSeconds = bounded(
            input.gainAttackSeconds, 1.0e-5, 60.0, 0.010);
        result.gainReleaseSeconds = bounded(
            input.gainReleaseSeconds, 1.0e-5, 60.0, 0.100);
        // 保持现有传统路线的公共清洁。仅直接的有界泰勒核心
        // 应用其自己的[1, 64]域。
        result.parityDrive = bounded(input.parityDrive, 0.01, 64.0, 5.0);
        result.parityBias = bounded(input.parityBias, -3.0, 3.0, 0.12);
        result.oddResidualAmount = bounded(
            input.oddResidualAmount, -4.0, 4.0, 0.12);
        result.evenResidualAmount = bounded(
            input.evenResidualAmount, -4.0, 4.0, 0.08);
        return result;
    }

private:
    enum class ResidualRoute
    {
        Traditional,
        BoundedTaylor,
        DriveDecoupled,
        AdaptiveBandlimited
    };

    [[nodiscard]] ProgramStateParityResult processSampleInternal(
        double input, const ProgramStateSnapshot& rawState,
        ResidualRoute residualRoute, double driveRatio) noexcept
    {
        if (!finite(input))
        {
            reset();
            return {};
        }

        constexpr double detectorLimit = 1.0e6;
        constexpr double minimumLevel = 1.0e-12;
        const auto boundedInput = std::clamp(
            input, -detectorLimit, detectorLimit);

        // 每个坐标都接受一个明确的有界解释。两个能量坐标构
        // 成基础检测器；峰值、波峰、占空比、历史和先前的
        // G_s是独立的有界调度项。
        const auto fastEnergy = bounded(rawState.fastEnergy, 0.0, 1.0e12, 0.0);
        const auto slowEnergy = bounded(rawState.slowEnergy, 0.0, 1.0e12, 0.0);
        const auto peak = bounded(rawState.peak, 0.0, detectorLimit, 0.0);
        const auto crest = bounded(rawState.crestRatio, 1.0, 64.0, 1.0);
        const auto duty = bounded(rawState.peakDuty, 0.0, 1.0, 0.0);
        const auto history = bounded(rawState.historyRatio, 0.0, 8.0, 1.0);
        const auto priorGain = bounded(rawState.gainState, 0.0, 16.0, 1.0);

        const auto fastDb = gainToDb(std::sqrt(fastEnergy));
        const auto slowDb = gainToDb(std::sqrt(slowEnergy));
        const auto energyDb = slowDb + parameters_.fastEnergyBlend
                                        * (fastDb - slowDb);
        const auto peakDb = gainToDb(peak);
        const auto levelDb = energyDb + parameters_.peakLevelBlend
                                      * std::clamp(peakDb - energyDb,
                                                   -24.0, 24.0);

        const auto crestCoordinate = std::clamp(std::log2(crest) / 6.0,
                                                 0.0, 1.0);
        const auto dutyCoordinate = 1.0 - duty;
        const auto historyCoordinate = std::clamp(
            std::log2(std::max(history, minimumLevel)) / 3.0, -1.0, 1.0);
        const auto gainCoordinate = std::clamp(
            -gainToDb(std::max(priorGain, minimumLevel)) / 60.0, -0.4, 1.0);

        const auto scheduledLevelDb = levelDb
            + parameters_.crestWeightDb * crestCoordinate
            + parameters_.dutyWeightDb * dutyCoordinate
            + parameters_.historyWeightDb * historyCoordinate
            + parameters_.priorGainWeightDb * gainCoordinate;
        const auto width = parameters_.kneeWidthDb;
        const auto over = (scheduledLevelDb - parameters_.thresholdDb) / width;
        const auto reductionDb = (1.0 - 1.0 / parameters_.ratio)
                               * width * softplus(over);
        const auto targetGainDb = std::clamp(
            parameters_.makeupDb - reductionDb, -120.0, 24.0);
        const auto coefficient = targetGainDb < gainDb_ ? attack_ : release_;
        gainDb_ = coefficient * gainDb_ + (1.0 - coefficient) * targetGainDb;
        if (!finite(gainDb_))
            gainDb_ = 0.0;

        const auto linearGain = dbToGain(gainDb_);
        const auto gained = boundedInput * linearGain;
        ParityResidual parity;
        if (residualRoute == ResidualRoute::BoundedTaylor)
            parity = boundedTaylorParity_.processSample(gained);
        else if (residualRoute == ResidualRoute::DriveDecoupled)
            parity = evaluateDriveDecoupledParityResidual(
                gained, parameters_.parityDrive, parameters_.parityBias,
                driveRatio);
        else
            parity = evaluateSharedParityResidual(
                gained, parameters_.parityDrive, parameters_.parityBias);
        auto odd = parameters_.oddResidualAmount * parity.odd;
        auto even = parameters_.evenResidualAmount * parity.even;
        if (residualRoute == ResidualRoute::AdaptiveBandlimited)
        {
            odd = adaptiveResidualBandlimit_.processSample(
                gained, odd + even, driveRatio);
            even = 0.0;
        }
        const auto processed = gained + odd + even;
        if (!finite(gained) || !finite(processed) || !finite(linearGain)
            || !finite(odd) || !finite(even))
        {
            reset();
            return { boundedInput, boundedInput, 1.0, 0.0, 0.0 };
        }
        return { gained, processed, linearGain, odd, even };
    }

    [[nodiscard]] static bool finite(double value) noexcept
    {
        return std::isfinite(value);
    }

    [[nodiscard]] static double bounded(double value, double minimum,
                                        double maximum, double fallback) noexcept
    {
        return finite(value) ? std::clamp(value, minimum, maximum) : fallback;
    }

    [[nodiscard]] static double gainToDb(double gain) noexcept
    {
        return 20.0 * std::log10(std::max(gain, 1.0e-12));
    }

    [[nodiscard]] static double dbToGain(double decibels) noexcept
    {
        return std::exp(decibels * (std::log(10.0) / 20.0));
    }

    [[nodiscard]] static double softplus(double value) noexcept
    {
        if (value > 40.0)
            return value;
        if (value < -40.0)
            return std::exp(value);
        return std::log1p(std::exp(value));
    }

    [[nodiscard]] double timeCoefficient(double seconds) const noexcept
    {
        return std::exp(-1.0 / (seconds * sampleRate_));
    }

    double sampleRate_ = 48000.0;
    double attack_ = 0.0;
    double release_ = 0.0;
    double gainDb_ = 0.0;
    ProgramStateParityParameters parameters_ {};
    BoundedTaylorParityCore boundedTaylorParity_ {};
    AdaptiveResidualBandlimit adaptiveResidualBandlimit_ {};
};

} // 命名空间 amplab
