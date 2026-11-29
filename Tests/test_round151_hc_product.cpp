#include <JuceHeader.h>

#include "harmonic_product/HarmonicControlProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;

// Round151：Harmonic Control 产品级测试。参数清单冻结、宿主状态
// 往返、双精度冒烟，以及对完整 HC 链路（多条路线）输出样本的
// StableHash128 冻结指纹。指纹防止未来的产品改动在无意识中
// 改变音频路径；与套件的逐位等价由
// analysis/harmonic_product_round151_identity.py 独立证明。

[[noreturn]] void fail(const std::string& message)
{
    throw std::runtime_error(message);
}

void require(bool condition, const std::string& message)
{
    if (! condition)
        fail(message);
}

class StableHash128
{
public:
    void appendByte(std::uint8_t byte) noexcept
    {
        low_ ^= byte;
        low_ *= UINT64_C(1099511628211);

        high_ ^= static_cast<std::uint64_t>(byte) + UINT64_C(0x9e3779b97f4a7c15)
               + (high_ << 6U) + (high_ >> 2U);
        high_ *= UINT64_C(0xd6e8feb86659fd93);
        high_ ^= high_ >> 32U;
    }

    template <typename UInt>
    void appendUnsigned(UInt value) noexcept
    {
        static_assert(std::is_unsigned_v<UInt>);
        for (std::size_t byte = 0; byte < sizeof(UInt); ++byte)
        {
            appendByte(static_cast<std::uint8_t>(
                value >> static_cast<unsigned>(8U * byte)));
        }
    }

    template <typename Sample>
    bool appendSample(Sample value) noexcept
    {
        static_assert(std::numeric_limits<Sample>::is_iec559);
        if (! std::isfinite(value))
            return false;
        if constexpr (std::is_same_v<Sample, float>)
        {
            static_assert(sizeof(float) == sizeof(std::uint32_t));
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            appendUnsigned(bits);
        }
        else
        {
            static_assert(std::is_same_v<Sample, double>);
            static_assert(sizeof(double) == sizeof(std::uint64_t));
            std::uint64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            appendUnsigned(bits);
        }
        return true;
    }

    [[nodiscard]] std::uint64_t low() const noexcept { return low_; }
    [[nodiscard]] std::uint64_t high() const noexcept { return high_; }

private:
    std::uint64_t low_ = UINT64_C(14695981039346656037);
    std::uint64_t high_ = UINT64_C(0x6a09e667f3bcc909);
};

std::uint64_t nextRandom(std::uint64_t& state) noexcept
{
    state ^= state >> 12U;
    state ^= state << 25U;
    state ^= state >> 27U;
    return state * UINT64_C(2685821657736338717);
}

constexpr int kSampleRate = 48000;
constexpr int kBlockSize = 512;
constexpr int kRenderSeconds = 2;
constexpr std::size_t kLegacyParameterCount = 57;
constexpr std::size_t kRc3ParameterCount = 107 + 2*amplab::harmonicOrderCount + 4
                                     + 4*amplab::orderEqIds.size() + 5 + 13 + 5 + 4 + 7 + 3
                                     + 4*amplab::orderBranchEqIds.size() + 8 + 9 + 8 + 3;
constexpr std::array kAddedParameterIds {
    amplab::orderPhaseReferenceId,amplab::orderPhaseSlopeId,amplab::orderPhaseCurvatureId,amplab::orderPhaseOddEvenId,
    amplab::orderDetectorModeId,amplab::orderDetectorPeakAttackId,amplab::orderDetectorPeakReleaseId,
    amplab::orderSensitivityPeakId,amplab::orderSensitivityRmsId,amplab::orderSensitivityCrestId,
    amplab::orderSensitivityReferenceId,amplab::orderSensitivityRangeId,amplab::orderSensitivityTargetId,
    amplab::orderSensitivityTiltId,amplab::orderSensitivityCurvatureId,amplab::orderPhaseModModeId,
    amplab::orderPhaseModSourceId,amplab::orderPhaseModDepthId,amplab::orderPhaseModTiltId,amplab::orderTransientPhaseId
};
constexpr auto kParameterCount = kRc3ParameterCount + kAddedParameterIds.size();

