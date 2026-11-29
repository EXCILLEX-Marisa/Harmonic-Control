#pragma once

#include "AntialiasedResidualPrimitive.h"
#include "KelvinM1PolynomialAntiderivative.h"
#include "NoiseAwareM1Kernel.h"
#include "ResidualAdaaCore.h"
#include "ResidualAdaa2Core.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace amplab
{

enum class HarmonicTopology : int
{
    StaticFullband = 0,
    PostFilteredResidual,
    InputShapedResidual,
    ParallelOrders
};

enum class HarmonicRound3Candidate : int
{
    Legacy = 0,
    PostOrder,
    SharedInput,
    PerOrder,
    Stateful
};

/**
 * 第四轮Kelvin假设选择器。NoiseAwareM1有意与HarmonicRound3Candidate分开。它是噪声意识的M1结果的实时工程实现，而不是声称参考插件包含此FIR。
 */
enum class HarmonicRound4Candidate : int
{
    Legacy = 0,
    NoiseAwareM1
};

/**
 * 第九轮抗混叠候选方案用于传统归一化双曲正切分支。ADAA1有意被应用于q(x) = N(x) - x而不是完整
 * 的N(x)。其稳态三节点扩展P1-D0 stencil保持了线性干净路径的当前采样点精确性，并不增加宿主延迟。
 */
enum class HarmonicAntialiasCandidate : int
{
    Traditional = 0,
    ADAA1
};

enum class HarmonicWaveshaper : int
{
    SmoothTanh = 0,
    CubicSoftClip,
    HardClip,
    // 只追加产品模式。一个正弦斜率过渡可以使用真正不同
    // 的曲率家族和匹配的P1/D1原语达到相同的有界轨
    // 道；现有索引0..2仍保持会话兼容。
    SineSoftClip
};

enum class HarmonicTransferProfile : int
{
    Legacy = 0,
    Unified
};

enum class HarmonicSourceMode : int
{
    Saturation = 0,
    PureH2,
    PureH3,
    BassFocus,
    // 产品级全信号削波器。插件处理器将此源信号路由到
    // HardDetailClipper；残差谐波控制核心 never 拥有它。
    HardDetail
};

enum class HarmonicSaturationProfile : int
{
    CompactV1 = 0,
    OpenRefined
};

/**
 * 条件器仅在InputShapedResidual内部使用。与下面独立的Kelvin式预均衡不同，这一阶段不对残差进行倒置。
 */
enum class HarmonicDefuzzFilterMode : int
{
    Lowpass = 0,
    HighShelf
};

/**
 * 广谱形状滤波器由配对的前置/补偿和独立的后置部分共享。Shelf 表示在低带为低 shelf，在高带为高
 * shelf；中带 shelf 的选择实现为一个宽频铃形滤波器，使得每个选择都保持为有限的、可逆的滤波器。
 */
enum class HarmonicShapingFilter : int
{
    Shelf = 0,
    Bell,
    BroadBell
};

struct HarmonicControlParameters
{
    double driveDb = 6.0;
    double defuzz = 0.75;
    double cutoffHz = 5000.0;
    double slopeDbPerOct = 12.0;
    HarmonicDefuzzFilterMode defuzzFilterMode
        = HarmonicDefuzzFilterMode::Lowpass;
    double defuzzHighShelfGainDb = -12.0;
    double residualMix = 1.0;
    double stateAttackMs = 10.0;
    double stateReleaseMs = 200.0;
    double stateDepth = 0.0;
    double extendedAdaaD0Amount = 0.0;
    double spread = 0.0;
    // Round77 仅兼容字段。公共ID仍保留在宿主
    // 列表中，但Round78将此混响权重实验替换为下
    // 面的正确配对塑造部分。
    double driveEqLowWeight = 1.0;
    double driveEqMidWeight = 1.0;
    double driveEqHighWeight = 1.0;
    // 凯文式粗犷的形状塑造。预处理会改变频谱以驱动非线
    // 性特性，并且在非线性残差上自动反转。后处理是对完
    // 全补偿信号应用的普通均衡器。每个频段的预处理、补
    // 偿和后处理阶段共享滤波器类型和频率。
    //
    std::array<double, 3> shapingPreDb { 0.0, 0.0, 0.0 };
    std::array<double, 3> shapingPostDb { 0.0, 0.0, 0.0 };
    std::array<double, 3> shapingFrequencyHz { 200.0, 1000.0, 4000.0 };
    std::array<HarmonicShapingFilter, 3> shapingFilter {
        HarmonicShapingFilter::Shelf,
        HarmonicShapingFilter::Bell,
        HarmonicShapingFilter::Shelf
    };
    // 独立半波曲率。0.5 是精确存在的曲线；较低的值
    // 通过向硬角方向移动来消除宽膝，而较高的值会使该半
    // 波曲率更早进入。
    double positiveShape = 0.5;
    double negativeShape = 0.5;
    // 项目拥有的饱和式细节分配器用于Hard波形塑造器
    // 。正/负形状已经拥有两个独立的膝点；此量在
    // Hard传输实际去除峰值幅度时，仅保留一个有界的
    // 弱上部成分。零是精确的遗留方案。
    double hardDetailPreservation = 0.0;
    HarmonicTopology topology = HarmonicTopology::InputShapedResidual;
    HarmonicRound3Candidate round3Candidate = HarmonicRound3Candidate::Legacy;
    HarmonicRound4Candidate round4Candidate = HarmonicRound4Candidate::Legacy;
    HarmonicAntialiasCandidate antialiasCandidate = HarmonicAntialiasCandidate::Traditional;
    HarmonicWaveshaper waveshaper = HarmonicWaveshaper::SmoothTanh;
    HarmonicTransferProfile transferProfile = HarmonicTransferProfile::Legacy;
    HarmonicSourceMode sourceMode = HarmonicSourceMode::Saturation;
    HarmonicSaturationProfile saturationProfile
        = HarmonicSaturationProfile::CompactV1;
    // 低音聚焦是一个独立的低频残差生成器。它遵循分裂频
    // 率增强器的公共行为，但不声称任何商业实现的私有拓
    // 扑结构。
    double bassFocusSplitHz = 120.0;
    double bassFocusDrive = 0.0;
    double bassFocusTone = -0.25;
    double bassFocusSustain = 0.0;
    bool bassFocusSplitMode = false;
    double bassFocusDryDb = 0.0;
    double bassFocusWetDb = -6.0;
    double bassFocusTopDb = 0.0;
    ResidualAdaaQuality adaaQuality = ResidualAdaaQuality::ExtendedP1D0;
    // 内部采样率用于使ADAA2的D1延迟精确地在一个宿主采
    // 样点内完成，位于所选过采样域内。直接调用者使用一个。
    std::size_t adaa2AlignmentSamples = 1;
};

/**
 * 实验性频率条件化的非线性残差生成器。该类有意不依赖JUCE，因此相同的实现可以被插件、命令行渲染器和单元测试使用。滤波器和参数渐变
 * 是按通道分开的：调用processSample处理通道0然后处理通道1，因此两个通道都会前进一帧，而不是让一个共享的渐变前进两次。
 */
class HarmonicControl
{
public:
    HarmonicControl() = default;

    void prepare(double sampleRate, std::size_t numChannels);
    void reset() noexcept;

    void setParameters(const HarmonicControlParameters& newParameters) noexcept;
    [[nodiscard]] HarmonicControlParameters getParameters() const noexcept { return parameters; }
    [[nodiscard]] bool isNoiseAwareM1RateSupported() const noexcept
    {
        return noiseAwareRateSupported;
    }
    [[nodiscard]] bool isNoiseAwareM1Active() const noexcept
    {
        return parameters.round4Candidate == HarmonicRound4Candidate::NoiseAwareM1
            && noiseAwareRateSupported;
    }
    [[nodiscard]] std::size_t getLatencySamples() const noexcept
    {
        if (isNoiseAwareM1Active())
            return noiseAwareKernel.getDelaySamples();
        return parameters.antialiasCandidate == HarmonicAntialiasCandidate::ADAA1
                && parameters.adaaQuality == ResidualAdaaQuality::Adaa2D1
            ? std::max<std::size_t>(1, parameters.adaa2AlignmentSamples) : 0;
    }
    [[nodiscard]] double getLastNonlinearResidual(std::size_t channel) const noexcept
    {
        return channel < channels.size() ? channels[channel].lastNonlinearResidual : 0.0;
    }
    [[nodiscard]] double getExtendedAdaaD0Amount(std::size_t channel) const noexcept
    {
        return channel < channels.size() ? channels[channel].extendedAdaaAmount : 0.0;
    }
    [[nodiscard]] std::size_t getExtendedAdaaRampSamplesRemaining(
        std::size_t channel) const noexcept
    {
        return channel < channels.size()
            ? channels[channel].extendedAdaaSamplesRemaining : 0;
    }

    /**
 * 用于数值测试预言的纯第九轮参考辅助工具。
 */
    [[nodiscard]] static double evaluateLegacyNormalisedTanh(double input,
                                                              double driveGain) noexcept;
    [[nodiscard]] static double evaluateNormalisedTanhResidualPrimitive(
        double input, double driveGain) noexcept;
    [[nodiscard]] static double evaluateFirstOrderAdaaResidual(
        double currentInput, double previousInput, double driveGain) noexcept;
    [[nodiscard]] static double evaluateUnifiedHalfShaped(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper) noexcept;
    /**
 * 精确的无记忆产品传输用于编辑预览和传输合同测试。动态细节分配故意被排除，因为它取决于节目信号，而不是静态均衡。
 */
    [[nodiscard]] static double evaluateStaticProductTransfer(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper,
        HarmonicTransferProfile transferProfile,
        HarmonicSaturationProfile saturationProfile) noexcept;
    [[nodiscard]] static double evaluatePureHarmonicResidual(
        HarmonicSourceMode mode, double input,
        double driveGain) noexcept;

    [[nodiscard]] float processSample(std::size_t channel, float input) noexcept
    {
        return static_cast<float>(processSampleInternal(channel, static_cast<double>(input)));
    }

    [[nodiscard]] double processSample(std::size_t channel, double input) noexcept
    {
        return processSampleInternal(channel, input);
    }

    /**
 * 主机速率积分表面用于配对的Round78形变部分。beginPairedShapingSample为每个通道/采样点精确推进共享的十毫秒参数斜坡，并应
 * 用Pre。在外部非线性路由产生其原始残差后，compensatePairedShapingResidualSample应用该相同Pre级联的系数反向，
 * 并应用公共残差Mix。每完成一帧调用一次applyPairedShapingSpread，然后用finishPairedShapingSample完成
 * 完整的延迟清洁加残差信号。分割边界让Kelvin主机速率条件器及其固定O8非线性残差域能够共享精确的形变合同，而无需将清洁通过信号送入过采样器。
 */
    [[nodiscard]] double beginPairedShapingSample(
        std::size_t channel, double input) noexcept;
    [[nodiscard]] double compensatePairedShapingResidualSample(
        std::size_t channel, double residual) noexcept;
    void applyPairedShapingSpread(double* frame,
                                  std::size_t numChannels) noexcept;
    [[nodiscard]] double finishPairedShapingSample(
        std::size_t channel, double input) noexcept;

    /**
 * 仅评估已冻结的M1非线性分支，对于一个已经通过NoiseAwareM1Kernel的输入。这是Round 31使用的乘积积分边
 * 界：条件器可以在宿主速率下保持，同时该残差仍处于所选过采样域内。它故意没有隐含的延迟清洁组件，并不咨询内部速率M1支持标志。
 */
    [[nodiscard]] float processConditionedNoiseAwareM1Residual(
        std::size_t channel, float input) noexcept
    {
        return static_cast<float>(processConditionedNoiseAwareM1ResidualInternal(
            channel, static_cast<double>(input)));
    }

    [[nodiscard]] double processConditionedNoiseAwareM1Residual(
        std::size_t channel, double input) noexcept
    {
        return processConditionedNoiseAwareM1ResidualInternal(channel, input);
    }

    /**
 * Round35 仅直接信号的复合扩展P1D0残差。这刻意没有公共产品选择器。它使用独立的历史和直流阻断状态，因此直接评估不能干扰冻结的第二代M1路径。
 */
    [[nodiscard]] float processConditionedNoiseAwareM1ExtendedP1D0Residual(
        std::size_t channel, float input) noexcept
    {
        return static_cast<float>(
            processConditionedNoiseAwareM1ExtendedP1D0ResidualInternal(
                channel, static_cast<double>(input)));
    }

    [[nodiscard]] double processConditionedNoiseAwareM1ExtendedP1D0Residual(
        std::size_t channel, double input) noexcept
    {
        return processConditionedNoiseAwareM1ExtendedP1D0ResidualInternal(
            channel, input);
    }

    [[nodiscard]] double getLastM1ExtendedP1D0Residual(
        std::size_t channel) const noexcept
    {
        return channel < channels.size()
            ? channels[channel].lastM1ExtendedP1D0Residual : 0.0;
    }

    template <typename Sample>
    void processBlock(Sample* const* channelData,
                      std::size_t numChannels,
                      std::size_t numSamples) noexcept
    {
        static_assert(std::is_same<Sample, float>::value || std::is_same<Sample, double>::value,
                      "HarmonicControl supports float and double sample buffers only");

        if (channelData == nullptr)
            return;

        for (std::size_t sample = 0; sample < numSamples; ++sample)
        {
            for (std::size_t channel = 0; channel < numChannels; ++channel)
                if (channelData[channel] != nullptr)
                    channelData[channel][sample] = processSample(
                        channel, channelData[channel][sample]);
            applyStereoSpread(channelData, numChannels, sample, false);
        }
    }

    /**
 * 在原地处理，并将每个输出采样点替换为其非线性分支。这避免了通过从带有延迟的NoiseAwareM1输出中减去一个未延迟的参考信号来估计非线性残差。
 */
    template <typename Sample>
    void processBlockNonlinearResidual(Sample* const* channels,
                                       std::size_t numChannels,
                                       std::size_t numSamples) noexcept
    {
        static_assert(std::is_same<Sample, float>::value || std::is_same<Sample, double>::value,
                      "HarmonicControl supports float and double sample buffers only");

        if (channels == nullptr)
            return;

        for (std::size_t sample = 0; sample < numSamples; ++sample)
        {
            for (std::size_t channel = 0; channel < numChannels; ++channel)
            {
                if (channels[channel] == nullptr)
                    continue;
                (void) processSample(channel, channels[channel][sample]);
                channels[channel][sample] = static_cast<Sample>(
                    getLastNonlinearResidual(channel));
            }
            applyStereoSpread(channels, numChannels, sample, true);
        }
    }

    template <typename Sample>
    void processBlockConditionedNoiseAwareM1Residual(
        Sample* const* channelData,
        std::size_t numChannels,
        std::size_t numSamples) noexcept
    {
        static_assert(std::is_same<Sample, float>::value
                          || std::is_same<Sample, double>::value,
                      "HarmonicControl supports float and double buffers only");
        if (channelData == nullptr)
            return;

        for (std::size_t sample = 0; sample < numSamples; ++sample)
        {
            for (std::size_t channel = 0; channel < numChannels; ++channel)
            {
                if (channelData[channel] == nullptr)
                    continue;
                channelData[channel][sample] = static_cast<Sample>(
                    processConditionedNoiseAwareM1Residual(
                        channel, channelData[channel][sample]));
            }
            applyStereoSpread(channelData, numChannels, sample, true);
        }
    }

    template <typename Sample>
    void processBlockConditionedNoiseAwareM1ExtendedP1D0Residual(
        Sample* const* channelData,
        std::size_t numChannels,
        std::size_t numSamples) noexcept
    {
        static_assert(std::is_same<Sample, float>::value
                          || std::is_same<Sample, double>::value,
                      "HarmonicControl supports float and double buffers only");
        if (channelData == nullptr)
            return;

        for (std::size_t sample = 0; sample < numSamples; ++sample)
        {
            for (std::size_t channel = 0; channel < numChannels; ++channel)
            {
                if (channelData[channel] == nullptr)
                    continue;
                channelData[channel][sample] = static_cast<Sample>(
                    processConditionedNoiseAwareM1ExtendedP1D0Residual(
                        channel, channelData[channel][sample]));
            }
            applyStereoSpread(channelData, numChannels, sample, true);
        }
    }

private:
    static constexpr std::size_t maxFilterStages = 4;
    static constexpr std::size_t numParallelOrders = 3;
    static constexpr std::size_t numIdentifiedOrders = 8;
    static constexpr std::size_t numShapingBands = 3;
    static constexpr std::size_t hardDetailGateFilterStages = 6;

    using FilterStages = std::array<double, maxFilterStages>;

    struct BiquadCoefficients
    {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
    };

    struct BiquadState
    {
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;

        void reset() noexcept
        {
            x1 = x2 = y1 = y2 = 0.0;
        }
    };

    struct TargetValues
    {
        double driveGain = 1.0;
        double defuzz = 0.0;
        double cutoffAlpha = 1.0;
        BiquadCoefficients defuzzHighShelf {};
        std::array<double, numParallelOrders> orderCutoffAlpha { 1.0, 1.0, 1.0 };
        std::array<double, numIdentifiedOrders> identifiedCutoffAlpha {};
        double slopeStages = 1.0;
        double residualMix = 1.0;
        std::array<BiquadCoefficients, numShapingBands> shapingPre {};
        std::array<BiquadCoefficients, numShapingBands> shapingCompensation {};
        std::array<BiquadCoefficients, numShapingBands> shapingPost {};
        double positiveShape = 0.5;
        double negativeShape = 0.5;
        double hardDetailPreservation = 0.0;
        double bassFocusAlpha = 1.0;
        double bassFocusWetAlpha = 1.0;
        double bassFocusDrive = 0.0;
        double bassFocusTone = -0.25;
        double bassFocusSustain = 0.0;
        double bassFocusDryGain = 1.0;
        double bassFocusWetGain = 0.5011872336272722;
        double bassFocusTopGain = 1.0;
    };

    struct ChannelState
    {
        FilterStages inputFilter {};
        FilterStages postResidualFilter {};
        std::array<FilterStages, numParallelOrders> orderFilters {};
        std::array<FilterStages, numIdentifiedOrders> identifiedInputFilters {};
        std::array<FilterStages, numIdentifiedOrders> identifiedOutputFilters {};
        NoiseAwareM1Kernel::State noiseAware {};
        std::array<double, NoiseAwareM1Kernel::maximumTaps>
            noiseAwareRawCleanHistory {};
        std::size_t noiseAwareRawCleanWrite = 0;

        double driveGain = 1.0;
        double defuzz = 0.0;
        double cutoffAlpha = 1.0;
        BiquadState defuzzHighShelfState {};
        BiquadCoefficients defuzzHighShelf {};
        std::array<double, numParallelOrders> orderCutoffAlpha { 1.0, 1.0, 1.0 };
        std::array<double, numIdentifiedOrders> identifiedCutoffAlpha {};
        double slopeStages = 1.0;
        double residualMix = 1.0;
        double detectorSquared = 0.0;
        double residualDcInput = 0.0;
        double residualDcOutput = 0.0;
        double lastNonlinearResidual = 0.0;
        std::array<BiquadState, numShapingBands> shapingPreState {};
        std::array<BiquadState, numShapingBands> shapingCompensationState {};
        std::array<BiquadState, numShapingBands> shapingPostState {};
        std::array<BiquadCoefficients, numShapingBands> shapingPre {};
        std::array<BiquadCoefficients, numShapingBands> shapingCompensation {};
        std::array<BiquadCoefficients, numShapingBands> shapingPost {};
        double positiveShape = 0.5;
        double negativeShape = 0.5;
        double hardDetailPreservation = 0.0;
        double hardDetailFilterX1 = 0.0;
        double hardDetailFilterX2 = 0.0;
        double hardDetailFilterY1 = 0.0;
        double hardDetailFilterY2 = 0.0;
        double hardDetailEnvelope = 0.0;
        std::array<double, hardDetailGateFilterStages>
            hardDetailHighpassLowpass {};
        std::array<double, hardDetailGateFilterStages>
            hardDetailLowpassCascade {};
        double hardDetailHighEnergy = 0.0;
        double hardDetailLowEnergy = 0.0;
        double bassFocusAlpha = 1.0;
        double bassFocusWetAlpha = 1.0;
        double bassFocusDrive = 0.0;
        double bassFocusTone = -0.25;
        double bassFocusSustain = 0.0;
        double bassFocusDryGain = 1.0;
        double bassFocusWetGain = 0.5011872336272722;
        double bassFocusTopGain = 1.0;
        std::array<double, 2> bassFocusGeneratorLow {};
        std::array<double, 2> bassFocusCleanLow {};
        std::array<double, 4> bassFocusWetLow {};
        double bassFocusEnvelope = 0.0;
        double bassFocusDcInput = 0.0;
        double bassFocusDcOutput = 0.0;
        double bassFocusPrevious = 0.0;
        double bassFocusOlder = 0.0;
        std::uint8_t bassFocusHistoryCount = 0;
        double previousBassFocusClean = 0.0;
        KelvinM1PolynomialAntiderivative::State m1ExtendedP1D0 {};
        double m1ExtendedResidualDcInput = 0.0;
        double m1ExtendedResidualDcOutput = 0.0;
        double lastM1ExtendedP1D0Residual = 0.0;
        double previousAdaaInput = 0.0;
        double olderAdaaInput = 0.0;
        double previousAdaaDriveGain = 1.0;
        double previousAdaaPositiveShape = 0.5;
        double previousAdaaNegativeShape = 0.5;
        AntialiasedResidualPrimitive extendedAdaa;
        double extendedAdaaAmount = 0.0;
        double extendedAdaaTarget = 0.0;
        double extendedAdaaStep = 0.0;
        std::size_t extendedAdaaSamplesRemaining = 0;
        std::uint8_t adaaHistoryCount = 0;
        double previousAdaa2DryInput = 0.0;
        std::array<double, 16> adaa2OutputDelay {};
        std::array<double, 16> adaa2ResidualDelay {};
        std::size_t adaa2OutputWrite = 0;
        std::size_t adaa2ResidualWrite = 0;
    };

    void updateTargets() noexcept;
    void initialiseSmoothers(ChannelState& state) const noexcept;
    void advanceSmoothers(ChannelState& state) const noexcept;
    void beginExtendedAdaaRamp(ChannelState& state, double target) const noexcept;
    static void advanceExtendedAdaaRamp(ChannelState& state) noexcept;

    [[nodiscard]] double processSampleInternal(std::size_t channel, double input) noexcept;
    [[nodiscard]] double processConditionedNoiseAwareM1ResidualInternal(
        std::size_t channel, double input) noexcept;
    [[nodiscard]] double
        processConditionedNoiseAwareM1ExtendedP1D0ResidualInternal(
            std::size_t channel, double input) noexcept;
    [[nodiscard]] static double normalisedTanh(double input, double driveGain) noexcept;
    [[nodiscard]] static double normalisedTanhResidual(double input,
                                                       double driveGain) noexcept;
    [[nodiscard]] static double evaluateWaveshaper(
        double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateWaveshaperResidualPrimitive(
        double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateWaveshaperAdaaResidual(
        double currentInput, double previousInput, double driveGain,
        HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateHalfShapedWaveshaper(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper,
        bool legacy) noexcept;
    [[nodiscard]] static double evaluateHalfShapedResidualPrimitive(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper,
        bool legacy) noexcept;
    [[nodiscard]] static double evaluateHalfShapedResidualSecondPrimitive(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper,
        bool legacy) noexcept;
    [[nodiscard]] static double evaluateHalfShapedAdaaResidual(
        double currentInput, double previousInput, double driveGain,
        double positiveShape, double negativeShape,
        HarmonicWaveshaper waveshaper, bool legacy) noexcept;
    [[nodiscard]] static double evaluateRefinedHalfShapedWaveshaper(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateRefinedHalfShapedResidualPrimitive(
        double input, double driveGain, double positiveShape,
        double negativeShape, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double
        evaluateRefinedHalfShapedResidualSecondPrimitive(
            double input, double driveGain, double positiveShape,
            double negativeShape, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluatePureHarmonicResidualPrimitive(
        HarmonicSourceMode mode, double input, double driveGain) noexcept;
    [[nodiscard]] static double evaluatePureHarmonicResidualSecondPrimitive(
        HarmonicSourceMode mode, double input, double driveGain) noexcept;
    [[nodiscard]] double processPureHarmonicResidual(
        ChannelState& state, double input, double driveGain) const noexcept;
    [[nodiscard]] double processBassFocusSample(
        ChannelState& state, double cleanInput,
        double generatorInput) const noexcept;
    [[nodiscard]] static double evaluateBassFocusResidual(
        double input, double amount, double tone,
        double richness, double outputScale) noexcept;
    [[nodiscard]] static double evaluateBassFocusResidualPrimitive(
        double input, double amount, double tone,
        double richness, double outputScale) noexcept;
    [[nodiscard]] static double evaluateBassFocusResidualSecondPrimitive(
        double input, double amount, double tone,
        double richness, double outputScale) noexcept;
    [[nodiscard]] static double evaluateLegacyWaveshaper(
        double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateLegacyWaveshaperResidualPrimitive(
        double input, double driveGain, HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double evaluateLegacyWaveshaperAdaaResidual(
        double currentInput, double previousInput, double driveGain,
        HarmonicWaveshaper waveshaper) noexcept;
    [[nodiscard]] static double stableLogCosh(double value) noexcept;
    [[nodiscard]] static double stableLogCoshDifference(double currentValue,
                                                        double previousValue) noexcept;
    [[nodiscard]] static double clippedTanhPrimitive(double argument) noexcept;
    [[nodiscard]] static double clippedTanhPrimitiveDifference(
        double currentArgument, double previousArgument) noexcept;
    [[nodiscard]] double processNormalisedTanhResidual(ChannelState& state,
                                                       double input,
                                                       double driveGain) const noexcept;
    [[nodiscard]] double processWaveshaperResidual(ChannelState& state,
                                                   double input,
                                                   double driveGain) const noexcept;
    [[nodiscard]] double applyHardDetailPreservation(
        ChannelState& state, double reference,
        double terminalOutput) const noexcept;
    [[nodiscard]] double applyAdaa2Alignment(ChannelState& state,
                                             double value,
                                             bool alreadyDelayedOne,
                                             bool residualPath) const noexcept;
    [[nodiscard]] static BiquadCoefficients makeShapingFilter(
        std::size_t band, HarmonicShapingFilter type, double frequencyHz,
        double gainDb, double sampleRate) noexcept;
    [[nodiscard]] static BiquadCoefficients inverseBiquad(
        const BiquadCoefficients& coefficients) noexcept;
    static void advanceBiquad(BiquadCoefficients& current,
                              const BiquadCoefficients& target,
                              double coefficient) noexcept;
    [[nodiscard]] static double processBiquad(BiquadState& state,
                                               double input,
                                               const BiquadCoefficients& coefficients) noexcept;
    [[nodiscard]] double processDefuzzConditioner(ChannelState& state,
                                                  double input) const noexcept;
    [[nodiscard]] double processShapingPre(ChannelState& state,
                                           double input) const noexcept;
    [[nodiscard]] double processShapingCompensation(ChannelState& state,
                                                    double residual) const noexcept;
    [[nodiscard]] double processShapingPost(ChannelState& state,
                                            double input) const noexcept;
    template <typename Sample>
    void applyStereoSpread(Sample* const* channelData,
                           std::size_t numChannels,
                           std::size_t sample,
                           bool residualOnly) noexcept
    {
        currentSpread += smoothingCoefficient
            * (parameters.spread - currentSpread);
        if (numChannels < 2 || channelData[0] == nullptr
            || channelData[1] == nullptr
            || channels.size() < 2)
            return;
        const auto leftResidual = residualOnly
            ? static_cast<double>(channelData[0][sample])
            : channels[0].lastNonlinearResidual;
        const auto rightResidual = residualOnly
            ? static_cast<double>(channelData[1][sample])
            : channels[1].lastNonlinearResidual;
        const auto sharedResidual = 0.5 * (leftResidual + rightResidual);
        spreadLowState += spreadLowAlpha * (sharedResidual - spreadLowState);
        if (currentSpread <= 1.0e-12)
            return;
        // 保持低频成分显著更窄，同时在宽度在听觉上有用的上
        // 部非线性残差部分进行暴露。这是在一个已经抗混叠的
        // 残差上进行的线性操作，因此无法产生新的非线性混叠
        // 源。
        const auto spreadSource = sharedResidual - 0.82 * spreadLowState;
        const auto side = 0.72 * currentSpread * spreadSource;
        channelData[0][sample] = static_cast<Sample>(
            static_cast<double>(channelData[0][sample]) + side);
        channelData[1][sample] = static_cast<Sample>(
            static_cast<double>(channelData[1][sample]) - side);
        channels[0].lastNonlinearResidual = leftResidual + side;
        channels[1].lastNonlinearResidual = rightResidual - side;
    }
    [[nodiscard]] static double runLowpass(FilterStages& state,
                                           double input,
                                           double alpha,
                                           double slopeStages) noexcept;
    [[nodiscard]] static double filteredBlend(FilterStages& state,
                                              double input,
                                              double alpha,
                                              double slopeStages,
                                              double amount) noexcept;
    [[nodiscard]] static double chebyshevResidual(int order, double input) noexcept;
    [[nodiscard]] double processRound3Candidate(ChannelState& state,
                                                double input) const noexcept;
    [[nodiscard]] double processNoiseAwareM1(std::size_t channel,
                                             ChannelState& state,
                                             double input,
                                             double shapedInput) const noexcept;
    [[nodiscard]] double processConditionedNoiseAwareM1Residual(
        ChannelState& state, double input) const noexcept;

    HarmonicControlParameters parameters {};
    TargetValues targets {};
    std::vector<ChannelState> channels;
    NoiseAwareM1Kernel noiseAwareKernel;
    bool noiseAwareRateSupported = true;
    double currentSampleRate = 48000.0;
    double smoothingCoefficient = 1.0;
    double currentSpread = 0.0;
    double spreadLowState = 0.0;
    double spreadLowAlpha = 1.0;
    double hardDetailB0 = 1.0;
    double hardDetailB1 = -2.0;
    double hardDetailB2 = 1.0;
    double hardDetailA1 = 0.0;
    double hardDetailA2 = 0.0;
    double hardDetailEnvelopeReleaseCoefficient = 0.0;
    double hardDetailGateFilterAlpha = 0.0;
    double hardDetailGateEnvelopeAlpha = 0.0;
    double bassFocusEnvelopeReleaseCoefficient = 0.0;
    double bassFocusDcPole = 0.0;
};

} // 命名空间 amplab
