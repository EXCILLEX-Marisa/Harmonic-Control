#pragma once

#include <JuceHeader.h>
#include "../HarmonicControlProcessor.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace harmonicui
{
// Offline product probe after a fixed 2 s preroll, not live audio. Long attack/
// release settings can still be settling; this is a finite-window probe.
// dBFS uses peak sine amplitude: a full-scale sine has a 0 dBFS fundamental.
struct HarmonicProbeResult
{
    bool valid { false };
    std::uint64_t generation { 0 };
    int modeIndex { 0 }, routeIndex { 0 }, latencySamples { 0 };
    double sampleRate { 48000.0 }, frequencyHz { 1000.0 };
    float inputPeak { 0.25f };
    std::array<float, 9> harmonicDbfs { -120, -120, -120, -120, -120, -120, -120, -120, -120 };
    std::array<double, 10> harmonicRms {};
    int harmonicCount { 9 };
    bool thdAvailable { false };
    float thdPercent { 0 }, evenRatio { 0 }, oddRatio { 0 };
    std::array<float, 48> xyInput {}, xyOutput {};
};

// Editor owns this worker. Both public methods run on the message thread.
// The live audio thread never renders the probe or takes the publication lock.
class HarmonicProbeAnalysis final : private juce::Thread
{
public:
    HarmonicProbeAnalysis() : Thread("Harmonic product probe") { startThread(); }
    ~HarmonicProbeAnalysis() override
    {
        signalThreadShouldExit();
        notify();
        stopThread(-1); // Cancellation checked at every 256-sample block.
    }
    void request(const juce::ValueTree& snapshot)
    {
        jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
        const juce::ScopedLock lock(mutex_);
        pendingState_ = snapshot.createCopy();
        generation_.fetch_add(1, std::memory_order_release);
        pending_ = true;
        latestReady_ = false;
        notify();
    }
    bool takeLatest(HarmonicProbeResult& result)
    {
        jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
        const juce::ScopedLock lock(mutex_);
        if (!latestReady_ || latest_.generation != generation_.load(std::memory_order_acquire))
            return false;
        result = latest_;
        latestReady_ = false;
        return true;
    }

private:
    bool cancelled(std::uint64_t generation) const noexcept
    {
        return threadShouldExit() || generation != generation_.load(std::memory_order_acquire);
    }
    void run() override
    {
        while (!threadShouldExit())
        {
            juce::ValueTree state;
            std::uint64_t generation = 0;
            {
                const juce::ScopedLock lock(mutex_);
                if (pending_)
                {
                    state = pendingState_;
                    generation = generation_.load(std::memory_order_acquire);
                    pending_ = false;
                }
            }
            if (!state.isValid()) { wait(200); continue; }
            HarmonicProbeResult result;
            if (render(state, generation, result))
            {
                const juce::ScopedLock lock(mutex_);
                if (!cancelled(generation)) { latest_ = result; latestReady_ = true; }
            }
        }
    }
    bool render(const juce::ValueTree& state, std::uint64_t generation, HarmonicProbeResult& result)
    {
        if (cancelled(generation)) return false;
        HarmonicControlAudioProcessor probe;
        probe.parameters.replaceState(state.createCopy());
        // Listening controls do not alter the probe's normal-output measurement.
        // Input/output gain, filters, terminal clip and guard remain in the path.
        for (const auto* id : { "delta_mode", "bypass" })
            if (auto* parameter = probe.parameters.getParameter(id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(0.0f));
        const auto value = [&probe](const char* id)
        {
            if (const auto* parameter = probe.parameters.getRawParameterValue(id))
                return static_cast<int>(parameter->load());
            return 0;
        };
        result.generation = generation;
        result.modeIndex = value("hc_mode");
        result.routeIndex = value("hc_harmonic_source_v2");
        result.harmonicCount = result.modeIndex == 0 && value(amplab::harmonicOrdersEnable) != 0 ? 10 : 9;
        constexpr int blockSize = 256, settlingSamples = 96000, analysisSamples = 4800;
        constexpr double twoPi = 6.28318530717958647692;
        probe.setRateAndBufferSizeDetails(result.sampleRate, blockSize);
        probe.prepareToPlay(result.sampleRate, blockSize);
        juce::AudioBuffer<float> block(2, blockSize);
        juce::MidiBuffer midi;
        std::array<double, 10> real {}, imaginary {};
        const auto harmonics = static_cast<std::size_t>(result.harmonicCount);
        const int totalSamples = settlingSamples + analysisSamples;
        for (int position = 0; position < totalSamples; position += blockSize)
        {
            if (cancelled(generation)) return false;
            const int count = std::min(blockSize, totalSamples - position);
            block.setSize(2, count, false, false, true);
            for (int sample = 0; sample < count; ++sample)
            {
                const float input = result.inputPeak * static_cast<float>(
                    std::sin(twoPi * static_cast<double>((position + sample) % 48) / 48.0));
                block.setSample(0, sample, input);
                block.setSample(1, sample, input);
            }
            probe.processBlock(block, midi);
            // getMeters reads the DSP latency atomic, including updates whose
            // host notification is still queued on the message thread.
            result.latencySamples = probe.getMeters().latencySamples;
            for (int sample = 0; sample < count; ++sample)
            {
                const int absolute = position + sample;
                if (absolute < settlingSamples) continue;
                const double output = block.getSample(0, sample);
                if (!std::isfinite(output)) return false;
                const double phase = twoPi * static_cast<double>(absolute % 48) / 48.0;
                for (std::size_t harmonic = 0; harmonic < harmonics; ++harmonic)
                {
                    real[harmonic] += output * std::cos(phase * static_cast<double>(harmonic + 1));
                    imaginary[harmonic] -= output * std::sin(phase * static_cast<double>(harmonic + 1));
                }
                if (absolute >= totalSamples - 48)
                {
                    const auto point = static_cast<std::size_t>(absolute - (totalSamples - 48));
                    const int delayedPhase = ((absolute - result.latencySamples) % 48 + 48) % 48;
                    result.xyInput[point] = result.inputPeak * static_cast<float>(
                        std::sin(twoPi * static_cast<double>(delayedPhase) / 48.0));
                    result.xyOutput[point] = static_cast<float>(output);
                }
            }
        }
        double evenEnergy = 0.0, oddEnergy = 0.0;
        for (std::size_t harmonic = 0; harmonic < harmonics; ++harmonic)
        {
            const double peak = 2.0 * std::hypot(real[harmonic], imaginary[harmonic]) / analysisSamples;
            result.harmonicRms[harmonic] = peak / std::sqrt(2.0);
            if (harmonic == 0) continue;
            result.harmonicDbfs[harmonic - 1] = static_cast<float>(
                std::max(-120.0, 20.0 * std::log10(std::max(peak, 1.0e-12))));
            const double energy = result.harmonicRms[harmonic] * result.harmonicRms[harmonic];
            ((harmonic + 1) % 2 == 0 ? evenEnergy : oddEnergy) += energy;
        }
        const double distortionEnergy = evenEnergy + oddEnergy;
        result.thdAvailable = result.harmonicRms[0] > 1.0e-6;
        if (result.thdAvailable)
            result.thdPercent = static_cast<float>(100.0 * std::sqrt(distortionEnergy) / result.harmonicRms[0]);
        if (distortionEnergy > 1.0e-16)
        {
            result.evenRatio = static_cast<float>(evenEnergy / distortionEnergy);
            result.oddRatio = static_cast<float>(oddEnergy / distortionEnergy);
        }
        result.valid = result.harmonicRms[0] > 1.0e-10;
        probe.releaseResources();
        return !cancelled(generation);
    }
    juce::CriticalSection mutex_;
    juce::ValueTree pendingState_;
    bool pending_ { false }, latestReady_ { false };
    std::atomic<std::uint64_t> generation_ { 0 };
    HarmonicProbeResult latest_;
};
} // namespace harmonicui