// 参数清单冻结（Round151 预登记 §2：套件 HC 全量 + 全局策略，
// 仅无 engine 选择器）。
const std::vector<juce::String> kLegacyParameterIds = {
    "input_db", "output_db", "oversampling", "delta_mode", "bypass",
    "hc_topology", "hc_drive_db", "hc_defuzz", "hc_cutoff_hz", "hc_slope",
    "hc_residual_mix", "hc_round3_candidate", "hc_round4_candidate",
    "hc_state_attack_ms", "hc_state_release_ms", "hc_state_depth",
    "harmonic_antialias_candidate", "harmonic_extended_adaa_d0_amount",
    "oversampling_filter", "gain_match",
    "hc_waveshaper", "hc_post_hard_clip", "hc_spread",
    "hc_transfer_profile",
    "hc_drive_low_weight", "hc_drive_mid_weight", "hc_drive_high_weight",
    "hc_positive_shape", "hc_negative_shape",
    "hc_shaping_low_pre_db", "hc_shaping_mid_pre_db", "hc_shaping_high_pre_db",
    "hc_shaping_low_post_db", "hc_shaping_mid_post_db", "hc_shaping_high_post_db",
    "hc_shaping_low_hz", "hc_shaping_mid_hz", "hc_shaping_high_hz",
    "hc_shaping_low_filter", "hc_shaping_mid_filter", "hc_shaping_high_filter",
    "adaa_quality",
    "hc_harmonic_source", "hc_saturation_profile",
    "hc_post_clip_detail_preservation",
    "hc_bass_focus_split_hz", "hc_bass_focus_drive", "hc_bass_focus_tone",
    "hc_bass_focus_sustain", "hc_bass_focus_split_mode",
    "hc_bass_focus_dry_db", "hc_bass_focus_wet_db", "hc_bass_focus_top_db",
    "hc_hard_detail_preservation",
    "hc_harmonic_source_v2", "hc_hard_detail_knee", "hc_hard_detail_asymmetry",
};

// Explicit append-only expansion for RMS Color mode. The Round151 HC order,
// defaults, and eight frozen audio hashes below are unchanged.
const std::vector<juce::String> kRmsParameterIds = {
    "hc_mode",
    "rms_model", "rms_headroom_db", "rms_color", "rms_attack_ms", "rms_release_ms",
    "rms_band_enabled", "rms_low_hz", "rms_high_hz", "rms_drive_db", "rms_mix",
    "rms_ratio", "rms_knee_width_db", "rms_makeup_db", "rms_color_follow",
    "rms_curve_depth", "rms_dual_state", "rms_slow_attack_ms", "rms_slow_release_ms",
    "rms_state_blend", "rms_basis_scale", "rms_h2", "rms_h3", "rms_h4", "rms_h5",
    "rms_h6", "rms_h7", "rms_h8", "rms_h9", "rms_odd_color_scale",
    "rms_surface_candidate", "rms_gain_surface_candidate",
    "rms_gain_headroom_c05_delta_db", "rms_gain_headroom_c10_delta_db",
    "rms_gain_ratio_c05_delta", "rms_gain_ratio_c10_delta",
    "rms_gain_knee_c05_delta_db", "rms_gain_knee_c10_delta_db",
    "rms_gain_makeup_c05_delta_db", "rms_gain_makeup_c10_delta_db",
    "rms_even_state", "rms_even_state_color", "rms_odd_state", "rms_odd_state_color",
    "rms_even_color_curve", "rms_odd_color_curve", "rms_order_kernel", "rms_kernel_pivot_hz",
    "rms_program_state_amount", "rms_harmonic_profile",
};

