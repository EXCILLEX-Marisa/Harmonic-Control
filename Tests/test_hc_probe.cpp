#include <JuceHeader.h>
#include "harmonic_product/HarmonicControlProcessor.h"
#include "harmonic_product/ui/HarmonicProbeAnalysis.h"
#include "harmonic_product/ui/HarmonicSpectrumDisplay.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
void set(HarmonicControlAudioProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "missing parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
harmonicui::HarmonicProbeResult awaitProbe(harmonicui::HarmonicProbeAnalysis& worker)
{
    harmonicui::HarmonicProbeResult result;
    const auto start = juce::Time::getMillisecondCounterHiRes();
    while (juce::Time::getMillisecondCounterHiRes() - start < 30000.0)
    {
        if (worker.takeLatest(result)) return result;
        juce::Thread::sleep(5);
    }
    throw std::runtime_error("probe did not complete within 30 s");
}
}
int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        HarmonicControlAudioProcessor processor;
        // Independent mathematical anchor: zero residual and no resampling,
        // neutral filters/gain => y[n] = 0.25 sin(2 pi n / 48).
        set(processor, "oversampling", 0);
        set(processor, "hc_mode", 0);
        set(processor, "hc_round4_candidate", 0);
        set(processor, "hc_topology", 0);
        set(processor, "hc_drive_db", 0);
        set(processor, "hc_residual_mix", 0);
        harmonicui::HarmonicProbeAnalysis worker;
        worker.request(processor.parameters.copyState());
        auto unity = awaitProbe(worker);
        require(unity.valid, "identity probe is invalid");
        require(std::abs(unity.harmonicRms[0] - 0.25 / std::sqrt(2.0)) < 1.0e-6,
                "H1 RMS differs from analytic sine amplitude");
        require(unity.thdPercent < 0.001f, "identity generated unexpected H2-H9");
        for (std::size_t i = 0; i < unity.xyInput.size(); ++i)
            require(std::abs(unity.xyInput[i] - unity.xyOutput[i]) < 1.0e-6f,
                    "PDC-aligned identity loop differs from y=x");
        require(harmonicui::HarmonicSpectrumDisplay::barHeightFraction(-20.0f)
                > harmonicui::HarmonicSpectrumDisplay::barHeightFraction(-80.0f),
                "higher harmonic level must give a taller bar");
        // Probe includes actual product input/output gain.
        set(processor, "input_db", 6);
        worker.request(processor.parameters.copyState());
        auto gained = awaitProbe(worker);
        require(std::abs(gained.harmonicRms[0] - 0.25 / std::sqrt(2.0) * std::pow(10.0, 6.0 / 20.0)) < 2.0e-6,
                "probe ignored product input gain");
        // Forced normal output must be invariant to listening monitor/bypass.
        set(processor, "delta_mode", 1);
        set(processor, "bypass", 1);
        worker.request(processor.parameters.copyState());
        auto monitored = awaitProbe(worker);
        require(std::abs(monitored.harmonicRms[0] - gained.harmonicRms[0]) < 1.0e-7,
                "listening controls leaked into fixed probe");
        // Latest request wins even if another render has already started.
        const auto nextGeneration = monitored.generation + 2;
        worker.request(processor.parameters.copyState());
        set(processor, "input_db", 0);
        worker.request(processor.parameters.copyState());
        auto newest = awaitProbe(worker);
        require(newest.generation == nextGeneration, "stale generation was published");
        require(std::abs(newest.harmonicRms[0] - unity.harmonicRms[0]) < 1.0e-7,
                "latest snapshot did not replace stale input gain");
        require(!worker.takeLatest(newest), "result was delivered more than once");
        // Independent cubic reference: y=x+0.06*x^3 at Drive=0 dB,
        // giving H1=A+3*0.06*A^3/4 and |H3|=0.06*A^3/4.
        set(processor, "hc_harmonic_source_v2", 2);
        set(processor, "hc_residual_mix", 1);
        worker.request(processor.parameters.copyState());
        auto cubic = awaitProbe(worker);
        constexpr double amplitude = 0.25;
        constexpr double thirdPeak = 0.06 * amplitude * amplitude * amplitude / 4.0;
        constexpr double fundamentalPeak = amplitude + 3.0 * thirdPeak;
        require(std::abs(cubic.harmonicRms[0] - fundamentalPeak / std::sqrt(2.0)) < 1.0e-7,
                "cubic H1 differs from independent polynomial reference");
        require(std::abs(cubic.harmonicRms[2] - thirdPeak / std::sqrt(2.0)) < 1.0e-8,
                "cubic H3 differs from independent polynomial reference");
        require(std::abs(cubic.harmonicDbfs[1] - 20.0 * std::log10(thirdPeak)) < 0.001,
                "cubic H3 dBFS has incorrect amplitude convention");
        require(std::abs(cubic.thdPercent - 100.0 * thirdPeak / fundamentalPeak) < 0.0001,
                "THD differs from independent cubic H3/H1 reference");
        require(cubic.oddRatio > 0.9999f && cubic.evenRatio < 0.0001f,
                "pure cubic harmonic energy is not odd");
        std::cout << "HC_PROBE_ANALYTIC_IDENTITY_GAIN_MONITOR_GENERATION_OK\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
