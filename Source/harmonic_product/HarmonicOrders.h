#pragma once

#include "dsp/HarmonicQuadrature.h"
#include "dsp/HarmonicOrderFrequency.h"
#include "dsp/HarmonicOrderInteraction.h"
#include "dsp/HarmonicOrderOscillator.h"
#include "dsp/HarmonicOrderOutput.h"
#include "dsp/HarmonicOrderPhase.h"
#include "dsp/HarmonicOrderSaturation.h"
#include "dsp/HarmonicOrderShaping.h"
#include "dsp/HarmonicOrderState.h"
#include "dsp/HarmonicOrderThirdOscillator.h"
#include "dsp/HarmonicOrderTopology.h"

#include <JuceHeader.h>

#include <memory>

namespace amplab
{
enum class OrderSubharmonic { off, half, quarter, third, eighth };

struct HarmonicOrdersParameters
{
    std::array<float, harmonicOrderCount> amplitudes { 1.0f };
    std::array<float, harmonicOrderCount> phasesDegrees {};
    OrderPhaseSettings phase;
    OrderDetectorSettings detector;
    OrderSensitivitySettings sensitivity;
    float inputDb = 0.0f, outputDb = 0.0f;
    float master = 1.0f, dry = 0.0f, wet = 1.0f;
    bool link = false, bypass = false;
    bool adaptiveQuality = false;
    enum class Monitor { output, fullResidual, nonlinearResidual, terminalResidual, gainResidual };
    Monitor monitor = Monitor::output;
    OrderShapingSettings shaping;
    OrderDynamicsSettings dynamics;
    OrderMemorySettings memory;
    OrderInteractionSettings interaction;
    OrderSubharmonic subharmonic = OrderSubharmonic::off;
    float oscillatorResonance = 80.0f, oscillatorDepth = 0.35f, oscillatorMix = 0.25f;
    OrderTopologySettings topology;
    OrderPeakSettings peakProtection;
    OrderFrequencySettings frequency;
    OrderSaturationSettings saturation;
    float memoryToOscillator = 0.0f, oscillatorToInteraction = 0.0f, harmonicThreshold = 0.0f;
};

inline constexpr auto harmonicOrdersEnable = "hc_orders_enable";
inline constexpr auto harmonicOrdersMaster = "hc_orders_master";
inline constexpr auto harmonicOrdersDry = "hc_orders_dry";
inline constexpr auto harmonicOrdersWet = "hc_orders_wet";
inline constexpr auto orderOscillatorEnableId = "hc_orders_oscillator";
inline constexpr auto orderOscillatorResonanceId = "hc_orders_oscillator_hz";
inline constexpr auto orderOscillatorDepthId = "hc_orders_oscillator_depth";
inline constexpr auto orderOscillatorMixId = "hc_orders_oscillator_mix";
inline constexpr auto orderOscillatorExtendedId = "hc_orders_oscillator_extended";
inline constexpr auto orderMemoryToOscillatorId = "hc_orders_memory_to_oscillator";
inline constexpr auto orderOscillatorToInteractionId = "hc_orders_oscillator_to_imd";
inline constexpr auto orderHarmonicThresholdId = "hc_orders_harmonic_threshold";
inline constexpr auto orderQualityId = "hc_orders_quality";
inline constexpr std::array<const char*, harmonicOrderCount> harmonicOrderAmplitudeIds {
    "hc_order_h1_amp", "hc_order_h2_amp", "hc_order_h3_amp", "hc_order_h4_amp",
    "hc_order_h5_amp", "hc_order_h6_amp", "hc_order_h7_amp", "hc_order_h8_amp",
    "hc_order_h9_amp", "hc_order_h10_amp"
};
inline constexpr std::array<const char*, harmonicOrderCount> harmonicOrderPhaseIds {
    "hc_order_h1_phase", "hc_order_h2_phase", "hc_order_h3_phase", "hc_order_h4_phase",
    "hc_order_h5_phase", "hc_order_h6_phase", "hc_order_h7_phase", "hc_order_h8_phase",
    "hc_order_h9_phase", "hc_order_h10_phase"
};

template <typename Sample>
class HarmonicOrders final
{
public:
    static constexpr int oversamplingFactor = 8;