const std::set<juce::String> kExpectedParameterIds = []
{
    std::set<juce::String> result(kLegacyParameterIds.begin(), kLegacyParameterIds.end());
    result.insert(kAddedParameterIds.begin(),kAddedParameterIds.end());
    result.insert(kRmsParameterIds.begin(), kRmsParameterIds.end());
    result.insert(amplab::harmonicOrdersEnable);
    result.insert(amplab::harmonicOrderAmplitudeIds.begin(), amplab::harmonicOrderAmplitudeIds.end());
    result.insert(amplab::harmonicOrderPhaseIds.begin(), amplab::harmonicOrderPhaseIds.end());
    result.insert(amplab::harmonicOrdersMaster);
    result.insert(amplab::harmonicOrdersDry);
    result.insert(amplab::harmonicOrdersWet);
    result.insert(amplab::orderShapingEnableId);
    result.insert(amplab::orderShapingCompensationId);
    result.insert(amplab::orderShapingClipId);
    result.insert(amplab::orderShapingPositiveId);
    result.insert(amplab::orderShapingNegativeId);
    for (const auto& ids : amplab::orderEqIds)
    {
        result.insert(ids.type);
        result.insert(ids.frequency);
        result.insert(ids.gain);
        result.insert(ids.quality);
    }
    result.insert({amplab::orderDynEnableId, amplab::orderDynLinkId, amplab::orderDynThresholdId,
                   amplab::orderDynRatioId, amplab::orderDynKneeId, amplab::orderDynAttackId,
                   amplab::orderDynReleaseId, amplab::orderDynSagId, amplab::orderDynBiasId,
                   amplab::orderMemEnableId, amplab::orderMemAmountId, amplab::orderMemWidthId, amplab::orderMemRateId});
    result.insert({amplab::orderInteractionEnableId, amplab::orderInteractionSplitId,
                   amplab::orderInteractionSumId, amplab::orderInteractionDifferenceId, amplab::orderInteractionCubicId,
                   amplab::orderOscillatorEnableId, amplab::orderOscillatorResonanceId,
                   amplab::orderOscillatorDepthId, amplab::orderOscillatorMixId,
                   amplab::orderTopologyModeId, amplab::orderTopologyParallelBlendId,
                   amplab::orderTopologySagCurvatureId, amplab::orderTopologyMemoryAmplitudeId,
                   amplab::orderTopologyMemoryPhaseId, amplab::orderTopologyFeedbackGainId, amplab::orderTopologyFeedbackMixId});
    result.insert({amplab::orderPeakEnableId, amplab::orderPeakCeilingId, amplab::orderPeakReleaseId});
    result.insert({amplab::orderDriveFrequencyId,amplab::orderDriveStaticId,amplab::orderDriveDynamicId,
                   amplab::orderSaturationTypeId,amplab::orderSaturationDriveId,amplab::orderSaturationMixId,
                   amplab::orderSaturationPositiveId,amplab::orderSaturationNegativeId});
    for (const auto& ids : amplab::orderBranchEqIds)
        result.insert({ids.type,ids.frequency,ids.gain,ids.quality});
    result.insert({amplab::orderDynDetectorHzId,amplab::orderDynDetectorHighId,amplab::orderDynProgramReleaseId,
                   amplab::orderDynTransientId,amplab::orderMemModelId,amplab::orderMemCoercivityId,
                   amplab::orderMemFieldBiasId,amplab::orderMemTransientId,amplab::orderMemoryToThresholdId});
    result.insert({amplab::orderOscillatorExtendedId,amplab::orderMemoryToOscillatorId,
                   amplab::orderOscillatorToInteractionId,amplab::orderHarmonicThresholdId,
                   amplab::orderInteractionFocusHzId,amplab::orderInteractionFocusDbId,amplab::orderInteractionFocusQId,
                   amplab::orderQualityId,amplab::orderBroadbandTypeId,amplab::orderBroadbandHzId,amplab::orderBroadbandQId});
    return result;
}();

struct RenderRow
{
    const char* label;
    std::vector<std::pair<const char*, float>> controls;
    bool doublePrecision = false;
};

