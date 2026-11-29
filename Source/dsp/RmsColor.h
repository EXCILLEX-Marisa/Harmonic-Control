#pragma once

#include "ProgramStateFeatures.h"
#include "ProgramStateParityCandidate.h"
#include "ResidualAdaa2Core.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace amplab
{

enum class RmsColorModel
{
    EnvelopeThreshold = 0,
    GainThenShape = 1,
    SmoothRmsGain = 2,
    StatefulParallelResidual = 3
};

/**
 * 面向产品的谐波密度剖面用于内存less的Color曲线。遗留版本保留了历史上的tanh/指数表面。紧凑版本保持相同的单位小
 * 信号斜率和带符号的偶数Color，但使用一个有界的低阶曲线加上抑制载波的RMS控制，以防止不必要的产生稳定的H6+能量。
 */
enum class RmsHarmonicProfile
{
    Legacy = 0,
    Compact = 1
};

/**
 * 嵌套的第三轮系数表面。旧版本故意保持为零，以便旧状态或预设不能选择进入新的残差生成器。
 */
enum class RmsSurfaceCandidate
{
    Legacy = 0,
    G0ColorOnly = 1,
    G1BlendedState = 2,
    G2FastSlowState = 3,
    G3InteractingState = 4
};

/**
 * 第四轮 H1 增益计算调度。遗留版本故意保持为零，并忽略所有锚点 delta。
 * ColorAnchored 候选人通过颜色 0、0.5 和 1 评估一个二次伯努利表面，同时保持检测器拓扑结构不变。
 */
enum class RmsGainSurfaceCandidate
{
    Legacy = 0,
    ColorAnchored = 1
};

struct RmsGainSurfaceValues
{
    double headroomDb = 6.0;
    double ratio = 2.0;
    double kneeWidthDb = 8.7;
    double makeupDb = 0.0;
};

/**
 * 实验性因果核被独立应用于H2--H5源。
 */
enum class RmsOrderKernel
{
    None = 0,
    Paired = 1,
    Integrated = 2,
    PerOrder = 3
};

/**
 * Round 10 内部候选开关。零仍保持精确的遗留路径。
 */
enum class RmsRound10Candidate
{
    Legacy = 0,
    ProgramStateParity = 1
};

/** Internal runtime policy; never serialized as a host sound parameter. */
enum class RmsExecutionPolicy
{
    LegacyExact = 0,
    ProductEfficient = 1,
    ResearchFull = 2
};

struct RmsResearchDiagnosticsValidity
{
    bool programState = true;
    bool round14 = true;
};

struct RmsColorParameters
{
    double headroomDb = 6.0;
    double color = 0.0;
    double attackMs = 10.0;
    double releaseMs = 100.0;
    double lowHz = 20.0;
    double highHz = 18000.0;
    bool bandEnabled = false;
    double driveDb = 6.0;
    double mix = 1.0;
    double ratio = 2.0;
    double kneeWidthDb = 8.7;
    double makeupDb = 0.0;
    double colorFollow = 0.0;
    double curveDepth = 0.0;
    bool dualState = false;
    double slowAttackMs = 50.0;
    double slowReleaseMs = 500.0;
    double stateBlend = 0.5;
    double basisScale = 1.0;
    std::array<double, 8> harmonicCoefficients {};
    double oddColorScale = 0.0;

    // 第四轮颜色条件化H1表面。索引0是在Color=0.5时的
    // delta，索引1是在Color=1时的delta。
    // Color=0始终使用现有的标量参数，因此每个零/默认状态都保持传统。
    RmsGainSurfaceCandidate gainSurfaceCandidate = RmsGainSurfaceCandidate::Legacy;
    std::array<double, 2> gainSurfaceHeadroomDeltaDb {};
    std::array<double, 2> gainSurfaceRatioDelta {};
    std::array<double, 2> gainSurfaceKneeWidthDeltaDb {};
    std::array<double, 2> gainSurfaceMakeupDeltaDb {};

    // 第三轮状态分离的H2--H5表面。
    // harmonicCoefficients[0..3]保持基a_k项不变，因此可以使用现有的研究控制。
    RmsSurfaceCandidate surfaceCandidate = RmsSurfaceCandidate::Legacy;
    std::array<double, 4> surfaceColorCoefficients {};
    std::array<double, 4> surfaceFastStateCoefficients {};
    std::array<double, 4> surfaceSlowStateCoefficients {};
    std::array<double, 4> surfaceStateColorCoefficients {};
    std::array<double, 4> surfaceInteractionCoefficients {};

    RmsOrderKernel orderKernel = RmsOrderKernel::None;
    double kernelPivotHz = 1000.0;
    // 一个值 <= 0 会选取该阶的 kernelPivotHz。
    std::array<double, 4> perOrderKernelHz {};
    RmsColorModel model = RmsColorModel::EnvelopeThreshold;

    // 仅附带的内部 R1/R2 研究块。它故意未包含在
    // PluginProcessor 中，也未出现在产品参数/状态表面上。
    RmsRound10Candidate round10Candidate = RmsRound10Candidate::Legacy;
    ProgramStateParityParameters programStateParity {};

    // 第14轮公共实验。此操作在处理器表面是追加-
    // only 的，并默认使用精确的遗留残差路径。
    double programStateAmount = 0.0;

    RmsHarmonicProfile harmonicProfile = RmsHarmonicProfile::Legacy;

    // 产品级抗混叠策略。False 是精确的历史路径；
    // true 启用在选定的过采样域内，针对支持的无记
    // 忆非线性阶段的首次导数路径。
    bool adaaEnabled = false;
    ResidualAdaaQuality adaaQuality = ResidualAdaaQuality::ExtendedP1D0;
    std::size_t adaa2AlignmentSamples = 1;
};

/**
 * 具有独立可控偶分量的RMS控制饱和。可选的带通滤波器仅在非线性发生器中存在。返回的信号始终是未经过滤的输入加上一个（直流阻断的）非线性残差，因此启用带
 * 通不会引入静态线性响应变化。prepare()可能分配通道状态。processSample()和processBlock()不进行分配且不抛出异常。
 */
class RmsColor
{
public:
    RmsColor() = default;

    void prepare(double sampleRate, std::size_t numChannels);
    void reset() noexcept;
    void setParameters(const RmsColorParameters& parameters) noexcept;
    // Efficient callers must check false: a cold Round14 cannot be enabled hot.
    // On rejection no part of the requested parameter update is applied.
    [[nodiscard]] bool trySetParameters(const RmsColorParameters& parameters) noexcept;
    // Call after prepare/reset, before the first processed sample. Never resets
    // or allocates implicitly, and rejects all hot policy switches.
    [[nodiscard]] bool trySetExecutionPolicy(RmsExecutionPolicy policy) noexcept;
    [[nodiscard]] RmsExecutionPolicy getExecutionPolicy() const noexcept
    {
        return executionPolicy_;
    }
    [[nodiscard]] RmsResearchDiagnosticsValidity getResearchDiagnosticsValidity() const noexcept
    {
        return { programStateActive_, round14Active_ };
    }

    [[nodiscard]] const RmsColorParameters& getParameters() const noexcept
    {
        return targetParameters_;
    }
    [[nodiscard]] std::size_t getLatencySamples() const noexcept
    {
        return targetParameters_.adaaEnabled
                && targetParameters_.adaaQuality
                    == ResidualAdaaQuality::Adaa2D1
            ? std::max<std::size_t>(1,
                  targetParameters_.adaa2AlignmentSamples) : 0;
    }

    float processSample(std::size_t channel, float input) noexcept;
    double processSample(std::size_t channel, double input) noexcept;

    float processSample(float input) noexcept { return processSample(0, input); }
    double processSample(double input) noexcept { return processSample(0, input); }

    void processSampleFrame(float* samples, std::size_t numChannels) noexcept;
    void processSampleFrame(double* samples, std::size_t numChannels) noexcept;
    [[nodiscard]] double getLastGainResidual(std::size_t channel) const noexcept;
    [[nodiscard]] double getLastNonlinearResidual(std::size_t channel) const noexcept;
    [[nodiscard]] ProgramStateSnapshot getProgramStateSnapshot(
        std::size_t channel) const noexcept;
    [[nodiscard]] double getLastProgramStateCandidateGainResidual(
        std::size_t channel) const noexcept;
    [[nodiscard]] double getLastProgramStateCandidateNonlinearResidual(
        std::size_t channel) const noexcept;
    [[nodiscard]] double getProgramStateAmount() const noexcept
    {
        return currentProgramStateAmount_;
    }

    /**
 * 评估模型G使用的精确有界的切比雪夫源。这个小型的公共诊断功能将同阶次的单位测试与检测器纹波和系数调度分开。生产处理调用相同的函数。
 */
    [[nodiscard]] static double evaluateChebyshevSource(
        double input, std::size_t order) noexcept;

    /**
 * 在Color值处解析H1增益计算参数。此诊断使用与实时路径相同的净化和插值方法，允许离线拟合和单元测试审核精确的锚值，而无需涉及检测器稳定。
 */
    [[nodiscard]] static RmsGainSurfaceValues evaluateGainSurface(
        const RmsColorParameters& parameters, double color) noexcept;

    void processBlock(float* const* channels,
                      std::size_t numChannels,
                      std::size_t numSamples) noexcept;
    void processBlock(double* const* channels,
                      std::size_t numChannels,
                      std::size_t numSamples) noexcept;

private:
    struct ChannelState
    {
        double rmsSquared = 0.0;
        // 始终温暖的载波拒绝状态仅用于Compact
        // EnvelopeThreshold产品配置文件。
        // 它跟随公共检测器而不是原始波形，因此不发明第二个
        // 检测器级别或更改Legacy路线。
        double compactRmsSquared = 0.0;
        double slowRmsSquared = 0.0;
        double highpassOutput = 0.0;
        double highpassInput = 0.0;
        double lowpassOutput = 0.0;
        double gainDcInput = 0.0;
        double gainDcOutput = 0.0;
        double nonlinearDcInput = 0.0;
        double nonlinearDcOutput = 0.0;
        double lastGainResidual = 0.0;
        double lastNonlinearResidual = 0.0;
        // Round 10 状态被保持温暖，以备可能的
        // opt-in 候选人，但与每一个遗留的输出路径断开连接。
        ProgramStateFeatures programState;
        ProgramStateSnapshot programSnapshot;
        ProgramStateParityCandidate programStateParity;
        // Round 14拥有一个完全独立的、始终温暖的状态/残差
        // 路径。它从不别名遗留的或内部的Round 10直流记忆。
        ProgramStateFeatures round14ProgramState;
        ProgramStateSnapshot round14ProgramSnapshot;
        ProgramStateParityCandidate round14ProgramStateParity;
        double round14GainDcInput = 0.0;
        double round14GainDcOutput = 0.0;
        double round14NonlinearDcInput = 0.0;
        double round14NonlinearDcOutput = 0.0;
        double lastRound14GainResidual = 0.0;
        double lastRound14NonlinearResidual = 0.0;
        // 两个状态足以支持配对的H4/H5双节核。
        std::array<std::array<double, 2>, 4> round3KernelState {};
        double previousAdaaInput = 0.0;
        double olderAdaaInput = 0.0;
        std::uint8_t adaaHistoryCount = 0;
        int adaaRoute = -1;
        double previousAdaa2DryInput = 0.0;
        double previousAdaa2BranchInput = 0.0;
        double previousAdaa2Gained = 0.0;
        std::array<double, 16> adaa2OutputDelay {};
        std::array<double, 16> adaa2GainResidualDelay {};
        std::array<double, 16> adaa2NonlinearResidualDelay {};
        std::size_t adaa2OutputWrite = 0;
        std::size_t adaa2GainResidualWrite = 0;
        std::size_t adaa2NonlinearResidualWrite = 0;
    };

    struct ContinuousParameters
    {
        double headroomDb = 6.0;
        double color = 0.0;
        double attackMs = 10.0;
        double releaseMs = 100.0;
        double lowHz = 20.0;
        double highHz = 18000.0;
        double driveDb = 6.0;
        double mix = 1.0;
        double ratio = 2.0;
        double kneeWidthDb = 8.7;
        double makeupDb = 0.0;
        double colorFollow = 0.0;
        double curveDepth = 0.0;
        double slowAttackMs = 50.0;
        double slowReleaseMs = 500.0;
        double stateBlend = 0.5;
        double basisScale = 1.0;
        std::array<double, 8> harmonicCoefficients {};
        double oddColorScale = 0.0;
        std::array<double, 2> gainSurfaceHeadroomDeltaDb {};
        std::array<double, 2> gainSurfaceRatioDelta {};
        std::array<double, 2> gainSurfaceKneeWidthDeltaDb {};
        std::array<double, 2> gainSurfaceMakeupDeltaDb {};
        std::array<double, 4> surfaceColorCoefficients {};
        std::array<double, 4> surfaceFastStateCoefficients {};
        std::array<double, 4> surfaceSlowStateCoefficients {};
        std::array<double, 4> surfaceStateColorCoefficients {};
        std::array<double, 4> surfaceInteractionCoefficients {};
        double kernelPivotHz = 1000.0;
        std::array<double, 4> perOrderKernelHz {};
    };

    struct RuntimeCoefficients
    {
        double attack = 0.0;
        double release = 0.0;
        double slowAttack = 0.0;
        double slowRelease = 0.0;
        double highpassPole = 0.0;
        double lowpassPole = 0.0;
    };

    void advanceParameters() noexcept;
    void refreshExecutionTopology() noexcept;
    void refreshKernelCoefficients() noexcept;
    void snapContinuousParametersToTarget() noexcept;
    [[nodiscard]] bool continuousParametersAreAtTarget() const noexcept;
    double processOne(double input, std::size_t channel) noexcept;
    double filterForNonlinearBranch(double input, ChannelState& state) const noexcept;
    double blockResidualDc(double residual, double& previousInput,
                           double& previousOutput) const noexcept;
    double envelopeThresholdModel(double input, double envelope,
                                  ChannelState& state) const noexcept;
    double gainThenShapeModel(double input, double envelope, double& gained,
                              ChannelState& state) const noexcept;
    double smoothRmsGainModel(double input, double envelope, double& gained,
                              ChannelState& state) const noexcept;
    double statefulParallelResidualModel(double input, double envelope,
                                         double& gained,
                                         ChannelState& state) const noexcept;
    double round3SurfaceModel(double input, double gainEnvelope,
                              double fastEnvelope, double slowEnvelope,
                              double& gained, ChannelState& state) const noexcept;
    double applySmoothRmsGain(double input, double envelope,
                              double& stateAmount) const noexcept;
    [[nodiscard]] double smoothStateAmount(double envelope) const noexcept;
    double applyRound3Kernel(double input, std::size_t orderIndex,
                             ChannelState& state) const noexcept;
    double onePoleKernel(double input, double pole,
                         double& filterState) const noexcept;
    double integratedKernel(double input, double integratedGain,
                            double& filterState) const noexcept;

    template <typename Sample>
    void processSampleFrameInternal(Sample* samples, std::size_t numChannels) noexcept;

    template <typename Sample>
    void processBlockInternal(Sample* const* channels,
                              std::size_t numChannels,
                              std::size_t numSamples) noexcept;

    static RmsColorParameters sanitise(const RmsColorParameters& parameters) noexcept;
    static ProgramStateParameters round14StateParameters(
        const RmsColorParameters& parameters) noexcept;
    static ProgramStateParityParameters round14CandidateParameters(
        const RmsColorParameters& parameters) noexcept;
    static double quadraticAnchor(double amount, double atZero,
                                  double atHalf, double atOne) noexcept;
    static double bernsteinColour(double color) noexcept;
    static double shapedCurve(double input, double shape, double color) noexcept;
    static double shapedCurvePrimitive(double input, double shape,
                                       double evenCoefficient) noexcept;
    static double compactShapedCurve(double input, double shape,
                                     double evenCoefficient) noexcept;
    static double compactShapedCurvePrimitive(double input, double shape,
                                               double evenCoefficient) noexcept;
    static double compactShapedCurveSecondPrimitive(
        double input, double shape, double evenCoefficient) noexcept;
    double antialiasedShapedCurve(double input, double shape,
                                 double evenCoefficient, int route,
                                   ChannelState& state) const noexcept;
    [[nodiscard]] double applyAdaa2Alignment(
        ChannelState& state, double value, bool alreadyDelayedOne,
        int path) const noexcept;
    static double stateSeparatedCurve(double input, double baseShape, double color,
                                      double stateAmount, double colorFollow,
                                      double curveDepth) noexcept;
    void updateRuntimeCoefficients(
        double attackMs, double releaseMs, double slowAttackMs, double slowReleaseMs,
        double lowHz, double highHz, RuntimeCoefficients& result,
        std::array<double, 6>& inputs) const noexcept;

    struct KernelCoefficients
    {
        double cutoffHz = -1.0;
        double pole = 0.0;
        double integratedGain = 0.0;
    };
    std::array<KernelCoefficients, 4> kernelCoefficients_ {};

    double sampleRate_ = 44100.0;
    double parameterStep_ = 1.0;
    double programStateAmountStep_ = 1.0;
    double currentProgramStateAmount_ = 0.0;
    double dcPole_ = 0.999;
    double compactCarrierCoefficient_ = 0.0;
    // Round 10 是一个内部研究拓扑，不是一个可编程的产品控
    // 制。其枚举值只能在 prepare()/reset() 之后
    // 第一个处理的采样点之前选择；热点拓扑请求在失败时会关闭。
    RmsExecutionPolicy executionPolicy_ = RmsExecutionPolicy::LegacyExact;
    bool programStateActive_ = true;
    bool round14Active_ = true;
    bool processingStarted_ = false;
    std::vector<ChannelState> channelStates_;
    RmsColorParameters targetParameters_ {};
    ContinuousParameters current_ {};
    RuntimeCoefficients currentCoefficients_ {};
    RuntimeCoefficients targetCoefficients_ {};
    std::array<double, 6> currentRuntimeInputs_ { -1, -1, -1, -1, -1, -1 };
    std::array<double, 6> targetRuntimeInputs_ { -1, -1, -1, -1, -1, -1 };
    bool continuousParametersSettled_ = true;
    bool runtimeCoefficientsSettled_ = true;
    bool programStateAmountSettled_ = true;
};

} // 命名空间 amplab