    void prepare(double sampleRate, int maxBlock, int channels)
    {
        rate_ = sampleRate;
        channels_ = channels;
        shaping_.prepare(sampleRate,oversamplingFactor);
        frequency_.prepare(sampleRate,oversamplingFactor);
        saturation_.prepare(sampleRate*oversamplingFactor);
        peakProtection_.prepare(sampleRate);
        nonlinearState_.prepare(sampleRate);
        sensitivity_.prepare(sampleRate);
        phaseModulator_.prepare(sampleRate);
        interaction_.prepare(sampleRate*oversamplingFactor);
        oscillator_.prepare(sampleRate);
        quarterPump_.prepare(sampleRate);
        quarterOscillator_.prepare(sampleRate);
        thirdOscillator_.prepare(sampleRate);
        for (auto& oscillator : eighthOscillators_)
            oscillator.prepare(sampleRate);
        for (int ch = 0; ch < channels_; ++ch)
            quadrature_[static_cast<std::size_t>(ch)].prepare(sampleRate);

        baseband_.setSize(2*channels_, maxBlock);
        alignedDry_.setSize(channels_, maxBlock);
        alignedAuxiliary_.setSize(channels_, maxBlock);
        alignedImdActivity_.setSize(channels_, maxBlock);
        adaptiveFactor_ = rate_ >= 176400.0 ? 2 : rate_ >= 88200.0 ? 4 : 8;
        const auto prepareBank = [this,maxBlock](std::size_t index, int stages)
        {
            banks_[index] = std::make_unique<juce::dsp::Oversampling<Sample>>(
                static_cast<std::size_t>(2*channels_), static_cast<std::size_t>(stages),
                juce::dsp::Oversampling<Sample>::filterHalfBandFIREquiripple, true, false);
            banks_[index]->initProcessing(static_cast<std::size_t>(maxBlock));
        };
        prepareBank(0,3);
        if (adaptiveFactor_ != oversamplingFactor)
            prepareBank(1,adaptiveFactor_ == 4 ? 2 : 1);
        else
            banks_[1].reset();
        oversampler_ = banks_[0].get();
        wideFactor_ = oversamplingFactor;
        const auto ticks = bankTicks(*oversampler_,wideFactor_);
        const auto bankLatency = (ticks+oversamplingFactor-1)/oversamplingFactor;
        bankPaddings_[0] = static_cast<std::size_t>(bankLatency*oversamplingFactor-ticks);
        bankPaddings_[1] = banks_[1] != nullptr
            ? static_cast<std::size_t>(std::max(0,bankLatency*adaptiveFactor_-bankTicks(*banks_[1],adaptiveFactor_))) : 0;
        bankPadding_ = bankPaddings_[0];
        for (auto& line : oversampledPadding_)
            line.resize(std::max(bankPaddings_[0],bankPaddings_[1]));
        latency_ = quadrature_[0].latency() + bankLatency;
        // Measure the interpolation delay alone. getLatencyInSamples() includes
        // decimation, which follows the nonlinear stage and its control input.
        for (std::size_t bank = 0; bank < banks_.size(); ++bank)
            if (banks_[bank] != nullptr)
            {
                const auto factor = bank == 0 ? oversamplingFactor : adaptiveFactor_;
                controlDelays_[bank] = quadrature_[0].latency() + interpolationDelay(*banks_[bank],factor);
            }
        controlDelay_ = controlDelays_[0];
        sensitivityHistory_.resize(static_cast<std::size_t>(latency_));
        sensitivityFrames_.resize(static_cast<std::size_t>(maxBlock));
        phaseModHistory_.resize(static_cast<std::size_t>(latency_));
        phaseModFrames_.resize(static_cast<std::size_t>(maxBlock));
        topology_.prepare(sampleRate,maxBlock,latency_,0,oversamplingFactor,quadrature_[0].latency());
        for (auto& channel : dryHistory_)
            channel.resize(static_cast<std::size_t>(latency_));
        for (auto& channel : oscillatorHistory_)
            channel.resize(static_cast<std::size_t>(latency_));
        for (auto& channel : gainHistory_)
            channel.resize(static_cast<std::size_t>(latency_));
        reset();
    }

    int latency(bool finalPeakProtection = false) const noexcept
    {
        return latency_ + (finalPeakProtection ? HarmonicOrderOutput<Sample>::latency : 0);
    }

    int effectiveOversampling(bool adaptiveQuality) const noexcept
    {
        return adaptiveQuality ? adaptiveFactor_ : oversamplingFactor;
    }
    bool peakProtectionActive() const noexcept { return peakProtectionActive_; }

