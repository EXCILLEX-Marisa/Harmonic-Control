#include <JuceHeader.h>
#include "harmonic_product/HarmonicControlProcessor.h"
#include "dsp/RmsColor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int maximumBlock = 257;
constexpr double pi = 3.14159265358979323846;
using Processor = HarmonicControlAudioProcessor;

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

std::string errorLabel(double error)
{
    std::ostringstream stream;
    stream.precision(17);
    stream << error;
    return stream.str();
}

void set(Processor& p, const char* id, float raw)
{
    auto* parameter = p.parameters.getParameter(id);
    require(parameter != nullptr, std::string("missing parameter ") + id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(raw));
}

float get(Processor& p, const char* id)
{
    auto* raw = p.parameters.getRawParameterValue(id);
    require(raw != nullptr, std::string("missing raw ") + id);
    return raw->load();
}

void configure(Processor& p, int model = 2, int profile = 1,
               int os = 0, int filter = 0, int delta = 0, bool adaa2 = false)
{
    set(p, "hc_mode", 1);
    set(p, "rms_model", static_cast<float>(model));
    set(p, "rms_harmonic_profile", static_cast<float>(profile));
    set(p, "oversampling", static_cast<float>(os));
    set(p, "oversampling_filter", static_cast<float>(filter));
    set(p, "delta_mode", static_cast<float>(delta));
    set(p, "rms_drive_db", 12);
    set(p, "rms_headroom_db", -3);
    set(p, "rms_color", 0.42f);
    set(p, "rms_attack_ms", 4);
    set(p, "rms_release_ms", 130);
    set(p, "rms_ratio", 3);
    set(p, "rms_mix", 0.7f);
    set(p, "rms_band_enabled", 1);
    set(p, "rms_low_hz", 120);
    set(p, "rms_high_hz", 7000);
    set(p, "rms_h2", 0.05f);
    set(p, "rms_h3", -0.03f);
    // HC topology must have no effect on RMS routing, protection, or PDC.
    set(p, "hc_round4_candidate", 1);
    set(p, "hc_harmonic_source_v2", 4);
    set(p, "hc_post_hard_clip", 1);
    set(p, "harmonic_antialias_candidate", adaa2 ? 1.0f : 0.0f);
    set(p, "adaa_quality", adaa2 ? 1.0f : 0.0f);
}

template <typename T>
juce::AudioBuffer<T> stimulus(int count = 8197, bool silence = false)
{
    juce::AudioBuffer<T> b(2, count);
    for (int ch = 0; ch < 2; ++ch)
        for (int n = 0; n < count; ++n)
        {
            auto t = n / kSampleRate;
            auto envelope = (n % 2011) < 1400 ? 0.85 : 0.09;
            auto value = envelope * (std::sin(2 * pi * (ch == 0 ? 997 : 743) * t)
                + 0.15 * std::sin(2 * pi * 7019 * t + ch));
            b.setSample(ch, n, silence ? T{} : static_cast<T>(value));
        }
    return b;
}

template <typename T>
juce::AudioBuffer<T> render(Processor& p, const juce::AudioBuffer<T>& input,
                          bool irregular = true)
{
    juce::AudioBuffer<T> result(input);
    constexpr std::array<int, 7> pattern { 1, 17, 257, 3, 64, 129, 11 };
    std::size_t block = 0;
    for (int offset = 0; offset < result.getNumSamples();)
    {
        const int count = std::min(result.getNumSamples() - offset,
                                  irregular ? pattern[block++ % pattern.size()] : maximumBlock);
        juce::AudioBuffer<T> part(result.getArrayOfWritePointers(), 2, offset, count);
        juce::MidiBuffer midi;
        p.processBlock(part, midi);
        offset += count;
    }
    return result;
}

template <typename T>
double difference(const juce::AudioBuffer<T>& a, const juce::AudioBuffer<T>& b)
{
    require(a.getNumSamples() == b.getNumSamples(), "comparison length");
    double error = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int n = 0; n < a.getNumSamples(); ++n)
        {
            require(std::isfinite(a.getSample(ch, n)) && std::isfinite(b.getSample(ch, n)),
                    "nonfinite audio in comparison");
            error = std::max(error, std::abs(static_cast<double>(a.getSample(ch, n))
                                           - static_cast<double>(b.getSample(ch, n))));
        }
    return error;
}

