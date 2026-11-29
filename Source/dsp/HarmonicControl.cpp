#include "HarmonicControl.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace amplab
{
namespace
{
constexpr double pi = 3.1415926535897932384626433832795;
constexpr double tanhBias = 0.12;
constexpr double extendedAdaaRampSeconds = 0.005;
constexpr double spreadLowCutoffHz = 700.0;
constexpr double hardDetailPivotHz = 3000.0;
constexpr double hardDetailEnvelopeReleaseSeconds = 0.002;
constexpr double hardDetailMaximumHeadroomFraction = 0.125;
constexpr double hardDetailActivationRangeFraction = 0.025;
constexpr double hardDetailRatioMinimum = 0.008;
constexpr double hardDetailRatioMaximum = 0.10;
constexpr double hardDetailRatioLowerTransition = 0.006;
constexpr double hardDetailRatioUpperTransition = 0.05;

double clampFinite(double value, double low, double high, double fallback) noexcept
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

double dbToGain(double decibels) noexcept
{
    return std::pow(10.0, decibels / 20.0);
}

double onePoleAlpha(double cutoffHz, double sampleRate) noexcept
{
    const auto safeRate = std::max(1.0, sampleRate);
    const auto safeCutoff = std::clamp(cutoffHz, 1.0, 0.45 * safeRate);
    return std::clamp(1.0 - std::exp(-2.0 * pi * safeCutoff / safeRate), 0.0, 1.0);
}

using BassFocusCoefficients = std::array<double, 9>;

BassFocusCoefficients makeBassFocusCoefficients(
    double amount, double tone, double richness,
    double outputScale) noexcept
{
    BassFocusCoefficients coefficients {};
    const auto evenWeight = 0.5 * (std::clamp(tone, -1.0, 1.0) + 1.0);
    const auto oddWeight = 1.0 - evenWeight;
    const auto boundedRichness = std::clamp(richness, 0.0, 1.0);
    const auto richness2 = boundedRichness * boundedRichness;
    const auto richness3 = richness2 * boundedRichness;
    const auto scale = amount * outputScale;

    // 监听显示，早期的H4--H8/H5--H7平衡使
    // 低音听起来显得撕裂，尽管其单音家族符合大众方向。
    // 保持有用的H2/H3翻译锚点，果断削减第二阶生成
    // 项，并仅保留微量的第三阶项。多项式对于P1和
    // ADAA2原语仍保持解析性。
    const auto e2 = scale * evenWeight * 0.66;
    const auto e4 = scale * evenWeight * 0.20 * boundedRichness;
    const auto e6 = scale * evenWeight * 0.035 * richness2;
    const auto e8 = 0.0 * richness3;
    const auto o3 = scale * oddWeight * 0.76;
    const auto o5 = scale * oddWeight * 0.14 * boundedRichness;
    const auto o7 = scale * oddWeight * 0.020 * richness2;

    // T2、T4、T6 和 T8。
    coefficients[0] += -e2 + e4 - e6 + e8;
    coefficients[2] += 2.0 * e2 - 8.0 * e4 + 18.0 * e6 - 32.0 * e8;
    coefficients[4] += 8.0 * e4 - 48.0 * e6 + 160.0 * e8;
    coefficients[6] += 32.0 * e6 - 256.0 * e8;
    coefficients[8] += 128.0 * e8;

    // T3、T5 和 T7。
    coefficients[1] += -3.0 * o3 + 5.0 * o5 - 7.0 * o7;
    coefficients[3] += 4.0 * o3 - 20.0 * o5 + 56.0 * o7;
    coefficients[5] += 16.0 * o5 - 112.0 * o7;
    coefficients[7] += 64.0 * o7;
    return coefficients;
}

double evaluateBassFocusPolynomial(
    const BassFocusCoefficients& coefficients, double input,
    int integralOrder) noexcept
{
    const auto x = std::clamp(input, -1.0, 1.0);
    auto power = integralOrder == 0 ? 1.0
               : integralOrder == 1 ? x : x * x;
    auto result = 0.0;
    for (std::size_t order = 0; order < coefficients.size(); ++order)
    {
        auto denominator = 1.0;
        if (integralOrder >= 1)
            denominator *= static_cast<double>(order + 1);
        if (integralOrder >= 2)
            denominator *= static_cast<double>(order + 2);
        result += coefficients[order] * power / denominator;
        power *= x;
    }
    return result;
}

double advance(double current, double target, double coefficient) noexcept
{
    return current + coefficient * (target - current);
}

double smootherstep(double position) noexcept
{
    const auto t = std::clamp(position, 0.0, 1.0);
    const auto squared = t * t;
    return squared * t * (10.0 + t * (-15.0 + 6.0 * t));
}

double compactSlopeIntegral(double position) noexcept
{
    const auto t = std::clamp(position, 0.0, 1.0);
    const auto t2 = t * t;
    const auto t4 = t2 * t2;
    const auto t5 = t4 * t;
    const auto t6 = t5 * t;
    return t - t6 + 3.0 * t5 - 2.5 * t4;
}

double compactSlopeSecondIntegral(double position) noexcept
{
    const auto t = std::clamp(position, 0.0, 1.0);
    const auto t2 = t * t;
    const auto t5 = t2 * t2 * t;
    const auto t6 = t5 * t;
    const auto t7 = t6 * t;
    return 0.5 * t2 - t7 / 7.0 + 0.5 * t6 - 0.5 * t5;
}

double compactSlopeThirdIntegral(double position) noexcept
{
    const auto t = std::clamp(position, 0.0, 1.0);
    const auto t2 = t * t;
    const auto t3 = t2 * t;
    const auto t6 = t3 * t3;
    const auto t7 = t6 * t;
    const auto t8 = t7 * t;
    return t3 / 6.0 - t8 / 56.0 + t7 / 14.0 - t6 / 12.0;
}

double baseUnifiedKnee(HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::HardClip)
        return 1.0;
    if (waveshaper == HarmonicWaveshaper::CubicSoftClip)
        return 0.75;
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return 0.50;
    return 0.5;
}

double halfShapedUnifiedKnee(HarmonicWaveshaper waveshaper,
                             double shape) noexcept
{
    const auto boundedShape = std::clamp(shape, 0.0, 1.0);
    const auto base = baseUnifiedKnee(waveshaper);
    if (boundedShape == 0.5)
        return base;
    if (boundedShape < 0.5)
    {
        const auto position = 1.0 - 2.0 * boundedShape;
        return base + smootherstep(position) * (1.0 - base);
    }
    const auto position = 2.0 * boundedShape - 1.0;
    return base + smootherstep(position) * (0.25 - base);
}

double compactUnifiedMagnitude(double magnitude, double knee) noexcept
{
    const auto boundedMagnitude = std::max(0.0, magnitude);
    const auto boundedKnee = std::clamp(knee, 0.0, 1.0);
    if (boundedMagnitude <= boundedKnee)
        return boundedMagnitude;

    const auto inputSpan = 2.0 * (1.0 - boundedKnee);
    if (inputSpan <= std::numeric_limits<double>::epsilon())
        return 1.0;
    if (boundedMagnitude >= boundedKnee + inputSpan)
        return 1.0;

    const auto position = (boundedMagnitude - boundedKnee) / inputSpan;
    return boundedKnee + inputSpan * compactSlopeIntegral(position);
}

double compactUnifiedMagnitudePrimitive(double magnitude,
                                        double knee) noexcept
{
    const auto boundedMagnitude = std::max(0.0, magnitude);
    const auto boundedKnee = std::clamp(knee, 0.0, 1.0);
    if (boundedMagnitude <= boundedKnee)
        return 0.5 * boundedMagnitude * boundedMagnitude;

    const auto inputSpan = 2.0 * (1.0 - boundedKnee);
    if (inputSpan <= std::numeric_limits<double>::epsilon())
        return boundedMagnitude - 0.5;

    const auto terminalInput = boundedKnee + inputSpan;
    const auto bounded = std::min(boundedMagnitude, terminalInput);
    const auto distance = bounded - boundedKnee;
    const auto position = distance / inputSpan;
    auto primitive = 0.5 * boundedKnee * boundedKnee
        + boundedKnee * distance
        + inputSpan * inputSpan
            * compactSlopeSecondIntegral(position);
    if (boundedMagnitude > terminalInput)
        primitive += boundedMagnitude - terminalInput;
    return primitive;
}

double compactUnified(double driven, double knee) noexcept
{
    return std::copysign(
        compactUnifiedMagnitude(std::abs(driven), knee), driven);
}

double compactUnifiedPrimitive(double driven, double knee) noexcept
{
    return compactUnifiedMagnitudePrimitive(std::abs(driven), knee);
}

double compactUnifiedMagnitudeSecondPrimitive(double magnitude,
                                              double knee) noexcept
{
    const auto m = std::max(0.0, magnitude);
    const auto k = std::clamp(knee, 0.0, 1.0);
    if (m <= k)
        return m * m * m / 6.0;

    const auto span = 2.0 * (1.0 - k);
    if (span <= std::numeric_limits<double>::epsilon())
    {
        const auto excess = m - 1.0;
        return 1.0 / 6.0 + 0.5 * excess
             + 0.5 * excess * excess;
    }

    const auto terminal = k + span;
    const auto bounded = std::min(m, terminal);
    const auto distance = bounded - k;
    const auto position = distance / span;
    auto secondPrimitive = k * k * k / 6.0
        + 0.5 * k * k * distance
        + 0.5 * k * distance * distance
        + span * span * span * compactSlopeThirdIntegral(position);
    if (m > terminal)
    {
        const auto excess = m - terminal;
        const auto primitiveAtTerminal =
            compactUnifiedMagnitudePrimitive(terminal, k);
        secondPrimitive += primitiveAtTerminal * excess
                         + 0.5 * excess * excess;
    }
    return secondPrimitive;
}

double compactUnifiedSecondPrimitive(double driven, double knee) noexcept
{
    return std::copysign(
        compactUnifiedMagnitudeSecondPrimitive(std::abs(driven), knee),
        driven);
}

double sineUnifiedMagnitude(double magnitude, double knee) noexcept
{
    const auto m = std::max(0.0, magnitude);
    const auto k = std::clamp(knee, 0.0, 1.0);
    if (m <= k)
        return m;
    const auto span = 1.0 - k;
    if (span <= std::numeric_limits<double>::epsilon())
        return 1.0;
    const auto terminal = k + 0.5 * pi * span;
    if (m >= terminal)
        return 1.0;
    return k + span * std::sin((m - k) / span);
}

double sineUnifiedMagnitudePrimitive(double magnitude, double knee) noexcept
{
    const auto m = std::max(0.0, magnitude);
    const auto k = std::clamp(knee, 0.0, 1.0);
    if (m <= k)
        return 0.5 * m * m;
    const auto span = 1.0 - k;
    if (span <= std::numeric_limits<double>::epsilon())
        return m - 0.5;
    const auto terminal = k + 0.5 * pi * span;
    const auto bounded = std::min(m, terminal);
    const auto distance = bounded - k;
    auto primitive = 0.5 * k * k + k * distance
        + span * span * (1.0 - std::cos(distance / span));
    if (m > terminal)
        primitive += m - terminal;
    return primitive;
}

double sineUnifiedMagnitudeSecondPrimitive(double magnitude,
                                           double knee) noexcept
{
    const auto m = std::max(0.0, magnitude);
    const auto k = std::clamp(knee, 0.0, 1.0);
    if (m <= k)
        return m * m * m / 6.0;
    const auto span = 1.0 - k;
    if (span <= std::numeric_limits<double>::epsilon())
    {
        const auto excess = m - 1.0;
        return 1.0 / 6.0 + 0.5 * excess
             + 0.5 * excess * excess;
    }
    const auto terminal = k + 0.5 * pi * span;
    const auto bounded = std::min(m, terminal);
    const auto distance = bounded - k;
    auto secondPrimitive = k * k * k / 6.0
        + 0.5 * k * k * distance
        + 0.5 * k * distance * distance
        + span * span * (distance
            - span * std::sin(distance / span));
    if (m > terminal)
    {
        const auto excess = m - terminal;
        const auto primitiveAtTerminal
            = sineUnifiedMagnitudePrimitive(terminal, k);
        secondPrimitive += primitiveAtTerminal * excess
                         + 0.5 * excess * excess;
    }
    return secondPrimitive;
}

double sineUnified(double driven, double knee) noexcept
{
    return std::copysign(
        sineUnifiedMagnitude(std::abs(driven), knee), driven);
}

double sineUnifiedPrimitive(double driven, double knee) noexcept
{
    return sineUnifiedMagnitudePrimitive(std::abs(driven), knee);
}

double sineUnifiedSecondPrimitive(double driven, double knee) noexcept
{
    return std::copysign(
        sineUnifiedMagnitudeSecondPrimitive(std::abs(driven), knee), driven);
}

double unifiedOdd(double driven, HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnified(driven, baseUnifiedKnee(waveshaper));
    return compactUnified(driven, baseUnifiedKnee(waveshaper));
}

double unifiedOddPrimitive(double driven,
                           HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnifiedPrimitive(driven, baseUnifiedKnee(waveshaper));
    return compactUnifiedPrimitive(driven, baseUnifiedKnee(waveshaper));
}

double halfShapedOdd(double driven, double shape,
                     HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnified(
            driven, halfShapedUnifiedKnee(waveshaper, shape));
    return compactUnified(
        driven, halfShapedUnifiedKnee(waveshaper, shape));
}

double halfShapedOddPrimitive(double driven, double shape,
                              HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnifiedPrimitive(
            driven, halfShapedUnifiedKnee(waveshaper, shape));
    return compactUnifiedPrimitive(
        driven, halfShapedUnifiedKnee(waveshaper, shape));
}

double halfShapedOddSecondPrimitive(double driven, double shape,
                                    HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnifiedSecondPrimitive(
            driven, halfShapedUnifiedKnee(waveshaper, shape));
    return compactUnifiedSecondPrimitive(
        driven, halfShapedUnifiedKnee(waveshaper, shape));
}
} // 命名空间