const std::vector<RenderRow>& renderRows()
{
    static const std::vector<RenderRow> rows {
        { "default_saturation_4x", {} },
        { "pure_h3", { { "hc_harmonic_source_v2", 0.25f },
                       { "hc_drive_db", 0.6470588f } } },
        { "hard_detail", { { "hc_harmonic_source_v2", 1.0f },
                           { "hc_drive_db", 0.4705882f } } },
        { "post_clip", { { "hc_post_hard_clip", 1.0f } } },
        { "kelvin_m1", { { "hc_round4_candidate", 1.0f } } },
        { "os8_fir", { { "oversampling", 1.0f },
                       { "oversampling_filter", 1.0f } } },
        { "nonlinear_residual_delta", { { "delta_mode", 0.5f } } },
        { "default_saturation_double", {}, true },
    };
    return rows;
}

// 确定性刺激：997 Hz 基波 + 三次谐波 + 伪随机噪声，峰
// 值约 1.15 dBFS 以驱动硬细节/后削波路线。
template <typename Sample>
juce::AudioBuffer<Sample> makeStimulus(std::size_t channels)
{
    juce::AudioBuffer<Sample> buffer(static_cast<int>(channels),
                                     kSampleRate * kRenderSeconds);
    std::uint64_t noiseState = UINT64_C(0x853c49e6748fea9b);
    const auto count = static_cast<std::size_t>(buffer.getNumSamples());
    for (std::size_t sample = 0; sample < count; ++sample)
    {
        const auto t = static_cast<double>(sample) / kSampleRate;
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            const auto random = nextRandom(noiseState);
            const auto centred = static_cast<double>(
                static_cast<std::int32_t>((random >> 40U) & 0x00ffffffU)
                - INT32_C(0x00800000));
            const auto noise = std::ldexp(centred, -24) * 0.4;
            const auto phase = t * (channel == 0 ? 997.0 : 743.0);
            const auto value = 0.85 * std::sin(2.0 * kPi * phase)
                             + 0.18 * std::sin(6.0 * kPi * phase)
                             + noise;
            buffer.setSample(static_cast<int>(channel),
                             static_cast<int>(sample),
                             static_cast<Sample>(value));
        }
    }
    return buffer;
}

template <typename Sample>
StableHash128 renderRow(HarmonicControlAudioProcessor& processor,
                        const RenderRow& row)
{
    for (const auto& [id, normalised] : row.controls)
    {
        auto* parameter = processor.parameters.getParameter(id);
        require(parameter != nullptr,
                std::string("missing control parameter: ") + id);
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        require(ranged != nullptr,
                std::string("control is not ranged: ") + id);
        ranged->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, normalised));
    }

    const auto stimulus = makeStimulus<Sample>(2);
    processor.prepareToPlay(kSampleRate, kBlockSize);

    juce::AudioBuffer<Sample> buffer(stimulus);
    const auto totalSamples = buffer.getNumSamples();
    for (int start = 0; start < totalSamples; start += kBlockSize)
    {
        const auto samples = std::min(kBlockSize, totalSamples - start);
        juce::AudioBuffer<Sample> block(buffer.getNumChannels(), samples);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            block.copyFrom(channel, 0, buffer, channel, start, samples);
        juce::MidiBuffer midi;
        processor.processBlock(block, midi);
        for (int channel = 0; channel < block.getNumChannels(); ++channel)
            for (int sample = 0; sample < samples; ++sample)
                buffer.setSample(channel, start + sample,
                                 block.getSample(channel, sample));
    }

    StableHash128 hash;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        {
            const auto ok = hash.appendSample(
                buffer.getSample(channel, sample));
            require(ok, std::string("non-finite output sample in row ")
                        + row.label);
        }
    return hash;
}

std::string hashLabel(const StableHash128& hash)
{
    std::ostringstream stream;
    stream << std::hex << std::setfill('0') << std::setw(16) << hash.low()
           << std::setw(16) << hash.high();
    return stream.str();
}

