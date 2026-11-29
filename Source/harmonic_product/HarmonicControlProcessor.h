#pragma once

#include <JuceHeader.h>

#include "dsp/HardDetailClipper.h"
#include "dsp/HarmonicControl.h"
#include "dsp/HostRateCeilingGuard.h"
#include "dsp/PostHardClipper.h"
#include "dsp/RmsColor.h"
#include "HarmonicOrders.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// 保留 Round151 HC 路由，追加同套件实现的 RMS Color 模式。
// 既有参数顺序和映射冻结，两种模式共用 I/O、监视、质量策略与预设。
class HarmonicControlAudioProcessor final : public juce::AudioProcessor,
                                            private juce::AsyncUpdater
{
public:
    HarmonicControlAudioProcessor();
    ~HarmonicControlAudioProcessor() override;

    void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }
    juce::AudioProcessorParameter* getBypassParameter() const override
    {
        return parameters.getParameter("bypass");
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void restoreParameterState(const juce::ValueTree& restored);

    struct MeterSnapshot
    {
        float inputPeakDb { -100.0f };
        float outputPeakDb { -100.0f };
        bool guardActive { false };
        int latencySamples { 0 };
        int effectiveOversampling { 1 };
    };

    MeterSnapshot getMeters() const noexcept;
    void setEditorActive(bool active) noexcept
    {
        editorActive.store(active, std::memory_order_relaxed);
    }

    int getActiveOversamplingFilterIndex() const noexcept
    {
        return activeOversamplingFilter.load(std::memory_order_relaxed);
    }

    juce::AudioProcessorValueTreeState parameters;

private:
    static constexpr std::size_t numOversamplingChoices = 4;
    static constexpr std::size_t numOversamplingFilters = 2;
    static constexpr std::size_t maxSupportedChannels = 2;
    static constexpr std::size_t kelvinM1ResidualOversamplingIndex = 3;
    // 最高质量的等波纹FIR过采样在很大程度上比原始IIR路径
    // 具有更长的宿主速率延迟。保持此固定容量线路足够大，以适应
    // 每个支持的FIR因子，而不进行process()分配。
    static constexpr std::size_t kelvinM1CleanDelayCapacity = 1024;

    enum class OversamplingFilter : int
    {
        MinimumPhaseIIR = 0,
        LinearPhaseFIR
    };

    // 与追加的 hc_mode 选择索引一致。
    enum class Engine : int
    {
        HarmonicControl = 0,
        RmsColor
    };

    enum class DeltaMode : int
    {
        Output = 0,
        FullResidual,
        NonlinearResidual,
        GainModulationResidual,
        TerminalClipResidual
    };

    template <typename Sample>
    struct ProcessingState
    {
        std::unique_ptr<amplab::HarmonicOrders<Sample>> harmonicOrders;
        bool harmonicOrdersActive = false;
        using OversamplerBank = std::array<
            std::unique_ptr<juce::dsp::Oversampling<Sample>>,
            numOversamplingChoices>;
        std::array<OversamplerBank, numOversamplingFilters> oversamplers;
        // JUCE 内置的整数延迟模式使用一个 Thiran
        // 分数延迟全通滤波器。这适用于最小相位路径，但在线
        // 性相位 FIR 之后会重新引入高频相位弯曲。对于
        // FIR，我们改用在最终过采样率下添加 0 到 7
        // 个纯采样点，使总宿主延迟为整数而不使用全通滤波器。
        std::array<std::array<std::size_t, numOversamplingChoices>,
                   numOversamplingFilters>
            oversamplingAlignmentDelaySamples {};
        std::array<
            std::array<
                std::array<std::array<Sample, 8>, maxSupportedChannels>,
                numOversamplingChoices>,
            numOversamplingFilters> oversamplingAlignmentDelay {};
        std::array<
            std::array<std::array<std::size_t, maxSupportedChannels>,
                       numOversamplingChoices>,
            numOversamplingFilters> oversamplingAlignmentWrite {};
        std::array<amplab::HarmonicControl, numOversamplingChoices> harmonic;
        std::array<amplab::RmsColor, numOversamplingChoices> rmsColor;
        std::array<amplab::HarmonicControl, numOversamplingChoices> kelvinM1Residual;
        // 在固定 O8 Kelvin 非线性残差发生器前后，
        // 由宿主采样率路径负责 Round78 的 Pre／逆补偿／Post 处理段。
        amplab::HarmonicControl kelvinM1Shaping;
        // 硬细节是一个全信号削波器，而不是一个HC残差生成
        // 器。它拥有Drive，两个半波膝点，以及在所选过
        // 采样域中选择的细节分配器。
        std::array<amplab::HardDetailClipper, numOversamplingChoices>
            harmonicHardDetailClipper;
        std::array<amplab::PostHardClipper, numOversamplingChoices>
            harmonicPostClipper;
        // 凯文路线将延迟的原始干净信号与其固定的O8残差在
        // 宿主速率下重新组合，因此其可选的后削波器拥有一个
        // 匹配的宿主速率状态，而不是假装居住在残差银行中。
        amplab::PostHardClipper kelvinPostClipper;

        amplab::NoiseAwareM1Kernel kelvinM1HostKernel;
        std::array<amplab::NoiseAwareM1Kernel::State, maxSupportedChannels>
            kelvinM1HostState {};
        std::array<std::array<Sample, kelvinM1CleanDelayCapacity>,
                   maxSupportedChannels> kelvinM1CleanDelay {};
        std::array<std::size_t, maxSupportedChannels>
            kelvinM1CleanDelayWrite {};

        juce::AudioBuffer<Sample> dryInput;
        juce::AudioBuffer<Sample> delayedDry;
        juce::AudioBuffer<Sample> kelvinConditioned;
        juce::AudioBuffer<Sample> kelvinDelayedClean;
        std::vector<Sample> dryDelay;
        std::size_t dryDelayCapacity = 0;
        std::size_t dryDelayWrite = 0;
        std::size_t preparedChannels = 0;
        std::size_t activeOversampling = numOversamplingChoices;
        int activeEngine = -1;
        // 智能限制器的上限保护级也是每个公共监视器的固定八
        // 采样对齐线。记住当前哪个信号家族拥有该线，以便监
        // 视器切换不能从 previously 选择的监视
        // 器中回放采样。
        int activeSmartGuardFeed = -1;
        bool activeHarmonicPostClip = false;
        bool activeHarmonicHardDetail = false;
        bool activeKelvinRoute = false;
        amplab::HarmonicRound4Candidate latchedHarmonicRound4
            = amplab::HarmonicRound4Candidate::Legacy;
        bool harmonicRound4Latched = false;
        int maximumBlockSize = 0;
        double sampleRate = 48000.0;
        OversamplingFilter latchedOversamplingFilter
            = OversamplingFilter::MinimumPhaseIIR;
        bool oversamplingFilterLatched = false;

        juce::SmoothedValue<Sample, juce::ValueSmoothingTypes::Linear> inputGain;
        juce::SmoothedValue<Sample, juce::ValueSmoothingTypes::Linear> outputGain;
        amplab::HostRateCeilingGuard publicCeilingGuard;

        void prepare(double newSampleRate,
                     int newMaximumBlockSize,
                     std::size_t channels,
                     OversamplingFilter filter);
        void reset();
        void resetOversamplingAlignment(
            std::size_t filterIndex,
            std::size_t oversamplingIndex) noexcept;
        void applyOversamplingAlignmentDelay(
            juce::dsp::AudioBlock<Sample>& block,
            std::size_t oversamplingIndex) noexcept;
        double getEffectiveOversamplingLatency(
            std::size_t oversamplingIndex) const noexcept;
        void writeDelayedDry(const juce::AudioBuffer<Sample>& source,
                             juce::AudioBuffer<Sample>& destination,
                             int numSamples,
                             int requestedLatencySamples) noexcept;
    };

    template <typename Sample>
    void process(juce::AudioBuffer<Sample>& buffer);

    template <typename Sample>
    void processOversampled(ProcessingState<Sample>& state,
                            juce::AudioBuffer<Sample>& buffer,
                            std::size_t oversamplingIndex,
                            Engine engine,
                            DeltaMode deltaMode);

    template <typename Sample>
    void processKelvinM1Oversampled(ProcessingState<Sample>& state,
                                    juce::AudioBuffer<Sample>& buffer,
                                    DeltaMode deltaMode);

    template <typename Sample>
    void updateEngineParameters(ProcessingState<Sample>& state, std::size_t oversamplingIndex,
                                bool updateAllEngines = false);

    template <typename Sample>
    int calculateLatency(const ProcessingState<Sample>& state,
                         std::size_t oversamplingIndex,
                         Engine engine) const noexcept;

    float value(const char* parameterId) const noexcept;
    bool harmonicOrdersSelected() const noexcept;
    amplab::HarmonicOrdersParameters harmonicOrdersParameters() const noexcept;
    void updateReportedLatency(int newLatency, bool synchronous = false);
    void handleAsyncUpdate() override;

    ProcessingState<float> floatState;
    ProcessingState<double> doubleState;
    std::atomic<int> reportedLatency { 0 };
    std::atomic<int> activeOversamplingFilter { 0 };
    std::atomic<int> effectiveOversampling { 1 };
    std::atomic<bool> editorActive { false };
    std::atomic<float> inPeakDb { -100.0f };
    std::atomic<float> outPeakDb { -100.0f };
    std::atomic<bool> guardActive { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicControlAudioProcessor)
};