void HarmonicControl::prepare(double sampleRate, std::size_t numChannels)
{
    currentSampleRate = std::max(1.0, std::isfinite(sampleRate) ? sampleRate : 48000.0);
    noiseAwareKernel.prepare(currentSampleRate);
    noiseAwareKernel.setTargetAmount(parameters.defuzz);
    noiseAwareRateSupported = noiseAwareKernel.isRateSupported();

    // 一个10毫秒的一阶斜率足够进行实验，同时在自动化
    // 过程中防止系数不连续。
    smoothingCoefficient = 1.0 - std::exp(-1.0 / (0.010 * currentSampleRate));
    spreadLowAlpha = onePoleAlpha(spreadLowCutoffHz, currentSampleRate);
    const auto detailCutoff = std::min(
        hardDetailPivotHz, 0.45 * currentSampleRate);
    const auto detailOmega = 2.0 * pi * detailCutoff / currentSampleRate;
    const auto detailCosine = std::cos(detailOmega);
    const auto detailAlpha = std::sin(detailOmega) / std::sqrt(2.0);
    const auto detailNormalisation = 1.0 / (1.0 + detailAlpha);
    hardDetailB0 = 0.5 * (1.0 + detailCosine) * detailNormalisation;
    hardDetailB1 = -(1.0 + detailCosine) * detailNormalisation;
    hardDetailB2 = hardDetailB0;
    hardDetailA1 = -2.0 * detailCosine * detailNormalisation;
    hardDetailA2 = (1.0 - detailAlpha) * detailNormalisation;
    hardDetailEnvelopeReleaseCoefficient = std::exp(
        -1.0 / (hardDetailEnvelopeReleaseSeconds * currentSampleRate));
    const auto detailGateG = std::tan(
        pi * detailCutoff / currentSampleRate);
    hardDetailGateFilterAlpha = detailGateG / (1.0 + detailGateG);
    hardDetailGateEnvelopeAlpha = 1.0 - std::exp(
        -1.0 / (0.010 * currentSampleRate));
    bassFocusEnvelopeReleaseCoefficient = std::exp(
        -1.0 / (0.180 * currentSampleRate));
    bassFocusDcPole = std::exp(-2.0 * pi * 5.0 / currentSampleRate);
    updateTargets();
    currentSpread = parameters.spread;
    spreadLowState = 0.0;

    channels.assign(numChannels, ChannelState {});
    for (auto& state : channels)
    {
        state.extendedAdaa.prepare(currentSampleRate, extendedAdaaRampSeconds);
        (void) state.extendedAdaa.requestCandidate(
            AntialiasedResidualCandidate::ExtendedP1D0);
    }
    reset();
}

void HarmonicControl::reset() noexcept
{
    currentSpread = parameters.spread;
    spreadLowState = 0.0;
    for (auto& state : channels)
    {
        state.inputFilter.fill(0.0);
        state.postResidualFilter.fill(0.0);
        state.defuzzHighShelfState.reset();
        for (auto& order : state.orderFilters)
            order.fill(0.0);
        for (auto& order : state.identifiedInputFilters)
            order.fill(0.0);
        for (auto& order : state.identifiedOutputFilters)
            order.fill(0.0);
        noiseAwareKernel.reset(state.noiseAware);
        state.noiseAwareRawCleanHistory.fill(0.0);
        state.noiseAwareRawCleanWrite = 0;
        state.detectorSquared = 0.0;
        state.residualDcInput = 0.0;
        state.residualDcOutput = 0.0;
        state.hardDetailFilterX1 = 0.0;
        state.hardDetailFilterX2 = 0.0;
        state.hardDetailFilterY1 = 0.0;
        state.hardDetailFilterY2 = 0.0;
        state.hardDetailEnvelope = 0.0;
        state.hardDetailHighpassLowpass.fill(0.0);
        state.hardDetailLowpassCascade.fill(0.0);
        state.hardDetailHighEnergy = 0.0;
        state.hardDetailLowEnergy = 0.0;
        state.bassFocusGeneratorLow.fill(0.0);
        state.bassFocusCleanLow.fill(0.0);
        state.bassFocusWetLow.fill(0.0);
        state.bassFocusEnvelope = 0.0;
        state.bassFocusDcInput = 0.0;
        state.bassFocusDcOutput = 0.0;
        state.bassFocusPrevious = 0.0;
        state.bassFocusOlder = 0.0;
        state.bassFocusHistoryCount = 0;
        state.previousBassFocusClean = 0.0;
        state.lastNonlinearResidual = 0.0;
        for (auto& filter : state.shapingPreState)
            filter.reset();
        for (auto& filter : state.shapingCompensationState)
            filter.reset();
        for (auto& filter : state.shapingPostState)
            filter.reset();
        KelvinM1PolynomialAntiderivative::reset(state.m1ExtendedP1D0);
        state.m1ExtendedResidualDcInput = 0.0;
        state.m1ExtendedResidualDcOutput = 0.0;
        state.lastM1ExtendedP1D0Residual = 0.0;
        state.previousAdaaInput = 0.0;
        state.olderAdaaInput = 0.0;
        state.previousAdaaDriveGain = 1.0;
        state.previousAdaaPositiveShape = 0.5;
        state.previousAdaaNegativeShape = 0.5;
        state.adaaHistoryCount = 0;
        state.previousAdaa2DryInput = 0.0;
        state.adaa2OutputDelay.fill(0.0);
        state.adaa2ResidualDelay.fill(0.0);
        state.adaa2OutputWrite = 0;
        state.adaa2ResidualWrite = 0;
        state.extendedAdaa.resetSilence();
        state.extendedAdaaAmount = parameters.extendedAdaaD0Amount;
        state.extendedAdaaTarget = parameters.extendedAdaaD0Amount;
        state.extendedAdaaStep = 0.0;
        state.extendedAdaaSamplesRemaining = 0;
        initialiseSmoothers(state);
    }
}