void testParameterInventory(HarmonicControlAudioProcessor& processor)
{
    std::set<juce::String> actual;
    std::size_t parameterIndex = 0;
    for (auto* parameter : processor.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        require(ranged != nullptr, "parameter is not ranged");
        if (parameterIndex < kLegacyParameterCount)
            require(ranged->getParameterID() == kLegacyParameterIds[parameterIndex],
                    "Round151 legacy host parameter index changed: " + std::to_string(parameterIndex));
        if (parameterIndex >= kRc3ParameterCount)
        {
            const auto tail = parameterIndex-kRc3ParameterCount;
            require(tail < kAddedParameterIds.size() && ranged->getParameterID() == kAddedParameterIds[tail],
                    "Append-only parameter order changed");
        }
        ++parameterIndex;
        actual.insert(ranged->getParameterID());
    }
    require(actual.size() == kParameterCount,
            "unexpected parameter count: " + std::to_string(actual.size()));
    for (const auto& expected : kExpectedParameterIds)
        require(actual.count(expected) == 1,
                "missing parameter: " + expected.toStdString());
    require(actual == kExpectedParameterIds, "parameter set mismatch");
}

void testDefaults(HarmonicControlAudioProcessor& processor)
{
    struct Expected
    {
        const char* id;
        float rawValue;
    };
    static const Expected expected[] = {
        { "input_db", 0.0f }, { "output_db", 0.0f },
        { "oversampling", 2.0f }, { "delta_mode", 0.0f },
        { "bypass", 0.0f }, { "gain_match", 0.0f },
        { "oversampling_filter", 0.0f },
        { "harmonic_antialias_candidate", 0.0f },
        { "harmonic_extended_adaa_d0_amount", 0.0f },
        { "adaa_quality", 0.0f },
        { "hc_topology", 2.0f }, { "hc_drive_db", 6.0f },
        { "hc_defuzz", 0.75f }, { "hc_cutoff_hz", 5000.0f },
        { "hc_slope", 1.0f }, { "hc_residual_mix", 1.0f },
        { "hc_state_depth", 0.0f },
        { "hc_waveshaper", 0.0f }, { "hc_post_hard_clip", 0.0f },
        { "hc_spread", 0.0f }, { "hc_transfer_profile", 1.0f },
        { "hc_saturation_profile", 1.0f },
        { "hc_hard_detail_preservation", 0.0f },
        { "hc_harmonic_source", 0.0f },
        { "hc_harmonic_source_v2", 0.0f },
        { "hc_hard_detail_knee", 95.36f },
        { "hc_hard_detail_asymmetry", 0.0f },
        { "hc_mode", 0.0f }, { "rms_model", 2.0f },
        { "rms_color", 0.0f }, { "rms_drive_db", 6.0f },
        { "rms_mix", 1.0f }, { "rms_harmonic_profile", 1.0f },
        { "rms_program_state_amount", 0.0f },
        { amplab::orderInteractionEnableId, 0.0f },
        { amplab::orderOscillatorEnableId, 0.0f },
        { amplab::orderTopologyModeId, 0.0f },
    };
    for (const auto& entry : expected)
    {
        const auto* raw = processor.parameters.getRawParameterValue(entry.id);
        require(raw != nullptr,
                std::string("missing raw parameter: ") + entry.id);
        // 95.36 一类的默认值在 float 存储与 0.1 步进吸附下
        // 不与字面量逐位相等，容差放宽到 0.05（一个步进）。
        const auto actual = raw->load(std::memory_order_relaxed);
        require(std::abs(actual - entry.rawValue) <= 0.05f,
                std::string("unexpected default for ") + entry.id + ": "
                    + std::to_string(actual));
    }
}