amplab::RmsColorParameters oracleParameters(Processor& p)
{
    amplab::RmsColorParameters r;
    r.model = static_cast<amplab::RmsColorModel>(static_cast<int>(get(p, "rms_model")));
    r.harmonicProfile = static_cast<amplab::RmsHarmonicProfile>(
        static_cast<int>(get(p, "rms_harmonic_profile")));
    r.headroomDb = get(p, "rms_headroom_db");
    r.color = get(p, "rms_color");
    r.attackMs = get(p, "rms_attack_ms");
    r.releaseMs = get(p, "rms_release_ms");
    r.driveDb = get(p, "rms_drive_db");
    r.mix = get(p, "rms_mix");
    r.ratio = get(p, "rms_ratio");
    r.kneeWidthDb = get(p, "rms_knee_width_db");
    r.makeupDb = get(p, "rms_makeup_db");
    r.colorFollow = get(p, "rms_color_follow");
    r.curveDepth = get(p, "rms_curve_depth");
    r.dualState = get(p, "rms_dual_state") >= 0.5f;
    r.slowAttackMs = get(p, "rms_slow_attack_ms");
    r.slowReleaseMs = get(p, "rms_slow_release_ms");
    r.stateBlend = get(p, "rms_state_blend");
    r.basisScale = get(p, "rms_basis_scale");
    r.oddColorScale = get(p, "rms_odd_color_scale");
    r.bandEnabled = get(p, "rms_band_enabled") >= 0.5f;
    r.lowHz = get(p, "rms_low_hz");
    r.highHz = get(p, "rms_high_hz");
    r.harmonicCoefficients[0] = get(p, "rms_h2");
    r.harmonicCoefficients[1] = get(p, "rms_h3");
    r.adaaEnabled = get(p, "harmonic_antialias_candidate") >= 0.5f;
    r.adaaQuality = static_cast<amplab::ResidualAdaaQuality>(
        static_cast<int>(get(p, "adaa_quality")));
    r.adaa2AlignmentSamples = 1;
    return r;
}

// This is a product integration oracle from the original suite's DSP core.
// It checks wiring and Delta selection, not independent mathematical correctness.
// The existing Python RMS references remain the algorithm correctness gate.
template <typename T>
void testCoreOracle()
{
    const auto input = stimulus<T>();
    const double tolerance = std::is_same_v<T, float> ? 2e-6 : 1e-11;
    for (int model = 0; model < 4; ++model)
        for (int profile = 0; profile < 2; ++profile)
            for (bool adaa2 : { false, true })
                for (int delta = 0; delta < 5; ++delta)
                {
                    auto pStorage = std::make_unique<Processor>();
                    auto& p = *pStorage;
                    configure(p, model, profile, 0, 0, delta, adaa2);
                    p.prepareToPlay(kSampleRate, maximumBlock);
                    auto actual = render(p, input);
                    auto expected = input;
                    amplab::RmsColor core;
                    core.prepare(kSampleRate, 2);
                    core.setParameters(oracleParameters(p));
                    core.reset();
                    std::array<T, 2> frame {};
                    const int delay = adaa2 ? 1 : 0;
                    for (int n = 0; n < input.getNumSamples(); ++n)
                    {
                        for (int ch = 0; ch < 2; ++ch) frame[ch] = input.getSample(ch, n);
                        core.processSampleFrame(frame.data(), 2);
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            T value = frame[ch];
                            if (delta == 1)
                                value -= n >= delay ? input.getSample(ch, n - delay) : T{};
                            if (delta == 2) value = static_cast<T>(core.getLastNonlinearResidual(ch));
                            if (delta == 3) value = static_cast<T>(core.getLastGainResidual(ch));
                            if (delta == 4) value = T{};
                            expected.setSample(ch, n, value);
                        }
                    }
                    const auto error = difference(actual, expected);
                    require(error < tolerance, "core oracle model=" + std::to_string(model)
                        + " profile=" + std::to_string(profile) + " delta=" + std::to_string(delta)
                        + " ADAA2=" + std::to_string(adaa2) + " error=" + errorLabel(error));
                    require(p.getLatencySamples() == delay, "RMS 1x PDC contaminated by HC topology");
                }
}