void HarmonicControl::setParameters(const HarmonicControlParameters& newParameters) noexcept
{
    const auto previousRound3Candidate = parameters.round3Candidate;
    const auto previousRound4Candidate = parameters.round4Candidate;
    const auto previousAntialiasCandidate = parameters.antialiasCandidate;
    const auto previousWaveshaper = parameters.waveshaper;
    const auto previousTransferProfile = parameters.transferProfile;
    const auto previousTopology = parameters.topology;
    const auto previousDefuzzFilterMode = parameters.defuzzFilterMode;
    const auto previousExtendedAdaaAmount = parameters.extendedAdaaD0Amount;
    const auto previousAdaaQuality = parameters.adaaQuality;
    const auto previousAdaa2AlignmentSamples = parameters.adaa2AlignmentSamples;
    const auto previousSourceMode = parameters.sourceMode;
    const auto previousSaturationProfile = parameters.saturationProfile;
    const auto previousBassFocusSplitMode = parameters.bassFocusSplitMode;
    parameters.driveDb = clampFinite(newParameters.driveDb, -36.0, 36.0, 6.0);
    parameters.defuzz = clampFinite(newParameters.defuzz, 0.0, 1.0, 0.0);
    parameters.cutoffHz = clampFinite(newParameters.cutoffHz, 20.0, 40000.0, 5000.0);
    parameters.slopeDbPerOct = clampFinite(newParameters.slopeDbPerOct, 6.0, 24.0, 12.0);
    parameters.defuzzHighShelfGainDb = clampFinite(
        newParameters.defuzzHighShelfGainDb, -24.0, 0.0, -12.0);
    switch (newParameters.defuzzFilterMode)
    {
        case HarmonicDefuzzFilterMode::Lowpass:
        case HarmonicDefuzzFilterMode::HighShelf:
            parameters.defuzzFilterMode = newParameters.defuzzFilterMode;
            break;
        default:
            parameters.defuzzFilterMode = HarmonicDefuzzFilterMode::Lowpass;
            break;
    }
    parameters.residualMix = clampFinite(newParameters.residualMix, 0.0, 2.0, 1.0);
    parameters.stateAttackMs = clampFinite(newParameters.stateAttackMs, 0.1, 5000.0, 10.0);
    parameters.stateReleaseMs = clampFinite(newParameters.stateReleaseMs, 1.0, 10000.0, 200.0);
    parameters.stateDepth = clampFinite(newParameters.stateDepth, 0.0, 1.0, 0.0);
    parameters.extendedAdaaD0Amount = clampFinite(
        newParameters.extendedAdaaD0Amount, 0.0, 1.0, 0.0);
    parameters.spread = clampFinite(newParameters.spread, 0.0, 1.0, 0.0);
    parameters.driveEqLowWeight = clampFinite(
        newParameters.driveEqLowWeight, 0.0, 1.0, 1.0);
    parameters.driveEqMidWeight = clampFinite(
        newParameters.driveEqMidWeight, 0.0, 1.0, 1.0);
    parameters.driveEqHighWeight = clampFinite(
        newParameters.driveEqHighWeight, 0.0, 1.0, 1.0);
    constexpr std::array<double, 3> frequencyMinimum { 30.0, 100.0, 1000.0 };
    constexpr std::array<double, 3> frequencyMaximum { 600.0, 8000.0, 20000.0 };
    constexpr std::array<double, 3> frequencyFallback { 200.0, 1000.0, 4000.0 };
    for (std::size_t band = 0; band < numShapingBands; ++band)
    {
        parameters.shapingPreDb[band] = clampFinite(
            newParameters.shapingPreDb[band], -12.0, 12.0, 0.0);
        parameters.shapingPostDb[band] = clampFinite(
            newParameters.shapingPostDb[band], -12.0, 12.0, 0.0);
        parameters.shapingFrequencyHz[band] = clampFinite(
            newParameters.shapingFrequencyHz[band],
            frequencyMinimum[band], frequencyMaximum[band],
            frequencyFallback[band]);
        switch (newParameters.shapingFilter[band])
        {
            case HarmonicShapingFilter::Shelf:
            case HarmonicShapingFilter::Bell:
            case HarmonicShapingFilter::BroadBell:
                parameters.shapingFilter[band]
                    = newParameters.shapingFilter[band];
                break;
            default:
                parameters.shapingFilter[band]
                    = band == 1 ? HarmonicShapingFilter::Bell
                                : HarmonicShapingFilter::Shelf;
                break;
        }
    }
    parameters.positiveShape = clampFinite(
        newParameters.positiveShape, 0.0, 1.0, 0.5);
    parameters.negativeShape = clampFinite(
        newParameters.negativeShape, 0.0, 1.0, 0.5);
    parameters.hardDetailPreservation = clampFinite(
        newParameters.hardDetailPreservation, 0.0, 1.0, 0.0);
    switch (newParameters.sourceMode)
    {
        case HarmonicSourceMode::Saturation:
        case HarmonicSourceMode::PureH2:
        case HarmonicSourceMode::PureH3:
        case HarmonicSourceMode::BassFocus:
        case HarmonicSourceMode::HardDetail:
            parameters.sourceMode = newParameters.sourceMode;
            break;
        default:
            parameters.sourceMode = HarmonicSourceMode::Saturation;
            break;
    }
    switch (newParameters.saturationProfile)
    {
        case HarmonicSaturationProfile::CompactV1:
        case HarmonicSaturationProfile::OpenRefined:
            parameters.saturationProfile = newParameters.saturationProfile;
            break;
        default:
            parameters.saturationProfile = HarmonicSaturationProfile::CompactV1;
            break;
    }
    parameters.bassFocusSplitHz = clampFinite(
        newParameters.bassFocusSplitHz, 30.0, 300.0, 120.0);
    parameters.bassFocusDrive = clampFinite(
        newParameters.bassFocusDrive, 0.0, 1.0, 0.0);
    parameters.bassFocusTone = clampFinite(
        newParameters.bassFocusTone, -1.0, 1.0, -0.25);
    parameters.bassFocusSustain = clampFinite(
        newParameters.bassFocusSustain, 0.0, 1.0, 0.0);
    parameters.bassFocusSplitMode = newParameters.bassFocusSplitMode;
    parameters.bassFocusDryDb = clampFinite(
        newParameters.bassFocusDryDb, -24.0, 6.0, 0.0);
    parameters.bassFocusWetDb = clampFinite(
        newParameters.bassFocusWetDb, -24.0, 6.0, -6.0);
    parameters.bassFocusTopDb = clampFinite(
        newParameters.bassFocusTopDb, -24.0, 6.0, 0.0);
    parameters.adaaQuality = newParameters.adaaQuality
            == ResidualAdaaQuality::Adaa2D1
        ? ResidualAdaaQuality::Adaa2D1
        : ResidualAdaaQuality::ExtendedP1D0;
    parameters.adaa2AlignmentSamples = std::clamp<std::size_t>(
        newParameters.adaa2AlignmentSamples, 1, 16);
    noiseAwareKernel.setTargetAmount(parameters.defuzz);

    switch (newParameters.topology)
    {
        case HarmonicTopology::StaticFullband:
        case HarmonicTopology::PostFilteredResidual:
        case HarmonicTopology::InputShapedResidual:
        case HarmonicTopology::ParallelOrders:
            parameters.topology = newParameters.topology;
            break;
        default:
            parameters.topology = HarmonicTopology::InputShapedResidual;
            break;
    }

    switch (newParameters.round3Candidate)
    {
        case HarmonicRound3Candidate::Legacy:
        case HarmonicRound3Candidate::PostOrder:
        case HarmonicRound3Candidate::SharedInput:
        case HarmonicRound3Candidate::PerOrder:
        case HarmonicRound3Candidate::Stateful:
            parameters.round3Candidate = newParameters.round3Candidate;
            break;
        default:
            parameters.round3Candidate = HarmonicRound3Candidate::Legacy;
            break;
    }

    switch (newParameters.round4Candidate)
    {
        case HarmonicRound4Candidate::Legacy:
        case HarmonicRound4Candidate::NoiseAwareM1:
            parameters.round4Candidate = newParameters.round4Candidate;
            break;
        default:
            parameters.round4Candidate = HarmonicRound4Candidate::Legacy;
            break;
    }

    switch (newParameters.antialiasCandidate)
    {
        case HarmonicAntialiasCandidate::Traditional:
        case HarmonicAntialiasCandidate::ADAA1:
            parameters.antialiasCandidate = newParameters.antialiasCandidate;
            break;
        default:
            parameters.antialiasCandidate = HarmonicAntialiasCandidate::Traditional;
            break;
    }

    switch (newParameters.waveshaper)
    {
        case HarmonicWaveshaper::SmoothTanh:
        case HarmonicWaveshaper::CubicSoftClip:
        case HarmonicWaveshaper::HardClip:
        case HarmonicWaveshaper::SineSoftClip:
            parameters.waveshaper = newParameters.waveshaper;
            break;
        default:
            parameters.waveshaper = HarmonicWaveshaper::SmoothTanh;
            break;
    }

    switch (newParameters.transferProfile)
    {
        case HarmonicTransferProfile::Legacy:
        case HarmonicTransferProfile::Unified:
            parameters.transferProfile = newParameters.transferProfile;
            break;
        default:
            parameters.transferProfile = HarmonicTransferProfile::Legacy;
            break;
    }

    if (parameters.antialiasCandidate != previousAntialiasCandidate
        || parameters.waveshaper != previousWaveshaper
        || parameters.transferProfile != previousTransferProfile
        || parameters.topology != previousTopology
        || parameters.defuzzFilterMode != previousDefuzzFilterMode
        || parameters.round3Candidate != previousRound3Candidate
        || parameters.round4Candidate != previousRound4Candidate
        || parameters.adaaQuality != previousAdaaQuality
        || parameters.adaa2AlignmentSamples != previousAdaa2AlignmentSamples
        || parameters.sourceMode != previousSourceMode
        || parameters.saturationProfile != previousSaturationProfile)
    {
        // 相邻的输入必须属于一个固定的非线性分支。一个
        // snapped 候选/拓扑变化会启动一个全新的第一采
        // 样点 bootstrap，而不是从另一个分支中恢复历史。
        for (auto& state : channels)
        {
            state.previousAdaaInput = 0.0;
            state.olderAdaaInput = 0.0;
            state.previousAdaaDriveGain = 1.0;
            state.previousAdaaPositiveShape = 0.5;
            state.previousAdaaNegativeShape = 0.5;
            state.adaaHistoryCount = 0;
            state.previousAdaa2DryInput = 0.0;
            state.adaa2OutputDelay.fill(0.0);
            state.adaa2ResidualDelay.fill(0.0);
            state.adaa2OutputWrite = 0;
            state.adaa2ResidualWrite = 0;
            state.hardDetailFilterX1 = 0.0;
            state.hardDetailFilterX2 = 0.0;
            state.hardDetailFilterY1 = 0.0;
            state.hardDetailFilterY2 = 0.0;
            state.hardDetailEnvelope = 0.0;
            state.hardDetailHighpassLowpass.fill(0.0);
            state.hardDetailLowpassCascade.fill(0.0);
            state.hardDetailHighEnergy = 0.0;
            state.hardDetailLowEnergy = 0.0;
            state.bassFocusPrevious = 0.0;
            state.bassFocusOlder = 0.0;
            state.bassFocusHistoryCount = 0;
            state.previousBassFocusClean = 0.0;
        }
    }

    if (parameters.extendedAdaaD0Amount != previousExtendedAdaaAmount)
    {
        for (auto& state : channels)
            beginExtendedAdaaRamp(state, parameters.extendedAdaaD0Amount);
    }

    if (parameters.topology != previousTopology
        || parameters.waveshaper != previousWaveshaper
        || parameters.transferProfile != previousTransferProfile
        || parameters.round3Candidate != previousRound3Candidate
        || parameters.round4Candidate != previousRound4Candidate
        || parameters.defuzzFilterMode != previousDefuzzFilterMode
        || parameters.sourceMode != previousSourceMode
        || parameters.saturationProfile != previousSaturationProfile)
    {
        // 一个三节点 stencil 可能永远不能跨越两个
        // 不同的上游分支。仅重置其样本历史；保持公共金额
        // ramp 完整，以便拓扑变化不会导致冷金额跳跃。
        for (auto& state : channels)
            state.extendedAdaa.resetSilence();
    }

    if (parameters.defuzzFilterMode != previousDefuzzFilterMode)
    {
        for (auto& state : channels)
        {
            state.inputFilter.fill(0.0);
            state.defuzzHighShelfState.reset();
        }
    }

    if (parameters.round3Candidate != previousRound3Candidate)
    {
        // 候选选择器是被固定的拓扑变化。仅清除第三轮分支可
        // 以防止当自动化离开后再次进入时，沉睡的IIR或检
        // 测器历史重新出现。
        for (auto& state : channels)
        {
            for (auto& order : state.identifiedInputFilters)
                order.fill(0.0);
            for (auto& order : state.identifiedOutputFilters)
                order.fill(0.0);
            state.detectorSquared = 0.0;
            state.residualDcInput = 0.0;
            state.residualDcOutput = 0.0;
            state.lastNonlinearResidual = 0.0;
            KelvinM1PolynomialAntiderivative::reset(state.m1ExtendedP1D0);
            state.m1ExtendedResidualDcInput = 0.0;
            state.m1ExtendedResidualDcOutput = 0.0;
            state.lastM1ExtendedP1D0Residual = 0.0;
        }
    }

    if (parameters.round4Candidate != previousRound4Candidate)
    {
        for (auto& state : channels)
        {
            noiseAwareKernel.reset(state.noiseAware);
            state.noiseAwareRawCleanHistory.fill(0.0);
            state.noiseAwareRawCleanWrite = 0;
            state.residualDcInput = 0.0;
            state.residualDcOutput = 0.0;
            state.lastNonlinearResidual = 0.0;
            KelvinM1PolynomialAntiderivative::reset(state.m1ExtendedP1D0);
            state.m1ExtendedResidualDcInput = 0.0;
            state.m1ExtendedResidualDcOutput = 0.0;
            state.lastM1ExtendedP1D0Residual = 0.0;
        }
    }

    if (parameters.sourceMode != previousSourceMode
        || parameters.bassFocusSplitMode != previousBassFocusSplitMode)
    {
        for (auto& state : channels)
        {
            state.bassFocusGeneratorLow.fill(0.0);
            state.bassFocusCleanLow.fill(0.0);
            state.bassFocusWetLow.fill(0.0);
            state.bassFocusEnvelope = 0.0;
            state.bassFocusDcInput = 0.0;
            state.bassFocusDcOutput = 0.0;
            state.bassFocusPrevious = 0.0;
            state.bassFocusOlder = 0.0;
            state.bassFocusHistoryCount = 0;
            state.previousBassFocusClean = 0.0;
        }
    }

    updateTargets();
}

void HarmonicControl::updateTargets() noexcept
{
    targets.driveGain = dbToGain(parameters.driveDb);
    targets.defuzz = parameters.defuzz;
    targets.cutoffAlpha = onePoleAlpha(parameters.cutoffHz, currentSampleRate);
    targets.defuzzHighShelf = makeShapingFilter(
        2, HarmonicShapingFilter::Shelf, parameters.cutoffHz,
        parameters.defuzzHighShelfGainDb, currentSampleRate);

    // ParallelOrders 是有意不同的、固定
    // 按顺序的输出滤波假设。高阶接收的带宽逐渐减少。
    constexpr std::array<double, numParallelOrders> cutoffRatios { 1.0, 0.72, 0.50 };
    for (std::size_t order = 0; order < numParallelOrders; ++order)
        targets.orderCutoffAlpha[order] =
            onePoleAlpha(parameters.cutoffHz * cutoffRatios[order], currentSampleRate);

    for (std::size_t index = 0; index < numIdentifiedOrders; ++index)
    {
        const auto ratio = std::pow(0.78, static_cast<double>(index));
        targets.identifiedCutoffAlpha[index] =
            onePoleAlpha(parameters.cutoffHz * ratio, currentSampleRate);
    }

    targets.slopeStages = parameters.slopeDbPerOct / 6.0;
    targets.residualMix = parameters.residualMix;
    for (std::size_t band = 0; band < numShapingBands; ++band)
    {
        targets.shapingPre[band] = makeShapingFilter(
            band, parameters.shapingFilter[band],
            parameters.shapingFrequencyHz[band],
            parameters.shapingPreDb[band], currentSampleRate);
        targets.shapingCompensation[band] = inverseBiquad(
            targets.shapingPre[band]);
        targets.shapingPost[band] = makeShapingFilter(
            band, parameters.shapingFilter[band],
            parameters.shapingFrequencyHz[band],
            parameters.shapingPostDb[band], currentSampleRate);
    }
    targets.positiveShape = parameters.positiveShape;
    targets.negativeShape = parameters.negativeShape;
    targets.hardDetailPreservation = parameters.hardDetailPreservation;
    targets.bassFocusAlpha = onePoleAlpha(
        parameters.bassFocusSplitHz, currentSampleRate);
    // 保持生成的路径带宽在分裂移动时受限制。四个温和的
    // 湿声极点抑制稀疏的高次多项式阶次及其调制产物，而
    // 不会对干净的混响分支进行滤波。
    targets.bassFocusWetAlpha = onePoleAlpha(
        std::clamp(8.0 * parameters.bassFocusSplitHz, 700.0, 2200.0),
        currentSampleRate);
    targets.bassFocusDrive = parameters.bassFocusDrive;
    targets.bassFocusTone = parameters.bassFocusTone;
    targets.bassFocusSustain = parameters.bassFocusSustain;
    targets.bassFocusDryGain = dbToGain(parameters.bassFocusDryDb);
    targets.bassFocusWetGain = dbToGain(parameters.bassFocusWetDb);
    targets.bassFocusTopGain = dbToGain(parameters.bassFocusTopDb);
}

void HarmonicControl::beginExtendedAdaaRamp(ChannelState& state,
                                            double target) const noexcept
{
    state.extendedAdaaTarget = std::clamp(target, 0.0, 1.0);
    const auto samples = static_cast<std::size_t>(std::max(
        1.0, std::floor(extendedAdaaRampSeconds * currentSampleRate + 0.5)));
    state.extendedAdaaSamplesRemaining = samples;
    state.extendedAdaaStep = (state.extendedAdaaTarget
                            - state.extendedAdaaAmount)
                           / static_cast<double>(samples);
}

void HarmonicControl::advanceExtendedAdaaRamp(ChannelState& state) noexcept
{
    if (state.extendedAdaaSamplesRemaining == 0)
        return;

    --state.extendedAdaaSamplesRemaining;
    if (state.extendedAdaaSamplesRemaining == 0)
    {
        state.extendedAdaaAmount = state.extendedAdaaTarget;
        state.extendedAdaaStep = 0.0;
        return;
    }
    state.extendedAdaaAmount += state.extendedAdaaStep;
}