void testStateRoundtrip(HarmonicControlAudioProcessor& processor)
{
    auto* drive = dynamic_cast<juce::RangedAudioParameter*>(
        processor.parameters.getParameter("hc_drive_db"));
    auto* source = dynamic_cast<juce::RangedAudioParameter*>(
        processor.parameters.getParameter("hc_harmonic_source_v2"));
    auto* mix = dynamic_cast<juce::RangedAudioParameter*>(
        processor.parameters.getParameter("hc_residual_mix"));
    require(drive != nullptr && source != nullptr && mix != nullptr,
            "roundtrip control parameters missing");
    drive->setValueNotifyingHost(0.317f);
    source->setValueNotifyingHost(0.75f);
    mix->setValueNotifyingHost(0.111f);

    juce::MemoryBlock saved;
    processor.getStateInformation(saved);

    HarmonicControlAudioProcessor restored;
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));

    for (auto* parameter : processor.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        const auto* restoredParameter = restored.parameters.getParameter(
            ranged->getParameterID());
        require(restoredParameter != nullptr,
                "restored state missing parameter");
        const auto original = ranged->getValue();
        const auto restoredValue = restoredParameter->getValue();
        require(std::abs(original - restoredValue) <= 1.0e-6,
                "state roundtrip mismatch for "
                    + ranged->getParameterID().toStdString());
    }
}
} // namespace

int main()
{
    try
    {
        HarmonicControlAudioProcessor processor;
        testParameterInventory(processor);
        testDefaults(processor);
        testStateRoundtrip(processor);

        struct RowHash
        {
            std::string label;
            std::uint64_t low;
            std::uint64_t high;
        };
        std::vector<RowHash> computed;
        for (const auto& row : renderRows())
        {
            HarmonicControlAudioProcessor rowProcessor;
            const auto hash = row.doublePrecision
                ? renderRow<double>(rowProcessor, row)
                : renderRow<float>(rowProcessor, row);
            computed.push_back({ row.label, hash.low(), hash.high() });
            std::cout << "HC_PRODUCT_GOLDEN[" << row.label << "]="
                      << hashLabel(hash) << std::endl;
        }

        struct Frozen
        {
            const char* row;
            std::uint64_t low;
            std::uint64_t high;
        };
        // 冻结指纹：Round151 首跑固化（48 kHz / 512 块 / 2 秒）。
        static const Frozen frozen[] = {
            { "default_saturation_4x",
              UINT64_C(0x989bc99816b9db9e), UINT64_C(0x317cc87c96edd136) },
            { "pure_h3",
              UINT64_C(0x97a86d77eb18f8fb), UINT64_C(0x9916e8e2e3386554) },
            { "hard_detail",
              UINT64_C(0x88c4d2889879e99c), UINT64_C(0x1e8b99912be71758) },
            { "post_clip",
              UINT64_C(0xbd5461a0f103c66c), UINT64_C(0x7e95418f45574eac) },
            { "kelvin_m1",
              UINT64_C(0x99830158e6273521), UINT64_C(0xbccbae0947e3616f) },
            { "os8_fir",
              UINT64_C(0x97db32038ea1f004), UINT64_C(0xd6787491bdad4a67) },
            { "nonlinear_residual_delta",
              UINT64_C(0x258b2f73f74854b9), UINT64_C(0x99a86584a2717954) },
            { "default_saturation_double",
              UINT64_C(0x819e7376e49b9139), UINT64_C(0xf150356cfc1f3b6b) },
        };
        for (const auto& entry : frozen)
        {
            if (entry.low == 0 && entry.high == 0)
                fail(std::string("golden hash unfrozen for row: ")
                     + entry.row
                     + " (copy the printed HC_PRODUCT_GOLDEN value)");
            const auto match = std::find_if(
                computed.begin(), computed.end(),
                [&](const RowHash& item)
                { return item.label == entry.row; });
            require(match != computed.end(),
                    std::string("missing computed row: ") + entry.row);
            require(match->low == entry.low && match->high == entry.high,
                    std::string("golden hash mismatch for row: ")
                        + entry.row);
        }

        std::cout << "ROUND151_HC_PRODUCT_OK" << std::endl;
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "ROUND151_HC_PRODUCT_FAIL: " << error.what() << std::endl;
        return 1;
    }
}