    void reset() noexcept
    {
        if (oversampler_)
            oversampler_->reset();
        shaping_.reset();
        frequency_.reset();
        saturation_.reset();
        peakProtection_.reset();
        nonlinearState_.reset();
        sensitivity_.reset();
        std::fill(sensitivityHistory_.begin(),sensitivityHistory_.end(),
                  SensitivityFrame{HarmonicOrderSensitivity::unity(),HarmonicOrderSensitivity::unity()});
        sensitivityTail_ = 0;
        phaseModulator_.reset();
        std::fill(phaseModHistory_.begin(),phaseModHistory_.end(),PhaseModFrame{PhaseMod::unity(),PhaseMod::unity()});
        phaseModTail_ = 0;
        interaction_.reset();
        oscillator_.reset();
        quarterPump_.reset();
        quarterOscillator_.reset();
        thirdOscillator_.reset();
        for (auto& oscillator : eighthOscillators_)
            oscillator.reset();
        oscillatorRunning_ = false;
        quarterRunning_ = false;
        thirdRunning_ = false;
        eighthRunning_ = false;
        topology_.reset();
        for (auto& filter : quadrature_)
            filter.reset();
        for (auto& line : dryHistory_)
            std::fill(line.begin(),line.end(),Sample{});
        for (auto& line : oscillatorHistory_)
            std::fill(line.begin(),line.end(),Sample{});
        for (auto& line : gainHistory_)
            std::fill(line.begin(),line.end(),Sample{});
        for (auto& line : oversampledPadding_)
            std::fill(line.begin(),line.end(),Sample{});
        delayCursor_ = 0;
        paddingCursor_ = 0;
        initialized_ = false;
    }