void HarmonicControl::initialiseSmoothers(ChannelState& state) const noexcept
{
    state.driveGain = targets.driveGain;
    state.defuzz = targets.defuzz;
    state.cutoffAlpha = targets.cutoffAlpha;
    state.defuzzHighShelf = targets.defuzzHighShelf;
    state.orderCutoffAlpha = targets.orderCutoffAlpha;
    state.identifiedCutoffAlpha = targets.identifiedCutoffAlpha;
    state.slopeStages = targets.slopeStages;
    state.residualMix = targets.residualMix;
    state.shapingPre = targets.shapingPre;
    state.shapingCompensation = targets.shapingCompensation;
    state.shapingPost = targets.shapingPost;
    state.positiveShape = targets.positiveShape;
    state.negativeShape = targets.negativeShape;
    state.hardDetailPreservation = targets.hardDetailPreservation;
    state.bassFocusAlpha = targets.bassFocusAlpha;
    state.bassFocusWetAlpha = targets.bassFocusWetAlpha;
    state.bassFocusDrive = targets.bassFocusDrive;
    state.bassFocusTone = targets.bassFocusTone;
    state.bassFocusSustain = targets.bassFocusSustain;
    state.bassFocusDryGain = targets.bassFocusDryGain;
    state.bassFocusWetGain = targets.bassFocusWetGain;
    state.bassFocusTopGain = targets.bassFocusTopGain;
}

void HarmonicControl::advanceSmoothers(ChannelState& state) const noexcept
{
    state.driveGain = advance(state.driveGain, targets.driveGain, smoothingCoefficient);
    state.defuzz = advance(state.defuzz, targets.defuzz, smoothingCoefficient);
    state.cutoffAlpha = advance(state.cutoffAlpha, targets.cutoffAlpha, smoothingCoefficient);
    advanceBiquad(state.defuzzHighShelf, targets.defuzzHighShelf,
                  smoothingCoefficient);
    state.slopeStages = advance(state.slopeStages, targets.slopeStages, smoothingCoefficient);
    state.residualMix = advance(state.residualMix, targets.residualMix, smoothingCoefficient);
    for (std::size_t band = 0; band < numShapingBands; ++band)
    {
        advanceBiquad(state.shapingPre[band], targets.shapingPre[band],
                      smoothingCoefficient);
        advanceBiquad(state.shapingCompensation[band],
                      targets.shapingCompensation[band], smoothingCoefficient);
        advanceBiquad(state.shapingPost[band], targets.shapingPost[band],
                      smoothingCoefficient);
    }
    state.positiveShape = advance(
        state.positiveShape, targets.positiveShape, smoothingCoefficient);
    state.negativeShape = advance(
        state.negativeShape, targets.negativeShape, smoothingCoefficient);
    state.hardDetailPreservation = advance(
        state.hardDetailPreservation, targets.hardDetailPreservation,
        smoothingCoefficient);
    state.bassFocusAlpha = advance(
        state.bassFocusAlpha, targets.bassFocusAlpha, smoothingCoefficient);
    state.bassFocusWetAlpha = advance(
        state.bassFocusWetAlpha, targets.bassFocusWetAlpha,
        smoothingCoefficient);
    state.bassFocusDrive = advance(
        state.bassFocusDrive, targets.bassFocusDrive, smoothingCoefficient);
    state.bassFocusTone = advance(
        state.bassFocusTone, targets.bassFocusTone, smoothingCoefficient);
    state.bassFocusSustain = advance(
        state.bassFocusSustain, targets.bassFocusSustain, smoothingCoefficient);
    state.bassFocusDryGain = advance(
        state.bassFocusDryGain, targets.bassFocusDryGain, smoothingCoefficient);
    state.bassFocusWetGain = advance(
        state.bassFocusWetGain, targets.bassFocusWetGain, smoothingCoefficient);
    state.bassFocusTopGain = advance(
        state.bassFocusTopGain, targets.bassFocusTopGain, smoothingCoefficient);

    for (std::size_t order = 0; order < numParallelOrders; ++order)
    {
        state.orderCutoffAlpha[order] =
            advance(state.orderCutoffAlpha[order],
                    targets.orderCutoffAlpha[order],
                    smoothingCoefficient);
    }
    for (std::size_t order = 0; order < numIdentifiedOrders; ++order)
    {
        state.identifiedCutoffAlpha[order] =
            advance(state.identifiedCutoffAlpha[order],
                    targets.identifiedCutoffAlpha[order],
                    smoothingCoefficient);
    }
}

double HarmonicControl::normalisedTanh(double input, double driveGain) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto biasValue = std::tanh(tanhBias);
    const auto normalisation = gain * (1.0 - biasValue * biasValue);
    const auto argument = std::clamp(gain * input + tanhBias, -20.0, 20.0);

    // 减去零输入值会消除原点处的直流分量。在原点处除以
    // 导数会使N'(0)精确为一。小的固定偏置有意地提
    // 供了可测量的偶次和奇次谐波。
    return (std::tanh(argument) - biasValue) / normalisation;
}

double HarmonicControl::normalisedTanhResidual(double input,
                                               double driveGain) noexcept
{
    return normalisedTanh(input, driveGain) - input;
}

double HarmonicControl::evaluateLegacyWaveshaper(
    double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SmoothTanh)
        return normalisedTanh(input, driveGain);

    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    if (waveshaper == HarmonicWaveshaper::HardClip)
        return std::clamp(driven, -1.0, 1.0) / gain;
    if (waveshaper == HarmonicWaveshaper::SineSoftClip)
        return sineUnified(driven, baseUnifiedKnee(waveshaper)) / gain;

    const auto magnitude = std::abs(driven);
    if (magnitude >= 1.0)
        return std::copysign(2.0 / (3.0 * gain), driven);
    return (driven - driven * driven * driven / 3.0) / gain;
}

double HarmonicControl::evaluateLegacyWaveshaperResidualPrimitive(
    double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept
{
    if (waveshaper == HarmonicWaveshaper::SmoothTanh)
        return evaluateNormalisedTanhResidualPrimitive(input, driveGain);

    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto magnitude = std::abs(driven);
    double primitive = 0.0;
    if (waveshaper == HarmonicWaveshaper::HardClip)
    {
        primitive = magnitude <= 1.0
            ? 0.5 * magnitude * magnitude
            : magnitude - 0.5;
    }
    else if (waveshaper == HarmonicWaveshaper::SineSoftClip)
    {
        primitive = sineUnifiedMagnitudePrimitive(
            magnitude, baseUnifiedKnee(waveshaper));
    }
    else if (magnitude <= 1.0)
    {
        const auto squared = magnitude * magnitude;
        primitive = 0.5 * squared - squared * squared / 12.0;
    }
    else
    {
        primitive = 5.0 / 12.0 + (2.0 / 3.0) * (magnitude - 1.0);
    }
    return primitive / (gain * gain) - 0.5 * input * input;
}

double HarmonicControl::evaluateLegacyWaveshaperAdaaResidual(
    double currentInput, double previousInput, double driveGain,
    HarmonicWaveshaper waveshaper) noexcept
{
    const auto difference = currentInput - previousInput;
    const auto threshold = 1.0e-7
        * std::max({ 1.0, std::abs(currentInput), std::abs(previousInput) });
    if (std::abs(difference) <= threshold)
    {
        const auto midpoint = 0.5 * (currentInput + previousInput);
        return evaluateLegacyWaveshaper(midpoint, driveGain, waveshaper)
             - midpoint;
    }
    const auto residual = (
        evaluateLegacyWaveshaperResidualPrimitive(
            currentInput, driveGain, waveshaper)
        - evaluateLegacyWaveshaperResidualPrimitive(
            previousInput, driveGain, waveshaper)) / difference;
    if (std::isfinite(residual))
        return residual;
    const auto midpoint = 0.5 * (currentInput + previousInput);
    return evaluateLegacyWaveshaper(midpoint, driveGain, waveshaper)
         - midpoint;
}

double HarmonicControl::evaluateWaveshaper(
    double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto odd = unifiedOdd(driven, waveshaper);
    // Drive 是一个操作级控制，而不是隐藏的湿声量。在
    // 单位 Drive 时，所选的传输保持激活；Hard
    // 是恰好通过 +/-1 线性，并在该阈值之外削波。一个
    // 完全干净的结果由公共的残差混响或旁路控制拥有。
    return odd / gain;
}

double HarmonicControl::evaluateWaveshaperResidualPrimitive(
    double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto oddPrimitive = unifiedOddPrimitive(driven, waveshaper);

    const auto residualPrimitive
        = oddPrimitive / (gain * gain)
        - 0.5 * input * input;
    return residualPrimitive;
}

double HarmonicControl::evaluateWaveshaperAdaaResidual(
    double currentInput, double previousInput, double driveGain,
    HarmonicWaveshaper waveshaper) noexcept
{
    const auto difference = currentInput - previousInput;
    const auto threshold = 1.0e-7
        * std::max({ 1.0, std::abs(currentInput), std::abs(previousInput) });
    if (std::abs(difference) <= threshold)
    {
        const auto midpoint = 0.5 * (currentInput + previousInput);
        return evaluateWaveshaper(midpoint, driveGain, waveshaper) - midpoint;
    }
    const auto residual = (
        evaluateWaveshaperResidualPrimitive(
            currentInput, driveGain, waveshaper)
        - evaluateWaveshaperResidualPrimitive(
            previousInput, driveGain, waveshaper)) / difference;
    if (std::isfinite(residual))
        return residual;
    const auto midpoint = 0.5 * (currentInput + previousInput);
    return evaluateWaveshaper(midpoint, driveGain, waveshaper) - midpoint;
}

double HarmonicControl::evaluateHalfShapedWaveshaper(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper,
    bool legacy) noexcept
{
    if (legacy)
        return evaluateLegacyWaveshaper(input, driveGain, waveshaper);
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto shape = input >= 0.0 ? positiveShape : negativeShape;
    const auto odd = halfShapedOdd(driven, shape, waveshaper);
    return odd / gain;
}

double HarmonicControl::evaluateHalfShapedResidualPrimitive(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper,
    bool legacy) noexcept
{
    if (legacy)
        return evaluateLegacyWaveshaperResidualPrimitive(
            input, driveGain, waveshaper);
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto shape = input >= 0.0 ? positiveShape : negativeShape;
    const auto oddPrimitive = halfShapedOddPrimitive(
        driven, shape, waveshaper);
    const auto residualPrimitive
        = oddPrimitive / (gain * gain)
        - 0.5 * input * input;
    return residualPrimitive;
}

double HarmonicControl::evaluateHalfShapedResidualSecondPrimitive(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper,
    bool legacy) noexcept
{
    // Round79 仅对紧凑型统一家族资格认证
    // ADAA2。遗留曲线保留已发货的
    // Extended-P1-D0 路径，且从不调用此回退方案。
    if (legacy)
        return 0.0;

    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto shape = input >= 0.0 ? positiveShape : negativeShape;
    const auto transferSecondPrimitive = halfShapedOddSecondPrimitive(
        driven, shape, waveshaper) / (gain * gain * gain);
    return transferSecondPrimitive - input * input * input / 6.0;
}

double HarmonicControl::evaluateHalfShapedAdaaResidual(
    double currentInput, double previousInput, double driveGain,
    double positiveShape, double negativeShape,
    HarmonicWaveshaper waveshaper, bool legacy) noexcept
{
    const auto difference = currentInput - previousInput;
    const auto threshold = 1.0e-7
        * std::max({ 1.0, std::abs(currentInput), std::abs(previousInput) });
    if (std::abs(difference) <= threshold)
    {
        const auto midpoint = 0.5 * (currentInput + previousInput);
        return evaluateHalfShapedWaveshaper(
            midpoint, driveGain, positiveShape, negativeShape,
            waveshaper, legacy) - midpoint;
    }

    const auto residual = (
        evaluateHalfShapedResidualPrimitive(
            currentInput, driveGain, positiveShape, negativeShape,
            waveshaper, legacy)
        - evaluateHalfShapedResidualPrimitive(
            previousInput, driveGain, positiveShape, negativeShape,
            waveshaper, legacy)) / difference;
    if (std::isfinite(residual))
        return residual;
    const auto midpoint = 0.5 * (currentInput + previousInput);
    return evaluateHalfShapedWaveshaper(
        midpoint, driveGain, positiveShape, negativeShape,
        waveshaper, legacy) - midpoint;
}

double HarmonicControl::evaluateUnifiedHalfShaped(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper) noexcept
{
    return evaluateHalfShapedWaveshaper(
        input, driveGain, positiveShape, negativeShape, waveshaper, false);
}

double HarmonicControl::evaluateStaticProductTransfer(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper,
    HarmonicTransferProfile transferProfile,
    HarmonicSaturationProfile saturationProfile) noexcept
{
    if (transferProfile == HarmonicTransferProfile::Legacy)
        return evaluateLegacyWaveshaper(input, driveGain, waveshaper);
    if (saturationProfile == HarmonicSaturationProfile::OpenRefined)
        return evaluateRefinedHalfShapedWaveshaper(
            input, driveGain, positiveShape, negativeShape, waveshaper);
    return evaluateHalfShapedWaveshaper(
        input, driveGain, positiveShape, negativeShape,
        waveshaper, false);
}

double HarmonicControl::evaluateRefinedHalfShapedWaveshaper(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto rational = driven / std::sqrt(1.0 + driven * driven);
    const auto compact = halfShapedOdd(
        driven, input >= 0.0 ? positiveShape : negativeShape, waveshaper);
    const auto rationalShare = waveshaper == HarmonicWaveshaper::SmoothTanh
        ? 0.72 : (waveshaper == HarmonicWaveshaper::CubicSoftClip ? 0.36 : 0.0);
    return (rationalShare * rational
            + (1.0 - rationalShare) * compact) / gain;
}

double HarmonicControl::evaluateRefinedHalfShapedResidualPrimitive(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto rationalPrimitive = std::sqrt(1.0 + driven * driven)
        / (gain * gain);
    const auto compactPrimitive = halfShapedOddPrimitive(
        driven, input >= 0.0 ? positiveShape : negativeShape, waveshaper)
        / (gain * gain);
    const auto rationalShare = waveshaper == HarmonicWaveshaper::SmoothTanh
        ? 0.72 : (waveshaper == HarmonicWaveshaper::CubicSoftClip ? 0.36 : 0.0);
    return rationalShare * rationalPrimitive
         + (1.0 - rationalShare) * compactPrimitive
         - 0.5 * input * input;
}

double HarmonicControl::evaluateRefinedHalfShapedResidualSecondPrimitive(
    double input, double driveGain, double positiveShape,
    double negativeShape, HarmonicWaveshaper waveshaper) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto driven = gain * input;
    const auto root = std::sqrt(1.0 + driven * driven);
    const auto rationalSecondPrimitive = 0.5
        * (driven * root + std::asinh(driven))
        / (gain * gain * gain);
    const auto compactSecondPrimitive = halfShapedOddSecondPrimitive(
        driven, input >= 0.0 ? positiveShape : negativeShape, waveshaper)
        / (gain * gain * gain);
    const auto rationalShare = waveshaper == HarmonicWaveshaper::SmoothTanh
        ? 0.72 : (waveshaper == HarmonicWaveshaper::CubicSoftClip ? 0.36 : 0.0);
    return rationalShare * rationalSecondPrimitive
         + (1.0 - rationalShare) * compactSecondPrimitive
         - input * input * input / 6.0;
}