template <typename T>
void testOversamplingAndBypass()
{
    auto input = stimulus<T>(4099);
    const double tolerance = std::is_same_v<T, float> ? 3e-6 : 1e-10;
    for (int os = 0; os < 4; ++os)
        for (int filter = 0; filter < 2; ++filter)
            for (bool adaa2 : { false, true })
            {
                auto normalStorage = std::make_unique<Processor>();
                auto splitStorage = std::make_unique<Processor>();
                auto fullDeltaStorage = std::make_unique<Processor>();
                auto bypassStorage = std::make_unique<Processor>();
                auto& normal = *normalStorage;
                auto& split = *splitStorage;
                auto& fullDelta = *fullDeltaStorage;
                auto& bypass = *bypassStorage;
                for (auto* p : { &normal, &split, &fullDelta, &bypass })
                {
                    configure(*p, 2, 1, os, filter, 0, adaa2);
                    p->prepareToPlay(kSampleRate, maximumBlock);
                }
                set(fullDelta, "delta_mode", 1);
                set(bypass, "bypass", 1);
                auto wet = render(normal, input, false);
                auto fragmented = render(split, input, true);
                auto delta = render(fullDelta, input);
                auto dry = render(bypass, input);
                // JUCE's half-band IIR snaps internal states to zero at every
                // block boundary (juce_Oversampling.cpp:374/433), using the
                // same 1e-8 threshold even for double (JUCE_SNAP_TO_ZERO in
                // juce_FloatVectorOperations.h:40). Different partitions can
                // therefore differ below this floor. First observed 4x double
                // IIR difference: 1.7444646663073056e-9. Only this comparison
                // has a 2e-8 allowance; FIR/native and Delta/PDC keep their
                // original strict tolerances. No golden audio hash changes.
                const double partitionTolerance = std::is_same_v<T, double>
                    && filter == 0 && os > 0 ? 2e-8 : tolerance;
                const auto partitionError = difference(wet, fragmented);
                require(partitionError < partitionTolerance, "oversampling block partition dependence OS="
                    + std::to_string(1 << os) + " filter=" + std::to_string(filter)
                    + " ADAA2=" + std::to_string(adaa2) + " precision="
                    + (std::is_same_v<T, float> ? "float" : "double") + " error=" + errorLabel(partitionError));
                const auto latency = normal.getLatencySamples();
                require(latency == bypass.getLatencySamples(), "bypass PDC differs");
                require(normal.getMeters().effectiveOversampling == (1 << os), "RMS effective OS meter");
                require(normal.getActiveOversamplingFilterIndex() == filter, "filter selection not honored");
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < input.getNumSamples(); ++n)
                    {
                        const T aligned = n >= latency ? input.getSample(ch, n - latency) : T{};
                        require(dry.getSample(ch, n) == aligned, "bypass dry is not PDC aligned");
                        require(std::abs(static_cast<double>(delta.getSample(ch, n))
                            - (static_cast<double>(fragmented.getSample(ch, n)) - aligned)) < tolerance,
                            "full Delta != wet - latency aligned dry");
                    }
            }
}

juce::MemoryBlock encodeState(const juce::ValueTree& state)
{
    juce::MemoryBlock block;
    auto xml = state.createXml();
    juce::AudioProcessor::copyXmlToBinary(*xml, block);
    return block;
}