    void process(juce::AudioBuffer<Sample>& buffer, const HarmonicOrdersParameters& settings) noexcept
    {
        peakProtectionActive_ = false;
        if (!oversampler_)
        {
            buffer.clear();
            return;
        }

        selectQuality(settings.adaptiveQuality);
        setTargets(settings);
        const bool shape = settings.shaping.enabled;
        shaping_.set(settings.shaping);
        frequency_.set(settings.frequency);
        saturation_.set(settings.saturation);
        const auto frequencyDrive = frequency_.drivesInput();
        const auto saturation = saturation_.active();
        const auto modulateImd = oscillatorToInteraction_.isSmoothing() || oscillatorToInteraction_.getTargetValue() != Sample{};
        std::array<bool,harmonicOrderCount> branchEq {};
        bool anyBranchEq = false;
        for (std::size_t k = 0; k < harmonicOrderCount; ++k)
            if ((branchEq[k] = frequency_.filtersOrder(k)))
            {
                anyBranchEq = true;
                highestActiveOrder_ = std::max(highestActiveOrder_,k);
            }
        auto topologySettings = settings.topology;
        const auto distributedMemory = settings.phase.mode != OrderPhaseModMode::uniform;
        phaseModulator_.set(settings.phase,distributedMemory ? topologySettings.memoryPhaseDegrees : 0.0);
        if (distributedMemory)
            topologySettings.memoryPhaseDegrees = 0.0f;
        const bool phaseModActive = phaseModulator_.active();
        const bool usePhaseMod = phaseModActive || phaseModTail_ > 0;
        nonlinearState_.set(settings.dynamics,settings.memory,settings.detector,phaseModulator_.needsOnset());
        sensitivity_.set(settings.sensitivity,settings.detector.mode);
        const bool sensitivityActive = sensitivity_.active();
        const bool useSensitivity = sensitivityActive || sensitivityTail_ > 0;
        const bool stateful = settings.dynamics.enabled || settings.memory.enabled || nonlinearState_.detectorActive();
        interaction_.set(settings.interaction);
        topology_.set(topologySettings);
        const bool coupling = topology_.hasCoupling();
        const bool feedback = topology_.usesFeedback();
        const bool routeState = topology_.isParallel() || coupling;
        using Monitor = HarmonicOrdersParameters::Monitor;
        const bool nonlinear = settings.monitor == Monitor::nonlinearResidual;
        const bool terminal = settings.monitor == Monitor::terminalResidual;
        const bool gainMonitor = settings.monitor == Monitor::gainResidual;
        const bool protectOutput = settings.peakProtection.enabled;
        const bool fullResidual = settings.monitor == Monitor::fullResidual && !settings.bypass;
        peakProtection_.set(settings.peakProtection,protectOutput && !settings.bypass
                            && (settings.monitor == Monitor::output || fullResidual));
        const auto samples = static_cast<std::size_t>(buffer.getNumSamples());
        const auto activeChannels = std::min(channels_,buffer.getNumChannels());
        auto packed = juce::dsp::AudioBlock<Sample>(baseband_).getSubBlock(0,samples);
        if (activeChannels < channels_)
            packed.clear();

        for (std::size_t i = 0; i < samples; ++i)
        {
            const auto inputGain = input_.getNextValue();
            const auto resonance = oscillatorResonance_.getNextValue();
            const auto rawDepth = oscillatorDepth_.getNextValue();
            const auto memoryToOscillator = memoryToOscillator_.getNextValue();
            const auto oscillatorToImd = oscillatorToInteraction_.getNextValue();
            const auto mix = oscillatorMix_.getNextValue();
            const auto quarterMix = quarterMix_.getNextValue();
            const auto thirdMix = thirdMix_.getNextValue();
            const auto eighthMix = eighthMix_.getNextValue();
            const bool oscillatorActive = mix != Sample{};
            const bool quarterActive = quarterMix != Sample{};
            const bool thirdActive = thirdMix != Sample{};
            const bool eighthActive = eighthMix != Sample{};
            if (!oscillatorActive && oscillatorRunning_)
                oscillator_.reset();
            if (!quarterActive && quarterRunning_)
            {
                quarterPump_.reset();
                quarterOscillator_.reset();
            }
            if (!thirdActive && thirdRunning_)
                thirdOscillator_.reset();
            if (!eighthActive && eighthRunning_)
                for (auto& oscillator : eighthOscillators_)
                    oscillator.reset();
            oscillatorRunning_ = oscillatorActive;
            quarterRunning_ = quarterActive;
            thirdRunning_ = thirdActive;
            eighthRunning_ = eighthActive;
            if (shape)
                shaping_.advancePre();
            if (frequencyDrive)
                frequency_.advanceInput();
            std::array<double,2> driven {};
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const auto channel = static_cast<std::size_t>(ch);
                const auto input = buffer.getReadPointer(ch)[i];
                auto& delayed = dryHistory_[channel][delayCursor_];
                alignedDry_.getWritePointer(ch)[i] = delayed;
                delayed = input;
                const auto amplified = static_cast<double>(input*inputGain);
                const auto depth = memoryToOscillator == Sample{} ? static_cast<double>(rawDepth)
                    : rawDepth*(1.0+0.60*memoryToOscillator*std::clamp(nonlinearState_.memoryState(channel),-1.0,1.0));
                auto& delayedOscillator = oscillatorHistory_[channel][delayCursor_];
                if (modulateImd)
                {
                    const auto later = (delayCursor_ + static_cast<std::size_t>(latency_-quadrature_[0].latency()))
                                       % oscillatorHistory_[channel].size();
                    alignedImdActivity_.getWritePointer(ch)[i] = oscillatorToImd*oscillatorHistory_[channel][later];
                }
                if (!gainMonitor)
                    alignedAuxiliary_.getWritePointer(ch)[i] = delayedOscillator;
                delayedOscillator = oscillatorActive
                    ? static_cast<Sample>(oscillator_.tick(amplified,channel,resonance,depth))*mix
                    : Sample{};
                if (quarterActive)
                {
                    const auto baseHz = std::min(static_cast<double>(resonance),250.0);
                    const auto pump = quarterPump_.tick(amplified,channel,2.0*baseHz,depth);
                    const auto subharmonic = quarterOscillator_.tick(std::tanh(4.0*pump),channel,baseHz,0.22);
                    delayedOscillator += static_cast<Sample>(subharmonic)*quarterMix;
                }
                if (thirdActive)
                    delayedOscillator += static_cast<Sample>(
                        thirdOscillator_.tick(amplified,channel,resonance,depth))*thirdMix;
                if (eighthActive)
                {
                    const auto baseHz = std::min(static_cast<double>(resonance),125.0);
                    const auto fast = eighthOscillators_[0].tick(amplified,channel,4.0*baseHz,depth);
                    const auto middle = eighthOscillators_[1].tick(std::tanh(4.0*fast),channel,2.0*baseHz,0.22);
                    const auto slow = eighthOscillators_[2].tick(std::tanh(4.0*middle),channel,baseHz,0.22);
                    delayedOscillator += static_cast<Sample>(slow)*eighthMix;
                }
                driven[channel] = shape ? shaping_.pre(amplified,channel) : amplified;
                if (frequencyDrive)
                    driven[channel] = frequency_.drive(driven[channel],channel,nonlinearState_.sagState(channel));
            }
            if (routeState)
            {
                auto conditioned = driven;
                if (stateful)
                    nonlinearState_.process(conditioned,activeChannels);
                topology_.processInput(i,driven,conditioned,activeChannels);
            }
            else if (stateful)
                nonlinearState_.process(driven,activeChannels);
            const auto readControl = (useSensitivity || usePhaseMod)
                ? (delayCursor_+sensitivityHistory_.size()-static_cast<std::size_t>(controlDelay_)) % sensitivityHistory_.size() : 0;
            if (useSensitivity)
            {
                for (int ch = 0; ch < activeChannels; ++ch)
                {
                    const auto channel = static_cast<std::size_t>(ch);
                    sensitivityHistory_[delayCursor_][channel] = sensitivityActive
                        ? sensitivity_.process(channel,nonlinearState_.detectorReading(channel))
                        : HarmonicOrderSensitivity::unity();
                    sensitivityFrames_[i][channel] = sensitivityHistory_[readControl][channel];
                }
                sensitivityTail_ = sensitivityActive ? latency_ : std::max(0,sensitivityTail_-1);
            }
            if (usePhaseMod)
            {
                phaseModulator_.advance();
                for (int ch = 0; ch < activeChannels; ++ch)
                {
                    const auto channel = static_cast<std::size_t>(ch);
                    phaseModHistory_[delayCursor_][channel] = phaseModActive
                        ? phaseModulator_.process(channel,nonlinearState_.memoryState(channel),
                                                  nonlinearState_.phaseDynamicsState(channel),nonlinearState_.onsetState(channel))
                        : PhaseMod::unity();
                    phaseModFrames_[i][channel] = phaseModHistory_[readControl][channel];
                }
                phaseModTail_ = phaseModActive ? latency_ : std::max(0,phaseModTail_-1);
            }
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const auto channel = static_cast<std::size_t>(ch);
                auto& gainResidual = gainHistory_[channel][delayCursor_];
                if (gainMonitor)
                    alignedAuxiliary_.getWritePointer(ch)[i] = gainResidual;
                gainResidual = static_cast<Sample>(nonlinearState_.gainResidual(channel));
                if (coupling)
                    topology_.observe(i,channel,nonlinearState_.sagState(channel),nonlinearState_.memoryState(channel));
                const auto z = quadrature_[channel].process(driven[channel]);
                packed.getChannelPointer(channel*2)[i] = static_cast<Sample>(z.real());
                packed.getChannelPointer(channel*2+1)[i] = static_cast<Sample>(z.imag());
            }
            if (++delayCursor_ == dryHistory_[0].size())
                delayCursor_ = 0;
        }