double HarmonicControl::evaluatePureHarmonicResidual(
    HarmonicSourceMode mode, double input, double driveGain) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto drivePosition = std::clamp(std::log2(gain) / 6.0, 0.0, 1.0);
    const auto amount = 0.06 + 0.44 * drivePosition;
    if (mode == HarmonicSourceMode::PureH2)
        return amount * input * input;
    if (mode == HarmonicSourceMode::PureH3)
        return amount * input * input * input;
    return 0.0;
}

double HarmonicControl::evaluatePureHarmonicResidualPrimitive(
    HarmonicSourceMode mode, double input, double driveGain) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto drivePosition = std::clamp(std::log2(gain) / 6.0, 0.0, 1.0);
    const auto amount = 0.06 + 0.44 * drivePosition;
    if (mode == HarmonicSourceMode::PureH2)
        return amount * input * input * input / 3.0;
    if (mode == HarmonicSourceMode::PureH3)
        return amount * input * input * input * input / 4.0;
    return 0.0;
}

double HarmonicControl::evaluatePureHarmonicResidualSecondPrimitive(
    HarmonicSourceMode mode, double input, double driveGain) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto drivePosition = std::clamp(std::log2(gain) / 6.0, 0.0, 1.0);
    const auto amount = 0.06 + 0.44 * drivePosition;
    const auto squared = input * input;
    if (mode == HarmonicSourceMode::PureH2)
        return amount * squared * squared / 12.0;
    if (mode == HarmonicSourceMode::PureH3)
        return amount * squared * squared * input / 20.0;
    return 0.0;
}

double HarmonicControl::evaluateBassFocusResidual(
    double input, double amount, double tone,
    double richness, double outputScale) noexcept
{
    return evaluateBassFocusPolynomial(
        makeBassFocusCoefficients(amount, tone, richness, outputScale),
        input, 0);
}

double HarmonicControl::evaluateBassFocusResidualPrimitive(
    double input, double amount, double tone,
    double richness, double outputScale) noexcept
{
    return evaluateBassFocusPolynomial(
        makeBassFocusCoefficients(amount, tone, richness, outputScale),
        input, 1);
}

double HarmonicControl::evaluateBassFocusResidualSecondPrimitive(
    double input, double amount, double tone,
    double richness, double outputScale) noexcept
{
    return evaluateBassFocusPolynomial(
        makeBassFocusCoefficients(amount, tone, richness, outputScale),
        input, 2);
}

double HarmonicControl::stableLogCosh(double value) noexcept
{
    const auto magnitude = std::abs(value);
    if (magnitude <= 20.0)
    {
        const auto halfSinh = std::sinh(0.5 * value);
        return std::log1p(2.0 * halfSinh * halfSinh);
    }
    return magnitude + std::log1p(std::exp(-2.0 * magnitude))
           - std::log(2.0);
}

double HarmonicControl::stableLogCoshDifference(double currentValue,
                                                double previousValue) noexcept
{
    if (currentValue == previousValue)
        return 0.0;
    if ((currentValue >= 0.0 && previousValue >= 0.0)
        || (currentValue <= 0.0 && previousValue <= 0.0))
    {
        const auto difference = currentValue - previousValue;
        if (std::abs(difference) <= 0.5)
        {
            const auto halfSinh = std::sinh(0.5 * difference);
            const auto relative = std::tanh(previousValue) * std::sinh(difference)
                                + 2.0 * halfSinh * halfSinh;
            return std::log1p(relative);
        }
        // 对于一个很长的同符号区间，相对cosh比率可以非常
        // 接近-1，其中log1p(relative)会放大
        // 抵消效应。该渐进行为在该区域是精确且条件良好的。
        const auto currentMagnitude = std::abs(currentValue);
        const auto previousMagnitude = std::abs(previousValue);
        return currentMagnitude - previousMagnitude
             + std::log1p(std::exp(-2.0 * currentMagnitude))
             - std::log1p(std::exp(-2.0 * previousMagnitude));
    }
    // 在零交叉点附近，log(cosh(.))本身通过上述稳
    // 定的log1p(2*sinh(z/2)^2)形式进行评
    // 估。相等幅度的相反点则恰好抵消，这符合偶对称性的要求。
    return stableLogCosh(currentValue) - stableLogCosh(previousValue);
}

double HarmonicControl::clippedTanhPrimitive(double argument) noexcept
{
    constexpr double clampMagnitude = 20.0;
    if (argument >= clampMagnitude)
    {
        return stableLogCosh(clampMagnitude)
             + std::tanh(clampMagnitude) * (argument - clampMagnitude);
    }
    if (argument <= -clampMagnitude)
    {
        return stableLogCosh(clampMagnitude)
             - std::tanh(clampMagnitude) * (argument + clampMagnitude);
    }
    return stableLogCosh(argument);
}

double HarmonicControl::clippedTanhPrimitiveDifference(
    double currentArgument, double previousArgument) noexcept
{
    constexpr double clampMagnitude = 20.0;
    const auto saturated = std::tanh(clampMagnitude);
    if (currentArgument == previousArgument)
        return 0.0;
    if (currentArgument < previousArgument)
        return -clippedTanhPrimitiveDifference(previousArgument, currentArgument);

    auto difference = 0.0;
    auto left = previousArgument;
    if (left < -clampMagnitude)
    {
        const auto right = std::min(currentArgument, -clampMagnitude);
        difference -= saturated * (right - left);
        left = right;
    }
    if (left < currentArgument && left < clampMagnitude)
    {
        const auto right = std::min(currentArgument, clampMagnitude);
        // 在未饱和区间内不可能发生溢出。使用直接的
        // log-cosh差值可以避免在增益较小时，当相邻
        // x值仅相差注册的epsilon时，减去较大的x域
        // 原生函数。
        difference += stableLogCoshDifference(right, left);
        left = right;
    }
    if (left < currentArgument)
        difference += saturated * (currentArgument - left);
    return difference;
}

double HarmonicControl::evaluateLegacyNormalisedTanh(double input,
                                                     double driveGain) noexcept
{
    return normalisedTanh(input, driveGain);
}

double HarmonicControl::evaluateNormalisedTanhResidualPrimitive(
    double input, double driveGain) noexcept
{
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto biasValue = std::tanh(tanhBias);
    const auto linearNormalisation = 1.0 - biasValue * biasValue;
    const auto argument = gain * input + tanhBias;

    // 任意一个积分常数在每一个分差中都会抵消。保持表达
    // 式在z域中，使从N(x)和dx = dz/g中得
    // 到的两个增益因子更加明确且易于审计。
    const auto nonlinearPrimitive =
        (clippedTanhPrimitive(argument) - biasValue * argument)
        / (gain * gain * linearNormalisation);
    return nonlinearPrimitive - 0.5 * input * input;
}

double HarmonicControl::evaluateFirstOrderAdaaResidual(
    double currentInput, double previousInput, double driveGain) noexcept
{
    if (! std::isfinite(currentInput) || ! std::isfinite(previousInput))
        return 0.0;

    const auto difference = currentInput - previousInput;
    const auto threshold = 1.0e-7
        * std::max({ 1.0, std::abs(currentInput), std::abs(previousInput) });
    if (std::abs(difference) <= threshold)
        return normalisedTanhResidual(0.5 * (currentInput + previousInput),
                                      driveGain);

    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto biasValue = std::tanh(tanhBias);
    const auto linearNormalisation = 1.0 - biasValue * biasValue;
    const auto currentArgument = gain * currentInput + tanhBias;
    const auto previousArgument = gain * previousInput + tanhBias;
    const auto primitiveDifference = clippedTanhPrimitiveDifference(
        currentArgument, previousArgument);
    // 代数上这表示[Q(x_n)-Q(x_p)]/(
    // x_n-x_p)，但直接计算微小差异。这可以防止当Q
    // 本身为O(1/g^2)而残差积分非常小时发生灾难性损失。
    const auto residual =
        (primitiveDifference / (gain * difference) - biasValue)
        / (gain * linearNormalisation)
        - 0.5 * (currentInput + previousInput);
    return std::isfinite(residual)
        ? residual
        : normalisedTanhResidual(0.5 * (currentInput + previousInput), driveGain);
}

double HarmonicControl::processNormalisedTanhResidual(ChannelState& state,
                                                      double input,
                                                      double driveGain) const noexcept
{
    const auto traditional = normalisedTanhResidual(input, driveGain);
    const auto residualAt = [driveGain] (double value) noexcept
    {
        return normalisedTanhResidual(value, driveGain);
    };
    const auto primitiveAt = [driveGain] (double value) noexcept
    {
        return evaluateNormalisedTanhResidualPrimitive(value, driveGain);
    };
    const auto antialiased = ResidualAdaaCore::evaluate(
        input, state.previousAdaaInput, state.olderAdaaInput,
        state.adaaHistoryCount, residualAt, primitiveAt);
    state.olderAdaaInput = state.previousAdaaInput;
    state.previousAdaaInput = input;
    state.previousAdaaDriveGain = driveGain;
    state.adaaHistoryCount = static_cast<std::uint8_t>(
        std::min<int>(2, static_cast<int>(state.adaaHistoryCount) + 1));

    if (parameters.antialiasCandidate == HarmonicAntialiasCandidate::ADAA1)
        return antialiased;
    return traditional + state.extendedAdaaAmount
                       * (antialiased - traditional);
}

double HarmonicControl::processPureHarmonicResidual(
    ChannelState& state, double input, double driveGain) const noexcept
{
    const auto mode = parameters.sourceMode;
    const auto residualAt = [mode, driveGain] (double value) noexcept
    {
        return evaluatePureHarmonicResidual(mode, value, driveGain);
    };
    const auto primitiveAt = [mode, driveGain] (double value) noexcept
    {
        return evaluatePureHarmonicResidualPrimitive(mode, value, driveGain);
    };
    const auto secondPrimitiveAt = [mode, driveGain] (double value) noexcept
    {
        return evaluatePureHarmonicResidualSecondPrimitive(
            mode, value, driveGain);
    };

    const auto previous = state.previousAdaaInput;
    const auto older = state.olderAdaaInput;
    const auto historyCount = state.adaaHistoryCount;
    const auto traditional = residualAt(input);
    const auto adaa1 = ResidualAdaaCore::evaluate(
        input, previous, older, historyCount, residualAt, primitiveAt);
    const auto adaa2Full = parameters.antialiasCandidate
                == HarmonicAntialiasCandidate::ADAA1
            && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1
        ? ResidualAdaa2Core::evaluate(
            input, previous, older, historyCount,
            residualAt, primitiveAt, secondPrimitiveAt)
        : 0.0;

    state.olderAdaaInput = previous;
    state.previousAdaaInput = input;
    state.previousAdaaDriveGain = driveGain;
    state.adaaHistoryCount = static_cast<std::uint8_t>(
        std::min<int>(2, static_cast<int>(historyCount) + 1));

    auto residual = traditional;
    if (parameters.antialiasCandidate == HarmonicAntialiasCandidate::ADAA1)
        residual = parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1
            ? adaa2Full - previous : adaa1;

    if (mode == HarmonicSourceMode::PureH2)
    {
        const auto dcPole = std::exp(-2.0 * pi * 5.0 / currentSampleRate);
        const auto dcBlocked = residual - state.residualDcInput
                             + dcPole * state.residualDcOutput;
        state.residualDcInput = residual;
        state.residualDcOutput = dcBlocked;
        residual = dcBlocked;
    }
    return std::isfinite(residual) ? residual : 0.0;
}

