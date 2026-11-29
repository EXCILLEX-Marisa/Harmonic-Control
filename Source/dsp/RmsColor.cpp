#include "RmsColor.h"
#include "ResidualAdaaCore.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace amplab
{
namespace
{
constexpr double pi = 3.1415926535897932384626433832795;
constexpr double minimumThreshold = 1.0e-6;
constexpr double minimumLevel = 1.0e-12;
constexpr double maximumDetectorMagnitude = 1.0e6;
constexpr double compactCarrierRejectionMs = 3.0;

double clampFinite(double value, double minimum, double maximum, double fallback) noexcept
{
    return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
}

double dbToGain(double decibels) noexcept
{
    return std::exp(decibels * (std::log(10.0) / 20.0));
}

double timeCoefficient(double milliseconds, double sampleRate) noexcept
{
    const auto seconds = std::max(1.0e-5, milliseconds * 0.001);
    return std::exp(-1.0 / (seconds * sampleRate));
}

double gainToDb(double gain) noexcept
{
    return 20.0 * std::log10(std::max(gain, minimumLevel));
}

double softplus(double value) noexcept
{
    if (value > 40.0)
        return value;
    if (value < -40.0)
        return std::exp(value);
    return std::log1p(std::exp(value));
}

double quadraticAnchorValue(double amount, double atZero,
                            double atHalf, double atOne) noexcept
{
    const auto position = std::clamp(amount, 0.0, 1.0);
    const auto oneMinus = 1.0 - position;
    const auto middleControl = 2.0 * atHalf - 0.5 * (atZero + atOne);
    return oneMinus * oneMinus * atZero
         + 2.0 * oneMinus * position * middleControl
         + position * position * atOne;
}

bool continuousTargetsEqual(const RmsColorParameters& left,
                            const RmsColorParameters& right) noexcept
{
    return left.headroomDb == right.headroomDb
        && left.color == right.color
        && left.attackMs == right.attackMs
        && left.releaseMs == right.releaseMs
        && left.lowHz == right.lowHz
        && left.highHz == right.highHz
        && left.driveDb == right.driveDb
        && left.mix == right.mix
        && left.ratio == right.ratio
        && left.kneeWidthDb == right.kneeWidthDb
        && left.makeupDb == right.makeupDb
        && left.colorFollow == right.colorFollow
        && left.curveDepth == right.curveDepth
        && left.slowAttackMs == right.slowAttackMs
        && left.slowReleaseMs == right.slowReleaseMs
        && left.stateBlend == right.stateBlend
        && left.basisScale == right.basisScale
        && left.harmonicCoefficients == right.harmonicCoefficients
        && left.oddColorScale == right.oddColorScale
        && left.gainSurfaceHeadroomDeltaDb
            == right.gainSurfaceHeadroomDeltaDb
        && left.gainSurfaceRatioDelta == right.gainSurfaceRatioDelta
        && left.gainSurfaceKneeWidthDeltaDb
            == right.gainSurfaceKneeWidthDeltaDb
        && left.gainSurfaceMakeupDeltaDb == right.gainSurfaceMakeupDeltaDb
        && left.surfaceColorCoefficients == right.surfaceColorCoefficients
        && left.surfaceFastStateCoefficients
            == right.surfaceFastStateCoefficients
        && left.surfaceSlowStateCoefficients
            == right.surfaceSlowStateCoefficients
        && left.surfaceStateColorCoefficients
            == right.surfaceStateColorCoefficients
        && left.surfaceInteractionCoefficients
            == right.surfaceInteractionCoefficients
        && left.kernelPivotHz == right.kernelPivotHz
        && left.perOrderKernelHz == right.perOrderKernelHz;
}

bool parityParametersEqual(const ProgramStateParityParameters& a,
                           const ProgramStateParityParameters& b) noexcept
{
    return a.thresholdDb == b.thresholdDb
        && a.ratio == b.ratio
        && a.kneeWidthDb == b.kneeWidthDb
        && a.makeupDb == b.makeupDb
        && a.fastEnergyBlend == b.fastEnergyBlend
        && a.peakLevelBlend == b.peakLevelBlend
        && a.crestWeightDb == b.crestWeightDb
        && a.dutyWeightDb == b.dutyWeightDb
        && a.historyWeightDb == b.historyWeightDb
        && a.priorGainWeightDb == b.priorGainWeightDb
        && a.gainAttackSeconds == b.gainAttackSeconds
        && a.gainReleaseSeconds == b.gainReleaseSeconds
        && a.parityDrive == b.parityDrive
        && a.parityBias == b.parityBias
        && a.oddResidualAmount == b.oddResidualAmount
        && a.evenResidualAmount == b.evenResidualAmount;
}

RmsGainSurfaceValues resolveGainSurface(
    RmsGainSurfaceCandidate candidate, double color,
    double headroomDb, double ratio, double kneeWidthDb, double makeupDb,
    const std::array<double, 2>& headroomDeltaDb,
    const std::array<double, 2>& ratioDelta,
    const std::array<double, 2>& kneeWidthDeltaDb,
    const std::array<double, 2>& makeupDeltaDb) noexcept
{
    RmsGainSurfaceValues result { headroomDb, ratio, kneeWidthDb, makeupDb };
    if (candidate == RmsGainSurfaceCandidate::ColorAnchored)
    {
        // Analog Color 是参考产品中的一个无符号
        // 0..1 控制。研究引擎也接受负的 Color
        // 来翻转其偶次残差，因此 H1 表面故意仅跟随幅度。
        const auto amount = std::clamp(std::abs(color), 0.0, 1.0);
        result.headroomDb = quadraticAnchorValue(
            amount, headroomDb, headroomDb + headroomDeltaDb[0],
            headroomDb + headroomDeltaDb[1]);
        result.ratio = quadraticAnchorValue(
            amount, ratio, ratio + ratioDelta[0], ratio + ratioDelta[1]);
        result.kneeWidthDb = quadraticAnchorValue(
            amount, kneeWidthDb, kneeWidthDb + kneeWidthDeltaDb[0],
            kneeWidthDb + kneeWidthDeltaDb[1]);
        result.makeupDb = quadraticAnchorValue(
            amount, makeupDb, makeupDb + makeupDeltaDb[0],
            makeupDb + makeupDeltaDb[1]);
    }

    result.headroomDb = std::clamp(result.headroomDb, -24.0, 36.0);
    result.ratio = std::clamp(result.ratio, 1.0, 20.0);
    result.kneeWidthDb = std::clamp(result.kneeWidthDb, 0.01, 24.0);
    result.makeupDb = std::clamp(result.makeupDb, -24.0, 24.0);
    return result;
}
} // 命名空间

void RmsColor::prepare(double sampleRate, std::size_t numChannels)
{
    sampleRate_ = std::isfinite(sampleRate) && sampleRate > 1000.0 ? sampleRate : 44100.0;
    channelStates_.assign(std::max<std::size_t>(numChannels, 1), ChannelState {});

    // 一个20毫秒的单极斜率足够避免控制 zipper
    // 效应，同时比故意缓慢的RMS释放设置要快得多。
    parameterStep_ = 1.0 - std::exp(-1.0 / (0.020 * sampleRate_));
    programStateAmountStep_ = 1.0 - std::exp(-1.0 / (0.005 * sampleRate_));
    dcPole_ = std::exp(-2.0 * pi * 5.0 / sampleRate_);
    compactCarrierCoefficient_ = timeCoefficient(
        compactCarrierRejectionMs, sampleRate_);
    reset();
}

void RmsColor::reset() noexcept
{
    processingStarted_ = false;
    // Reset snaps the amount before selecting a new cold/warm topology.
    currentProgramStateAmount_ = targetParameters_.programStateAmount;
    refreshExecutionTopology();
    for (auto& state : channelStates_)
    {
        state = {};
        state.programState.prepare(sampleRate_);
        state.programSnapshot = state.programState.getSnapshot();
        state.programStateParity.prepare(sampleRate_);
        state.programStateParity.setParameters(targetParameters_.programStateParity);
        state.round14ProgramState.prepare(sampleRate_);
        state.round14ProgramState.setParameters(
            round14StateParameters(targetParameters_));
        state.round14ProgramSnapshot = state.round14ProgramState.getSnapshot();
        state.round14ProgramStateParity.prepare(sampleRate_);
        state.round14ProgramStateParity.setParameters(
            round14CandidateParameters(targetParameters_));
    }

    snapContinuousParametersToTarget();
    kernelCoefficients_ = {};
    refreshKernelCoefficients();
    currentRuntimeInputs_.fill(-1.0);
    updateRuntimeCoefficients(current_.attackMs, current_.releaseMs,
        current_.slowAttackMs, current_.slowReleaseMs,
        current_.lowHz, current_.highHz, currentCoefficients_, currentRuntimeInputs_);
    targetCoefficients_ = currentCoefficients_;
    targetRuntimeInputs_ = currentRuntimeInputs_;
    continuousParametersSettled_ = true;
    runtimeCoefficientsSettled_ = true;
    programStateAmountSettled_ = true;
}

bool RmsColor::trySetExecutionPolicy(RmsExecutionPolicy policy) noexcept
{
    if (processingStarted_ || (policy != RmsExecutionPolicy::LegacyExact
        && policy != RmsExecutionPolicy::ProductEfficient
        && policy != RmsExecutionPolicy::ResearchFull))
        return false;
    executionPolicy_ = policy;
    refreshExecutionTopology();
    return true;
}

void RmsColor::refreshExecutionTopology() noexcept
{
    const auto full = executionPolicy_ != RmsExecutionPolicy::ProductEfficient;
    programStateActive_ = full || targetParameters_.round10Candidate
        == RmsRound10Candidate::ProgramStateParity;
    // An enabled Round14 stays warm even after amount reaches zero. A topology
    // created cold cannot later turn it on without explicit reset/prepare.
    // Pre-start parameter changes still smooth the current positive amount
    // toward zero. Its audible tail requires a live candidate until reset.
    round14Active_ = full || targetParameters_.programStateAmount > 0.0
        || currentProgramStateAmount_ > 0.0;
}

void RmsColor::setParameters(const RmsColorParameters& parameters) noexcept
{
    (void) trySetParameters(parameters);
}

bool RmsColor::trySetParameters(const RmsColorParameters& parameters) noexcept
{
    auto sanitised = sanitise(parameters);
    if (processingStarted_
        && executionPolicy_ == RmsExecutionPolicy::ProductEfficient
        && !round14Active_ && sanitised.programStateAmount > 0.0)
        return false;
    if (processingStarted_
        && sanitised.round10Candidate != targetParameters_.round10Candidate)
    {
        // 失败关闭：Round 10 没有面向产品的过渡协
        // 议。保持锁定的拓扑和动态状态；其他参数，除了在此
        // 候选块之外的参数仍可更新。当请求保持锁定的枚举值
        // 时，仅参数更新是被接受的。
        sanitised.round10Candidate = targetParameters_.round10Candidate;
        sanitised.programStateParity = targetParameters_.programStateParity;
    }
    const auto round10Changed
        = sanitised.round10Candidate != targetParameters_.round10Candidate;
    const auto topologyChanged
        = sanitised.model != targetParameters_.model
       || sanitised.surfaceCandidate != targetParameters_.surfaceCandidate
       || sanitised.orderKernel != targetParameters_.orderKernel
       || sanitised.harmonicProfile != targetParameters_.harmonicProfile
       || sanitised.adaaQuality != targetParameters_.adaaQuality
       || sanitised.adaa2AlignmentSamples
            != targetParameters_.adaa2AlignmentSamples;
    const auto runtimeCoefficientTargetChanged
        = sanitised.attackMs != targetParameters_.attackMs
       || sanitised.releaseMs != targetParameters_.releaseMs
       || sanitised.slowAttackMs != targetParameters_.slowAttackMs
       || sanitised.slowReleaseMs != targetParameters_.slowReleaseMs
       || sanitised.lowHz != targetParameters_.lowHz
       || sanitised.highHz != targetParameters_.highHz;
    const auto continuousTargetChanged
        = !continuousTargetsEqual(sanitised, targetParameters_);
    const auto programStateAmountTargetChanged
        = sanitised.programStateAmount != targetParameters_.programStateAmount;
    const auto parityChanged = !parityParametersEqual(
        sanitised.programStateParity, targetParameters_.programStateParity);
    const auto round14StateChanged = sanitised.attackMs != targetParameters_.attackMs
        || sanitised.releaseMs != targetParameters_.releaseMs
        || sanitised.slowAttackMs != targetParameters_.slowAttackMs
        || sanitised.slowReleaseMs != targetParameters_.slowReleaseMs;
    const auto round14CandidateChanged = parityChanged
        || sanitised.headroomDb != targetParameters_.headroomDb
        || sanitised.driveDb != targetParameters_.driveDb
        || sanitised.ratio != targetParameters_.ratio
        || sanitised.kneeWidthDb != targetParameters_.kneeWidthDb
        || sanitised.makeupDb != targetParameters_.makeupDb
        || sanitised.stateBlend != targetParameters_.stateBlend
        || sanitised.attackMs != targetParameters_.attackMs
        || sanitised.releaseMs != targetParameters_.releaseMs
        || sanitised.color != targetParameters_.color;
    updateRuntimeCoefficients(sanitised.attackMs, sanitised.releaseMs,
        sanitised.slowAttackMs, sanitised.slowReleaseMs,
        sanitised.lowHz, sanitised.highHz, targetCoefficients_, targetRuntimeInputs_);
    targetParameters_ = sanitised;
    if (continuousTargetChanged)
        continuousParametersSettled_ = false;
    if (runtimeCoefficientTargetChanged)
        runtimeCoefficientsSettled_ = false;
    if (programStateAmountTargetChanged)
        programStateAmountSettled_ = false;
    const auto round14State = round14StateChanged
        ? round14StateParameters(targetParameters_) : ProgramStateParameters {};
    const auto round14Candidate = round14CandidateChanged
        ? round14CandidateParameters(targetParameters_) : ProgramStateParityParameters {};

    for (auto& state : channelStates_)
    {
        if (parityChanged)
            state.programStateParity.setParameters(targetParameters_.programStateParity);
        if (round10Changed)
            state.programStateParity.reset();
        // 参数更新永远不会重置第14轮的影子路径。它在公共量
        // 为零时仍保持温暖，并在整个自动化过程中保持如此。
        if (round14StateChanged)
            state.round14ProgramState.setParameters(round14State);
        if (round14CandidateChanged)
            state.round14ProgramStateParity.setParameters(round14Candidate);
    }

    // 避免在拓扑结构更改后重新激活休眠的滤波器历史。这
    // 是一项有界工作且不进行分配。
    if (topologyChanged)
    {
        for (auto& state : channelStates_)
        {
            state.round3KernelState = {};
            state.previousAdaaInput = 0.0;
            state.olderAdaaInput = 0.0;
            state.adaaHistoryCount = 0;
            state.adaaRoute = -1;
            state.previousAdaa2DryInput = 0.0;
            state.previousAdaa2BranchInput = 0.0;
            state.previousAdaa2Gained = 0.0;
            state.adaa2OutputDelay.fill(0.0);
            state.adaa2GainResidualDelay.fill(0.0);
            state.adaa2NonlinearResidualDelay.fill(0.0);
            state.adaa2OutputWrite = 0;
            state.adaa2GainResidualWrite = 0;
            state.adaa2NonlinearResidualWrite = 0;
        }
    }
    if (!processingStarted_)
        refreshExecutionTopology();
    return true;
}

float RmsColor::processSample(std::size_t channel, float input) noexcept
{
    advanceParameters();
    return static_cast<float>(processOne(static_cast<double>(input), channel));
}

double RmsColor::processSample(std::size_t channel, double input) noexcept
{
    advanceParameters();
    return processOne(input, channel);
}

void RmsColor::processSampleFrame(float* samples, std::size_t numChannels) noexcept
{
    processSampleFrameInternal(samples, numChannels);
}

void RmsColor::processSampleFrame(double* samples, std::size_t numChannels) noexcept
{
    processSampleFrameInternal(samples, numChannels);
}

double RmsColor::getLastGainResidual(std::size_t channel) const noexcept
{
    return channel < channelStates_.size() ? channelStates_[channel].lastGainResidual : 0.0;
}

double RmsColor::getLastNonlinearResidual(std::size_t channel) const noexcept
{
    return channel < channelStates_.size() ? channelStates_[channel].lastNonlinearResidual : 0.0;
}

ProgramStateSnapshot RmsColor::getProgramStateSnapshot(
    std::size_t channel) const noexcept
{
    return programStateActive_ && channel < channelStates_.size()
        ? channelStates_[channel].programSnapshot : ProgramStateSnapshot {};
}

double RmsColor::getLastProgramStateCandidateGainResidual(
    std::size_t channel) const noexcept
{
    return round14Active_ && channel < channelStates_.size()
        ? channelStates_[channel].lastRound14GainResidual : 0.0;
}

double RmsColor::getLastProgramStateCandidateNonlinearResidual(
    std::size_t channel) const noexcept
{
    return round14Active_ && channel < channelStates_.size()
        ? channelStates_[channel].lastRound14NonlinearResidual : 0.0;
}

void RmsColor::processBlock(float* const* channels,
                            std::size_t numChannels,
                            std::size_t numSamples) noexcept
{
    processBlockInternal(channels, numChannels, numSamples);
}

void RmsColor::processBlock(double* const* channels,
                            std::size_t numChannels,
                            std::size_t numSamples) noexcept
{
    processBlockInternal(channels, numChannels, numSamples);
}

template <typename Sample>
void RmsColor::processBlockInternal(Sample* const* channels,
                                    std::size_t numChannels,
                                    std::size_t numSamples) noexcept
{
    if (channels == nullptr || channelStates_.empty())
        return;

    const auto channelsToProcess = std::min(numChannels, channelStates_.size());
    for (std::size_t sample = 0; sample < numSamples; ++sample)
    {
        // 一次进阶每个时间采样，而不是每个通道一次，因此立
        // 体声和单声道自动化具有相同的时间常数。
        advanceParameters();
        for (std::size_t channel = 0; channel < channelsToProcess; ++channel)
        {
            if (channels[channel] != nullptr)
                channels[channel][sample] = static_cast<Sample>(
                    processOne(static_cast<double>(channels[channel][sample]), channel));
        }
    }
}

template <typename Sample>
void RmsColor::processSampleFrameInternal(Sample* samples, std::size_t numChannels) noexcept
{
    if (samples == nullptr || channelStates_.empty())
        return;

    advanceParameters();
    const auto channelsToProcess = std::min(numChannels, channelStates_.size());
    for (std::size_t channel = 0; channel < channelsToProcess; ++channel)
        samples[channel] = static_cast<Sample>(
            processOne(static_cast<double>(samples[channel]), channel));
}

void RmsColor::advanceParameters() noexcept
{
    if (!continuousParametersSettled_)
    {
        const auto approach = [this](double& value, double target)
        {
            value += parameterStep_ * (target - value);
        };

        approach(current_.headroomDb, targetParameters_.headroomDb);
        approach(current_.color, targetParameters_.color);
        approach(current_.attackMs, targetParameters_.attackMs);
        approach(current_.releaseMs, targetParameters_.releaseMs);
        approach(current_.lowHz, targetParameters_.lowHz);
        approach(current_.highHz, targetParameters_.highHz);
        approach(current_.driveDb, targetParameters_.driveDb);
        approach(current_.mix, targetParameters_.mix);
        approach(current_.ratio, targetParameters_.ratio);
        approach(current_.kneeWidthDb, targetParameters_.kneeWidthDb);
        approach(current_.makeupDb, targetParameters_.makeupDb);
        approach(current_.colorFollow, targetParameters_.colorFollow);
        approach(current_.curveDepth, targetParameters_.curveDepth);
        approach(current_.slowAttackMs, targetParameters_.slowAttackMs);
        approach(current_.slowReleaseMs, targetParameters_.slowReleaseMs);
        approach(current_.stateBlend, targetParameters_.stateBlend);
        approach(current_.basisScale, targetParameters_.basisScale);
        for (std::size_t index = 0;
             index < current_.harmonicCoefficients.size(); ++index)
        {
            approach(current_.harmonicCoefficients[index],
                     targetParameters_.harmonicCoefficients[index]);
        }
        approach(current_.oddColorScale, targetParameters_.oddColorScale);
        for (std::size_t index = 0;
             index < current_.gainSurfaceHeadroomDeltaDb.size(); ++index)
        {
            approach(current_.gainSurfaceHeadroomDeltaDb[index],
                     targetParameters_.gainSurfaceHeadroomDeltaDb[index]);
            approach(current_.gainSurfaceRatioDelta[index],
                     targetParameters_.gainSurfaceRatioDelta[index]);
            approach(current_.gainSurfaceKneeWidthDeltaDb[index],
                     targetParameters_.gainSurfaceKneeWidthDeltaDb[index]);
            approach(current_.gainSurfaceMakeupDeltaDb[index],
                     targetParameters_.gainSurfaceMakeupDeltaDb[index]);
        }
        for (std::size_t index = 0;
             index < current_.surfaceColorCoefficients.size(); ++index)
        {
            approach(current_.surfaceColorCoefficients[index],
                     targetParameters_.surfaceColorCoefficients[index]);
            approach(current_.surfaceFastStateCoefficients[index],
                     targetParameters_.surfaceFastStateCoefficients[index]);
            approach(current_.surfaceSlowStateCoefficients[index],
                     targetParameters_.surfaceSlowStateCoefficients[index]);
            approach(current_.surfaceStateColorCoefficients[index],
                     targetParameters_.surfaceStateColorCoefficients[index]);
            approach(current_.surfaceInteractionCoefficients[index],
                     targetParameters_.surfaceInteractionCoefficients[index]);
            approach(current_.perOrderKernelHz[index],
                     targetParameters_.perOrderKernelHz[index]);
        }
        approach(current_.kernelPivotHz, targetParameters_.kernelPivotHz);
        if (continuousParametersAreAtTarget())
        {
            snapContinuousParametersToTarget();
            continuousParametersSettled_ = true;
        }
    }
    if (!runtimeCoefficientsSettled_)
    {
        updateRuntimeCoefficients(current_.attackMs, current_.releaseMs,
            current_.slowAttackMs, current_.slowReleaseMs,
            current_.lowHz, current_.highHz, currentCoefficients_, currentRuntimeInputs_);

        const auto settled = [](double current, double target)
        {
            return std::abs(current - target)
                <= 1.0e-12 * std::max(1.0, std::abs(target));
        };
        runtimeCoefficientsSettled_
            = settled(current_.attackMs, targetParameters_.attackMs)
           && settled(current_.releaseMs, targetParameters_.releaseMs)
           && settled(current_.slowAttackMs, targetParameters_.slowAttackMs)
           && settled(current_.slowReleaseMs, targetParameters_.slowReleaseMs)
           && settled(current_.lowHz, targetParameters_.lowHz)
           && settled(current_.highHz, targetParameters_.highHz);
        if (runtimeCoefficientsSettled_)
        {
            currentCoefficients_ = targetCoefficients_;
            // The legacy group snaps coefficients before all continuous values
            // snap. A later automation must remap those exact current values.
            currentRuntimeInputs_.fill(-1.0);
        }
    }
    if (!programStateAmountSettled_)
    {
        currentProgramStateAmount_ += programStateAmountStep_
            * (targetParameters_.programStateAmount - currentProgramStateAmount_);
        currentProgramStateAmount_ = std::clamp(
            currentProgramStateAmount_, 0.0, 1.0);
        if (std::abs(currentProgramStateAmount_
                     - targetParameters_.programStateAmount) <= 1.0e-12)
        {
            currentProgramStateAmount_ = targetParameters_.programStateAmount;
            programStateAmountSettled_ = true;
        }
    }
    refreshKernelCoefficients();
}

void RmsColor::snapContinuousParametersToTarget() noexcept
{
    current_.headroomDb = targetParameters_.headroomDb;
    current_.color = targetParameters_.color;
    current_.attackMs = targetParameters_.attackMs;
    current_.releaseMs = targetParameters_.releaseMs;
    current_.lowHz = targetParameters_.lowHz;
    current_.highHz = targetParameters_.highHz;
    current_.driveDb = targetParameters_.driveDb;
    current_.mix = targetParameters_.mix;
    current_.ratio = targetParameters_.ratio;
    current_.kneeWidthDb = targetParameters_.kneeWidthDb;
    current_.makeupDb = targetParameters_.makeupDb;
    current_.colorFollow = targetParameters_.colorFollow;
    current_.curveDepth = targetParameters_.curveDepth;
    current_.slowAttackMs = targetParameters_.slowAttackMs;
    current_.slowReleaseMs = targetParameters_.slowReleaseMs;
    current_.stateBlend = targetParameters_.stateBlend;
    current_.basisScale = targetParameters_.basisScale;
    current_.harmonicCoefficients = targetParameters_.harmonicCoefficients;
    current_.oddColorScale = targetParameters_.oddColorScale;
    current_.gainSurfaceHeadroomDeltaDb
        = targetParameters_.gainSurfaceHeadroomDeltaDb;
    current_.gainSurfaceRatioDelta = targetParameters_.gainSurfaceRatioDelta;
    current_.gainSurfaceKneeWidthDeltaDb
        = targetParameters_.gainSurfaceKneeWidthDeltaDb;
    current_.gainSurfaceMakeupDeltaDb
        = targetParameters_.gainSurfaceMakeupDeltaDb;
    current_.surfaceColorCoefficients
        = targetParameters_.surfaceColorCoefficients;
    current_.surfaceFastStateCoefficients
        = targetParameters_.surfaceFastStateCoefficients;
    current_.surfaceSlowStateCoefficients
        = targetParameters_.surfaceSlowStateCoefficients;
    current_.surfaceStateColorCoefficients
        = targetParameters_.surfaceStateColorCoefficients;
    current_.surfaceInteractionCoefficients
        = targetParameters_.surfaceInteractionCoefficients;
    current_.kernelPivotHz = targetParameters_.kernelPivotHz;
    current_.perOrderKernelHz = targetParameters_.perOrderKernelHz;
}

bool RmsColor::continuousParametersAreAtTarget() const noexcept
{
    const auto settled = [](double current, double target)
    {
        return std::abs(current - target)
            <= 1.0e-12 * std::max(1.0, std::abs(target));
    };
    if (!settled(current_.headroomDb, targetParameters_.headroomDb)
        || !settled(current_.color, targetParameters_.color)
        || !settled(current_.attackMs, targetParameters_.attackMs)
        || !settled(current_.releaseMs, targetParameters_.releaseMs)
        || !settled(current_.lowHz, targetParameters_.lowHz)
        || !settled(current_.highHz, targetParameters_.highHz)
        || !settled(current_.driveDb, targetParameters_.driveDb)
        || !settled(current_.mix, targetParameters_.mix)
        || !settled(current_.ratio, targetParameters_.ratio)
        || !settled(current_.kneeWidthDb, targetParameters_.kneeWidthDb)
        || !settled(current_.makeupDb, targetParameters_.makeupDb)
        || !settled(current_.colorFollow, targetParameters_.colorFollow)
        || !settled(current_.curveDepth, targetParameters_.curveDepth)
        || !settled(current_.slowAttackMs, targetParameters_.slowAttackMs)
        || !settled(current_.slowReleaseMs, targetParameters_.slowReleaseMs)
        || !settled(current_.stateBlend, targetParameters_.stateBlend)
        || !settled(current_.basisScale, targetParameters_.basisScale)
        || !settled(current_.oddColorScale, targetParameters_.oddColorScale)
        || !settled(current_.kernelPivotHz, targetParameters_.kernelPivotHz))
    {
        return false;
    }
    const auto arraysSettled = [&settled](const auto& current,
                                          const auto& target)
    {
        for (std::size_t index = 0; index < current.size(); ++index)
            if (!settled(current[index], target[index]))
                return false;
        return true;
    };
    return arraysSettled(current_.harmonicCoefficients,
                         targetParameters_.harmonicCoefficients)
        && arraysSettled(current_.gainSurfaceHeadroomDeltaDb,
                         targetParameters_.gainSurfaceHeadroomDeltaDb)
        && arraysSettled(current_.gainSurfaceRatioDelta,
                         targetParameters_.gainSurfaceRatioDelta)
        && arraysSettled(current_.gainSurfaceKneeWidthDeltaDb,
                         targetParameters_.gainSurfaceKneeWidthDeltaDb)
        && arraysSettled(current_.gainSurfaceMakeupDeltaDb,
                         targetParameters_.gainSurfaceMakeupDeltaDb)
        && arraysSettled(current_.surfaceColorCoefficients,
                         targetParameters_.surfaceColorCoefficients)
        && arraysSettled(current_.surfaceFastStateCoefficients,
                         targetParameters_.surfaceFastStateCoefficients)
        && arraysSettled(current_.surfaceSlowStateCoefficients,
                         targetParameters_.surfaceSlowStateCoefficients)
        && arraysSettled(current_.surfaceStateColorCoefficients,
                         targetParameters_.surfaceStateColorCoefficients)
        && arraysSettled(current_.surfaceInteractionCoefficients,
                         targetParameters_.surfaceInteractionCoefficients)
        && arraysSettled(current_.perOrderKernelHz,
                         targetParameters_.perOrderKernelHz);
}

double RmsColor::processOne(double input, std::size_t channel) noexcept
{
    if (channel >= channelStates_.size())
        return std::isfinite(input) ? input : 0.0;

    auto& state = channelStates_[channel];
    processingStarted_ = true;
    if (!std::isfinite(input))
    {
        const auto programState = state.programState;
        const auto programParity = state.programStateParity;
        const auto round14State = state.round14ProgramState;
        const auto round14Parity = state.round14ProgramStateParity;
        state = {};
        state.programState = programState;
        state.programState.reset();
        state.programSnapshot = state.programState.getSnapshot();
        state.programStateParity = programParity;
        state.programStateParity.reset();
        state.round14ProgramState = round14State;
        state.round14ProgramState.reset();
        state.round14ProgramSnapshot = state.round14ProgramState.getSnapshot();
        state.round14ProgramStateParity = round14Parity;
        state.round14ProgramStateParity.reset();
        return 0.0;
    }

    // 保持干声值的精确性。只有检测器/非线性分支被限制，以
    // 防止对一个非常大的但有限的采样点进行平方运算时溢出。
    const auto detectorInput = std::clamp(input,
                                          -maximumDetectorMagnitude,
                                          maximumDetectorMagnitude);
    const auto filtered = filterForNonlinearBranch(detectorInput, state);
    const auto branchInput = targetParameters_.bandEnabled ? filtered : detectorInput;

    const auto usesRound10 = targetParameters_.round10Candidate
                          == RmsRound10Candidate::ProgramStateParity;
    if (programStateActive_)
        state.programSnapshot = state.programState.processSample(branchInput);
    ProgramStateParityResult round14Result;
    if (round14Active_)
    {
        state.round14ProgramSnapshot
            = state.round14ProgramState.processSample(branchInput);
        round14Result = state.round14ProgramStateParity.processSample(
            branchInput, state.round14ProgramSnapshot);
    }
    ProgramStateParityResult round10Result;
    if (usesRound10)
    {
        // 可选的R1/R2状态无法访问任何遗留的谐波、表面
        // 、阶核、模型或混音数据。
        round10Result = state.programStateParity.processSample(
            branchInput, state.programSnapshot);
    }

    const auto targetPower = branchInput * branchInput;
    const auto coefficient = targetPower > state.rmsSquared
        ? currentCoefficients_.attack : currentCoefficients_.release;
    state.rmsSquared = coefficient * state.rmsSquared + (1.0 - coefficient) * targetPower;
    state.rmsSquared = std::max(0.0, state.rmsSquared);
    const auto envelope = std::sqrt(state.rmsSquared);

    // 一个一阶的峰值依赖攻击/释放检测器必然保留一点载
    // 波涟漪。将该涟漪馈入一个归一化的多项式阈值重新调
    // 制低阶曲线，并重建H6+，尽管该曲线本身在H5处
    // 停止。紧凑模块在公共检测器之后添加一个固定功率域
    // 载波拒绝极点。该极点在每条路径上都保持温暖，并被
    // 紧凑包络阈值和光滑增益路径消耗。三毫秒保留对1
    // kHz载波的2 kHz功率涟漪的强拒绝，而不主导
    // 最快的公共释放设置。
    //
    state.compactRmsSquared = compactCarrierCoefficient_
                                * state.compactRmsSquared
                            + (1.0 - compactCarrierCoefficient_)
                                * state.rmsSquared;
    state.compactRmsSquared = std::max(0.0, state.compactRmsSquared);
    const auto compactEnvelope = std::sqrt(state.compactRmsSquared);

    // 保持慢RMS状态即使在双状态候选被禁用时也保持温
    // 暖。它完全与传统信号路径断开，因此双State=
    // false仍保持逐采样兼容，同时自动化可以启用候
    // 选而无需从空检测器开始。
    const auto slowCoefficient = targetPower > state.slowRmsSquared
        ? currentCoefficients_.slowAttack
        : currentCoefficients_.slowRelease;
    state.slowRmsSquared = slowCoefficient * state.slowRmsSquared
                         + (1.0 - slowCoefficient) * targetPower;
    state.slowRmsSquared = std::max(0.0, state.slowRmsSquared);

    const auto usesSmoothState = targetParameters_.model == RmsColorModel::SmoothRmsGain
                               || targetParameters_.model
                                      == RmsColorModel::StatefulParallelResidual;
    // 紧凑型是一个完整的产品配置，不仅仅是一个静态的多
    // 项式替代品。重用其始终温暖的载波拒绝检测器，以实
    // 现平滑的增益模型。否则，不对称的攻击/释放纹波会
    // 重新调制一个明确的五阶曲线，并重新生成强H6+边
    // 带，尽管静态波形塑造器本身不包含高于五阶的项。
    //
    auto controlEnvelope = usesSmoothState
            && targetParameters_.harmonicProfile == RmsHarmonicProfile::Compact
        ? compactEnvelope : envelope;
    if (usesSmoothState && targetParameters_.dualState)
    {
        const auto fastDb = gainToDb(controlEnvelope);
        const auto slowDb = gainToDb(std::sqrt(state.slowRmsSquared));
        const auto blend = std::clamp(current_.stateBlend, 0.0, 1.0);
        controlEnvelope = dbToGain(fastDb + blend * (slowDb - fastDb));
    }

    auto gained = branchInput;
    auto processed = branchInput;
    if (usesRound10)
    {
        state.previousAdaaInput = 0.0;
        state.olderAdaaInput = 0.0;
        state.adaaHistoryCount = 0;
        state.adaaRoute = -1;
        gained = round10Result.gained;
        processed = round10Result.processed;
    }
    else switch (targetParameters_.model)
    {
        case RmsColorModel::GainThenShape:
            processed = gainThenShapeModel(branchInput, envelope, gained, state);
            break;
        case RmsColorModel::SmoothRmsGain:
            processed = smoothRmsGainModel(
                branchInput, controlEnvelope, gained, state);
            break;
        case RmsColorModel::StatefulParallelResidual:
            if (targetParameters_.surfaceCandidate == RmsSurfaceCandidate::Legacy)
            {
                processed = statefulParallelResidualModel(
                    branchInput, controlEnvelope, gained, state);
            }
            else
            {
                state.previousAdaaInput = 0.0;
                state.olderAdaaInput = 0.0;
                state.adaaHistoryCount = 0;
                state.adaaRoute = -1;
                processed = round3SurfaceModel(
                    branchInput, controlEnvelope, envelope,
                    std::sqrt(state.slowRmsSquared), gained, state);
            }
            break;
        case RmsColorModel::EnvelopeThreshold:
        default:
            processed = envelopeThresholdModel(
                branchInput,
                targetParameters_.harmonicProfile
                        == RmsHarmonicProfile::Compact
                    ? compactEnvelope : envelope,
                state);
            break;
    }

    // 只有在当前采样点的增益计算完成后，才完成G_s。
    // 下一个采样点可能观察到它，但它不能代数地反馈到产
    // 生它的检测器或增益计算中。
    auto realisedLinearGain = 1.0;
    if (std::abs(branchInput) > minimumThreshold)
        realisedLinearGain = std::abs(gained / branchInput);
    if (programStateActive_)
    {
        state.programState.completeGainState(realisedLinearGain);
        state.programSnapshot = state.programState.getSnapshot();
    }
    if (round14Active_)
    {
        state.round14ProgramState.completeGainState(round14Result.linearGain);
        state.round14ProgramSnapshot = state.round14ProgramState.getSnapshot();
    }

    const auto adaa2FullPath = targetParameters_.adaaEnabled
        && targetParameters_.adaaQuality == ResidualAdaaQuality::Adaa2D1
        && targetParameters_.harmonicProfile == RmsHarmonicProfile::Compact
        && !usesRound10
        && currentProgramStateAmount_ <= 0.0
        && (targetParameters_.model == RmsColorModel::GainThenShape
            || targetParameters_.model == RmsColorModel::SmoothRmsGain
            || (targetParameters_.model
                    == RmsColorModel::StatefulParallelResidual
                && targetParameters_.surfaceCandidate
                    == RmsSurfaceCandidate::Legacy));
    const auto assemblyDry = adaa2FullPath
        ? state.previousAdaa2DryInput : input;
    const auto assemblyBranch = adaa2FullPath
        ? state.previousAdaa2BranchInput : branchInput;
    const auto assemblyGained = adaa2FullPath
        ? state.previousAdaa2Gained : gained;
    state.previousAdaa2DryInput = input;
    state.previousAdaa2BranchInput = branchInput;
    state.previousAdaa2Gained = gained;

    const auto rawGainResidual = assemblyGained - assemblyBranch;
    const auto rawNonlinearResidual = processed - assemblyGained;
    const auto independentGain = usesRound10
                              || targetParameters_.model == RmsColorModel::SmoothRmsGain
                              || targetParameters_.model
                                     == RmsColorModel::StatefulParallelResidual;
    const auto gainMix = independentGain ? 1.0 : current_.mix;
    const auto legacyGainResidual = gainMix * blockResidualDc(
        rawGainResidual, state.gainDcInput, state.gainDcOutput);
    const auto nonlinearMix = usesRound10 ? 1.0 : current_.mix;
    const auto legacyNonlinearResidual = nonlinearMix * blockResidualDc(
        rawNonlinearResidual, state.nonlinearDcInput, state.nonlinearDcOutput);

    if (round14Active_)
    {
        state.lastRound14GainResidual = blockResidualDc(
            round14Result.gained - branchInput,
            state.round14GainDcInput, state.round14GainDcOutput);
        // rms_mix仅属于非线性残差。动态增益保持完全
        // 实现，与传统独立增益路径上的情况完全一致。
        state.lastRound14NonlinearResidual = current_.mix * blockResidualDc(
            round14Result.processed - round14Result.gained,
            state.round14NonlinearDcInput, state.round14NonlinearDcOutput);

    }

    const auto amount = currentProgramStateAmount_;
    if (amount <= 0.0)
    {
        // 保留先前的表达和操作顺序，以确保旧项目、预设和默
        // 认公共参数值不变。
        state.lastGainResidual = legacyGainResidual;
        state.lastNonlinearResidual = legacyNonlinearResidual;
    }
    else if (amount >= 1.0)
    {
        state.lastGainResidual = state.lastRound14GainResidual;
        state.lastNonlinearResidual = state.lastRound14NonlinearResidual;
    }
    else
    {
        state.lastGainResidual = legacyGainResidual
            + amount * (state.lastRound14GainResidual - legacyGainResidual);
        state.lastNonlinearResidual = legacyNonlinearResidual
            + amount * (state.lastRound14NonlinearResidual
                        - legacyNonlinearResidual);
    }
    const auto selectedGainResidual = state.lastGainResidual;
    const auto selectedNonlinearResidual = state.lastNonlinearResidual;
    state.lastGainResidual = applyAdaa2Alignment(
        state, selectedGainResidual, adaa2FullPath, 1);
    state.lastNonlinearResidual = applyAdaa2Alignment(
        state, selectedNonlinearResidual, adaa2FullPath, 2);
    const auto rawOutput = assemblyDry
        + selectedGainResidual + selectedNonlinearResidual;
    const auto output = applyAdaa2Alignment(
        state, rawOutput, adaa2FullPath, 0);
    return std::isfinite(output) ? output : input;
}

double RmsColor::filterForNonlinearBranch(double input, ChannelState& state) const noexcept
{
    const auto highpass = currentCoefficients_.highpassPole
                          * (state.highpassOutput + input - state.highpassInput);
    state.highpassInput = input;
    state.highpassOutput = highpass;

    state.lowpassOutput += (1.0 - currentCoefficients_.lowpassPole)
                         * (highpass - state.lowpassOutput);
    return state.lowpassOutput;
}

void RmsColor::updateRuntimeCoefficients(
    double attackMs, double releaseMs, double slowAttackMs, double slowReleaseMs,
    double lowHz, double highHz, RuntimeCoefficients& result,
    std::array<double, 6>& inputs) const noexcept
{
    const std::array<double, 4> times { attackMs, releaseMs, slowAttackMs, slowReleaseMs };
    const std::array<double*, 4> coefficients {
        &result.attack, &result.release, &result.slowAttack, &result.slowRelease };
    for (std::size_t i = 0; i < times.size(); ++i)
        if (times[i] != inputs[i])
        {
            *coefficients[i] = timeCoefficient(times[i], sampleRate_);
            inputs[i] = times[i];
        }
    highHz = std::clamp(highHz, 10.0, sampleRate_ * 0.45);
    lowHz = std::clamp(lowHz, 0.1, highHz * 0.95);
    if (lowHz != inputs[4])
    {
        result.highpassPole = std::exp(-2.0 * pi * lowHz / sampleRate_);
        inputs[4] = lowHz;
    }
    if (highHz != inputs[5])
    {
        result.lowpassPole = std::exp(-2.0 * pi * highHz / sampleRate_);
        inputs[5] = highHz;
    }
}

double RmsColor::blockResidualDc(double residual, double& previousInput,
                                 double& previousOutput) const noexcept
{
    const auto output = residual - previousInput + dcPole_ * previousOutput;
    previousInput = residual;
    previousOutput = output;
    return output;
}

double RmsColor::envelopeThresholdModel(double input, double envelope,
                                        ChannelState& state) const noexcept
{
    const auto headroom = dbToGain(current_.headroomDb);
    const auto threshold = std::max(minimumThreshold, envelope * headroom);
    const auto normalised = input / threshold;
    const auto shape = std::max(0.0, dbToGain(current_.driveDb) - 1.0);
    const auto evenCoefficient = 0.35 * bernsteinColour(current_.color);
    return threshold * antialiasedShapedCurve(
        normalised, shape, evenCoefficient, 0, state);
}

double RmsColor::gainThenShapeModel(double input, double envelope,
                                    double& gained,
                                    ChannelState& state) const noexcept
{
    const auto drive = dbToGain(current_.driveDb);
    const auto headroom = dbToGain(current_.headroomDb);
    const auto drivenEnvelope = envelope * drive;
    const auto rmsGain = drivenEnvelope > headroom
                             ? headroom / std::max(drivenEnvelope, minimumThreshold)
                             : 1.0;

    // 在这个竞争模型中，包络首先产生一个普通的增益轨迹
    // 。一个单独的非对称静态曲线随后跟随其后。
    gained = input * rmsGain;
    const auto shape = std::max(0.0, drive - 1.0);
    const auto evenCoefficient = 0.35 * bernsteinColour(current_.color);
    return antialiasedShapedCurve(gained, shape, evenCoefficient, 1, state);
}

double RmsColor::smoothRmsGainModel(double input, double envelope,
                                    double& gained,
                                    ChannelState& state) const noexcept
{
    double stateAmount = 0.0;
    gained = applySmoothRmsGain(input, envelope, stateAmount);

    // 默认值（follow=depth=0）为模型A：
    // 一个在平滑RMS增益之后的独立静态曲线。两个有界
    // 控制暴露了嵌套的B/C假设，而无需添加另一个不兼
    // 容的模型枚举值。在第四轮候选方案中，检测器驱动仅
    // 是RMS增益计算器的一个校准水平偏移。将其排除在
    // 静态曲线之外保持了状态分离的合同：H1来自公共增
    // 益表面，而颜色残差由显式并行模型添加。
    const auto baseShape = targetParameters_.gainSurfaceCandidate
                               == RmsGainSurfaceCandidate::ColorAnchored
                               ? 0.0
                               : std::max(0.0, dbToGain(current_.driveDb) - 1.0);
    const auto colorMagnitude = std::clamp(std::abs(current_.color), 0.0, 1.0);
    const auto colorSign = current_.color < 0.0 ? -1.0 : 1.0;
    const auto boundedState = std::clamp(stateAmount, 0.0, 1.0);
    const auto staticOddScale = quadraticAnchor(
        colorMagnitude, 1.0, 1.18, 1.45);
    const auto staticEven = colorSign * quadraticAnchor(
        colorMagnitude, 0.0, 0.5, 1.0);
    const auto evenFollowScale = 1.0
        + std::clamp(current_.colorFollow, 0.0, 1.0)
            * (boundedState - 0.5);
    const auto depth = std::clamp(current_.curveDepth, 0.0, 1.0);
    const auto oddStateScale = 1.0 + 2.0 * depth * boundedState;
    const auto evenStateScale = 1.0 + depth * boundedState;
    const auto shape = baseShape * staticOddScale * oddStateScale;
    const auto evenCoefficient = 0.35 * staticEven
        * evenFollowScale * evenStateScale;
    return antialiasedShapedCurve(
        gained, shape, evenCoefficient, 2, state);
}

double RmsColor::applySmoothRmsGain(double input, double envelope,
                                    double& stateAmount) const noexcept
{
    // 检测器驱动在RMS轨迹与膝点相交的位置发生变化，
    // 但不会添加原本隐藏的线性增益。在高电平情况下，它
    // 会连续趋向于请求的有限比率，而不是旧模型的实际上
    // 无限比率的限制。
    const auto surface = resolveGainSurface(
        targetParameters_.gainSurfaceCandidate, current_.color,
        current_.headroomDb, current_.ratio, current_.kneeWidthDb,
        current_.makeupDb, current_.gainSurfaceHeadroomDeltaDb,
        current_.gainSurfaceRatioDelta, current_.gainSurfaceKneeWidthDeltaDb,
        current_.gainSurfaceMakeupDeltaDb);
    const auto detectedLevelDb = gainToDb(envelope) + current_.driveDb;
    const auto ratio = surface.ratio;
    const auto width = surface.kneeWidthDb;
    const auto over = (detectedLevelDb - surface.headroomDb) / width;
    const auto reductionDb = (1.0 - 1.0 / ratio) * width * softplus(over);
    const auto gainDb = std::clamp(surface.makeupDb - reductionDb, -120.0, 24.0);
    stateAmount = std::clamp(reductionDb / std::max(6.0, width), 0.0, 1.0);
    return input * dbToGain(gainDb);
}

double RmsColor::smoothStateAmount(double envelope) const noexcept
{
    const auto surface = resolveGainSurface(
        targetParameters_.gainSurfaceCandidate, current_.color,
        current_.headroomDb, current_.ratio, current_.kneeWidthDb,
        current_.makeupDb, current_.gainSurfaceHeadroomDeltaDb,
        current_.gainSurfaceRatioDelta, current_.gainSurfaceKneeWidthDeltaDb,
        current_.gainSurfaceMakeupDeltaDb);
    const auto detectedLevelDb = gainToDb(envelope) + current_.driveDb;
    const auto ratio = surface.ratio;
    const auto width = surface.kneeWidthDb;
    const auto over = (detectedLevelDb - surface.headroomDb) / width;
    const auto reductionDb = (1.0 - 1.0 / ratio) * width * softplus(over);
    return std::clamp(reductionDb / std::max(6.0, width), 0.0, 1.0);
}

double RmsColor::statefulParallelResidualModel(double input, double envelope,
                                                double& gained,
                                                ChannelState& state) const noexcept
{
    double stateAmount = 0.0;
    gained = applySmoothRmsGain(input, envelope, stateAmount);

    const auto scale = std::max(0.01, current_.basisScale);
    const auto basis = antialiasedShapedCurve(
        gained / scale, 1.0, 0.0, 3, state);
    const auto evenColor = bernsteinColour(current_.color);
    const auto evenState = 1.0
        + std::clamp(current_.colorFollow, 0.0, 1.0) * (stateAmount - 0.5);
    const auto oddColor = 1.0 + current_.oddColorScale
                                    * std::clamp(std::abs(current_.color), 0.0, 1.0);
    const auto oddState = 1.0 + 2.0 * std::clamp(current_.curveDepth, 0.0, 1.0)
                                    * stateAmount;

    auto power = basis * basis;
    auto sum = 0.0;
    for (std::size_t index = 0; index < current_.harmonicCoefficients.size(); ++index)
    {
        const auto order = index + 2U;
        const auto modulation = (order & 1U) == 0U
                                    ? evenColor * evenState
                                    : oddColor * oddState;
        sum += current_.harmonicCoefficients[index] * modulation * power;
        power *= basis;
    }

    return gained + scale * sum;
}

double RmsColor::round3SurfaceModel(double input, double gainEnvelope,
                                    double fastEnvelope, double slowEnvelope,
                                    double& gained, ChannelState& state) const noexcept
{
    double gainState = 0.0;
    gained = applySmoothRmsGain(input, gainEnvelope, gainState);

    const auto fastState = smoothStateAmount(fastEnvelope);
    const auto slowState = smoothStateAmount(slowEnvelope);
    const auto blend = std::clamp(current_.stateBlend, 0.0, 1.0);
    const auto blendedState = fastState + blend * (slowState - fastState);
    const auto signedColor = bernsteinColour(current_.color);
    const auto colorMagnitude = std::abs(signedColor);

    // 将控制包络转换为正弦等效峰值估计，并应用测量得到的增
    // 益。对xi进行钳位可以确保所有切比雪夫源在任意有限的
    // 输入和超出拟合域的 crest 因数范围内保持有界。
    auto linearGain = dbToGain(current_.makeupDb);
    if (std::abs(input) > minimumLevel)
        linearGain = std::abs(gained / input);
    linearGain = clampFinite(linearGain, 0.0, 1.0e6, 1.0);
    const auto amplitude = std::sqrt(2.0) * std::max(0.0, gainEnvelope)
                         * std::max(0.01, current_.basisScale) * linearGain;
    const auto normalisationScale = std::max(minimumThreshold, amplitude);
    const auto normalised = std::clamp(gained / normalisationScale, -1.0, 1.0);

    auto residual = 0.0;
    for (std::size_t index = 0; index < 4; ++index)
    {
        const auto order = index + 2U;
        const auto colorBasis = (order & 1U) == 0U
                                    ? signedColor : colorMagnitude;
        auto coefficient = current_.harmonicCoefficients[index]
                         + current_.surfaceColorCoefficients[index] * colorBasis;

        switch (targetParameters_.surfaceCandidate)
        {
            case RmsSurfaceCandidate::G1BlendedState:
                coefficient += current_.surfaceFastStateCoefficients[index]
                                   * blendedState
                             + current_.surfaceStateColorCoefficients[index]
                                   * blendedState * colorBasis;
                break;
            case RmsSurfaceCandidate::G2FastSlowState:
            case RmsSurfaceCandidate::G3InteractingState:
                coefficient += current_.surfaceFastStateCoefficients[index] * fastState
                             + current_.surfaceSlowStateCoefficients[index] * slowState
                             + current_.surfaceStateColorCoefficients[index]
                                   * 0.5 * (fastState + slowState) * colorBasis;
                if (targetParameters_.surfaceCandidate
                    == RmsSurfaceCandidate::G3InteractingState)
                {
                    coefficient += current_.surfaceInteractionCoefficients[index]
                                   * fastState * slowState;
                }
                break;
            case RmsSurfaceCandidate::G0ColorOnly:
            case RmsSurfaceCandidate::Legacy:
            default:
                break;
        }

        coefficient = std::clamp(coefficient, -20.0, 20.0);
        const auto source = amplitude * coefficient
                          * evaluateChebyshevSource(normalised, order);
        residual += applyRound3Kernel(source, index, state);
    }

    if (!std::isfinite(residual))
    {
        state.round3KernelState = {};
        residual = 0.0;
    }
    return gained + residual;
}

void RmsColor::refreshKernelCoefficients() noexcept
{
    const auto mode = targetParameters_.orderKernel;
    if (mode == RmsOrderKernel::None)
        return;
    for (std::size_t order = 0; order < kernelCoefficients_.size(); ++order)
    {
        auto cutoff = current_.kernelPivotHz;
        if (mode == RmsOrderKernel::PerOrder
            && current_.perOrderKernelHz[order] > 0.0)
            cutoff = current_.perOrderKernelHz[order];
        cutoff = std::clamp(cutoff, 5.0, sampleRate_ * 0.45);
        auto& coefficients = kernelCoefficients_[order];
        if (cutoff == coefficients.cutoffHz)
            continue;
        if (order > 0 && cutoff == kernelCoefficients_[0].cutoffHz)
        {
            coefficients = kernelCoefficients_[0];
            continue;
        }
        coefficients.cutoffHz = cutoff;
        coefficients.pole = std::exp(-2.0 * pi * cutoff / sampleRate_);
        const auto angle = std::clamp(pi * cutoff / sampleRate_, 0.0, pi * 0.45);
        const auto g = std::tan(angle);
        coefficients.integratedGain = g / (1.0 + g);
    }
}

double RmsColor::applyRound3Kernel(double input, std::size_t orderIndex,
                                   ChannelState& state) const noexcept
{
    if (orderIndex >= state.round3KernelState.size())
        return 0.0;

    const auto mode = targetParameters_.orderKernel;
    if (mode == RmsOrderKernel::None)
        return input;

    const auto& coefficients = kernelCoefficients_[orderIndex];

    if (mode == RmsOrderKernel::PerOrder)
        return onePoleKernel(input, coefficients.pole,
                             state.round3KernelState[orderIndex][0]);

    const auto sections = orderIndex < 2 ? 1U : 2U;
    auto output = input;
    for (std::size_t section = 0; section < sections; ++section)
    {
        auto& kernelState = state.round3KernelState[orderIndex][section];
        output = mode == RmsOrderKernel::Integrated
                     ? integratedKernel(output, coefficients.integratedGain, kernelState)
                     : onePoleKernel(output, coefficients.pole, kernelState);
    }
    return output;
}

double RmsColor::onePoleKernel(double input, double pole,
                               double& filterState) const noexcept
{
    filterState += (1.0 - pole) * (input - filterState);
    if (!std::isfinite(filterState))
        filterState = 0.0;
    return filterState;
}

double RmsColor::integratedKernel(double input, double integratedGain,
                                  double& filterState) const noexcept
{
    // 保持拓扑结构的泄漏积分器，归一化到直流点为单位。
    const auto v = (input - filterState) * integratedGain;
    const auto output = v + filterState;
    filterState = output + v;
    if (!std::isfinite(filterState) || !std::isfinite(output))
    {
        filterState = 0.0;
        return 0.0;
    }
    return output;
}

double RmsColor::quadraticAnchor(double amount, double atZero,
                                 double atHalf, double atOne) noexcept
{
    return quadraticAnchorValue(amount, atZero, atHalf, atOne);
}

double RmsColor::bernsteinColour(double color) noexcept
{
    const auto sign = color < 0.0 ? -1.0 : 1.0;
    const auto amount = std::clamp(std::abs(color), 0.0, 1.0);

    // 这些遗留的锚点是故意线性的，以保留v1声音。
    return sign * quadraticAnchor(amount, 0.0, 0.5, 1.0);
}

double RmsColor::shapedCurve(double input, double shape, double color) noexcept
{
    double odd = input;
    if (shape > 1.0e-8)
        odd = std::tanh(shape * input) / shape;

    // 1-exp(-x^2) 是平滑的、偶函数，在原点处为
    // 零，并且在该点处一阶导数也为零。因此，它在不改变奇曲
    // 线的局部小信号斜率的情况下，引入可控的偶次色散。
    const auto even = 0.35 * bernsteinColour(color) * (-std::expm1(-input * input));
    return odd + even;
}

double RmsColor::shapedCurvePrimitive(double input, double shape,
                                      double evenCoefficient) noexcept
{
    auto oddPrimitive = 0.5 * input * input;
    if (shape > 1.0e-8)
    {
        const auto argument = shape * input;
        const auto magnitude = std::abs(argument);
        const auto logCosh = magnitude
            + std::log1p(std::exp(-2.0 * magnitude))
            - std::log(2.0);
        oddPrimitive = logCosh / (shape * shape);
    }

    constexpr auto halfSqrtPi = 0.886226925452758013649083741671;
    const auto evenPrimitive = evenCoefficient
        * (input - halfSqrtPi * std::erf(input));
    return oddPrimitive + evenPrimitive;
}

double RmsColor::compactShapedCurve(double input, double shape,
                                    double evenCoefficient) noexcept
{
    const auto magnitude = std::abs(input);
    const auto amount = shape > 0.0 ? shape / (1.0 + shape) : 0.0;
    double oddMagnitude = 0.0;
    double evenMagnitude = 0.0;
    if (magnitude <= 1.0)
    {
        const auto squared = magnitude * magnitude;
        // 将身份与一个积分的(1-x^2)^2斜率融合。在
        // 全量时它是单调的，当|x|=1时斜率为零，并且对
        // 于范围内的稳定正弦波，不包含高于H5的奇次项。
        oddMagnitude = magnitude + amount
            * (-2.0 * squared * magnitude / 3.0
               + squared * squared * magnitude / 5.0);
        evenMagnitude = evenCoefficient * squared;
    }
    else
    {
        const auto excess = magnitude - 1.0;
        oddMagnitude = 1.0 - 7.0 * amount / 15.0
                     + (1.0 - amount) * excess;
        // 匹配 e*x^2 在 |x|=1 处的值和一阶导
        // 数，然后使用线性尾部，使得病态有限输入不会溢出。
        evenMagnitude = evenCoefficient * (1.0 + 2.0 * excess);
    }
    return std::copysign(oddMagnitude, input) + evenMagnitude;
}

double RmsColor::compactShapedCurvePrimitive(
    double input, double shape, double evenCoefficient) noexcept
{
    const auto magnitude = std::abs(input);
    const auto amount = shape > 0.0 ? shape / (1.0 + shape) : 0.0;
    double oddPrimitive = 0.0;
    double evenPrimitiveMagnitude = 0.0;
    if (magnitude <= 1.0)
    {
        const auto squared = magnitude * magnitude;
        oddPrimitive = 0.5 * squared + amount
            * (-squared * squared / 6.0
               + squared * squared * squared / 30.0);
        evenPrimitiveMagnitude = evenCoefficient
                               * squared * magnitude / 3.0;
    }
    else
    {
        const auto excess = magnitude - 1.0;
        const auto valueAtOne = 1.0 - 7.0 * amount / 15.0;
        const auto tailSlope = 1.0 - amount;
        oddPrimitive = 0.5 - 2.0 * amount / 15.0
                     + valueAtOne * excess
                     + 0.5 * tailSlope * excess * excess;
        evenPrimitiveMagnitude = evenCoefficient
            * (1.0 / 3.0 + excess + excess * excess);
    }
    return oddPrimitive
         + std::copysign(1.0, input) * evenPrimitiveMagnitude;
}

double RmsColor::compactShapedCurveSecondPrimitive(
    double input, double shape, double evenCoefficient) noexcept
{
    const auto magnitude = std::abs(input);
    const auto amount = shape > 0.0 ? shape / (1.0 + shape) : 0.0;
    double oddMagnitude = 0.0;
    double evenMagnitude = 0.0;
    if (magnitude <= 1.0)
    {
        const auto squared = magnitude * magnitude;
        oddMagnitude = magnitude * squared / 6.0 + amount
            * (-squared * squared * magnitude / 30.0
               + squared * squared * squared * magnitude / 210.0);
        evenMagnitude = evenCoefficient * squared * squared / 12.0;
    }
    else
    {
        const auto excess = magnitude - 1.0;
        const auto primitiveAtOne = 0.5 - 2.0 * amount / 15.0;
        const auto valueAtOne = 1.0 - 7.0 * amount / 15.0;
        const auto tailSlope = 1.0 - amount;
        oddMagnitude = 1.0 / 6.0 - amount / 35.0
            + primitiveAtOne * excess
            + 0.5 * valueAtOne * excess * excess
            + tailSlope * excess * excess * excess / 6.0;
        evenMagnitude = evenCoefficient
            * (1.0 / 12.0 + excess / 3.0
               + 0.5 * excess * excess
               + excess * excess * excess / 3.0);
    }
    return std::copysign(oddMagnitude, input) + evenMagnitude
         - input * input * input / 6.0;
}

double RmsColor::antialiasedShapedCurve(double input, double shape,
                                        double evenCoefficient, int route,
                                        ChannelState& state) const noexcept
{
    const auto traditional = [&]() noexcept
    {
        if (targetParameters_.harmonicProfile == RmsHarmonicProfile::Compact)
            return compactShapedCurve(input, shape, evenCoefficient);
        auto odd = input;
        if (shape > 1.0e-8)
            odd = std::tanh(shape * input) / shape;
        return odd + evenCoefficient * (-std::expm1(-input * input));
    };

    if (state.adaaRoute != route)
    {
        state.adaaRoute = route;
        state.previousAdaaInput = 0.0;
        state.olderAdaaInput = 0.0;
        state.adaaHistoryCount = 0;
    }

    const auto previous = state.previousAdaaInput;
    const auto older = state.olderAdaaInput;
    const auto historyCount = state.adaaHistoryCount;
    state.olderAdaaInput = previous;
    state.previousAdaaInput = input;
    state.adaaHistoryCount = static_cast<std::uint8_t>(
        std::min<int>(2, static_cast<int>(historyCount) + 1));

    // History is advanced above even while ADAA is disabled. Enabling it
    // therefore observes exactly the same route-isolated samples as before.
    if (!targetParameters_.adaaEnabled)
        return traditional();

    const auto residualAt = [&](double value) noexcept
    {
        const auto shaped = targetParameters_.harmonicProfile
                == RmsHarmonicProfile::Compact
            ? compactShapedCurve(value, shape, evenCoefficient)
            : [&]() noexcept
              {
                  auto odd = value;
                  if (shape > 1.0e-8)
                      odd = std::tanh(shape * value) / shape;
                  return odd + evenCoefficient
                      * (-std::expm1(-value * value));
              }();
        return shaped - value;
    };
    const auto primitiveAt = [&](double value) noexcept
    {
        return (targetParameters_.harmonicProfile
                    == RmsHarmonicProfile::Compact
                ? compactShapedCurvePrimitive(value, shape, evenCoefficient)
                : shapedCurvePrimitive(value, shape, evenCoefficient))
             - 0.5 * value * value;
    };
    const auto residual = ResidualAdaaCore::evaluate(
        input, previous, older, historyCount, residualAt, primitiveAt);
    const auto firstOrderOutput = input + residual;
    if (targetParameters_.adaaEnabled
        && targetParameters_.adaaQuality == ResidualAdaaQuality::Adaa2D1
        && targetParameters_.harmonicProfile == RmsHarmonicProfile::Compact
        && route != 0
        && currentProgramStateAmount_ <= 0.0)
    {
        const auto residualSecondPrimitiveAt = [&](double value) noexcept
        {
            return compactShapedCurveSecondPrimitive(
                value, shape, evenCoefficient);
        };
        const auto secondOrderOutput = ResidualAdaa2Core::evaluate(
            input, previous, older, historyCount,
            residualAt, primitiveAt, residualSecondPrimitiveAt);
        if (std::isfinite(secondOrderOutput))
            return secondOrderOutput;
    }
    return targetParameters_.adaaEnabled && std::isfinite(firstOrderOutput)
        ? firstOrderOutput : traditional();
}

double RmsColor::applyAdaa2Alignment(
    ChannelState& state, double value, bool alreadyDelayedOne,
    int path) const noexcept
{
    if (!targetParameters_.adaaEnabled
        || targetParameters_.adaaQuality != ResidualAdaaQuality::Adaa2D1)
        return value;

    const auto total = std::clamp<std::size_t>(
        targetParameters_.adaa2AlignmentSamples, 1, 16);
    const auto delay = alreadyDelayedOne ? total - 1 : total;
    if (delay == 0)
        return value;

    auto* buffer = &state.adaa2OutputDelay;
    auto* write = &state.adaa2OutputWrite;
    if (path == 1)
    {
        buffer = &state.adaa2GainResidualDelay;
        write = &state.adaa2GainResidualWrite;
    }
    else if (path == 2)
    {
        buffer = &state.adaa2NonlinearResidualDelay;
        write = &state.adaa2NonlinearResidualWrite;
    }
    const auto read = (*write + buffer->size() - delay) % buffer->size();
    const auto output = (*buffer)[read];
    (*buffer)[*write] = std::isfinite(value) ? value : 0.0;
    *write = (*write + 1) % buffer->size();
    return output;
}

double RmsColor::stateSeparatedCurve(double input, double baseShape, double color,
                                     double stateAmount, double colorFollow,
                                     double curveDepth) noexcept
{
    const auto colorMagnitude = std::clamp(std::abs(color), 0.0, 1.0);
    const auto colorSign = color < 0.0 ? -1.0 : 1.0;
    const auto state = std::clamp(stateAmount, 0.0, 1.0);

    // 模型A：颜色是一个真正的静态曲线锚点。它同时改变奇
    // 数饱和度系数和带符号的偶数系数。适度的奇数锚点扩展
    // 使这保持为一个最小的灰盒曲线，而不是一个表格拟合。
    const auto staticOddScale = quadraticAnchor(colorMagnitude, 1.0, 1.18, 1.45);
    const auto staticEven = colorSign
        * quadraticAnchor(colorMagnitude, 0.0, 0.5, 1.0);

    // 模型B：颜色跟随仅调度偶分量。在全跟随状态下，它
    // 从膝点以下0.5倍渐变为最深测量状态下的1.5倍
    // ；奇曲线严格不变。
    const auto evenFollowScale = 1.0
        + std::clamp(colorFollow, 0.0, 1.0) * (state - 0.5);

    // 模型C：曲线深度使用相同的RMS状态调度完整的非
    // 线性曲线。两个系数均保持明确的界限内。
    const auto depth = std::clamp(curveDepth, 0.0, 1.0);
    const auto oddStateScale = 1.0 + 2.0 * depth * state;
    const auto evenStateScale = 1.0 + depth * state;
    const auto shape = baseShape * staticOddScale * oddStateScale;

    double odd = input;
    if (shape > 1.0e-8)
        odd = std::tanh(shape * input) / shape;
    const auto even = 0.35 * staticEven * evenFollowScale * evenStateScale
                    * (-std::expm1(-input * input));
    return odd + even;
}

double RmsColor::evaluateChebyshevSource(double input, std::size_t order) noexcept
{
    const auto x = std::clamp(input, -1.0, 1.0);
    if (order == 0)
        return 1.0;
    if (order == 1)
        return x;

    auto previous = 1.0;
    auto current = x;
    for (std::size_t index = 2; index <= order; ++index)
    {
        const auto next = 2.0 * x * current - previous;
        previous = current;
        current = next;
    }
    return current;
}

RmsGainSurfaceValues RmsColor::evaluateGainSurface(
    const RmsColorParameters& parameters, double color) noexcept
{
    const auto clean = sanitise(parameters);
    return resolveGainSurface(
        clean.gainSurfaceCandidate, color, clean.headroomDb, clean.ratio,
        clean.kneeWidthDb, clean.makeupDb, clean.gainSurfaceHeadroomDeltaDb,
        clean.gainSurfaceRatioDelta, clean.gainSurfaceKneeWidthDeltaDb,
        clean.gainSurfaceMakeupDeltaDb);
}

RmsColorParameters RmsColor::sanitise(const RmsColorParameters& parameters) noexcept
{
    auto result = parameters;
    result.programStateParity = ProgramStateParityCandidate::sanitise(
        parameters.programStateParity);
    result.headroomDb = clampFinite(parameters.headroomDb, -24.0, 36.0, 6.0);
    result.color = clampFinite(parameters.color, -1.0, 1.0, 0.0);
    result.attackMs = clampFinite(parameters.attackMs, 0.01, 2000.0, 10.0);
    result.releaseMs = clampFinite(parameters.releaseMs, 0.05, 5000.0, 100.0);
    result.lowHz = clampFinite(parameters.lowHz, 0.1, 40000.0, 20.0);
    result.highHz = clampFinite(parameters.highHz, 10.0, 96000.0, 18000.0);
    result.driveDb = clampFinite(parameters.driveDb, -12.0, 36.0, 6.0);
    result.mix = clampFinite(parameters.mix, 0.0, 2.0, 1.0);
    result.ratio = clampFinite(parameters.ratio, 1.0, 20.0, 2.0);
    result.kneeWidthDb = clampFinite(parameters.kneeWidthDb, 0.01, 24.0, 8.7);
    result.makeupDb = clampFinite(parameters.makeupDb, -24.0, 24.0, 0.0);
    result.colorFollow = clampFinite(parameters.colorFollow, 0.0, 1.0, 0.0);
    result.curveDepth = clampFinite(parameters.curveDepth, 0.0, 1.0, 0.0);
    result.slowAttackMs = clampFinite(parameters.slowAttackMs, 0.01, 5000.0, 50.0);
    result.slowReleaseMs = clampFinite(parameters.slowReleaseMs, 0.05, 10000.0, 500.0);
    result.stateBlend = clampFinite(parameters.stateBlend, 0.0, 1.0, 0.5);
    result.basisScale = clampFinite(parameters.basisScale, 0.01, 4.0, 1.0);
    result.programStateAmount = clampFinite(
        parameters.programStateAmount, 0.0, 1.0, 0.0);
    for (std::size_t index = 0; index < result.harmonicCoefficients.size(); ++index)
        result.harmonicCoefficients[index] = clampFinite(
            parameters.harmonicCoefficients[index], -4.0, 4.0, 0.0);
    result.oddColorScale = clampFinite(parameters.oddColorScale, -2.0, 2.0, 0.0);
    for (std::size_t index = 0; index < result.gainSurfaceHeadroomDeltaDb.size();
         ++index)
    {
        result.gainSurfaceHeadroomDeltaDb[index] = clampFinite(
            parameters.gainSurfaceHeadroomDeltaDb[index], -60.0, 60.0, 0.0);
        result.gainSurfaceRatioDelta[index] = clampFinite(
            parameters.gainSurfaceRatioDelta[index], -19.0, 19.0, 0.0);
        result.gainSurfaceKneeWidthDeltaDb[index] = clampFinite(
            parameters.gainSurfaceKneeWidthDeltaDb[index], -24.0, 24.0, 0.0);
        result.gainSurfaceMakeupDeltaDb[index] = clampFinite(
            parameters.gainSurfaceMakeupDeltaDb[index], -48.0, 48.0, 0.0);
    }
    for (std::size_t index = 0; index < result.surfaceColorCoefficients.size();
         ++index)
    {
        result.surfaceColorCoefficients[index] = clampFinite(
            parameters.surfaceColorCoefficients[index], -4.0, 4.0, 0.0);
        result.surfaceFastStateCoefficients[index] = clampFinite(
            parameters.surfaceFastStateCoefficients[index], -4.0, 4.0, 0.0);
        result.surfaceSlowStateCoefficients[index] = clampFinite(
            parameters.surfaceSlowStateCoefficients[index], -4.0, 4.0, 0.0);
        result.surfaceStateColorCoefficients[index] = clampFinite(
            parameters.surfaceStateColorCoefficients[index], -4.0, 4.0, 0.0);
        result.surfaceInteractionCoefficients[index] = clampFinite(
            parameters.surfaceInteractionCoefficients[index], -4.0, 4.0, 0.0);
        const auto orderCutoff = parameters.perOrderKernelHz[index];
        result.perOrderKernelHz[index] = std::isfinite(orderCutoff)
                                             ? std::clamp(orderCutoff, 0.0, 96000.0)
                                             : 0.0;
    }
    result.kernelPivotHz = clampFinite(parameters.kernelPivotHz,
                                       5.0, 96000.0, 1000.0);
    if (result.surfaceCandidate != RmsSurfaceCandidate::Legacy
        && result.surfaceCandidate != RmsSurfaceCandidate::G0ColorOnly
        && result.surfaceCandidate != RmsSurfaceCandidate::G1BlendedState
        && result.surfaceCandidate != RmsSurfaceCandidate::G2FastSlowState
        && result.surfaceCandidate != RmsSurfaceCandidate::G3InteractingState)
    {
        result.surfaceCandidate = RmsSurfaceCandidate::Legacy;
    }
    if (result.gainSurfaceCandidate != RmsGainSurfaceCandidate::Legacy
        && result.gainSurfaceCandidate != RmsGainSurfaceCandidate::ColorAnchored)
    {
        result.gainSurfaceCandidate = RmsGainSurfaceCandidate::Legacy;
    }
    if (result.orderKernel != RmsOrderKernel::None
        && result.orderKernel != RmsOrderKernel::Paired
        && result.orderKernel != RmsOrderKernel::Integrated
        && result.orderKernel != RmsOrderKernel::PerOrder)
    {
        result.orderKernel = RmsOrderKernel::None;
    }
    if (result.round10Candidate != RmsRound10Candidate::Legacy
        && result.round10Candidate != RmsRound10Candidate::ProgramStateParity)
    {
        result.round10Candidate = RmsRound10Candidate::Legacy;
    }
    if (result.harmonicProfile != RmsHarmonicProfile::Legacy
        && result.harmonicProfile != RmsHarmonicProfile::Compact)
    {
        result.harmonicProfile = RmsHarmonicProfile::Legacy;
    }
    result.adaaQuality = parameters.adaaQuality
            == ResidualAdaaQuality::Adaa2D1
        ? ResidualAdaaQuality::Adaa2D1
        : ResidualAdaaQuality::ExtendedP1D0;
    result.adaa2AlignmentSamples = std::clamp<std::size_t>(
        parameters.adaa2AlignmentSamples, 1, 16);
    if (result.model != RmsColorModel::EnvelopeThreshold
        && result.model != RmsColorModel::GainThenShape
        && result.model != RmsColorModel::SmoothRmsGain
        && result.model != RmsColorModel::StatefulParallelResidual)
        result.model = RmsColorModel::EnvelopeThreshold;
    return result;
}

ProgramStateParameters RmsColor::round14StateParameters(
    const RmsColorParameters& parameters) noexcept
{
    ProgramStateParameters result;
    result.fastAttackSeconds = parameters.attackMs * 0.001;
    result.fastReleaseSeconds = parameters.releaseMs * 0.001;
    result.slowAttackSeconds = parameters.slowAttackMs * 0.001;
    result.slowReleaseSeconds = parameters.slowReleaseMs * 0.001;
    // 峰值和 duty 状态使用相同的公共时间控制；没
    // 有隐藏的商业时间常数进入实验路径。
    result.peakReleaseSeconds = parameters.attackMs * 0.001;
    result.dutySeconds = parameters.releaseMs * 0.001;
    return result;
}

ProgramStateParityParameters RmsColor::round14CandidateParameters(
    const RmsColorParameters& parameters) noexcept
{
    auto result = parameters.programStateParity;
    // 现有的增益计算器检测level+drive against
    // headroom。共享的候选者表达了与一个阈值相同的公共控制。
    result.thresholdDb = parameters.headroomDb - parameters.driveDb;
    result.ratio = parameters.ratio;
    result.kneeWidthDb = parameters.kneeWidthDb;
    result.makeupDb = parameters.makeupDb;
    result.fastEnergyBlend = 1.0 - parameters.stateBlend;
    result.gainAttackSeconds = parameters.attackMs * 0.001;
    result.gainReleaseSeconds = parameters.releaseMs * 0.001;
    result.parityDrive = dbToGain(parameters.driveDb);

    // 一个共享的奇偶性原语生成完整的频谱。颜色仅调度其
    // 低维的奇偶分量；rms_mix随后被应用于整个非
    // 线性残差。
    result.oddResidualAmount *= 1.0 + std::abs(parameters.color);
    result.evenResidualAmount *= parameters.color;
    return ProgramStateParityCandidate::sanitise(result);
}

} // 命名空间 amplab