        auto wide = oversampler_->processSamplesUp(packed);
        const auto firstOrder = nonlinear ? std::size_t{1} : std::size_t{0};
        const auto wideFactor = static_cast<std::size_t>(wideFactor_);
        for (std::size_t i = 0; i < wide.getNumSamples(); ++i)
        {
            const auto nativeIndex = i/wideFactor;
            const auto threshold = harmonicThreshold_.getNextValue();
            interaction_.advance();
            if (feedback)
                topology_.advanceWide();
            if (shape)
                shaping_.advanceClip();
            if (anyBranchEq)
                frequency_.advanceOrders();
            if (saturation)
                saturation_.advance();
            std::array<std::complex<Sample>, harmonicOrderCount> coefficients;
            for (std::size_t k = 0; k < harmonicOrderCount; ++k)
            {
                const auto phase = phase_[k].next();
                const auto amplitude = amplitude_[k].getNextValue();
                if (k <= highestActiveOrder_)
                    coefficients[k] = {static_cast<Sample>(amplitude*phase.real()),
                                       static_cast<Sample>(amplitude*phase.imag())};
            }

            for (auto ch = 0; ch < channels_; ++ch)
            {
                const auto channel = static_cast<std::size_t>(ch);
                const auto inPhase = wide.getChannelPointer(channel*2);
                const auto quadrature = wide.getChannelPointer(channel*2+1);
                const auto modifiers = coupling ? topology_.modifiers(nativeIndex,channel)
                                                : OrderTopologyModifiers{};
                const auto* drive = useSensitivity && ch < activeChannels ? &sensitivityFrames_[nativeIndex][channel] : nullptr;
                const auto* phaseMod = usePhaseMod && ch < activeChannels ? &phaseModFrames_[nativeIndex][channel] : nullptr;
                const std::complex<Sample> rotation(static_cast<Sample>(modifiers.phaseCos),
                                                    static_cast<Sample>(modifiers.phaseSin));
                std::complex<Sample> z(inPhase[i], quadrature[i]);
                const auto power = std::norm(z);
                if (power > Sample{1})
                    z /= std::sqrt(power);
                Sample gate {1};
                if (threshold > Sample{})
                {
                    const auto slope = std::clamp((std::min(Sample{1},std::sqrt(power))-threshold)
                                                  /static_cast<Sample>(0.12),Sample{},Sample{1});
                    gate = slope*slope*(Sample{3}-Sample{2}*slope);
                }

                Sample sum {};
                Sample fundamental {};
                auto order = z;
                for (auto k = std::size_t{0}; k <= highestActiveOrder_; ++k)
                {
                    auto harmonic = order*coefficients[k];
                    if (phaseMod != nullptr)
                        harmonic *= std::complex<Sample>((*phaseMod)[k]);
                    auto contribution = coupling && k != 0
                        ? static_cast<Sample>(modifiers.amplitude)*(harmonic*rotation).real()
                        : harmonic.real();
                    if (k != 0 && threshold > Sample{})
                        contribution *= gate;
                    if (drive != nullptr && k != 0)
                        contribution *= static_cast<Sample>((*drive)[k-1]);
                    if (branchEq[k])
                        contribution = static_cast<Sample>(frequency_.filter(contribution,k,channel));
                    if (shape && k == 0)
                        fundamental = contribution;
                    else if (k >= firstOrder)
                        sum += contribution;
                    order *= z;
                }
                const auto imdModulator = modulateImd && ch < activeChannels
                    ? static_cast<double>(alignedImdActivity_.getReadPointer(ch)[nativeIndex]) : 0.0;
                const auto interaction = interaction_.process(
                    {static_cast<double>(z.real()),static_cast<double>(z.imag())},channel,imdModulator);
                if (interaction != 0.0)
                    sum += static_cast<Sample>(interaction);
                if (shape && !nonlinear)
                {
                    sum += fundamental;
                    if (feedback)
                        sum = static_cast<Sample>(topology_.processFeedback(sum,channel));
                    if (saturation)
                        sum = static_cast<Sample>(saturation_.process(sum,drive != nullptr ? drive->back() : 1.0));
                    const auto clipped = static_cast<Sample>(shaping_.clip(sum,modifiers.curvature));
                    sum = terminal ? clipped - sum : clipped;
                }
                else
                {
                    if (feedback)
                        sum = static_cast<Sample>(topology_.processFeedback(sum,channel));
                    if (saturation && !nonlinear && !terminal)
                        sum = static_cast<Sample>(saturation_.process(sum,drive != nullptr ? drive->back() : 1.0));
                }
                if (bankPadding_ != 0)
                    std::swap(sum,oversampledPadding_[channel][paddingCursor_]);
                inPhase[i] = sum;
                quadrature[i] = {};
            }
            if (bankPadding_ != 0 && ++paddingCursor_ == bankPadding_)
                paddingCursor_ = 0;
        }