double HarmonicControl::processBassFocusSample(
    ChannelState& state, double cleanInput,
    double generatorInput) const noexcept
{
    auto generatorLow = generatorInput;
    auto cleanLow = cleanInput;
    for (std::size_t stage = 0; stage < 2; ++stage)
    {
        state.bassFocusGeneratorLow[stage] += state.bassFocusAlpha
            * (generatorLow - state.bassFocusGeneratorLow[stage]);
        generatorLow = state.bassFocusGeneratorLow[stage];
        state.bassFocusCleanLow[stage] += state.bassFocusAlpha
            * (cleanLow - state.bassFocusCleanLow[stage]);
        cleanLow = state.bassFocusCleanLow[stage];
    }

    const auto magnitude = std::abs(generatorLow);
    state.bassFocusEnvelope = std::max(
        magnitude,
        bassFocusEnvelopeReleaseCoefficient * state.bassFocusEnvelope);
    const auto envelope = std::max(0.002, state.bassFocusEnvelope);
    const auto gate = std::clamp(
        (state.bassFocusEnvelope - 0.001) / 0.015, 0.0, 1.0);
    // Sustain 控制 *drive law* 是
    // 否跟随输入电平，而不是生成的谐波是否具有几乎固定
    // 的绝对电平。振荡器本身始终是峰值归一化的，其输出
    // 始终由跟踪的包络线进行恢复。自然尺度的驱动量与该
    // 包络线成比例，因此安静的音符更清晰，响亮的音符则
    // 更丰富；Max 直接使用请求的驱动量，保持相对频
    // 谱，同时整个生成的成分仍跟随音符电平。
    const auto sustain = std::clamp(state.bassFocusSustain, 0.0, 1.0);
    const auto normalised = std::clamp(
        generatorLow / envelope, -1.0, 1.0);
    const auto oddNaturalDriveTracking = std::clamp(
        state.bassFocusEnvelope / 0.35, 0.0, 1.0);
    const auto evenWeight = 0.5
        * (std::clamp(state.bassFocusTone, -1.0, 1.0) + 1.0);
    // 测量的公共偶数端点在安静的音符上保留了有用的温暖
    // ，而公共奇数端点是强依赖于电平的透明增强器。将这
    // 些公共行为与音调连续混合。
    const auto naturalDriveTracking = evenWeight
        + (1.0 - evenWeight) * oddNaturalDriveTracking;
    const auto effectiveDrive = state.bassFocusDrive
        * ((1.0 - sustain) * naturalDriveTracking + sustain);
    const auto outputScale = envelope * gate;
    const auto richness = effectiveDrive * effectiveDrive;

    // 每个采样点构建一次多项式。之前的实现为D0、P1
    // 和D1分别独立地重建相同的九个系数，尽管只有单一
    // 的抗混叠路径可以被听到。
    const auto coefficients = makeBassFocusCoefficients(
        effectiveDrive, state.bassFocusTone, richness, outputScale);
    const auto residualAt = [&coefficients](double value) noexcept
    {
        return evaluateBassFocusPolynomial(coefficients, value, 0);
    };
    const auto primitiveAt = [&coefficients](double value) noexcept
    {
        return evaluateBassFocusPolynomial(coefficients, value, 1);
    };
    const auto secondPrimitiveAt = [&coefficients](double value) noexcept
    {
        return evaluateBassFocusPolynomial(coefficients, value, 2);
    };

    const auto previous = state.bassFocusPrevious;
    const auto older = state.bassFocusOlder;
    const auto historyCount = state.bassFocusHistoryCount;
    const auto antialiased = parameters.antialiasCandidate
        == HarmonicAntialiasCandidate::ADAA1;
    const auto adaa2 = antialiased
        && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1;
    const auto generated = !antialiased
        ? residualAt(normalised)
        : (adaa2
            ? ResidualAdaa2Core::evaluate(
                normalised, previous, older, historyCount,
                residualAt, primitiveAt, secondPrimitiveAt) - previous
            : ResidualAdaaCore::evaluate(
                normalised, previous, older, historyCount,
                residualAt, primitiveAt));
    state.bassFocusOlder = previous;
    state.bassFocusPrevious = normalised;
    state.bassFocusHistoryCount = static_cast<std::uint8_t>(
        std::min<int>(2, static_cast<int>(historyCount) + 1));

    const auto dcBlocked = generated - state.bassFocusDcInput
                         + bassFocusDcPole * state.bassFocusDcOutput;
    state.bassFocusDcInput = generated;
    state.bassFocusDcOutput = dcBlocked;

    auto bandwidthBounded = dcBlocked;
    for (auto& stage : state.bassFocusWetLow)
    {
        stage += state.bassFocusWetAlpha * (bandwidthBounded - stage);
        bandwidthBounded = stage;
    }
    const auto compensated = processShapingCompensation(
        state, bandwidthBounded);
    const auto pathResidual = state.residualMix
        * state.bassFocusWetGain * compensated;
    const auto clean = parameters.bassFocusSplitMode
        ? state.bassFocusDryGain * cleanLow
            + state.bassFocusTopGain * (cleanInput - cleanLow)
        : state.bassFocusDryGain * cleanInput;
    const auto alignedClean = adaa2 ? state.previousBassFocusClean : clean;
    state.previousBassFocusClean = clean;
    state.lastNonlinearResidual = applyAdaa2Alignment(
        state, pathResidual, adaa2, true);
    const auto rawOutput = processShapingPost(
        state, alignedClean + pathResidual);
    const auto output = applyAdaa2Alignment(
        state, rawOutput, adaa2, false);
    return std::isfinite(output) ? output : 0.0;
}

double HarmonicControl::processWaveshaperResidual(ChannelState& state,
                                                  double input,
                                                  double driveGain) const noexcept
{
    if (parameters.transferProfile == HarmonicTransferProfile::Legacy
        && parameters.waveshaper == HarmonicWaveshaper::SmoothTanh)
        return processNormalisedTanhResidual(state, input, driveGain);

    const auto legacy = parameters.transferProfile
        == HarmonicTransferProfile::Legacy;
    const auto refined = !legacy
        && parameters.saturationProfile == HarmonicSaturationProfile::OpenRefined;
    const auto shapeNeutral = state.positiveShape == 0.5
        && state.negativeShape == 0.5;
    const auto traditional = legacy
        ? evaluateLegacyWaveshaper(input, driveGain, parameters.waveshaper)
            - input
        : (refined
            ? evaluateRefinedHalfShapedWaveshaper(
                input, driveGain, state.positiveShape, state.negativeShape,
                parameters.waveshaper)
            : (shapeNeutral
            ? evaluateWaveshaper(input, driveGain, parameters.waveshaper)
            : evaluateHalfShapedWaveshaper(
                input, driveGain, state.positiveShape, state.negativeShape,
                parameters.waveshaper, false))) - input;
    // 共享的D0核心接收一个当前的、已平滑的曲线快照，
    // 适用于所有三个节点。这与RMS Color和
    // Smart Limit所使用的参数时间合同相同。
    const auto residualAt = [this, legacy, refined, driveGain, &state](
                                double value) noexcept
    {
        if (refined)
            return evaluateRefinedHalfShapedWaveshaper(
                value, driveGain, state.positiveShape, state.negativeShape,
                parameters.waveshaper) - value;
        return evaluateHalfShapedWaveshaper(
            value, driveGain, state.positiveShape, state.negativeShape,
            parameters.waveshaper, legacy) - value;
    };
    const auto primitiveAt = [this, legacy, refined, driveGain, &state](
                                 double value) noexcept
    {
        if (refined)
            return evaluateRefinedHalfShapedResidualPrimitive(
                value, driveGain, state.positiveShape, state.negativeShape,
                parameters.waveshaper);
        return evaluateHalfShapedResidualPrimitive(
            value, driveGain, state.positiveShape, state.negativeShape,
            parameters.waveshaper, legacy);
    };
    const auto secondPrimitiveAt = [this, legacy, refined, driveGain, &state](
                                       double value) noexcept
    {
        if (refined)
            return evaluateRefinedHalfShapedResidualSecondPrimitive(
                value, driveGain, state.positiveShape, state.negativeShape,
                parameters.waveshaper);
        return evaluateHalfShapedResidualSecondPrimitive(
            value, driveGain, state.positiveShape, state.negativeShape,
            parameters.waveshaper, legacy);
    };
    const auto previous = state.previousAdaaInput;
    const auto older = state.olderAdaaInput;
    const auto historyCount = state.adaaHistoryCount;
    const auto residual = ResidualAdaaCore::evaluate(
        input, previous, older, historyCount, residualAt, primitiveAt);
    const auto adaa2Full = !legacy
            && parameters.antialiasCandidate == HarmonicAntialiasCandidate::ADAA1
            && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1
        ? ResidualAdaa2Core::evaluate(
            input, previous, older, historyCount,
            residualAt, primitiveAt, secondPrimitiveAt)
        : 0.0;
    state.olderAdaaInput = state.previousAdaaInput;
    state.previousAdaaInput = input;
    state.previousAdaaDriveGain = driveGain;
    state.previousAdaaPositiveShape = state.positiveShape;
    state.previousAdaaNegativeShape = state.negativeShape;
    state.adaaHistoryCount = static_cast<std::uint8_t>(
        std::min<int>(2, static_cast<int>(state.adaaHistoryCount) + 1));
    auto selectedReference = input;
    auto selectedResidual = residual;
    if (parameters.antialiasCandidate != HarmonicAntialiasCandidate::ADAA1)
        selectedResidual = traditional;
    else if (!legacy
             && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1)
    {
        selectedReference = previous;
        selectedResidual = adaa2Full - previous;
    }
    const auto detailed = applyHardDetailPreservation(
        state, selectedReference, selectedReference + selectedResidual);
    return detailed - selectedReference;
}

double HarmonicControl::applyAdaa2Alignment(
    ChannelState& state, double value, bool alreadyDelayedOne,
    bool residualPath) const noexcept
{
    if (parameters.antialiasCandidate != HarmonicAntialiasCandidate::ADAA1
        || parameters.adaaQuality != ResidualAdaaQuality::Adaa2D1)
        return value;

    const auto total = std::clamp<std::size_t>(
        parameters.adaa2AlignmentSamples, 1, 16);
    const auto delay = alreadyDelayedOne ? total - 1 : total;
    if (delay == 0)
        return value;

    auto& buffer = residualPath
        ? state.adaa2ResidualDelay : state.adaa2OutputDelay;
    auto& write = residualPath
        ? state.adaa2ResidualWrite : state.adaa2OutputWrite;
    const auto read = (write + buffer.size() - delay) % buffer.size();
    const auto output = buffer[read];
    buffer[write] = std::isfinite(value) ? value : 0.0;
    write = (write + 1) % buffer.size();
    return output;
}

HarmonicControl::BiquadCoefficients HarmonicControl::makeShapingFilter(
    std::size_t band, HarmonicShapingFilter type, double frequencyHz,
    double gainDb, double sampleRate) noexcept
{
    if (!std::isfinite(gainDb) || std::abs(gainDb) <= 1.0e-12)
        return {};

    const auto safeRate = std::max(1.0, sampleRate);
    const auto frequency = std::clamp(
        frequencyHz, 10.0, 0.45 * safeRate);
    const auto gain = std::clamp(gainDb, -12.0, 12.0);
    const auto amplitude = std::pow(10.0, gain / 40.0);
    const auto omega = 2.0 * pi * frequency / safeRate;
    const auto cosine = std::cos(omega);
    const auto sine = std::sin(omega);

    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;

    const auto shelf = type == HarmonicShapingFilter::Shelf
        && (band == 0 || band == 2);
    if (shelf)
    {
        // RBJ S=1 声纳。零点在有限的 +/-12 dB
        // 范围内保持最小相位，因此下面的显式系数逆运算是稳定的。
        const auto alpha = sine / std::sqrt(2.0);
        const auto beta = 2.0 * std::sqrt(amplitude) * alpha;
        if (band == 0)
        {
            b0 = amplitude * ((amplitude + 1.0)
                - (amplitude - 1.0) * cosine + beta);
            b1 = 2.0 * amplitude * ((amplitude - 1.0)
                - (amplitude + 1.0) * cosine);
            b2 = amplitude * ((amplitude + 1.0)
                - (amplitude - 1.0) * cosine - beta);
            a0 = (amplitude + 1.0)
                + (amplitude - 1.0) * cosine + beta;
            a1 = -2.0 * ((amplitude - 1.0)
                + (amplitude + 1.0) * cosine);
            a2 = (amplitude + 1.0)
                + (amplitude - 1.0) * cosine - beta;
        }
        else
        {
            b0 = amplitude * ((amplitude + 1.0)
                + (amplitude - 1.0) * cosine + beta);
            b1 = -2.0 * amplitude * ((amplitude - 1.0)
                + (amplitude + 1.0) * cosine);
            b2 = amplitude * ((amplitude + 1.0)
                + (amplitude - 1.0) * cosine - beta);
            a0 = (amplitude + 1.0)
                - (amplitude - 1.0) * cosine + beta;
            a1 = 2.0 * ((amplitude - 1.0)
                - (amplitude + 1.0) * cosine);
            a2 = (amplitude + 1.0)
                - (amplitude - 1.0) * cosine - beta;
        }
    }
    else
    {
        const auto q = band == 1
            ? (type == HarmonicShapingFilter::Shelf ? 0.45
                : (type == HarmonicShapingFilter::BroadBell ? 2.0 : 0.90))
            : (type == HarmonicShapingFilter::BroadBell ? 0.45 : 0.90);
        const auto alpha = sine / (2.0 * q);
        b0 = 1.0 + alpha * amplitude;
        b1 = -2.0 * cosine;
        b2 = 1.0 - alpha * amplitude;
        a0 = 1.0 + alpha / amplitude;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha / amplitude;
    }

    if (!std::isfinite(a0) || std::abs(a0) <= 1.0e-15)
        return {};
    BiquadCoefficients result {
        b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0
    };
    if (!std::isfinite(result.b0) || !std::isfinite(result.b1)
        || !std::isfinite(result.b2) || !std::isfinite(result.a1)
        || !std::isfinite(result.a2))
        return {};
    return result;
}