void testState()
{
    // A product processor owns large fixed DSP banks. Hosts allocate it on
    // the heap; three instances here can exceed Windows' 1 MiB test stack.
    auto pStorage = std::make_unique<Processor>();
    auto& p = *pStorage;
    configure(p);
    set(p, "rms_surface_candidate", 3);
    set(p, "rms_even_state", 0.12f);
    set(p, "rms_program_state_amount", 0.3f);
    juce::MemoryBlock saved;
    p.getStateInformation(saved);
    auto restoredStorage = std::make_unique<Processor>();
    auto& restored = *restoredStorage;
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (auto* parameter : p.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        require(ranged != nullptr, "ranged parameter");
        auto* loaded = restored.parameters.getParameter(ranged->getParameterID());
        require(loaded != nullptr && std::abs(ranged->getValue() - loaded->getValue()) < 1e-6f,
                "new mode state roundtrip mismatch");
    }
    p.prepareToPlay(kSampleRate, maximumBlock);
    restored.prepareToPlay(kSampleRate, maximumBlock);
    auto input = stimulus<float>();
    require(difference(render(p, input), render(restored, input)) == 0, "RMS state roundtrip audio differs");

    auto legacyStorage = std::make_unique<Processor>();
    auto& legacy = *legacyStorage;
    set(legacy, "hc_drive_db", 9);
    auto oldTree = legacy.parameters.copyState();
    for (int index = oldTree.getNumChildren(); --index >= 0;)
    {
        const auto id = oldTree.getChild(index).getProperty("id").toString();
        if (id == "hc_mode" || id.startsWith("rms_")) oldTree.removeChild(index, nullptr);
    }
    const auto oldState = encodeState(oldTree);
    // Loading the same old HC state into an existing RMS instance must reset
    // every absent new control, not inherit the previous preset's values.
    p.setStateInformation(oldState.getData(), static_cast<int>(oldState.getSize()));
    require(get(p, "hc_mode") == 0, "old state inherited RMS mode");
    require(get(p, "rms_color") == 0 && get(p, "rms_program_state_amount") == 0,
            "old state retained RMS preset data");
    p.prepareToPlay(kSampleRate, maximumBlock);
    legacy.prepareToPlay(kSampleRate, maximumBlock);
    require(difference(render(p, input), render(legacy, input)) == 0, "old HC state audio differs");
    restored.setStateInformation("bad state", 9);
    require(get(restored, "hc_mode") == 1, "invalid state altered selected mode");
}

template <typename T>
void testModeSwitchAndRecovery()
{
    const auto input = stimulus<T>(maximumBlock);
    const auto silence = stimulus<T>(maximumBlock, true);
    auto pStorage = std::make_unique<Processor>();
    auto freshStorage = std::make_unique<Processor>();
    auto& p = *pStorage;
    auto& fresh = *freshStorage;
    configure(p, 3, 1, 2, 1, 0, true);
    configure(fresh, 3, 1, 2, 1, 0, true);
    p.prepareToPlay(kSampleRate, maximumBlock);
    fresh.prepareToPlay(kSampleRate, maximumBlock);
    render(p, input);
    set(p, "hc_mode", 0);
    render(p, input);
    set(p, "hc_mode", 1);
    // Re-entering a dormant bank resets its envelope, oversampler, and alignment.
    require(difference(render(p, silence), render(fresh, silence)) == 0,
            "mode switch leaked previous RMS/HC state into silence");
    auto bad = input;
    bad.setSample(0, 0, std::numeric_limits<T>::quiet_NaN());
    bad.setSample(1, 1, std::numeric_limits<T>::infinity());
    bad.setSample(0, 2, -std::numeric_limits<T>::infinity());
    bad.setSample(1, 3, std::numeric_limits<T>::max());
    auto clean = render(p, bad);
    difference(clean, clean);
    for (int n = 0; n < 512; ++n) render(p, silence);
    clean = render(p, silence);
    require(clean.getMagnitude(0, clean.getNumSamples()) < 1e-5,
            "invalid input did not recover into silence");
    // Re-prepare resets both precision banks, at each supported product rate.
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        p.prepareToPlay(rate, maximumBlock);
        auto resetSilence = render(p, silence);
        require(resetSilence.getMagnitude(0, resetSilence.getNumSamples()) == 0,
                "prepare/sample rate reset leaks stale state");
    }
}