        oversampler_->processSamplesDown(packed);
        for (std::size_t i = 0; i < samples; ++i)
        {
            if (shape)
                shaping_.advancePost();
            const auto dryGain = dry_.getNextValue();
            const auto wetGain = wet_.getNextValue();
            const auto outputGain = output_.getNextValue();
            std::array<Sample,2> frame {}, dryReference {};
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const auto dry = alignedDry_.getReadPointer(ch)[i];
                const auto channel = static_cast<std::size_t>(ch);
                auto wetSample = packed.getChannelPointer(channel*2)[i];
                if (topology_.isParallel())
                    wetSample = static_cast<Sample>(topology_.processOutput(i,channel,wetSample,!terminal && !nonlinear));
                const auto auxiliary = alignedAuxiliary_.getReadPointer(ch)[i];
                if (!terminal && !gainMonitor && auxiliary != Sample{})
                    wetSample += auxiliary;
                const auto wet = (shape ? static_cast<Sample>(shaping_.post(wetSample,channel))
                                        : wetSample)*wetGain;
                Sample result {};
                if (settings.bypass)
                    result = dry;
                else
                    switch (settings.monitor)
                    {
                        case HarmonicOrdersParameters::Monitor::output:
                            result = (dry*dryGain + wet)*outputGain;
                            break;
                        case HarmonicOrdersParameters::Monitor::fullResidual:
                            result = (dry*dryGain + wet)*outputGain;
                            if (!protectOutput)
                                result -= dry;
                            break;
                        case HarmonicOrdersParameters::Monitor::nonlinearResidual:
                            result = wet*outputGain;
                            break;
                        case HarmonicOrdersParameters::Monitor::terminalResidual:
                            if (shape)
                                result = wet*outputGain;
                            break;
                        case HarmonicOrdersParameters::Monitor::gainResidual:
                            result = auxiliary*wetGain*outputGain;
                            break;
                    }
                frame[channel] = result;
                dryReference[channel] = dry;
            }
            if (protectOutput)
                peakProtectionActive_ = peakProtection_.process(frame,dryReference,
                    static_cast<std::size_t>(activeChannels),fullResidual) || peakProtectionActive_;
            for (int ch = 0; ch < activeChannels; ++ch)
                buffer.getWritePointer(ch)[i] = frame[static_cast<std::size_t>(ch)];
        }
    }