HarmonicControl::BiquadCoefficients HarmonicControl::inverseBiquad(
    const BiquadCoefficients& coefficients) noexcept
{
    if (!std::isfinite(coefficients.b0)
        || std::abs(coefficients.b0) <= 1.0e-12)
        return {};
    const auto inverseB0 = 1.0 / coefficients.b0;
    return {
        inverseB0,
        coefficients.a1 * inverseB0,
        coefficients.a2 * inverseB0,
        coefficients.b1 * inverseB0,
        coefficients.b2 * inverseB0
    };
}

void HarmonicControl::advanceBiquad(BiquadCoefficients& current,
                                    const BiquadCoefficients& target,
                                    double coefficient) noexcept
{
    current.b0 = advance(current.b0, target.b0, coefficient);
    current.b1 = advance(current.b1, target.b1, coefficient);
    current.b2 = advance(current.b2, target.b2, coefficient);
    current.a1 = advance(current.a1, target.a1, coefficient);
    current.a2 = advance(current.a2, target.a2, coefficient);
}

double HarmonicControl::processBiquad(
    BiquadState& state, double input,
    const BiquadCoefficients& coefficients) noexcept
{
    const auto output = coefficients.b0 * input
        + coefficients.b1 * state.x1 + coefficients.b2 * state.x2
        - coefficients.a1 * state.y1 - coefficients.a2 * state.y2;
    state.x2 = state.x1;
    state.x1 = input;
    state.y2 = state.y1;
    state.y1 = std::isfinite(output) ? output : 0.0;
    if (!std::isfinite(output))
    {
        state.reset();
        return 0.0;
    }
    return output;
}

double HarmonicControl::processDefuzzConditioner(ChannelState& state,
                                                  double input) const noexcept
{
    if (parameters.defuzzFilterMode == HarmonicDefuzzFilterMode::HighShelf)
    {
        const auto filtered = processBiquad(
            state.defuzzHighShelfState, input, state.defuzzHighShelf);
        return input + std::clamp(state.defuzz, 0.0, 1.0)
            * (filtered - input);
    }

    return filteredBlend(state.inputFilter, input, state.cutoffAlpha,
                         state.slopeStages, state.defuzz);
}

double HarmonicControl::processShapingPre(ChannelState& state,
                                          double input) const noexcept
{
    auto output = input;
    for (std::size_t band = 0; band < numShapingBands; ++band)
        output = processBiquad(state.shapingPreState[band], output,
                               state.shapingPre[band]);
    return output;
}

double HarmonicControl::processShapingCompensation(
    ChannelState& state, double residual) const noexcept
{
    auto output = residual;
    // 将级联顺序反转。静态LTI阶段是可交换的，但系数
    // 被平滑时，反转顺序仍保持为标准拓扑。
    //
    for (std::size_t band = numShapingBands; band-- > 0;)
        output = processBiquad(state.shapingCompensationState[band], output,
                               state.shapingCompensation[band]);
    return output;
}

double HarmonicControl::processShapingPost(ChannelState& state,
                                           double input) const noexcept
{
    auto output = input;
    for (std::size_t band = 0; band < numShapingBands; ++band)
        output = processBiquad(state.shapingPostState[band], output,
                               state.shapingPost[band]);
    return output;
}

double HarmonicControl::beginPairedShapingSample(
    std::size_t channel, double input) noexcept
{
    if (channel >= channels.size())
        return std::isfinite(input) ? input : 0.0;

    auto& state = channels[channel];
    advanceSmoothers(state);
    const auto x = std::isfinite(input)
        ? std::clamp(input, -1.0e6, 1.0e6) : 0.0;
    const auto output = processShapingPre(state, x);
    return std::isfinite(output) ? output : 0.0;
}

double HarmonicControl::compensatePairedShapingResidualSample(
    std::size_t channel, double residual) noexcept
{
    if (channel >= channels.size())
        return 0.0;

    auto& state = channels[channel];
    const auto x = std::isfinite(residual)
        ? std::clamp(residual, -1.0e6, 1.0e6) : 0.0;
    const auto compensated = processShapingCompensation(state, x);
    state.lastNonlinearResidual = state.residualMix * compensated;
    if (! std::isfinite(state.lastNonlinearResidual))
    {
        state.lastNonlinearResidual = 0.0;
        for (auto& filter : state.shapingCompensationState)
            filter.reset();
    }
    return state.lastNonlinearResidual;
}

void HarmonicControl::applyPairedShapingSpread(
    double* frame, std::size_t numChannels) noexcept
{
    if (frame == nullptr)
        return;

    std::array<double*, 2> pointers {};
    const auto count = std::min<std::size_t>(
        { numChannels, channels.size(), pointers.size() });
    for (std::size_t channel = 0; channel < count; ++channel)
        pointers[channel] = frame + channel;
    applyStereoSpread(pointers.data(), count, 0, true);
}

double HarmonicControl::finishPairedShapingSample(
    std::size_t channel, double input) noexcept
{
    if (channel >= channels.size())
        return std::isfinite(input) ? input : 0.0;

    auto& state = channels[channel];
    const auto x = std::isfinite(input)
        ? std::clamp(input, -1.0e6, 1.0e6) : 0.0;
    const auto output = processShapingPost(state, x);
    return std::isfinite(output) ? output : 0.0;
}

double HarmonicControl::runLowpass(FilterStages& state,
                                   double input,
                                   double alpha,
                                   double slopeStages) noexcept
{
    const auto safeAlpha = std::clamp(alpha, 0.0, 1.0);
    std::array<double, maxFilterStages> outputs {};
    auto stageInput = input;

    for (std::size_t stage = 0; stage < maxFilterStages; ++stage)
    {
        state[stage] += safeAlpha * (stageInput - state[stage]);
        stageInput = state[stage];
        outputs[stage] = stageInput;
    }

    const auto stages = std::clamp(slopeStages, 1.0, static_cast<double>(maxFilterStages));
    const auto lower = static_cast<std::size_t>(std::floor(stages));
    if (lower >= maxFilterStages)
        return outputs.back();

    const auto fraction = stages - static_cast<double>(lower);
    const auto lowerOutput = outputs[lower - 1];
    const auto upperOutput = outputs[lower];
    return lowerOutput + fraction * (upperOutput - lowerOutput);
}

double HarmonicControl::filteredBlend(FilterStages& state,
                                      double input,
                                      double alpha,
                                      double slopeStages,
                                      double amount) noexcept
{
    const auto filtered = runLowpass(state, input, alpha, slopeStages);
    const auto blend = std::clamp(amount, 0.0, 1.0);
    return input + blend * (filtered - input);
}

double HarmonicControl::chebyshevResidual(int order, double input) noexcept
{
    const auto x = std::clamp(input, -1.0, 1.0);
    if (order < 2)
        return 0.0;

    double previous = 1.0;
    double current = x;
    for (int index = 2; index <= order; ++index)
    {
        const auto next = 2.0 * x * current - previous;
        previous = current;
        current = next;
    }

    // 移除原点处的值和斜率。因此该分支在x=0处的直流
    // 分量为零，无法改变小信号线性响应。
    double originPrevious = 1.0;
    double originCurrent = 0.0;
    double originDerivativePrevious = 0.0;
    double originDerivativeCurrent = 1.0;
    for (int index = 2; index <= order; ++index)
    {
        const auto next = -originPrevious;
        const auto derivativeNext = 2.0 * originCurrent - originDerivativePrevious;
        originPrevious = originCurrent;
        originCurrent = next;
        originDerivativePrevious = originDerivativeCurrent;
        originDerivativeCurrent = derivativeNext;
    }
    return current - originCurrent - originDerivativeCurrent * x;
}

double HarmonicControl::processRound3Candidate(ChannelState& state,
                                               double input) const noexcept
{
    constexpr std::array<double, numIdentifiedOrders> coefficients {
        -0.080, -0.060, 0.025, 0.015, -0.008, -0.004, 0.002, 0.001
    };

    const auto driveAmount = std::clamp((state.driveGain - 1.0) / 15.0, 0.0, 1.0);
    const auto attackSeconds = std::max(0.0001, parameters.stateAttackMs * 0.001);
    const auto releaseSeconds = std::max(0.001, parameters.stateReleaseMs * 0.001);
    const auto attack = std::exp(-1.0 / (attackSeconds * currentSampleRate));
    const auto release = std::exp(-1.0 / (releaseSeconds * currentSampleRate));
    const auto power = input * input;
    const auto detectorCoefficient = power > state.detectorSquared ? attack : release;
    state.detectorSquared = detectorCoefficient * state.detectorSquared
                          + (1.0 - detectorCoefficient) * power;
    const auto stateAmount = std::clamp(std::sqrt(std::max(0.0, state.detectorSquared))
                                        * state.driveGain, 0.0, 1.0);

    auto sharedInput = input;
    if (parameters.round3Candidate == HarmonicRound3Candidate::SharedInput)
    {
        sharedInput = filteredBlend(state.identifiedInputFilters[0], input,
                                    state.cutoffAlpha, state.slopeStages, state.defuzz);
    }

    double residual = 0.0;
    for (std::size_t index = 0; index < numIdentifiedOrders; ++index)
    {
        auto branchInput = sharedInput;
        if (parameters.round3Candidate == HarmonicRound3Candidate::PerOrder
            || parameters.round3Candidate == HarmonicRound3Candidate::Stateful)
        {
            branchInput = filteredBlend(state.identifiedInputFilters[index], input,
                                        state.identifiedCutoffAlpha[index],
                                        state.slopeStages, state.defuzz);
        }

        auto branch = coefficients[index] * driveAmount
                    * chebyshevResidual(static_cast<int>(index) + 2, branchInput);
        if (parameters.round3Candidate == HarmonicRound3Candidate::Stateful)
        {
            const auto signedState = 2.0 * stateAmount - 1.0;
            branch *= std::max(0.0, 1.0 + parameters.stateDepth * signedState);
        }
        if (parameters.round3Candidate == HarmonicRound3Candidate::PostOrder)
        {
            branch = filteredBlend(state.identifiedOutputFilters[index], branch,
                                   state.identifiedCutoffAlpha[index],
                                   state.slopeStages, state.defuzz);
        }
        residual += branch;
    }

    const auto dcPole = std::exp(-2.0 * pi * 5.0 / currentSampleRate);
    const auto dcBlocked = residual - state.residualDcInput
                         + dcPole * state.residualDcOutput;
    state.residualDcInput = residual;
    state.residualDcOutput = dcBlocked;
    return std::isfinite(dcBlocked) ? dcBlocked : 0.0;
}

double HarmonicControl::processConditionedNoiseAwareM1Residual(
    ChannelState& state,
    double conditionedInput) const noexcept
{
    constexpr std::array<double, numIdentifiedOrders> coefficients {
        -0.080, -0.060, 0.025, 0.015, -0.008, -0.004, 0.002, 0.001
    };

    const auto driveAmount = std::clamp((state.driveGain - 1.0) / 15.0,
                                        0.0, 1.0);
    double residual = 0.0;
    for (std::size_t index = 0; index < numIdentifiedOrders; ++index)
    {
        residual += coefficients[index] * driveAmount
                  * chebyshevResidual(static_cast<int>(index) + 2,
                                      conditionedInput);
    }

    const auto dcPole = std::exp(-2.0 * pi * 5.0 / currentSampleRate);
    const auto dcBlocked = residual - state.residualDcInput
                         + dcPole * state.residualDcOutput;
    state.residualDcInput = residual;
    state.residualDcOutput = dcBlocked;
    state.lastNonlinearResidual = state.residualMix * dcBlocked;
    return std::isfinite(state.lastNonlinearResidual)
        ? state.lastNonlinearResidual : 0.0;
}