template <typename T>
void testInactiveControlsAndHotBanks()
{
    auto changedStorage = std::make_unique<Processor>();
    auto unchangedStorage = std::make_unique<Processor>();
    auto& changed = *changedStorage;
    auto& unchanged = *unchangedStorage;
    for (auto* p : { &changed, &unchanged })
    {
        configure(*p, 2, 1, 2, 0);
        p->prepareToPlay(kSampleRate, maximumBlock);
    }
    const auto input = stimulus<T>(maximumBlock);
    render(changed, input);
    render(unchanged, input);
    set(changed, "hc_round4_candidate", 0);
    set(changed, "hc_harmonic_source_v2", 0);
    set(changed, "hc_post_hard_clip", 0);
    set(changed, "hc_drive_db", 24);
    require(difference(render(changed, input), render(unchanged, input)) == 0,
            "inactive HC controls disturbed active RMS memory");
    const auto silence = stimulus<T>(maximumBlock, true);
    // A bank visited earlier must not reappear with stale oversampling/DC state.
    set(changed, "oversampling", 3);
    render(changed, input);
    set(changed, "oversampling", 2);
    require(render(changed, silence).getMagnitude(0, maximumBlock) == 0,
            "revisiting OS bank leaked stale RMS audio");
    render(changed, input);
    set(changed, "oversampling_filter", 1);
    require(render(changed, silence).getMagnitude(0, maximumBlock) == 0,
            "hot IIR/FIR change leaked stale RMS audio");
}

void testMetersAndOversized()
{
    auto pStorage = std::make_unique<Processor>();
    auto& p = *pStorage;
    configure(p);
    p.setEditorActive(true);
    set(p, "rms_mix", 0);
    p.prepareToPlay(kSampleRate, maximumBlock);
    juce::AudioBuffer<float> loud(2, maximumBlock);
    for (int ch = 0; ch < 2; ++ch)
        for (int n = 0; n < maximumBlock; ++n) loud.setSample(ch, n, 1.2f);
    render(p, loud);
    require(!p.getMeters().guardActive, "RMS unguarded loud output falsely reported guard active");
    set(p, "hc_mode", 0);
    set(p, "hc_harmonic_source_v2", 0);
    set(p, "hc_round4_candidate", 1);
    set(p, "oversampling", 0);
    p.prepareToPlay(kSampleRate, maximumBlock);
    render(p, loud);
    require(p.getMeters().effectiveOversampling == 8, "Kelvin fixed 8x route reported requested 1x");
    juce::AudioBuffer<float> oversized(2, maximumBlock + 1);
    oversized.clear();
    oversized.setSample(0, 0, std::numeric_limits<float>::quiet_NaN());
    oversized.setSample(1, 3, std::numeric_limits<float>::infinity());
    juce::MidiBuffer midi;
    p.processBlock(oversized, midi);
    difference(oversized, oversized);
    require(std::isfinite(p.getMeters().inputPeakDb) && std::isfinite(p.getMeters().outputPeakDb),
            "invalid host samples leaked into meter telemetry");
    require(oversized.getMagnitude(0, oversized.getNumSamples()) == 0,
            "oversized callback should fail closed with silence");
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    std::cout << "HC processor fixture bytes=" << sizeof(Processor)
              << "; allocated on heap as in a host\n" << std::flush;
    try
    {
        testCoreOracle<float>();
        testCoreOracle<double>();
        testOversamplingAndBypass<float>();
        testOversamplingAndBypass<double>();
        testState();
        testModeSwitchAndRecovery<float>();
        testModeSwitchAndRecovery<double>();
        testInactiveControlsAndHotBanks<float>();
        testInactiveControlsAndHotBanks<double>();
        testMetersAndOversized();
        std::cout << "HC_RMS_MODE_OK: original suite core oracle, Delta, float/double, "
                     "1/2/4/8x IIR/FIR, PDC, bypass, state, mode reset, invalid input, meters\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "HC_RMS_MODE_FAIL: " << error.what() << '\n';
        return 1;
    }
}