private:
    using Ramp = juce::SmoothedValue<Sample>;
    using SensitivityFrame = std::array<HarmonicOrderSensitivity::Gains,2>;
    using PhaseMod = HarmonicPhaseModulator<harmonicOrderCount>;
    using PhaseModFrame = std::array<PhaseMod::Rotations,2>;

    static int interpolationDelay(juce::dsp::Oversampling<Sample>& bank,int factor)
    {
        juce::AudioBuffer<Sample> impulse(1,1);
        impulse.setSample(0,0,Sample{1});
        // The impulse response may span more than the maximum host block.
        // Stream one sample at a time through the already prepared bank.
        int peakIndex = 0;
        Sample peak {};
        const auto length = static_cast<int>(std::ceil(bank.getLatencyInSamples()))*2+1;
        for (int i = 0; i < length; ++i)
        {
            const auto wide = bank.processSamplesUp(juce::dsp::AudioBlock<const Sample>(impulse));
            const auto* samples = wide.getChannelPointer(0);
            for (int j = 0; j < factor; ++j)
                if (std::abs(samples[j]) > peak)
                {
                    peak = std::abs(samples[j]);
                    peakIndex = i*factor+j;
                }
            impulse.setSample(0,0,Sample{});
        }
        bank.reset();
        return (peakIndex+factor/2)/factor;
    }

    static int bankTicks(const juce::dsp::Oversampling<Sample>& bank, int factor) noexcept
    {
        const auto exact = bank.getLatencyInSamples()*factor;
        const auto ticks = juce::roundToInt(exact);
        jassert(std::abs(exact-ticks) < 1.0e-4);
        return ticks;
    }

    void selectQuality(bool adaptive) noexcept
    {
        const auto index = static_cast<std::size_t>(adaptive && banks_[1] != nullptr);
        auto* next = banks_[index].get();
        if (next == oversampler_)
            return;
        oversampler_ = next;
        oversampler_->reset();
        wideFactor_ = effectiveOversampling(adaptive);
        controlDelay_ = controlDelays_[index];
        bankPadding_ = bankPaddings_[index];
        paddingCursor_ = 0;
        for (auto& line : oversampledPadding_)
            std::fill(line.begin(),line.end(),Sample{});
        const auto wideRate = rate_*wideFactor_;
        shaping_.prepare(rate_,wideFactor_);
        frequency_.prepare(rate_,wideFactor_);
        saturation_.prepare(wideRate);
        interaction_.prepare(wideRate);
        topology_.setWideRate(wideRate);
        for (auto& coefficient : amplitude_)
            coefficient.reset(wideRate,0.010);
        for (auto& phase : phase_)
            phase.setRate(wideRate);
        harmonicThreshold_.reset(wideRate,0.010);
    }

    static float finiteRange(float value, float minimum, float maximum, float fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(value,minimum,maximum) : fallback;
    }

    void setTargets(const HarmonicOrdersParameters& p) noexcept
    {
        const auto target = [this](Ramp& ramp, double rate, Sample value)
        {
            if (!initialized_)
            {
                ramp.reset(rate,0.010);
                ramp.setCurrentAndTargetValue(value);
            }
            else
                ramp.setTargetValue(value);
        };
        const auto inputDb = finiteRange(p.inputDb,-24.0f,24.0f,0.0f);
        const auto outputDb = finiteRange(p.outputDb,-24.0f,24.0f,0.0f);
        const auto gain = [](float db)
        {
            return static_cast<Sample>(juce::Decibels::decibelsToGain(db));
        };

        target(input_,rate_,gain(inputDb));
        target(dry_,rate_,static_cast<Sample>(finiteRange(p.dry,0.0f,1.0f,0.0f)));
        target(wet_,rate_,static_cast<Sample>(finiteRange(p.wet,0.0f,1.0f,1.0f))
                        * (p.link ? gain(-inputDb) : Sample{1}));
        target(output_,rate_,gain(outputDb));
        target(oscillatorResonance_,rate_,finiteRange(p.oscillatorResonance,20.0f,500.0f,80.0f));
        target(oscillatorDepth_,rate_,finiteRange(p.oscillatorDepth,0.0f,0.45f,0.35f));
        const auto subharmonicMix = finiteRange(p.oscillatorMix,0.0f,1.0f,0.25f);
        target(oscillatorMix_,rate_,p.subharmonic == OrderSubharmonic::half ? subharmonicMix : 0.0f);
        target(quarterMix_,rate_,p.subharmonic == OrderSubharmonic::quarter ? subharmonicMix : 0.0f);
        target(thirdMix_,rate_,p.subharmonic == OrderSubharmonic::third ? subharmonicMix : 0.0f);
        target(eighthMix_,rate_,p.subharmonic == OrderSubharmonic::eighth ? subharmonicMix : 0.0f);
        target(memoryToOscillator_,rate_,finiteRange(p.memoryToOscillator,-1.0f,1.0f,0.0f));
        target(oscillatorToInteraction_,rate_,finiteRange(p.oscillatorToInteraction,-1.0f,1.0f,0.0f));
        target(harmonicThreshold_,rate_*wideFactor_,finiteRange(p.harmonicThreshold,0.0f,0.9f,0.0f));

        highestActiveOrder_ = 0;
        const auto master = finiteRange(p.master,0.0f,1.0f,1.0f);
        const auto h1 = finiteRange(p.phasesDegrees[0],-180.0f,180.0f,0.0f);
        for (std::size_t k = 0; k < harmonicOrderCount; ++k)
        {
            const auto amplitude = finiteRange(p.amplitudes[k],0.0f,1.0f,k==0 ? 1.0f : 0.0f)*master;
            const auto trim = finiteRange(p.phasesDegrees[k],-180.0f,180.0f,0.0f);
            const auto phase = harmonicPhaseDegrees(k,h1,trim,p.phase);
            const auto wideRate = rate_*wideFactor_;
            if (!initialized_)
                phase_[k].setRate(wideRate);
            phase_[k].setTarget(juce::degreesToRadians(phase),!initialized_);
            target(amplitude_[k],wideRate,amplitude);
            if (amplitude > 0 || amplitude_[k].isSmoothing())
                highestActiveOrder_ = k;
        }
        initialized_ = true;
    }

    std::array<HarmonicQuadrature, 2> quadrature_;
    HarmonicOrderShaping shaping_;
    HarmonicOrderFrequency frequency_;
    HarmonicOrderSaturation saturation_;
    HarmonicOrderOutput<Sample> peakProtection_;
    HarmonicOrderState nonlinearState_;
    HarmonicOrderSensitivity sensitivity_;
    PhaseMod phaseModulator_;
    HarmonicOrderInteraction interaction_;
    HarmonicOrderOscillator oscillator_, quarterPump_, quarterOscillator_;
    std::array<HarmonicOrderOscillator,3> eighthOscillators_;
    HarmonicOrderThirdOscillator thirdOscillator_;
    HarmonicOrderTopology topology_;
    std::array<std::vector<Sample>,2> dryHistory_, oscillatorHistory_, gainHistory_;
    std::array<std::vector<Sample>,2> oversampledPadding_;
    std::vector<SensitivityFrame> sensitivityHistory_, sensitivityFrames_;
    std::vector<PhaseModFrame> phaseModHistory_, phaseModFrames_;
    juce::AudioBuffer<Sample> baseband_, alignedDry_, alignedAuxiliary_, alignedImdActivity_;
    std::array<std::unique_ptr<juce::dsp::Oversampling<Sample>>,2> banks_;
    juce::dsp::Oversampling<Sample>* oversampler_ = nullptr;
    std::array<Ramp,harmonicOrderCount> amplitude_;
    std::array<HarmonicPhaseRamp,harmonicOrderCount> phase_;
    Ramp input_, dry_, wet_, output_;
    Ramp oscillatorResonance_, oscillatorDepth_, oscillatorMix_, quarterMix_, thirdMix_, eighthMix_;
    Ramp memoryToOscillator_, oscillatorToInteraction_, harmonicThreshold_;
    double rate_ = 48000.0;
    int channels_ = 0, latency_ = 0, wideFactor_ = oversamplingFactor, adaptiveFactor_ = oversamplingFactor;
    std::array<std::size_t,2> bankPaddings_ {};
    std::array<int,2> controlDelays_ {};
    int controlDelay_ = 0, sensitivityTail_ = 0, phaseModTail_ = 0;
    std::size_t delayCursor_ = 0, highestActiveOrder_ = 0;
    std::size_t bankPadding_ = 0, paddingCursor_ = 0;
    bool initialized_ = false, oscillatorRunning_ = false, quarterRunning_ = false, thirdRunning_ = false, eighthRunning_ = false;
    bool peakProtectionActive_ = false;
};
} // namespace amplab