double HarmonicControl::processNoiseAwareM1(std::size_t channel,
                                            ChannelState& state,
                                            double input,
                                            double shapedInput) const noexcept
{
    (void) channel;
    const auto conditioned = noiseAwareKernel.process(
        state.noiseAware, shapedInput);
    auto residual = processConditionedNoiseAwareM1Residual(
        state, conditioned.conditionedInput);
    residual = processShapingCompensation(state, residual);
    state.lastNonlinearResidual = std::isfinite(residual) ? residual : 0.0;

    const auto delay = noiseAwareKernel.getDelaySamples();
    auto clean = input;
    if (delay > 0 && delay < state.noiseAwareRawCleanHistory.size())
    {
        const auto read = (state.noiseAwareRawCleanWrite
                         + state.noiseAwareRawCleanHistory.size() - delay)
                        % state.noiseAwareRawCleanHistory.size();
        clean = state.noiseAwareRawCleanHistory[read];
    }
    state.noiseAwareRawCleanHistory[state.noiseAwareRawCleanWrite] = input;
    state.noiseAwareRawCleanWrite = (state.noiseAwareRawCleanWrite + 1)
                                  % state.noiseAwareRawCleanHistory.size();

    const auto output = processShapingPost(
        state, clean + state.lastNonlinearResidual);
    return std::isfinite(output) ? output : 0.0;
}

double HarmonicControl::applyHardDetailPreservation(
    ChannelState& state, double reference,
    double terminalOutput) const noexcept
{
    if (parameters.waveshaper != HarmonicWaveshaper::HardClip
        || !std::isfinite(reference) || !std::isfinite(terminalOutput))
        return terminalOutput;

    auto detail = hardDetailB0 * reference
        + hardDetailB1 * state.hardDetailFilterX1
        + hardDetailB2 * state.hardDetailFilterX2
        - hardDetailA1 * state.hardDetailFilterY1
        - hardDetailA2 * state.hardDetailFilterY2;
    if (!std::isfinite(detail))
        detail = 0.0;
    state.hardDetailFilterX2 = state.hardDetailFilterX1;
    state.hardDetailFilterX1 = reference;
    state.hardDetailFilterY2 = state.hardDetailFilterY1;
    state.hardDetailFilterY1 = detail;
    state.hardDetailEnvelope = std::max(
        std::abs(detail),
        hardDetailEnvelopeReleaseCoefficient * state.hardDetailEnvelope);
    if (!std::isfinite(state.hardDetailEnvelope))
        state.hardDetailEnvelope = 0.0;

    auto highObservation = reference;
    for (auto& stage : state.hardDetailHighpassLowpass)
    {
        const auto integrator = hardDetailGateFilterAlpha
            * (highObservation - stage);
        const auto low = integrator + stage;
        stage = low + integrator;
        highObservation -= low;
    }
    auto lowObservation = reference;
    for (auto& stage : state.hardDetailLowpassCascade)
    {
        const auto integrator = hardDetailGateFilterAlpha
            * (lowObservation - stage);
        const auto low = integrator + stage;
        stage = low + integrator;
        lowObservation = low;
    }
    state.hardDetailHighEnergy += hardDetailGateEnvelopeAlpha
        * (highObservation * highObservation - state.hardDetailHighEnergy);
    state.hardDetailLowEnergy += hardDetailGateEnvelopeAlpha
        * (lowObservation * lowObservation - state.hardDetailLowEnergy);
    state.hardDetailHighEnergy = std::max(0.0, state.hardDetailHighEnergy);
    state.hardDetailLowEnergy = std::max(0.0, state.hardDetailLowEnergy);

    // 在选择Hard Detail时，即使公开量为零，
    // 也应保持分析状态的温暖。因此，开启Detail只
    // 会显示平滑的分配量，而不会显示冷滤波启动的瞬态。
    if (state.hardDetailPreservation <= 0.0)
        return terminalOutput;

    const auto ratio = std::sqrt(state.hardDetailHighEnergy)
        / std::max(std::sqrt(state.hardDetailLowEnergy), 1.0e-15);
    auto programmeGate = 0.0;
    if (ratio > hardDetailRatioMinimum && ratio < hardDetailRatioMaximum)
    {
        const auto lower = std::clamp(
            (ratio - hardDetailRatioMinimum)
                / hardDetailRatioLowerTransition,
            0.0, 1.0);
        const auto upper = std::clamp(
            (hardDetailRatioMaximum - ratio)
                / hardDetailRatioUpperTransition,
            0.0, 1.0);
        programmeGate = lower * lower * (3.0 - 2.0 * lower)
            * upper * upper * (3.0 - 2.0 * upper);
    }

    const auto loss = std::abs(terminalOutput - reference);
    if (loss <= 1.0e-15 || programmeGate <= 0.0)
        return terminalOutput;
    const auto amount = std::clamp(
        state.hardDetailPreservation * programmeGate, 0.0, 1.0);
    auto activity = std::clamp(
        loss / std::max(hardDetailActivationRangeFraction, 1.0e-15),
        0.0, 1.0);
    activity = activity * activity * (3.0 - 2.0 * activity);
    const auto requestedEnvelope = amount * state.hardDetailEnvelope;
    if (requestedEnvelope <= 1.0e-15 || activity <= 0.0)
        return terminalOutput;

    const auto headroom = std::min(
        requestedEnvelope, hardDetailMaximumHeadroomFraction);
    const auto protectedDetail = amount * detail
        * (headroom / requestedEnvelope);
    const auto terminalMagnitude = std::abs(terminalOutput);
    const auto carrierMagnitude = std::max(
        0.0, terminalMagnitude - activity * headroom);
    const auto carrier = std::copysign(
        carrierMagnitude,
        terminalMagnitude > 1.0e-15 ? terminalOutput : reference);
    auto candidate = carrier + activity * protectedDetail;
    candidate = std::clamp(
        candidate, -terminalMagnitude, terminalMagnitude);
    return std::isfinite(candidate) ? candidate : terminalOutput;
}

double HarmonicControl::processConditionedNoiseAwareM1ResidualInternal(
    std::size_t channel,
    double input) noexcept
{
    if (channel >= channels.size())
        return 0.0;

    auto& state = channels[channel];
    advanceSmoothers(state);
    advanceExtendedAdaaRamp(state);
    const auto x = std::isfinite(input)
        ? std::clamp(input, -1.0e6, 1.0e6) : 0.0;
    return processConditionedNoiseAwareM1Residual(state, x);
}

double HarmonicControl::
    processConditionedNoiseAwareM1ExtendedP1D0ResidualInternal(
        std::size_t channel, double input) noexcept
{
    if (channel >= channels.size())
        return 0.0;

    auto& state = channels[channel];
    if (!std::isfinite(input))
    {
        KelvinM1PolynomialAntiderivative::reset(state.m1ExtendedP1D0);
        state.m1ExtendedResidualDcInput = 0.0;
        state.m1ExtendedResidualDcOutput = 0.0;
        state.lastM1ExtendedP1D0Residual = 0.0;
        return 0.0;
    }

    advanceSmoothers(state);
    advanceExtendedAdaaRamp(state);
    const auto x = std::clamp(input, -1.0e6, 1.0e6);
    const auto driveAmount = std::clamp((state.driveGain - 1.0) / 15.0,
                                        0.0, 1.0);
    const auto evaluated = KelvinM1PolynomialAntiderivative::process(
        state.m1ExtendedP1D0, x, driveAmount);
    if (!evaluated.valid)
    {
        state.m1ExtendedResidualDcInput = 0.0;
        state.m1ExtendedResidualDcOutput = 0.0;
        state.lastM1ExtendedP1D0Residual = 0.0;
        return 0.0;
    }

    const auto dcPole = std::exp(-2.0 * pi * 5.0 / currentSampleRate);
    const auto dcBlocked = evaluated.residual
                         - state.m1ExtendedResidualDcInput
                         + dcPole * state.m1ExtendedResidualDcOutput;
    state.m1ExtendedResidualDcInput = evaluated.residual;
    state.m1ExtendedResidualDcOutput = dcBlocked;
    state.lastM1ExtendedP1D0Residual = state.residualMix * dcBlocked;
    if (!std::isfinite(state.lastM1ExtendedP1D0Residual))
    {
        KelvinM1PolynomialAntiderivative::reset(state.m1ExtendedP1D0);
        state.m1ExtendedResidualDcInput = 0.0;
        state.m1ExtendedResidualDcOutput = 0.0;
        state.lastM1ExtendedP1D0Residual = 0.0;
    }
    return state.lastM1ExtendedP1D0Residual;
}

double HarmonicControl::processSampleInternal(std::size_t channel, double input) noexcept
{
    if (channel >= channels.size())
        return input;

    auto& state = channels[channel];
    advanceSmoothers(state);
    advanceExtendedAdaaRamp(state);

    const auto x = std::isfinite(input) ? input : 0.0;
    const auto driveInput = processShapingPre(state, x);
    double residual = 0.0;

    if (parameters.sourceMode == HarmonicSourceMode::BassFocus)
        return processBassFocusSample(state, x, driveInput);

    // 硬细节是一个由PluginProcessor专属
    // 削波器拥有的全信号源。一个直接的核心调用者会获得
    // 身份，而不是意外地跌落到饱和状态。
    if (parameters.sourceMode == HarmonicSourceMode::HardDetail)
    {
        state.lastNonlinearResidual = 0.0;
        return x;
    }

    if (parameters.sourceMode == HarmonicSourceMode::PureH2
        || parameters.sourceMode == HarmonicSourceMode::PureH3)
    {
        const auto generatorInput = parameters.topology
                == HarmonicTopology::InputShapedResidual
            ? processDefuzzConditioner(state, driveInput) : driveInput;
        residual = processPureHarmonicResidual(
            state, generatorInput, state.driveGain);
        residual = processShapingCompensation(state, residual);
        const auto pathResidual = state.residualMix * residual;
        const auto adaa2 = parameters.antialiasCandidate
                == HarmonicAntialiasCandidate::ADAA1
            && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1;
        const auto alignedClean = adaa2 ? state.previousAdaa2DryInput : x;
        state.previousAdaa2DryInput = x;
        state.lastNonlinearResidual = applyAdaa2Alignment(
            state, pathResidual, adaa2, true);
        const auto rawOutput = processShapingPost(
            state, alignedClean + pathResidual);
        const auto output = applyAdaa2Alignment(
            state, rawOutput, adaa2, false);
        return std::isfinite(output) ? output : 0.0;
    }

    if (isNoiseAwareM1Active())
        return processNoiseAwareM1(channel, state, x, driveInput);

    if (parameters.round3Candidate != HarmonicRound3Candidate::Legacy)
    {
        residual = processRound3Candidate(state, driveInput);
        residual = processShapingCompensation(state, residual);
        const auto pathResidual = state.residualMix * residual;
        state.lastNonlinearResidual = applyAdaa2Alignment(
            state, pathResidual, false, true);
        const auto rawOutput = processShapingPost(state, x + pathResidual);
        const auto output = applyAdaa2Alignment(
            state, rawOutput, false, false);
        return std::isfinite(output) ? output : 0.0;
    }

    switch (parameters.topology)
    {
        case HarmonicTopology::StaticFullband:
        {
            residual = processWaveshaperResidual(
                state, driveInput, state.driveGain);
            break;
        }

        case HarmonicTopology::PostFilteredResidual:
        {
            const auto rawResidual = processWaveshaperResidual(
                state, driveInput, state.driveGain);
            residual = filteredBlend(state.postResidualFilter,
                                     rawResidual,
                                     state.cutoffAlpha,
                                     state.slopeStages,
                                     state.defuzz);
            break;
        }

        case HarmonicTopology::InputShapedResidual:
        {
            // 去模糊是独立的残差处理模块，位于独立的预均衡器之
            // 后。其低通或高架响应不包含在预反相作用于非线性残
            // 差中。
            const auto shapedInput = processDefuzzConditioner(
                state, driveInput);
            residual = processWaveshaperResidual(
                state, shapedInput, state.driveGain);
            break;
        }

        case HarmonicTopology::ParallelOrders:
        {
            // 一个稳定、有界的并行多项式计数模型。每个分支都在
            // 零点附近以命名的阶数开始，并且仅在生成后进行滤波
            // ，不同于InputShapedResidual。
            const auto bounded = std::tanh(0.9 * driveInput) / 0.9;
            const auto amount = std::tanh(0.30 * state.driveGain);
            const auto square = bounded * bounded;
            std::array<double, numParallelOrders> orderResiduals {
                -0.18 * amount * square,
                -0.30 * amount * amount * square * bounded,
                0.08 * amount * amount * amount * square * square
            };

            for (std::size_t order = 0; order < numParallelOrders; ++order)
            {
                residual += filteredBlend(state.orderFilters[order],
                                          orderResiduals[order],
                                          state.orderCutoffAlpha[order],
                                          state.slopeStages,
                                          state.defuzz);
            }
            break;
        }
    }

    const auto adaa2FullPath = parameters.antialiasCandidate
                == HarmonicAntialiasCandidate::ADAA1
            && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1
            && parameters.transferProfile == HarmonicTransferProfile::Unified
            && parameters.topology != HarmonicTopology::ParallelOrders;
    const auto alignedClean = adaa2FullPath
        ? state.previousAdaa2DryInput : x;
    state.previousAdaa2DryInput = x;

    residual = processShapingCompensation(state, residual);
    const auto pathResidual = state.residualMix * residual;
    state.lastNonlinearResidual = applyAdaa2Alignment(
        state, pathResidual, adaa2FullPath, true);
    const auto rawOutput = processShapingPost(
        state, alignedClean + pathResidual);
    const auto output = applyAdaa2Alignment(
        state, rawOutput, adaa2FullPath, false);
    return std::isfinite(output) ? output : 0.0;
}

} // 命名空间 amplab
