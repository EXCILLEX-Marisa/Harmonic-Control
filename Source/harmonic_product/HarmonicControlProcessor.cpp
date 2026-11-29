#include "HarmonicControlProcessor.h"
#include "HarmonicControlEditor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
using APVTS = juce::AudioProcessorValueTreeState;

template <typename Sample>
Sample finiteInputPeak(const juce::AudioBuffer<Sample>& buffer) noexcept
{
    Sample peak {};
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        {
            const auto input = buffer.getSample(channel, sample);
            if (std::isfinite(input))
                peak = std::max(peak, std::min(std::abs(input), static_cast<Sample>(1.0e6)));
        }
    return peak;
}

constexpr auto round14RmsProgramStateAmount = "rms_program_state_amount";
constexpr auto round74RmsHarmonicProfile = "rms_harmonic_profile";
constexpr auto round15HarmonicExtendedAdaaAmount = "harmonic_extended_adaa_d0_amount";
constexpr auto round45OversamplingFilter = "oversampling_filter";
constexpr auto round73GainMatch = "gain_match";
constexpr auto round74HarmonicWaveshaper = "hc_waveshaper";
constexpr auto round74HarmonicPostHardClip = "hc_post_hard_clip";
constexpr auto round74HarmonicSpread = "hc_spread";
constexpr auto round76HarmonicTransferProfile = "hc_transfer_profile";
constexpr auto round77HarmonicLowDrive = "hc_drive_low_weight";
constexpr auto round77HarmonicMidDrive = "hc_drive_mid_weight";
constexpr auto round77HarmonicHighDrive = "hc_drive_high_weight";
constexpr auto round77HarmonicPositiveShape = "hc_positive_shape";
constexpr auto round77HarmonicNegativeShape = "hc_negative_shape";
constexpr auto round78HarmonicLowPre = "hc_shaping_low_pre_db";
constexpr auto round78HarmonicMidPre = "hc_shaping_mid_pre_db";
constexpr auto round78HarmonicHighPre = "hc_shaping_high_pre_db";
constexpr auto round78HarmonicLowPost = "hc_shaping_low_post_db";
constexpr auto round78HarmonicMidPost = "hc_shaping_mid_post_db";
constexpr auto round78HarmonicHighPost = "hc_shaping_high_post_db";
constexpr auto round78HarmonicLowFrequency = "hc_shaping_low_hz";
constexpr auto round78HarmonicMidFrequency = "hc_shaping_mid_hz";
constexpr auto round78HarmonicHighFrequency = "hc_shaping_high_hz";
constexpr auto round78HarmonicLowFilter = "hc_shaping_low_filter";
constexpr auto round78HarmonicMidFilter = "hc_shaping_mid_filter";
constexpr auto round78HarmonicHighFilter = "hc_shaping_high_filter";
constexpr auto round80AdaaQuality = "adaa_quality";
constexpr auto round87HarmonicSource = "hc_harmonic_source";
constexpr auto round87HarmonicSaturationProfile = "hc_saturation_profile";
constexpr auto round87HarmonicPostClipDetail =
    "hc_post_clip_detail_preservation";
constexpr auto round87BassFocusSplitHz = "hc_bass_focus_split_hz";
constexpr auto round87BassFocusDrive = "hc_bass_focus_drive";
constexpr auto round87BassFocusTone = "hc_bass_focus_tone";
constexpr auto round87BassFocusSustain = "hc_bass_focus_sustain";
constexpr auto round87BassFocusSplitMode = "hc_bass_focus_split_mode";
constexpr auto round87BassFocusDryDb = "hc_bass_focus_dry_db";
constexpr auto round87BassFocusWetDb = "hc_bass_focus_wet_db";
constexpr auto round87BassFocusTopDb = "hc_bass_focus_top_db";
constexpr auto round89HarmonicHardDetail =
    "hc_hard_detail_preservation";
// Round91 保持四选一的 Round87 选择器冻结，因此其宿
// 主标准化的自动化映射无法移动。产品 UI 使用这个只追加的 V2
// 选择器，其第五个选项拥有全信号 Hard Detail 路由。
constexpr auto round91HarmonicSource = "hc_harmonic_source_v2";
constexpr auto round91HardDetailKnee = "hc_hard_detail_knee";
constexpr auto round91HardDetailAsymmetry = "hc_hard_detail_asymmetry";
// 公共上限保护级的谐波路线检测余量，与套件同值同源。
constexpr std::array<double, 4> hardDetailTruePeakGuardReserveDb {
    1.35, 0.70, 0.30, 0.30
};
constexpr double postHardClipTruePeakGuardReserveDb = 0.30;

std::unique_ptr<juce::RangedAudioParameter> choice(const char* id,
                                                   const char* name,
                                                   std::initializer_list<const char*> labels,
                                                   int defaultIndex)
{
    juce::StringArray values;
    for (const auto* label : labels)
        values.add(label);
    return std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { id, 1 }, name,
                                                         values, defaultIndex);
}

std::unique_ptr<juce::RangedAudioParameter> nonAutomatableChoice(
    const char* id,
    const char* name,
    std::initializer_list<const char*> labels,
    int defaultIndex)
{
    juce::StringArray values;
    for (const auto* label : labels)
        values.add(label);
    return std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { id, 1 }, name, values, defaultIndex,
        juce::AudioParameterChoiceAttributes {}.withAutomatable(false));
}

std::unique_ptr<juce::RangedAudioParameter> floating(const char* id,
                                                     const char* name,
                                                     float minimum,
                                                     float maximum,
                                                     float interval,
                                                     float defaultValue,
                                                     float skew = 1.0f,
                                                     const char* suffix = "")
{
    juce::NormalisableRange<float> range { minimum, maximum, interval, skew };
    return std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { id, 1 }, name,
                                                        range, defaultValue,
                                                        juce::AudioParameterFloatAttributes {}
                                                            .withLabel(suffix));
}

std::unique_ptr<juce::RangedAudioParameter> boolean(const char* id,
                                                    const char* name,
                                                    bool defaultValue)
{
    return std::make_unique<juce::AudioParameterBool>(juce::ParameterID { id, 1 }, name,
                                                       defaultValue);
}

std::unique_ptr<juce::RangedAudioParameter> nonAutomatableBoolean(
    const char* id, const char* name, bool defaultValue)
{
    return std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { id, 1 }, name, defaultValue,
        juce::AudioParameterBoolAttributes {}.withAutomatable(false));
}
} // namespace

HarmonicControlAudioProcessor::HarmonicControlAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "HarmonicControlStateV1", createParameterLayout())
{
}

HarmonicControlAudioProcessor::~HarmonicControlAudioProcessor()
{
    cancelPendingUpdate();
}

APVTS::ParameterLayout HarmonicControlAudioProcessor::createParameterLayout()
{
    APVTS::ParameterLayout layout;

    // 参数面策略（Round151 预登记 §2）：套件内 HC 全量参数 +
    // 全局策略，同 ID/范围/默认值。Round151 参数顺序保持冻结；
    // 后续 RMS 参数和模式选择仅在末尾追加。
    layout.add(floating("input_db", "Input", -24.0f, 24.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating("output_db", "Output", -24.0f, 24.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(choice("oversampling", "Oversampling", { "1x", "2x", "4x", "8x" }, 2));
    layout.add(choice("delta_mode", "Monitor",
                      { "Output", "Full residual", "Nonlinear residual",
                        "Gain modulation residual", "Terminal clip residual" }, 0));
    layout.add(boolean("bypass", "Bypass", false));

    layout.add(choice("hc_topology", "HC topology",
                      { "Static fullband", "Post-filtered residual",
                        "Input-shaped residual", "Parallel orders" }, 2));
    layout.add(floating("hc_drive_db", "HC drive", -12.0f, 36.0f, 0.01f, 6.0f, 1.0f, " dB"));
    layout.add(floating("hc_defuzz", "HC De-Fuzz", 0.0f, 1.0f, 0.001f, 0.75f));
    layout.add(floating("hc_cutoff_hz", "HC cutoff", 100.0f, 22000.0f, 0.1f, 5000.0f, 0.25f, " Hz"));
    layout.add(choice("hc_slope", "HC slope", { "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct" }, 1));
    layout.add(floating("hc_residual_mix", "HC residual mix", 0.0f, 2.0f, 0.001f, 1.0f));
    layout.add(choice("hc_round3_candidate", "HC round 3 candidate",
                      { "Legacy", "Post-order", "Shared input",
                        "Per-order", "Stateful" }, 0));
    // 两种条件器路由都在前期准备就绪，但它们有不同的物
    // 理延迟。在保持只追加的ID/选择映射的同时，使拓
    // 扑边界明确化以供宿主使用：UI更改将在下一个块中
    // 被接受并更新PDC，但样本自动化不会被通告。
    layout.add(nonAutomatableChoice(
        "hc_round4_candidate", "HC round 4 candidate",
        { "Legacy", "Noise-aware M1" }, 0));
    layout.add(floating("hc_state_attack_ms", "HC state attack", 0.1f, 5000.0f,
                        0.01f, 10.0f, 0.35f, " ms"));
    layout.add(floating("hc_state_release_ms", "HC state release", 1.0f, 10000.0f,
                        0.1f, 200.0f, 0.35f, " ms"));
    layout.add(floating("hc_state_depth", "HC state depth", 0.0f, 1.0f,
                        0.001f, 0.0f));

    // 保持原有的只追加的ID和双选择映射以确保预设/宿
    // 主的兼容性。控制现在是全局策略选择器；ADAA1
    // 增强，而不是替代所选宿主过采样器。
    layout.add(nonAutomatableChoice(
        "harmonic_antialias_candidate", "Antialias mode",
        { "Oversampling", "ADAA + oversampling" }, 0));

    layout.add(floating(round15HarmonicExtendedAdaaAmount,
                        "HC extended ADAA D0 amount",
                        0.0f, 1.0f, 0.001f, 0.0f));

    // Round 45 附加了一个质量拓扑结构，而不会
    // 改变现有的过采样因子选择。它故意不可自动化，因为
    // FIR和IIR路径有不同的物理延迟，并且在处理器
    // 准备时被锁定。
    layout.add(nonAutomatableChoice(round45OversamplingFilter,
                                    "Oversampling filter",
                                    { "Minimum phase (IIR)",
                                      "Linear phase (FIR)" },
                                    0));

    // Round73 添加一个只追加的全局工具。它在选定引擎及其
    // 安全上限之后补偿常见的输入驱动，而用户的输出衰减保
    // 持为最终信号操作。
    layout.add(boolean(round73GainMatch, "Gain match", false));

    layout.add(choice(round74HarmonicWaveshaper, "HC waveshaper",
                      { "Smooth", "Firm", "Hard", "Sine Soft" }, 0));
    // 启用后削波器可以增加ADAA2和最终重建-保护级
    // 延迟，因此它是一个拓扑选择而不是一个采样可调的音
    // 调控制。
    layout.add(nonAutomatableBoolean(
        round74HarmonicPostHardClip, "HC post hard clip", false));
    layout.add(choice(round74HarmonicSpread, "HC harmonic spread",
                      { "Off", "Subtle", "Medium", "Wide", "Maximum" }, 0));
    // 新实例使用常见的斜率/常见的上限波形塑造家族。没
    // 有此ID的状态明确地恢复Round74传输。
    layout.add(choice(round76HarmonicTransferProfile, "HC transfer profile",
                      { "Legacy", "Unified" }, 1));

    // Round77 仅添加中性参数，追加仅限
    // Harmonic Control 产品参数。互补滤
    // 波器仍保持内部，并固定在 200 Hz / 4
    // kHz，直到监听确认公共混响器值得再增加两个自动化维度。
    layout.add(floating(round77HarmonicLowDrive, "HC low drive",
                        0.0f, 100.0f, 0.1f, 100.0f, 1.0f, " %"));
    layout.add(floating(round77HarmonicMidDrive, "HC mid drive",
                        0.0f, 100.0f, 0.1f, 100.0f, 1.0f, " %"));
    layout.add(floating(round77HarmonicHighDrive, "HC high drive",
                        0.0f, 100.0f, 0.1f, 100.0f, 1.0f, " %"));
    layout.add(floating(round77HarmonicPositiveShape, "HC positive shape",
                        0.0f, 100.0f, 0.1f, 50.0f, 1.0f, " %"));
    layout.add(floating(round77HarmonicNegativeShape, "HC negative shape",
                        0.0f, 100.0f, 0.1f, 50.0f, 1.0f, " %"));

    // Round78将公共的跨音域加权实验替换为一个成对
    // 的三频段形变部分。非线性处理后，Pre会自动反转；
    // Post仍保持为一个独立的常规均衡器。相同的频率和
    // 滤波器形状用于一个频段的Pre、补偿和Post。
    layout.add(floating(round78HarmonicLowPre, "HC shaping low Pre",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicMidPre, "HC shaping mid Pre",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicHighPre, "HC shaping high Pre",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicLowPost, "HC shaping low Post",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicMidPost, "HC shaping mid Post",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicHighPost, "HC shaping high Post",
                        -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round78HarmonicLowFrequency, "HC shaping low frequency",
                        30.0f, 600.0f, 0.1f, 200.0f, 0.35f, " Hz"));
    layout.add(floating(round78HarmonicMidFrequency, "HC shaping mid frequency",
                        100.0f, 8000.0f, 0.1f, 1000.0f, 0.35f, " Hz"));
    layout.add(floating(round78HarmonicHighFrequency, "HC shaping high frequency",
                        1000.0f, 20000.0f, 0.1f, 4000.0f, 0.35f, " Hz"));
    layout.add(choice(round78HarmonicLowFilter, "HC shaping low filter",
                      { "Shelf", "Bell", "Broad bell" }, 0));
    layout.add(choice(round78HarmonicMidFilter, "HC shaping mid filter",
                      { "Broad bell", "Bell", "Focused bell" }, 0));
    layout.add(choice(round78HarmonicHighFilter, "HC shaping high filter",
                      { "Shelf", "Bell", "Broad bell" }, 0));

    // ADAA2 将内部时间标签增加一个宿主采样点，因此质
    // 量是一个不可自动化的只追加拓扑选择。扩展 P1-D0
    // 保持默认，并且是每个早于此 ID 的状态的恢复值。
    layout.add(nonAutomatableChoice(round80AdaaQuality,
                                    "ADAA quality",
                                    { "Extended P1-D0", "ADAA2 D1" },
                                    0));

    // Round87 保持只追加模式。饱和度保持所有在
    // Round87 之前的音频都可用，而低阶和 Bass
    // Focus 研究模式拥有新的 ID，因此不能重新解释旧会话的自动化。
    layout.add(choice(round87HarmonicSource, "HC harmonic source",
                      { "Saturation", "Pure H2", "Pure H3",
                        "Bass Focus" }, 0));
    layout.add(choice(round87HarmonicSaturationProfile,
                      "HC saturation profile",
                      { "Compact v1", "Open refined" }, 1));
    layout.add(floating(round87HarmonicPostClipDetail,
                        "HC post clip detail preservation",
                        0.0f, 1.0f, 0.001f, 0.0f));
    layout.add(floating(round87BassFocusSplitHz,
                        "HC Bass Focus split frequency",
                        30.0f, 300.0f, 0.1f, 120.0f, 0.35f, " Hz"));
    layout.add(floating(round87BassFocusDrive,
                        "HC Bass Focus drive",
                        0.0f, 100.0f, 0.1f, 0.0f, 1.0f, " %"));
    layout.add(floating(round87BassFocusTone,
                        "HC Bass Focus odd even tone",
                        -100.0f, 100.0f, 0.1f, -25.0f, 1.0f, " %"));
    layout.add(floating(round87BassFocusSustain,
                        "HC Bass Focus sustain",
                        0.0f, 100.0f, 0.1f, 0.0f, 1.0f, " %"));
    layout.add(boolean(round87BassFocusSplitMode,
                       "HC Bass Focus split mode", false));
    layout.add(floating(round87BassFocusDryDb,
                        "HC Bass Focus dry bass",
                        -24.0f, 6.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(round87BassFocusWetDb,
                        "HC Bass Focus wet harmonics",
                        -24.0f, 6.0f, 0.01f, -6.0f, 1.0f, " dB"));
    layout.add(floating(round87BassFocusTopDb,
                        "HC Bass Focus top",
                        -24.0f, 6.0f, 0.01f, 0.0f, 1.0f, " dB"));
    // Round89 附加了项目拥有的详细分配器。Round91 将其全信号
    // 削波器移动到 Harmonic Source 中，但不改变此 ID。
    layout.add(floating(round89HarmonicHardDetail,
                        "HC Hard detail preservation",
                        0.0f, 1.0f, 0.001f, 0.0f));

    // 不要将第五个选项添加到Round87参数中：这将导致所
    // 有已存在的host标准化自动化点移动。V2保留原来的四
    // 个索引，并在第四个索引处添加Hard Detail。
    layout.add(choice(round91HarmonicSource, "HC harmonic source V2",
                      { "Saturation", "Pure H2", "Pure H3",
                        "Bass Focus", "Hard Detail" }, 0));
    layout.add(floating(round91HardDetailKnee, "HC Hard detail knee",
                        0.0f, 100.0f, 0.1f, 95.36f, 1.0f, " %"));
    layout.add(floating(round91HardDetailAsymmetry,
                        "HC Hard detail asymmetry",
                        -100.0f, 100.0f, 0.1f, 0.0f, 1.0f, " %"));

    // 仅追加，冻结所有既有参数位置和归一化映射。模式改变 PDC。
    layout.add(nonAutomatableChoice("hc_mode", "Processing mode",
                                    { "Harmonic Control", "RMS Color" }, 0));
    layout.add(choice("rms_model", "RMS model",
                      { "Envelope threshold", "Gain then shape", "Smooth RMS gain",
                        "Stateful parallel residual" }, 2));
    layout.add(floating("rms_headroom_db", "RMS headroom", -18.0f, 24.0f, 0.01f, 6.0f, 1.0f, " dB"));
    layout.add(floating("rms_color", "RMS Color", -1.0f, 1.0f, 0.001f, 0.0f));
    layout.add(floating("rms_attack_ms", "RMS attack", 0.1f, 500.0f, 0.01f, 10.0f, 0.35f, " ms"));
    layout.add(floating("rms_release_ms", "RMS release", 1.0f, 2000.0f, 0.1f, 100.0f, 0.35f, " ms"));
    layout.add(boolean("rms_band_enabled", "RMS residual band", false));
    layout.add(floating("rms_low_hz", "RMS band low", 5.0f, 2000.0f, 0.1f, 20.0f, 0.35f, " Hz"));
    layout.add(floating("rms_high_hz", "RMS band high", 1000.0f, 22000.0f, 0.1f, 18000.0f, 0.35f, " Hz"));
    layout.add(floating("rms_drive_db", "RMS drive", -12.0f, 36.0f, 0.01f, 6.0f, 1.0f, " dB"));
    layout.add(floating("rms_mix", "RMS residual mix", 0.0f, 2.0f, 0.001f, 1.0f));
    layout.add(floating("rms_ratio", "RMS ratio", 1.0f, 20.0f, 0.001f, 2.0f));
    layout.add(floating("rms_knee_width_db", "RMS knee width", 0.01f, 24.0f, 0.01f,
                        8.7f, 1.0f, " dB"));
    layout.add(floating("rms_makeup_db", "RMS make-up", -24.0f, 24.0f, 0.01f, 0.0f,
                        1.0f, " dB"));
    layout.add(floating("rms_color_follow", "RMS Color follow", 0.0f, 1.0f, 0.001f, 0.0f));
    layout.add(floating("rms_curve_depth", "RMS curve depth", 0.0f, 1.0f, 0.001f, 0.0f));
    layout.add(boolean("rms_dual_state", "RMS dual state", false));
    layout.add(floating("rms_slow_attack_ms", "RMS slow attack", 0.1f, 5000.0f, 0.01f,
                        50.0f, 0.3f, " ms"));
    layout.add(floating("rms_slow_release_ms", "RMS slow release", 1.0f, 10000.0f, 0.1f,
                        500.0f, 0.3f, " ms"));
    layout.add(floating("rms_state_blend", "RMS state blend", 0.0f, 1.0f, 0.001f, 0.5f));
    layout.add(floating("rms_basis_scale", "RMS basis scale", 0.01f, 4.0f, 0.001f, 1.0f));
    layout.add(floating("rms_h2", "RMS H2", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h3", "RMS H3", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h4", "RMS H4", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h5", "RMS H5", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h6", "RMS H6", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h7", "RMS H7", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h8", "RMS H8", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_h9", "RMS H9", -4.0f, 4.0f, 0.0001f, 0.0f));
    layout.add(floating("rms_odd_color_scale", "RMS odd Color scale", -2.0f, 2.0f,
                        0.001f, 0.0f));
    layout.add(choice("rms_surface_candidate", "RMS surface candidate",
                      { "Legacy", "G0 Color", "G1 blended state",
                        "G2 fast slow", "G3 interaction" }, 0));
    layout.add(choice("rms_gain_surface_candidate", "RMS gain surface candidate",
                      { "Legacy", "Color anchored" }, 0));
    layout.add(floating("rms_gain_headroom_c05_delta_db", "RMS gain headroom C05 delta",
                        -60.0f, 60.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_gain_headroom_c10_delta_db", "RMS gain headroom C10 delta",
                        -60.0f, 60.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_gain_ratio_c05_delta", "RMS gain ratio C05 delta",
                        -19.0f, 19.0f, 0.000001f, 0.0f));
    layout.add(floating("rms_gain_ratio_c10_delta", "RMS gain ratio C10 delta",
                        -19.0f, 19.0f, 0.000001f, 0.0f));
    layout.add(floating("rms_gain_knee_c05_delta_db", "RMS gain knee C05 delta",
                        -24.0f, 24.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_gain_knee_c10_delta_db", "RMS gain knee C10 delta",
                        -24.0f, 24.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_gain_makeup_c05_delta_db", "RMS gain makeup C05 delta",
                        -48.0f, 48.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_gain_makeup_c10_delta_db", "RMS gain makeup C10 delta",
                        -48.0f, 48.0f, 0.000001f, 0.0f, 1.0f, " dB"));
    layout.add(floating("rms_even_state", "RMS even state", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(floating("rms_even_state_color", "RMS even state Color", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(floating("rms_odd_state", "RMS odd state", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(floating("rms_odd_state_color", "RMS odd state Color", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(floating("rms_even_color_curve", "RMS even Color curve", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(floating("rms_odd_color_curve", "RMS odd Color curve", -4.0f, 4.0f,
                        0.0001f, 0.0f));
    layout.add(choice("rms_order_kernel", "RMS order kernel",
                      { "None", "Paired", "Integrated", "Per order" }, 0));
    layout.add(floating("rms_kernel_pivot_hz", "RMS kernel pivot", 20.0f, 40000.0f,
                        0.1f, 1000.0f, 0.3f, " Hz"));

    layout.add(floating(round14RmsProgramStateAmount,
                        "RMS program state amount",
                        0.0f, 1.0f, 0.001f, 0.0f));
    layout.add(choice(round74RmsHarmonicProfile, "RMS harmonic profile",
                      { "Legacy full spectrum", "Compact low order" }, 1));

    layout.add(nonAutomatableChoice(amplab::harmonicOrdersEnable, "HC Order Engine",
                                    { "Legacy", "H1-H10" }, 0));
    for (std::size_t i = 0; i < amplab::harmonicOrderCount; ++i)
    {
        const auto label = "HC H" + juce::String(static_cast<int>(i+1));
        const auto amplitudeLabel = label + " Amplitude";
        const auto phaseLabel = label + " Phase";
        layout.add(floating(amplab::harmonicOrderAmplitudeIds[i], amplitudeLabel.toRawUTF8(),
                            0.0f, 1.0f, 0.00001f, i == 0 ? 1.0f : 0.0f));
        layout.add(floating(amplab::harmonicOrderPhaseIds[i], phaseLabel.toRawUTF8(),
                            -180.0f, 180.0f, 0.01f, 0.0f, 1.0f, " deg"));
    }
    layout.add(floating(amplab::harmonicOrdersMaster, "HC Harmonic Master", 0.0f, 1.0f, 0.00001f, 1.0f));
    layout.add(floating(amplab::harmonicOrdersDry, "HC Order Dry", 0.0f, 1.0f, 0.00001f, 0.0f));
    layout.add(floating(amplab::harmonicOrdersWet, "HC Order Wet", 0.0f, 1.0f, 0.00001f, 1.0f));

    layout.add(nonAutomatableChoice(amplab::orderShapingEnableId, "HC Order Shaping", { "Off", "On" }, 0));
    for (std::size_t i = 0; i < amplab::orderEqIds.size(); ++i)
    {
        const auto& ids = amplab::orderEqIds[i];
        const auto section = i < 4 ? "HC Order Pre " + juce::String(static_cast<int>(i+1))
                                  : juce::String{"HC Order Post"};
        const auto typeLabel = section + " Type";
        const auto frequencyLabel = section + " Frequency";
        const auto gainLabel = section + " Gain";
        const auto qLabel = section + " Q";
        layout.add(nonAutomatableChoice(ids.type, typeLabel.toRawUTF8(),
                                        { "Off", "Bell", "Low Shelf", "High Shelf" }, 0));
        layout.add(floating(ids.frequency, frequencyLabel.toRawUTF8(),
                            20.0f, 20000.0f, 0.1f, 1000.0f, 0.35f, " Hz"));
        layout.add(floating(ids.gain, gainLabel.toRawUTF8(), -18.0f, 18.0f, 0.01f, 0.0f, 1.0f, " dB"));
        layout.add(floating(ids.quality, qLabel.toRawUTF8(), 0.3f, 4.0f, 0.0001f, 0.7071f));
    }
    layout.add(boolean(amplab::orderShapingCompensationId, "HC Order De-emphasis", false));
    layout.add(choice(amplab::orderShapingClipId, "HC Order Clip", { "Off", "Soft", "Hard" }, 0));
    layout.add(floating(amplab::orderShapingPositiveId, "HC Order Positive Ceiling", 0.05f, 1.0f, 0.0001f, 1.0f));
    layout.add(floating(amplab::orderShapingNegativeId, "HC Order Negative Ceiling", 0.05f, 1.0f, 0.0001f, 1.0f));

    layout.add(nonAutomatableChoice(amplab::orderDynEnableId, "HC Order Dynamics", { "Off", "On" }, 0));
    layout.add(boolean(amplab::orderDynLinkId, "HC Order Dynamics Link", true));
    layout.add(floating(amplab::orderDynThresholdId, "HC Order Dynamics Threshold", -48.0f, 0.0f, 0.01f, -18.0f, 1.0f, " dB"));
    layout.add(floating(amplab::orderDynRatioId, "HC Order Dynamics Ratio", 1.0f, 12.0f, 0.001f, 2.0f));
    layout.add(floating(amplab::orderDynKneeId, "HC Order Dynamics Knee", 0.0f, 18.0f, 0.01f, 6.0f, 1.0f, " dB"));
    layout.add(floating(amplab::orderDynAttackId, "HC Order Dynamics Attack", 0.1f, 500.0f, 0.01f, 12.0f, 0.35f, " ms"));
    layout.add(floating(amplab::orderDynReleaseId, "HC Order Dynamics Release", 1.0f, 2000.0f, 0.1f, 87.0f, 0.35f, " ms"));
    layout.add(floating(amplab::orderDynSagId, "HC Order Sag", 0.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderDynBiasId, "HC Order Bias Drift", 0.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(nonAutomatableChoice(amplab::orderMemEnableId, "HC Order Hysteresis", { "Off", "On" }, 0));
    layout.add(floating(amplab::orderMemAmountId, "HC Order Hysteresis Amount", 0.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderMemWidthId, "HC Order Hysteresis Width", 0.2f, 2.0f, 0.0001f, 1.0f));
    layout.add(floating(amplab::orderMemRateId, "HC Order Hysteresis Rate", 0.0f, 150.0f, 0.01f, 0.0f, 0.35f, " ms"));

    layout.add(nonAutomatableChoice(amplab::orderInteractionEnableId, "HC Order Interaction", { "Off", "On" }, 0));
    layout.add(floating(amplab::orderInteractionSplitId, "HC Order Interaction Split",
                        80.0f, 8000.0f, 0.1f, 1200.0f, 0.35f, " Hz"));
    layout.add(floating(amplab::orderInteractionSumId, "HC Order Interaction Sum", -1.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderInteractionDifferenceId, "HC Order Interaction Difference", -1.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderInteractionCubicId, "HC Order Interaction Cubic", -1.0f, 1.0f, 0.0001f, 0.0f));

    layout.add(nonAutomatableChoice(amplab::orderOscillatorEnableId, "HC Order Subharmonic",
                                    { "Off", "Half Frequency", "Quarter Frequency", "Third Frequency" }, 0));
    layout.add(floating(amplab::orderOscillatorResonanceId, "HC Order Subharmonic Resonance",
                        20.0f, 500.0f, 0.01f, 80.0f, 0.35f, " Hz"));
    layout.add(floating(amplab::orderOscillatorDepthId, "HC Order Subharmonic Depth", 0.0f, 0.45f, 0.0001f, 0.35f));
    layout.add(floating(amplab::orderOscillatorMixId, "HC Order Subharmonic Mix", 0.0f, 1.0f, 0.0001f, 0.25f));

    layout.add(nonAutomatableChoice(amplab::orderTopologyModeId, "HC Order Topology",
                                    { "Serial", "Parallel", "Feedback" }, 0));
    layout.add(floating(amplab::orderTopologyParallelBlendId, "HC Order Parallel Blend", 0.0f, 1.0f, 0.0001f, 0.5f));
    layout.add(floating(amplab::orderTopologySagCurvatureId, "HC Order Sag to Curvature", -1.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderTopologyMemoryAmplitudeId, "HC Order Memory to Amplitude", -1.0f, 1.0f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderTopologyMemoryPhaseId, "HC Order Memory to Phase",
                        -45.0f, 45.0f, 0.01f, 0.0f, 1.0f, " deg"));
    layout.add(floating(amplab::orderTopologyFeedbackGainId, "HC Order Feedback Gain", -0.8f, 0.8f, 0.0001f, 0.0f));
    layout.add(floating(amplab::orderTopologyFeedbackMixId, "HC Order Feedback Mix", 0.0f, 1.0f, 0.0001f, 1.0f));

    layout.add(nonAutomatableChoice(amplab::orderPeakEnableId, "HC Output Peak Protection", { "Off", "On" }, 0));
    layout.add(floating(amplab::orderPeakCeilingId, "HC Output Peak Ceiling", -12.0f, 0.0f, 0.01f, -1.0f, 1.0f, " dBTP"));
    layout.add(floating(amplab::orderPeakReleaseId, "HC Output Peak Release", 10.0f, 400.0f, 0.1f, 80.0f, 0.35f, " ms"));

    layout.add(floating(amplab::orderDriveFrequencyId, "HC Frequency Drive Split", 40.0f, 12000.0f, 0.1f, 1200.0f, 0.35f, " Hz"));
    layout.add(floating(amplab::orderDriveStaticId, "HC Frequency Drive High", -18.0f, 18.0f, 0.01f, 0.0f, 1.0f, " dB"));
    layout.add(floating(amplab::orderDriveDynamicId, "HC Sag to High Drive", -12.0f, 12.0f, 0.01f, 0.0f, 1.0f, " dB"));
    for (std::size_t k = 0; k < amplab::harmonicOrderCount; ++k)
    {
        const auto& ids = amplab::orderBranchEqIds[k];
        const auto label = "HC H" + juce::String(static_cast<int>(k+1)) + " EQ ";
        layout.add(nonAutomatableChoice(ids.type,(label+"Type").toRawUTF8(),{"Off", "Bell", "Low Shelf", "High Shelf"},0));
        layout.add(floating(ids.frequency,(label+"Frequency").toRawUTF8(),20.0f,20000.0f,0.1f,1000.0f,0.35f," Hz"));
        layout.add(floating(ids.gain,(label+"Gain").toRawUTF8(),-18.0f,18.0f,0.01f,0.0f,1.0f," dB"));
        layout.add(floating(ids.quality,(label+"Q").toRawUTF8(),0.3f,4.0f,0.0001f,0.7071f));
    }
    layout.add(nonAutomatableChoice(amplab::orderSaturationTypeId, "HC Saturation Curve",
                                    { "Off", "Tanh", "Cubic", "Sine", "Hard", "Custom" }, 0));
    layout.add(floating(amplab::orderSaturationDriveId,"HC Saturation Drive",-18.0f,24.0f,0.01f,0.0f,1.0f," dB"));
    layout.add(floating(amplab::orderSaturationMixId,"HC Saturation Mix",0.0f,1.0f,0.0001f,1.0f));
    layout.add(floating(amplab::orderSaturationPositiveId,"HC Saturation Positive Midpoint",0.05f,0.95f,0.0001f,0.55f));
    layout.add(floating(amplab::orderSaturationNegativeId,"HC Saturation Negative Midpoint",0.05f,0.95f,0.0001f,0.55f));

    layout.add(floating(amplab::orderDynDetectorHzId,"HC Dynamics Detector Split",40.0f,12000.0f,0.1f,1000.0f,0.35f," Hz"));
    layout.add(floating(amplab::orderDynDetectorHighId,"HC Dynamics Detector High", -18.0f,18.0f,0.01f,0.0f,1.0f," dB"));
    layout.add(floating(amplab::orderDynProgramReleaseId,"HC Dynamics Program Release",0.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderDynTransientId,"HC Dynamics Transient Saturation",0.0f,1.0f,0.0001f,0.0f));
    layout.add(nonAutomatableChoice(amplab::orderMemModelId, "HC Hysteresis Model",
                                    { "Play / Prandtl-Ishlinskii", "Stop", "Preisach", "Jiles-Atherton" },0));
    layout.add(floating(amplab::orderMemCoercivityId,"HC Hysteresis Coercivity",0.4f,2.0f,0.0001f,1.0f));
    layout.add(floating(amplab::orderMemFieldBiasId,"HC Hysteresis Field Bias",-0.3f,0.3f,0.0001f,0.0f));
    layout.add(floating(amplab::orderMemTransientId,"HC Transient to Hysteresis Rate",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderMemoryToThresholdId,"HC Memory to Dynamics Threshold",-12.0f,12.0f,0.01f,0.0f,1.0f," dB"));

    layout.add(nonAutomatableChoice(amplab::orderOscillatorExtendedId,"HC Extended Subharmonic",
                                    { "Off", "Eighth Frequency" },0));
    layout.add(floating(amplab::orderMemoryToOscillatorId,"HC Memory to Subharmonic Depth",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderOscillatorToInteractionId,"HC Subharmonic to Interaction",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderHarmonicThresholdId,"HC Harmonic Excitation Threshold",0.0f,0.9f,0.0001f,0.0f));
    layout.add(floating(amplab::orderInteractionFocusHzId,"HC Interaction Focus Frequency",20.0f,20000.0f,0.1f,1000.0f,0.35f," Hz"));
    layout.add(floating(amplab::orderInteractionFocusDbId,"HC Interaction Focus Gain",-18.0f,18.0f,0.01f,0.0f,1.0f," dB"));
    layout.add(floating(amplab::orderInteractionFocusQId,"HC Interaction Focus Q",0.3f,4.0f,0.0001f,1.0f));
    layout.add(nonAutomatableChoice(amplab::orderQualityId,"HC Order Quality",{ "Fixed 8x", "Automatic" },0));
    layout.add(nonAutomatableChoice(amplab::orderBroadbandTypeId,"HC Input Broadband Filter",{ "Off", "Low Pass", "High Pass" },0));
    layout.add(floating(amplab::orderBroadbandHzId,"HC Input Filter Frequency",20.0f,20000.0f,0.1f,1000.0f,0.35f," Hz"));
    layout.add(floating(amplab::orderBroadbandQId,"HC Input Filter Q",0.3f,4.0f,0.0001f,0.7071f));

    // 0.3 development parameters are append-only after the RC3 inventory.
    layout.add(choice(amplab::orderPhaseReferenceId,"HC Phase Reference",{ "Absolute", "Fundamental-relative" },0));
    layout.add(floating(amplab::orderPhaseSlopeId,"HC Phase Slope",-180.0f,180.0f,0.01f,0.0f,1.0f," deg/order"));
    layout.add(floating(amplab::orderPhaseCurvatureId,"HC Phase Curvature",-45.0f,45.0f,0.01f,0.0f,1.0f," deg/order^2"));
    layout.add(floating(amplab::orderPhaseOddEvenId,"HC Odd/Even Phase",-180.0f,180.0f,0.01f,0.0f,1.0f," deg"));
    layout.add(choice(amplab::orderDetectorModeId,"HC Detector Mode",{ "Legacy Energy", "Peak", "RMS", "Hybrid" },0));
    layout.add(floating(amplab::orderDetectorPeakAttackId,"HC Peak Detector Attack",0.02f,25.0f,0.01f,0.25f,0.35f," ms"));
    layout.add(floating(amplab::orderDetectorPeakReleaseId,"HC Peak Detector Release",1.0f,1000.0f,0.01f,30.0f,0.35f," ms"));
    layout.add(floating(amplab::orderSensitivityPeakId,"HC Peak Sensitivity",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderSensitivityRmsId,"HC RMS Sensitivity",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderSensitivityCrestId,"HC Crest Sensitivity",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderSensitivityReferenceId,"HC Sensitivity Reference",-60.0f,0.0f,0.01f,-18.0f,1.0f," dBFS"));
    layout.add(floating(amplab::orderSensitivityRangeId,"HC Sensitivity Range",0.0f,24.0f,0.01f,12.0f,1.0f," dB"));
    layout.add(choice(amplab::orderSensitivityTargetId,"HC Sensitivity Target",{ "Harmonic Generator", "Saturation", "Both" },0));
    layout.add(floating(amplab::orderSensitivityTiltId,"HC Order Sensitivity Tilt",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderSensitivityCurvatureId,"HC Order Sensitivity Curvature",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(choice(amplab::orderPhaseModModeId,"HC Phase Modulation Mode",{ "Legacy Uniform", "Coherent", "Order Weighted" },0));
    layout.add(choice(amplab::orderPhaseModSourceId,"HC Phase Modulation Source",{ "Off", "Memory", "Dynamics" },0));
    layout.add(floating(amplab::orderPhaseModDepthId,"HC Phase Modulation Depth",-45.0f,45.0f,0.01f,0.0f,1.0f," deg"));
    layout.add(floating(amplab::orderPhaseModTiltId,"HC Phase Order Tilt",-1.0f,1.0f,0.0001f,0.0f));
    layout.add(floating(amplab::orderTransientPhaseId,"HC Transient to Phase",-45.0f,45.0f,0.01f,0.0f,1.0f," deg"));

    return layout;
}

bool HarmonicControlAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();
    return input == output && (input == juce::AudioChannelSet::mono()
                               || input == juce::AudioChannelSet::stereo());
}

template <typename Sample>
void HarmonicControlAudioProcessor::ProcessingState<Sample>::prepare(double newSampleRate,
                                                                     int newMaximumBlockSize,
                                                                     std::size_t channels,
                                                                     OversamplingFilter filter)
{
    sampleRate = newSampleRate;
    maximumBlockSize = std::max(1, newMaximumBlockSize);
    preparedChannels = std::clamp<std::size_t>(channels, 1, maxSupportedChannels);

    dryInput.setSize(static_cast<int>(preparedChannels), maximumBlockSize, false, true, false);
    delayedDry.setSize(static_cast<int>(preparedChannels), maximumBlockSize, false, true, false);
    kelvinConditioned.setSize(static_cast<int>(preparedChannels), maximumBlockSize,
                              false, true, false);
    kelvinDelayedClean.setSize(static_cast<int>(preparedChannels), maximumBlockSize,
                               false, true, false);
    dryDelayCapacity = static_cast<std::size_t>(std::ceil(sampleRate * 0.11))
                     + static_cast<std::size_t>(maximumBlockSize) + 2048;
    dryDelay.assign(dryDelayCapacity * preparedChannels, Sample {});

    // 提前准备两种高质量拓扑结构。滤波器相位是一个不可
    // 编程的用户选择，但直播UI更改不得从音频回调中分
    // 配或重建过采样器。
    for (std::size_t filterIndex = 0;
         filterIndex < numOversamplingFilters;
         ++filterIndex)
    {
        const auto bankFilter = static_cast<OversamplingFilter>(filterIndex);
        const auto filterType = bankFilter == OversamplingFilter::LinearPhaseFIR
            ? juce::dsp::Oversampling<Sample>::filterHalfBandFIREquiripple
            : juce::dsp::Oversampling<Sample>::filterHalfBandPolyphaseIIR;
        for (std::size_t index = 0; index < numOversamplingChoices; ++index)
        {
            const auto useJuceIntegerLatency
                = bankFilter != OversamplingFilter::LinearPhaseFIR;
            auto& oversampling = oversamplers[filterIndex][index];
            oversampling = std::make_unique<juce::dsp::Oversampling<Sample>>(
                preparedChannels, index, filterType, true,
                useJuceIntegerLatency);
            oversampling->initProcessing(
                static_cast<std::size_t>(maximumBlockSize));

            const auto factor = static_cast<std::size_t>(1) << index;
            const auto rawLatency = static_cast<double>(
                oversampling->getLatencyInSamples());
            if (bankFilter == OversamplingFilter::LinearPhaseFIR)
            {
                const auto targetLatency = std::ceil(rawLatency - 1.0e-12);
                const auto highRateDelay = std::llround(
                    (targetLatency - rawLatency)
                    * static_cast<double>(factor));
                const auto reconstructionError = std::abs(
                    rawLatency + static_cast<double>(highRateDelay)
                        / static_cast<double>(factor) - targetLatency);
                const auto valid = std::isfinite(rawLatency)
                    && highRateDelay >= 0
                    && highRateDelay < 8
                    && reconstructionError <= 1.0e-9;
                jassert(valid);
                oversamplingAlignmentDelaySamples[filterIndex][index]
                    = valid ? static_cast<std::size_t>(highRateDelay) : 0;
            }
            else
            {
                oversamplingAlignmentDelaySamples[filterIndex][index] = 0;
            }
        }
    }

    for (std::size_t index = 0; index < numOversamplingChoices; ++index)
    {
        const auto factor = static_cast<std::size_t>(1) << index;
        const auto highRate = sampleRate * static_cast<double>(factor);
        harmonic[index].prepare(highRate, preparedChannels);
        rmsColor[index].prepare(highRate, preparedChannels);
        kelvinM1Residual[index].prepare(highRate, preparedChannels);
        harmonicHardDetailClipper[index].prepare(highRate, preparedChannels);
        harmonicPostClipper[index].prepare(highRate, preparedChannels);
    }
    kelvinM1Shaping.prepare(sampleRate, preparedChannels);
    kelvinPostClipper.prepare(sampleRate, preparedChannels);

    inputGain.reset(sampleRate, 0.02);
    outputGain.reset(sampleRate, 0.02);
    inputGain.setCurrentAndTargetValue(static_cast<Sample>(1));
    outputGain.setCurrentAndTargetValue(static_cast<Sample>(1));
    kelvinM1HostKernel.prepare(sampleRate);
    publicCeilingGuard.prepare(sampleRate);
    latchedOversamplingFilter = filter;
    oversamplingFilterLatched = true;
    reset();
}

template <typename Sample>
void HarmonicControlAudioProcessor::ProcessingState<Sample>::reset()
{
    for (std::size_t filterIndex = 0;
         filterIndex < numOversamplingFilters;
         ++filterIndex)
    {
        for (std::size_t index = 0; index < numOversamplingChoices; ++index)
        {
            if (oversamplers[filterIndex][index] != nullptr)
                oversamplers[filterIndex][index]->reset();
            resetOversamplingAlignment(filterIndex, index);
        }
    }
    for (std::size_t index = 0; index < numOversamplingChoices; ++index)
    {
        harmonic[index].reset();
        rmsColor[index].reset();
        kelvinM1Residual[index].reset();
        harmonicHardDetailClipper[index].reset();
        harmonicPostClipper[index].reset();
    }
    kelvinM1Shaping.reset();
    kelvinPostClipper.reset();
    std::fill(dryDelay.begin(), dryDelay.end(), Sample {});
    kelvinConditioned.clear();
    kelvinDelayedClean.clear();
    for (auto& channel : kelvinM1HostState)
        kelvinM1HostKernel.reset(channel);
    for (auto& channel : kelvinM1CleanDelay)
        channel.fill(Sample {});
    kelvinM1CleanDelayWrite.fill(0);
    dryDelayWrite = 0;
    publicCeilingGuard.reset();
    activeOversampling = numOversamplingChoices;
    activeEngine = -1;
    activeSmartGuardFeed = -1;
    activeHarmonicPostClip = false;
    activeHarmonicHardDetail = false;
    activeKelvinRoute = false;
    latchedHarmonicRound4 = amplab::HarmonicRound4Candidate::Legacy;
    harmonicRound4Latched = false;
}

template <typename Sample>
void HarmonicControlAudioProcessor::ProcessingState<Sample>::
    resetOversamplingAlignment(std::size_t filterIndex,
                               std::size_t oversamplingIndex) noexcept
{
    if (filterIndex >= numOversamplingFilters
        || oversamplingIndex >= numOversamplingChoices)
        return;
    for (auto& channel :
         oversamplingAlignmentDelay[filterIndex][oversamplingIndex])
        channel.fill(Sample {});
    oversamplingAlignmentWrite[filterIndex][oversamplingIndex].fill(0);
}

template <typename Sample>
void HarmonicControlAudioProcessor::ProcessingState<Sample>::
    applyOversamplingAlignmentDelay(juce::dsp::AudioBlock<Sample>& block,
                                    std::size_t oversamplingIndex) noexcept
{
    if (oversamplingIndex >= numOversamplingChoices)
        return;
    const auto filterIndex = static_cast<std::size_t>(
        latchedOversamplingFilter);
    if (filterIndex >= numOversamplingFilters)
        return;
    const auto delay
        = oversamplingAlignmentDelaySamples[filterIndex][oversamplingIndex];
    if (delay == 0)
        return;

    jassert(delay
            < oversamplingAlignmentDelay[filterIndex][oversamplingIndex][0]
                  .size());
    const auto channels = std::min<std::size_t>(
        block.getNumChannels(), preparedChannels);
    const auto samples = block.getNumSamples();
    for (std::size_t channel = 0; channel < channels; ++channel)
    {
        auto& history
            = oversamplingAlignmentDelay[filterIndex][oversamplingIndex]
                                         [channel];
        auto& write
            = oversamplingAlignmentWrite[filterIndex][oversamplingIndex]
                                        [channel];
        for (std::size_t sample = 0; sample < samples; ++sample)
        {
            const auto delayed = history[write];
            history[write] = block.getSample(static_cast<int>(channel),
                                             static_cast<int>(sample));
            write = (write + 1) % delay;
            block.setSample(static_cast<int>(channel),
                            static_cast<int>(sample), delayed);
        }
    }
}

template <typename Sample>
double HarmonicControlAudioProcessor::ProcessingState<Sample>::
    getEffectiveOversamplingLatency(std::size_t oversamplingIndex) const noexcept
{
    const auto filterIndex = static_cast<std::size_t>(
        latchedOversamplingFilter);
    if (filterIndex >= numOversamplingFilters
        || oversamplingIndex >= numOversamplingChoices
        || oversamplers[filterIndex][oversamplingIndex] == nullptr)
        return 0.0;
    const auto factor = static_cast<double>(
        static_cast<std::size_t>(1) << oversamplingIndex);
    return static_cast<double>(
        oversamplers[filterIndex][oversamplingIndex]->getLatencyInSamples())
        + static_cast<double>(
            oversamplingAlignmentDelaySamples[filterIndex]
                                               [oversamplingIndex]) / factor;
}

template <typename Sample>
void HarmonicControlAudioProcessor::ProcessingState<Sample>::writeDelayedDry(
    const juce::AudioBuffer<Sample>& source,
    juce::AudioBuffer<Sample>& destination,
    int numSamples,
    int requestedLatencySamples) noexcept
{
    if (dryDelayCapacity == 0)
        return;

    const auto channels = std::min<std::size_t>(static_cast<std::size_t>(source.getNumChannels()),
                                                preparedChannels);
    const auto samples = std::min({ numSamples, source.getNumSamples(), destination.getNumSamples() });
    const auto delay = std::min<std::size_t>(static_cast<std::size_t>(std::max(0, requestedLatencySamples)),
                                             dryDelayCapacity - 1);

    for (int sample = 0; sample < samples; ++sample)
    {
        const auto read = (dryDelayWrite + dryDelayCapacity - delay) % dryDelayCapacity;
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            auto* line = dryDelay.data() + channel * dryDelayCapacity;
            line[dryDelayWrite] = source.getSample(static_cast<int>(channel), sample);
            destination.setSample(static_cast<int>(channel), sample, line[read]);
        }
        dryDelayWrite = (dryDelayWrite + 1) % dryDelayCapacity;
    }
}

void HarmonicControlAudioProcessor::prepareToPlay(double sampleRate,
                                                  int maximumExpectedSamplesPerBlock)
{
    const auto channels = static_cast<std::size_t>(std::max(1, getTotalNumInputChannels()));
    const auto filter = static_cast<OversamplingFilter>(
        std::clamp(static_cast<int>(value(round45OversamplingFilter)), 0, 1));
    activeOversamplingFilter.store(static_cast<int>(filter),
                                   std::memory_order_relaxed);
    floatState.prepare(sampleRate, maximumExpectedSamplesPerBlock, channels, filter);
    doubleState.prepare(sampleRate, maximumExpectedSamplesPerBlock, channels, filter);
    floatState.harmonicOrders = std::make_unique<amplab::HarmonicOrders<float>>();
    doubleState.harmonicOrders = std::make_unique<amplab::HarmonicOrders<double>>();
    const auto preparedChannels = static_cast<int>(floatState.preparedChannels);
    floatState.harmonicOrders->prepare(sampleRate, floatState.maximumBlockSize, preparedChannels);
    doubleState.harmonicOrders->prepare(sampleRate, doubleState.maximumBlockSize, preparedChannels);
    floatState.harmonicOrdersActive = doubleState.harmonicOrdersActive = harmonicOrdersSelected();

    // APVTS值可能在prepareToPlay之前被恢复或分
    // 配。在询问任何银行的延迟之前，将它们推送到每个已准备的银行
    // 中；否则，非默认的前瞻最初会报告构造函数默认值。
    for (std::size_t index = 0; index < numOversamplingChoices; ++index)
    {
        updateEngineParameters(floatState, index, true);
        updateEngineParameters(doubleState, index, true);
        floatState.harmonic[index].reset();
        floatState.rmsColor[index].reset();
        floatState.kelvinM1Residual[index].reset();
        floatState.harmonicHardDetailClipper[index].reset();
        floatState.harmonicPostClipper[index].reset();
        doubleState.harmonic[index].reset();
        doubleState.rmsColor[index].reset();
        doubleState.kelvinM1Residual[index].reset();
        doubleState.harmonicHardDetailClipper[index].reset();
        doubleState.harmonicPostClipper[index].reset();
    }
    floatState.kelvinM1Shaping.reset();
    doubleState.kelvinM1Shaping.reset();
    floatState.kelvinPostClipper.reset();
    doubleState.kelvinPostClipper.reset();
    for (auto& channel : floatState.kelvinM1HostState)
        floatState.kelvinM1HostKernel.reset(channel);
    for (auto& channel : doubleState.kelvinM1HostState)
        doubleState.kelvinM1HostKernel.reset(channel);

    const auto inputGain = juce::Decibels::decibelsToGain(value("input_db"));
    const auto matchedInputDb = value(round73GainMatch) >= 0.5f
        ? value("input_db") : 0.0f;
    const auto outputGain = juce::Decibels::decibelsToGain(
        value("output_db") - matchedInputDb);
    floatState.inputGain.setCurrentAndTargetValue(inputGain);
    floatState.outputGain.setCurrentAndTargetValue(outputGain);
    doubleState.inputGain.setCurrentAndTargetValue(static_cast<double>(inputGain));
    doubleState.outputGain.setCurrentAndTargetValue(static_cast<double>(outputGain));

    const auto engine = static_cast<Engine>(
        std::clamp(static_cast<int>(value("hc_mode")), 0, 1));
    auto os = static_cast<std::size_t>(std::clamp(static_cast<int>(value("oversampling")), 0, 3));
    const auto round4 = static_cast<amplab::HarmonicRound4Candidate>(
        std::clamp(static_cast<int>(value("hc_round4_candidate")), 0, 1));
    const auto harmonicSource = static_cast<amplab::HarmonicSourceMode>(
        std::clamp(static_cast<int>(value(round91HarmonicSource)), 0, 4));
    const auto hardDetailClipper = engine == Engine::HarmonicControl && harmonicSource
        == amplab::HarmonicSourceMode::HardDetail;
    floatState.latchedHarmonicRound4 = round4;
    doubleState.latchedHarmonicRound4 = round4;
    floatState.harmonicRound4Latched = true;
    doubleState.harmonicRound4Latched = true;
    const auto kelvinRoute = engine == Engine::HarmonicControl && !hardDetailClipper
        && harmonicSource == amplab::HarmonicSourceMode::Saturation
        && round4 == amplab::HarmonicRound4Candidate::NoiseAwareM1;
    const auto routeOversampling = kelvinRoute
        ? kelvinM1ResidualOversamplingIndex : os;
    floatState.activeOversampling = doubleState.activeOversampling
        = routeOversampling;
    floatState.activeEngine = doubleState.activeEngine = static_cast<int>(engine);
    floatState.activeHarmonicHardDetail
        = doubleState.activeHarmonicHardDetail = hardDetailClipper;
    floatState.activeKelvinRoute = doubleState.activeKelvinRoute = kelvinRoute;
    if (floatState.harmonicOrdersActive)
    {
        activeOversamplingFilter.store(static_cast<int>(OversamplingFilter::LinearPhaseFIR), std::memory_order_relaxed);
        effectiveOversampling.store(floatState.harmonicOrders->effectiveOversampling(value(amplab::orderQualityId) >= 0.5f),
                                    std::memory_order_relaxed);
        updateReportedLatency(floatState.harmonicOrders->latency(value(amplab::orderPeakEnableId) >= 0.5f), true);
    }
    else
    {
        effectiveOversampling.store(1 << routeOversampling, std::memory_order_relaxed);
        updateReportedLatency(calculateLatency(floatState, routeOversampling, engine), true);
    }
}

void HarmonicControlAudioProcessor::releaseResources()
{
    floatState.reset();
    doubleState.reset();
    if (floatState.harmonicOrders != nullptr)
        floatState.harmonicOrders->reset();
    if (doubleState.harmonicOrders != nullptr)
        doubleState.harmonicOrders->reset();
    floatState.harmonicOrdersActive = doubleState.harmonicOrdersActive = false;
}

float HarmonicControlAudioProcessor::value(const char* parameterId) const noexcept
{
    if (const auto* raw = parameters.getRawParameterValue(parameterId))
        return raw->load(std::memory_order_relaxed);
    return 0.0f;
}

bool HarmonicControlAudioProcessor::harmonicOrdersSelected() const noexcept
{
    return value("hc_mode") < 0.5f && value(amplab::harmonicOrdersEnable) >= 0.5f;
}

double HarmonicControlAudioProcessor::getTailLengthSeconds() const
{
    if (!harmonicOrdersSelected())
        return 0.0;
    if (value(amplab::orderOscillatorMixId) <= 0.0f)
        return 0.08;
    if (value(amplab::orderOscillatorExtendedId) >= 0.5f)
        return 12.0;
    const auto mode = static_cast<amplab::OrderSubharmonic>(static_cast<int>(value(amplab::orderOscillatorEnableId)));
    if (mode == amplab::OrderSubharmonic::third)
        return amplab::HarmonicOrderThirdOscillator::tailSeconds;
    if (mode != amplab::OrderSubharmonic::off)
        return 10.0;
    return 0.08;
}

amplab::HarmonicOrdersParameters HarmonicControlAudioProcessor::harmonicOrdersParameters() const noexcept
{
    amplab::HarmonicOrdersParameters settings;
    for (std::size_t i = 0; i < amplab::harmonicOrderCount; ++i)
    {
        settings.amplitudes[i] = value(amplab::harmonicOrderAmplitudeIds[i]);
        settings.phasesDegrees[i] = value(amplab::harmonicOrderPhaseIds[i]);
    }
    settings.phase.relative = value(amplab::orderPhaseReferenceId) >= 0.5f;
    settings.phase.mode = static_cast<amplab::OrderPhaseModMode>(
        std::clamp(static_cast<int>(value(amplab::orderPhaseModModeId)),0,2));
    settings.phase.source = static_cast<amplab::OrderPhaseModSource>(
        std::clamp(static_cast<int>(value(amplab::orderPhaseModSourceId)),0,2));
    settings.phase.depth = value(amplab::orderPhaseModDepthId);
    settings.phase.tilt = value(amplab::orderPhaseModTiltId);
    settings.phase.transient = value(amplab::orderTransientPhaseId);
    if (settings.phase.relative)
    {
        settings.phase.slope = value(amplab::orderPhaseSlopeId);
        settings.phase.curvature = value(amplab::orderPhaseCurvatureId);
        settings.phase.oddEven = value(amplab::orderPhaseOddEvenId);
    }
    settings.inputDb = value("input_db");
    settings.outputDb = value("output_db");
    settings.master = value(amplab::harmonicOrdersMaster);
    settings.dry = value(amplab::harmonicOrdersDry);
    settings.wet = value(amplab::harmonicOrdersWet);
    settings.link = value(round73GainMatch) >= 0.5f;
    settings.bypass = value("bypass") >= 0.5f;
    const auto monitor = static_cast<DeltaMode>(std::clamp(static_cast<int>(value("delta_mode")), 0, 4));
    using Mode = amplab::HarmonicOrdersParameters::Monitor;
    switch (monitor)
    {
        case DeltaMode::Output: settings.monitor = Mode::output; break;
        case DeltaMode::FullResidual: settings.monitor = Mode::fullResidual; break;
        case DeltaMode::NonlinearResidual: settings.monitor = Mode::nonlinearResidual; break;
        case DeltaMode::TerminalClipResidual: settings.monitor = Mode::terminalResidual; break;
        case DeltaMode::GainModulationResidual: settings.monitor = Mode::gainResidual; break;
    }
    auto& shaping = settings.shaping;
    shaping.enabled = value(amplab::orderShapingEnableId) >= 0.5f;
    const auto readEq = [this](const amplab::OrderEqIds& ids)
    {
        const auto type = static_cast<amplab::OrderEqType>(std::clamp(static_cast<int>(value(ids.type)),0,3));
        if (type == amplab::OrderEqType::off)
            return amplab::OrderEqSettings{};
        return amplab::OrderEqSettings{type,value(ids.frequency),value(ids.gain),value(ids.quality)};
    };
    if (shaping.enabled)
    {
        for (std::size_t i = 0; i < shaping.pre.size(); ++i)
            shaping.pre[i] = readEq(amplab::orderEqIds[i]);
        shaping.post = readEq(amplab::orderEqIds.back());
        shaping.compensate = value(amplab::orderShapingCompensationId) >= 0.5f;
        shaping.clip = static_cast<amplab::OrderClipType>(
            std::clamp(static_cast<int>(value(amplab::orderShapingClipId)),0,2));
        shaping.positiveCeiling = value(amplab::orderShapingPositiveId);
        shaping.negativeCeiling = value(amplab::orderShapingNegativeId);
    }
    auto& dynamics = settings.dynamics;
    dynamics.enabled = value(amplab::orderDynEnableId) >= 0.5f;
    settings.detector.mode = static_cast<amplab::OrderDetectorMode>(
        std::clamp(static_cast<int>(value(amplab::orderDetectorModeId)),0,3));
    if (settings.detector.mode != amplab::OrderDetectorMode::legacy)
    {
        auto& sensitivity = settings.sensitivity;
        settings.detector.peakAttackMs = value(amplab::orderDetectorPeakAttackId);
        settings.detector.peakReleaseMs = value(amplab::orderDetectorPeakReleaseId);
        sensitivity.peak = value(amplab::orderSensitivityPeakId);
        sensitivity.rms = value(amplab::orderSensitivityRmsId);
        sensitivity.crest = value(amplab::orderSensitivityCrestId);
        sensitivity.referenceDb = value(amplab::orderSensitivityReferenceId);
        sensitivity.rangeDb = value(amplab::orderSensitivityRangeId);
        sensitivity.target = static_cast<amplab::OrderSensitivityTarget>(
            std::clamp(static_cast<int>(value(amplab::orderSensitivityTargetId)),0,2));
        sensitivity.tilt = value(amplab::orderSensitivityTiltId);
        sensitivity.curvature = value(amplab::orderSensitivityCurvatureId);
    }
    if (dynamics.enabled || settings.detector.mode != amplab::OrderDetectorMode::legacy
        || settings.phase.source == amplab::OrderPhaseModSource::dynamics || std::abs(settings.phase.transient) > 1.0e-6f)
    {
        dynamics.stereoLink = value(amplab::orderDynLinkId) >= 0.5f;
        dynamics.thresholdDb = value(amplab::orderDynThresholdId);
        dynamics.ratio = value(amplab::orderDynRatioId);
        dynamics.kneeDb = value(amplab::orderDynKneeId);
        dynamics.attackMs = value(amplab::orderDynAttackId);
        dynamics.releaseMs = value(amplab::orderDynReleaseId);
        dynamics.sag = value(amplab::orderDynSagId);
        dynamics.bias = value(amplab::orderDynBiasId);
        dynamics.detectorHz = value(amplab::orderDynDetectorHzId);
        dynamics.detectorHighDb = value(amplab::orderDynDetectorHighId);
        dynamics.programRelease = value(amplab::orderDynProgramReleaseId);
        dynamics.transientSaturation = value(amplab::orderDynTransientId);
        dynamics.memoryToThresholdDb = value(amplab::orderMemoryToThresholdId);
    }
    auto& memory = settings.memory;
    memory.enabled = value(amplab::orderMemEnableId) >= 0.5f;
    if (memory.enabled)
    {
        memory.amount = value(amplab::orderMemAmountId);
        memory.width = value(amplab::orderMemWidthId);
        memory.rateMs = value(amplab::orderMemRateId);
        memory.model = static_cast<amplab::OrderMemoryModel>(
            std::clamp(static_cast<int>(value(amplab::orderMemModelId)),0,3));
        memory.coercivity = value(amplab::orderMemCoercivityId);
        memory.fieldBias = value(amplab::orderMemFieldBiasId);
        memory.transientRate = value(amplab::orderMemTransientId);
    }
    auto& interaction = settings.interaction;
    interaction.enabled = value(amplab::orderInteractionEnableId) >= 0.5f;
    if (interaction.enabled)
    {
        interaction.splitHz = value(amplab::orderInteractionSplitId);
        interaction.sum = value(amplab::orderInteractionSumId);
        interaction.difference = value(amplab::orderInteractionDifferenceId);
        interaction.cubic = value(amplab::orderInteractionCubicId);
        interaction.focusHz = value(amplab::orderInteractionFocusHzId);
        interaction.focusDb = value(amplab::orderInteractionFocusDbId);
        interaction.focusQ = value(amplab::orderInteractionFocusQId);
    }
    settings.subharmonic = static_cast<amplab::OrderSubharmonic>(
        std::clamp(static_cast<int>(value(amplab::orderOscillatorEnableId)),0,3));
    if (value(amplab::orderOscillatorExtendedId) >= 0.5f)
        settings.subharmonic = amplab::OrderSubharmonic::eighth;
    if (settings.subharmonic != amplab::OrderSubharmonic::off)
    {
        settings.oscillatorResonance = value(amplab::orderOscillatorResonanceId);
        settings.oscillatorDepth = value(amplab::orderOscillatorDepthId);
        settings.oscillatorMix = value(amplab::orderOscillatorMixId);
    }
    auto& topology = settings.topology;
    topology.mode = static_cast<amplab::OrderTopologyMode>(
        std::clamp(static_cast<int>(value(amplab::orderTopologyModeId)),0,2));
    topology.parallelBlend = value(amplab::orderTopologyParallelBlendId);
    topology.sagCurvature = value(amplab::orderTopologySagCurvatureId);
    topology.memoryAmplitude = value(amplab::orderTopologyMemoryAmplitudeId);
    topology.memoryPhaseDegrees = value(amplab::orderTopologyMemoryPhaseId);
    topology.feedbackGain = value(amplab::orderTopologyFeedbackGainId);
    topology.feedbackMix = value(amplab::orderTopologyFeedbackMixId);
    settings.peakProtection.enabled = value(amplab::orderPeakEnableId) >= 0.5f;
    if (settings.peakProtection.enabled)
    {
        settings.peakProtection.ceilingDb = value(amplab::orderPeakCeilingId);
        settings.peakProtection.releaseMs = value(amplab::orderPeakReleaseId);
    }
    settings.frequency.crossoverHz = value(amplab::orderDriveFrequencyId);
    settings.frequency.driveDb = value(amplab::orderDriveStaticId);
    settings.frequency.dynamicDb = value(amplab::orderDriveDynamicId);
    for (std::size_t k = 0; k < amplab::harmonicOrderCount; ++k)
        settings.frequency.branches[k] = readEq(amplab::orderBranchEqIds[k]);
    settings.saturation.type = static_cast<amplab::OrderSaturationType>(
        std::clamp(static_cast<int>(value(amplab::orderSaturationTypeId)),0,5));
    if (settings.saturation.type != amplab::OrderSaturationType::off)
    {
        settings.saturation.driveDb = value(amplab::orderSaturationDriveId);
        settings.saturation.mix = value(amplab::orderSaturationMixId);
        settings.saturation.positive = value(amplab::orderSaturationPositiveId);
        settings.saturation.negative = value(amplab::orderSaturationNegativeId);
    }
    settings.memoryToOscillator = value(amplab::orderMemoryToOscillatorId);
    settings.oscillatorToInteraction = value(amplab::orderOscillatorToInteractionId);
    settings.harmonicThreshold = value(amplab::orderHarmonicThresholdId);
    settings.adaptiveQuality = value(amplab::orderQualityId) >= 0.5f;
    const auto broadband = static_cast<int>(value(amplab::orderBroadbandTypeId));
    if (broadband != 0)
        settings.frequency.broadband = {broadband == 1 ? amplab::OrderEqType::lowPass : amplab::OrderEqType::highPass,
                                        value(amplab::orderBroadbandHzId),0.0f,value(amplab::orderBroadbandQId)};
    return settings;
}

template <typename Sample>
void HarmonicControlAudioProcessor::updateEngineParameters(ProcessingState<Sample>& state,
                                                           std::size_t oversamplingIndex,
                                                           bool updateAllEngines)
{
    // Only the selected engine pays parameter mapping and coefficient work on
    // the audio thread. prepareToPlay initialises every bank for later switches.
    const auto rmsSelected = value("hc_mode") >= 0.5f;
    if (updateAllEngines || !rmsSelected)
    {
        amplab::HarmonicControlParameters harmonic;
        harmonic.topology = static_cast<amplab::HarmonicTopology>(
            std::clamp(static_cast<int>(value("hc_topology")), 0, 3));
        harmonic.driveDb = value("hc_drive_db");
        harmonic.defuzz = value("hc_defuzz");
        harmonic.cutoffHz = value("hc_cutoff_hz");
        harmonic.slopeDbPerOct = 6.0 * (1.0 + std::clamp(static_cast<int>(value("hc_slope")), 0, 3));
        harmonic.residualMix = value("hc_residual_mix");
        harmonic.round3Candidate = static_cast<amplab::HarmonicRound3Candidate>(
            std::clamp(static_cast<int>(value("hc_round3_candidate")), 0, 4));
        // Round 31 的产品级 M1 路径在宿主采样率下运行，并改变延迟。
        // 常规高采样率 HarmonicControl 保持精确的 Legacy 路径；
        // 独立处理器仅计算已完成预处理的 M1 残差，
        // 不能暗中调用旧的内部采样率 FIR 回退路径。
        harmonic.round4Candidate = amplab::HarmonicRound4Candidate::Legacy;
        harmonic.stateAttackMs = value("hc_state_attack_ms");
        harmonic.stateReleaseMs = value("hc_state_release_ms");
        harmonic.stateDepth = value("hc_state_depth");
        harmonic.antialiasCandidate = static_cast<amplab::HarmonicAntialiasCandidate>(
            std::clamp(static_cast<int>(value("harmonic_antialias_candidate")), 0, 1));
        harmonic.extendedAdaaD0Amount = value(round15HarmonicExtendedAdaaAmount);
        harmonic.waveshaper = static_cast<amplab::HarmonicWaveshaper>(
            std::clamp(static_cast<int>(value(round74HarmonicWaveshaper)), 0, 3));
        harmonic.transferProfile = static_cast<amplab::HarmonicTransferProfile>(
            std::clamp(static_cast<int>(value(round76HarmonicTransferProfile)), 0, 1));
        harmonic.sourceMode = static_cast<amplab::HarmonicSourceMode>(
            std::clamp(static_cast<int>(value(round91HarmonicSource)), 0, 4));
        harmonic.saturationProfile = static_cast<amplab::HarmonicSaturationProfile>(
            std::clamp(static_cast<int>(value(round87HarmonicSaturationProfile)), 0, 1));
        // Hard Detail 是通过下面的专用全信号削
        // 波器路由的。保持历史残差分配器中性，以便直接的
        // HC 核心永远不能再次应用相同的产品控制。
        harmonic.hardDetailPreservation = 0.0;
        harmonic.bassFocusSplitHz = value(round87BassFocusSplitHz);
        harmonic.bassFocusDrive = 0.01 * value(round87BassFocusDrive);
        harmonic.bassFocusTone = 0.01 * value(round87BassFocusTone);
        harmonic.bassFocusSustain = 0.01 * value(round87BassFocusSustain);
        harmonic.bassFocusSplitMode = value(round87BassFocusSplitMode) >= 0.5f;
        harmonic.bassFocusDryDb = value(round87BassFocusDryDb);
        harmonic.bassFocusWetDb = value(round87BassFocusWetDb);
        harmonic.bassFocusTopDb = value(round87BassFocusTopDb);
        harmonic.adaaQuality = static_cast<amplab::ResidualAdaaQuality>(
            std::clamp(static_cast<int>(value(round80AdaaQuality)), 0, 1));
        harmonic.adaa2AlignmentSamples = static_cast<std::size_t>(1)
            << oversamplingIndex;
        harmonic.spread = 0.25 * std::clamp(
            static_cast<double>(value(round74HarmonicSpread)), 0.0, 4.0);
        harmonic.positiveShape = 0.01 * value(round77HarmonicPositiveShape);
        harmonic.negativeShape = 0.01 * value(round77HarmonicNegativeShape);
        harmonic.shapingPreDb = {
            value(round78HarmonicLowPre), value(round78HarmonicMidPre),
            value(round78HarmonicHighPre)
        };
        harmonic.shapingPostDb = {
            value(round78HarmonicLowPost), value(round78HarmonicMidPost),
            value(round78HarmonicHighPost)
        };
        harmonic.shapingFrequencyHz = {
            value(round78HarmonicLowFrequency),
            value(round78HarmonicMidFrequency),
            value(round78HarmonicHighFrequency)
        };
        harmonic.shapingFilter = {
            static_cast<amplab::HarmonicShapingFilter>(std::clamp(
                static_cast<int>(value(round78HarmonicLowFilter)), 0, 2)),
            static_cast<amplab::HarmonicShapingFilter>(std::clamp(
                static_cast<int>(value(round78HarmonicMidFilter)), 0, 2)),
            static_cast<amplab::HarmonicShapingFilter>(std::clamp(
                static_cast<int>(value(round78HarmonicHighFilter)), 0, 2))
        };
        state.harmonic[oversamplingIndex].setParameters(harmonic);
        // 固定-O8 凯尔文银行仅拥有非线性生成及其 DC 块
        // 器。Round82 保持公共 Mix、配对 Pre/
        // 逆补偿、Spread 和 Post 在一个主机速率状
        // 态机中，使得原始干净路径从未进入过采样器，而实际的
        // Pre 双二阶滤波器各自拥有其精确的系数逆。
        auto kelvinResidual = harmonic;
        kelvinResidual.residualMix = 1.0;
        kelvinResidual.spread = 0.0;
        kelvinResidual.shapingPreDb = { 0.0, 0.0, 0.0 };
        kelvinResidual.shapingPostDb = { 0.0, 0.0, 0.0 };
        state.kelvinM1Residual[oversamplingIndex].setParameters(kelvinResidual);
        state.kelvinM1Shaping.setParameters(harmonic);
        state.kelvinM1HostKernel.setTargetAmount(harmonic.defuzz);

        amplab::HardDetailClipperParameters hardDetail;
        hardDetail.adaaEnabled = value("harmonic_antialias_candidate") >= 0.5f;
        hardDetail.adaaQuality = static_cast<amplab::ResidualAdaaQuality>(
            std::clamp(static_cast<int>(value(round80AdaaQuality)), 0, 1));
        hardDetail.adaa2AlignmentSamples = static_cast<std::size_t>(1)
            << oversamplingIndex;
        hardDetail.driveGain = juce::Decibels::decibelsToGain(
            static_cast<double>(value("hc_drive_db")));
        hardDetail.knee = 0.01 * value(round91HardDetailKnee);
        hardDetail.asymmetry = 0.01 * value(round91HardDetailAsymmetry);
        hardDetail.detailPreservationAmount = value(round89HarmonicHardDetail);
        state.harmonicHardDetailClipper[oversamplingIndex].setParameters(hardDetail);

        amplab::PostHardClipperParameters postClipper;
        postClipper.adaaEnabled = value("harmonic_antialias_candidate") >= 0.5f;
        postClipper.adaaQuality = static_cast<amplab::ResidualAdaaQuality>(
            std::clamp(static_cast<int>(value(round80AdaaQuality)), 0, 1));
        postClipper.adaa2AlignmentSamples = static_cast<std::size_t>(1)
            << oversamplingIndex;
        postClipper.detailPreservationAmount = value(round87HarmonicPostClipDetail);
        state.harmonicPostClipper[oversamplingIndex].setParameters(postClipper);
        postClipper.adaa2AlignmentSamples = 1;
        state.kelvinPostClipper.setParameters(postClipper);
    }
    if (updateAllEngines || rmsSelected)
    {
        amplab::RmsColorParameters rms;
        rms.model = static_cast<amplab::RmsColorModel>(
            std::clamp(static_cast<int>(value("rms_model")), 0, 3));
        rms.headroomDb = value("rms_headroom_db");
        rms.color = value("rms_color");
        rms.attackMs = value("rms_attack_ms");
        rms.releaseMs = value("rms_release_ms");
        rms.bandEnabled = value("rms_band_enabled") >= 0.5f;
        rms.lowHz = value("rms_low_hz");
        rms.highHz = value("rms_high_hz");
        rms.driveDb = value("rms_drive_db");
        rms.mix = value("rms_mix");
        rms.ratio = value("rms_ratio");
        rms.kneeWidthDb = value("rms_knee_width_db");
        rms.makeupDb = value("rms_makeup_db");
        rms.colorFollow = value("rms_color_follow");
        rms.curveDepth = value("rms_curve_depth");
        rms.dualState = value("rms_dual_state") >= 0.5f;
        rms.slowAttackMs = value("rms_slow_attack_ms");
        rms.slowReleaseMs = value("rms_slow_release_ms");
        rms.stateBlend = value("rms_state_blend");
        rms.basisScale = value("rms_basis_scale");
        rms.harmonicCoefficients = { value("rms_h2"), value("rms_h3"),
                                     value("rms_h4"), value("rms_h5"),
                                     value("rms_h6"), value("rms_h7"),
                                     value("rms_h8"), value("rms_h9") };
        rms.oddColorScale = value("rms_odd_color_scale");
        rms.surfaceCandidate = static_cast<amplab::RmsSurfaceCandidate>(
            std::clamp(static_cast<int>(value("rms_surface_candidate")), 0, 4));
        rms.gainSurfaceCandidate = static_cast<amplab::RmsGainSurfaceCandidate>(
            std::clamp(static_cast<int>(value("rms_gain_surface_candidate")), 0, 1));
        rms.gainSurfaceHeadroomDeltaDb = {
            value("rms_gain_headroom_c05_delta_db"),
            value("rms_gain_headroom_c10_delta_db")
        };
        rms.gainSurfaceRatioDelta = {
            value("rms_gain_ratio_c05_delta"),
            value("rms_gain_ratio_c10_delta")
        };
        rms.gainSurfaceKneeWidthDeltaDb = {
            value("rms_gain_knee_c05_delta_db"),
            value("rms_gain_knee_c10_delta_db")
        };
        rms.gainSurfaceMakeupDeltaDb = {
            value("rms_gain_makeup_c05_delta_db"),
            value("rms_gain_makeup_c10_delta_db")
        };
        const auto evenState = static_cast<double>(value("rms_even_state"));
        const auto oddState = static_cast<double>(value("rms_odd_state"));
        const auto stateBlend = std::clamp(static_cast<double>(value("rms_state_blend")),
                                           0.0, 1.0);
        rms.surfaceColorCoefficients = {
            value("rms_even_color_curve"), value("rms_odd_color_curve"),
            value("rms_even_color_curve"), value("rms_odd_color_curve")
        };
        if (rms.surfaceCandidate == amplab::RmsSurfaceCandidate::G1BlendedState)
        {
            // G1 已经在 DSP 核心中评估了一个快/慢混合状态。在此
            // 处也对系数应用 stateBlend 会将控制信号缩放两次
            // （并在 stateBlend == 1 时完全消失）。
            rms.surfaceFastStateCoefficients = {
                evenState, oddState, evenState, oddState
            };
            rms.surfaceSlowStateCoefficients = {};
        }
        else
        {
            rms.surfaceFastStateCoefficients = {
                evenState * (1.0 - stateBlend), oddState * (1.0 - stateBlend),
                evenState * (1.0 - stateBlend), oddState * (1.0 - stateBlend)
            };
            rms.surfaceSlowStateCoefficients = {
                evenState * stateBlend, oddState * stateBlend,
                evenState * stateBlend, oddState * stateBlend
            };
        }
        rms.surfaceStateColorCoefficients = {
            value("rms_even_state_color"), value("rms_odd_state_color"),
            value("rms_even_state_color"), value("rms_odd_state_color")
        };
        rms.surfaceInteractionCoefficients = {
            value("rms_even_state_color") * value("rms_curve_depth"),
            value("rms_odd_state_color") * value("rms_curve_depth"),
            value("rms_even_state_color") * value("rms_curve_depth"),
            value("rms_odd_state_color") * value("rms_curve_depth")
        };
        rms.orderKernel = static_cast<amplab::RmsOrderKernel>(
            std::clamp(static_cast<int>(value("rms_order_kernel")), 0, 3));
        rms.kernelPivotHz = value("rms_kernel_pivot_hz");
        rms.perOrderKernelHz = { rms.kernelPivotHz, rms.kernelPivotHz,
                                 0.5 * rms.kernelPivotHz, 0.5 * rms.kernelPivotHz };
        rms.programStateAmount = value(round14RmsProgramStateAmount);
        rms.adaaEnabled = value("harmonic_antialias_candidate") >= 0.5f;
        rms.adaaQuality = static_cast<amplab::ResidualAdaaQuality>(
            std::clamp(static_cast<int>(value(round80AdaaQuality)), 0, 1));
        rms.adaa2AlignmentSamples = static_cast<std::size_t>(1)
            << oversamplingIndex;
        rms.harmonicProfile = static_cast<amplab::RmsHarmonicProfile>(
            std::clamp(static_cast<int>(value(round74RmsHarmonicProfile)), 0, 1));
        state.rmsColor[oversamplingIndex].setParameters(rms);
    }
}

template <typename Sample>
int HarmonicControlAudioProcessor::calculateLatency(const ProcessingState<Sample>& state,
                                                    std::size_t oversamplingIndex,
                                                    Engine engine) const noexcept
{
    const auto hardDetailClipper = engine == Engine::HarmonicControl && std::clamp(
        static_cast<int>(value(round91HarmonicSource)), 0, 4)
            == static_cast<int>(amplab::HarmonicSourceMode::HardDetail);
    const auto m1 = engine == Engine::HarmonicControl && !hardDetailClipper
        && value(round91HarmonicSource) < 0.5f
        && state.harmonicRound4Latched
        && state.latchedHarmonicRound4
            == amplab::HarmonicRound4Candidate::NoiseAwareM1;
    const auto routeOversamplingIndex = m1
        ? kelvinM1ResidualOversamplingIndex : oversamplingIndex;
    const auto filterIndex = static_cast<std::size_t>(
        state.latchedOversamplingFilter);
    if (filterIndex >= numOversamplingFilters
        || state.oversamplers[filterIndex][routeOversamplingIndex] == nullptr)
        return 0;

    const auto factor = static_cast<double>(
        static_cast<std::size_t>(1) << routeOversamplingIndex);
    auto latency = state.getEffectiveOversamplingLatency(
        routeOversamplingIndex);
    if (engine == Engine::HarmonicControl)
    {
        if (hardDetailClipper)
        {
            latency += static_cast<double>(
                state.harmonicHardDetailClipper[routeOversamplingIndex]
                    .getLatencySamples()) / factor;
        }
        else if (m1)
        {
            latency += static_cast<double>(
                state.kelvinM1HostKernel.getDelaySamples());
        }
        else
        {
            latency += static_cast<double>(
                state.harmonic[routeOversamplingIndex].getLatencySamples()) / factor;
        }
        if (value(round74HarmonicPostHardClip) >= 0.5f)
        {
            latency += m1
                ? static_cast<double>(state.kelvinPostClipper.getLatencySamples())
                : static_cast<double>(
                    state.harmonicPostClipper[routeOversamplingIndex]
                        .getLatencySamples()) / factor;
        }
        if (hardDetailClipper
            || value(round74HarmonicPostHardClip) >= 0.5f)
            latency += static_cast<double>(
                amplab::HostRateCeilingGuard::getLatencySamples());
    }
    if (engine == Engine::RmsColor)
        latency += static_cast<double>(
            state.rmsColor[oversamplingIndex].getLatencySamples()) / factor;
    return static_cast<int>(std::ceil(latency));
}

void HarmonicControlAudioProcessor::updateReportedLatency(int newLatency, bool synchronous)
{
    newLatency = std::max(0, newLatency);
    if (reportedLatency.exchange(newLatency, std::memory_order_relaxed) != newLatency)
    {
        if (synchronous || juce::MessageManager::getInstance()->isThisTheMessageThread())
            setLatencySamples(newLatency);
        else
            triggerAsyncUpdate();
    }
}

void HarmonicControlAudioProcessor::handleAsyncUpdate()
{
    setLatencySamples(reportedLatency.load(std::memory_order_relaxed));
}

template <typename Sample>
void HarmonicControlAudioProcessor::processOversampled(ProcessingState<Sample>& state,
                                                       juce::AudioBuffer<Sample>& buffer,
                                                       std::size_t oversamplingIndex,
                                                       Engine engine,
                                                       DeltaMode deltaMode)
{
    const auto filterIndex = static_cast<std::size_t>(
        state.latchedOversamplingFilter);
    auto& oversampling = *state.oversamplers[filterIndex][oversamplingIndex];
    juce::dsp::AudioBlock<Sample> baseBlock(buffer);
    auto highBlock = oversampling.processSamplesUp(baseBlock);
    const auto channels = highBlock.getNumChannels();
    const auto samples = highBlock.getNumSamples();

    std::array<Sample*, maxSupportedChannels> channelPointers {};
    for (std::size_t channel = 0; channel < channels; ++channel)
        channelPointers[channel] = highBlock.getChannelPointer(channel);

    if (engine == Engine::HarmonicControl)
    {
        const auto hardDetailClipper = engine == Engine::HarmonicControl && std::clamp(
            static_cast<int>(value(round91HarmonicSource)), 0, 4)
                == static_cast<int>(amplab::HarmonicSourceMode::HardDetail);
        const auto explicitPostClip
            = value(round74HarmonicPostHardClip) >= 0.5f;
        if (hardDetailClipper)
        {
            std::array<Sample, maxSupportedChannels> frame {};
            for (std::size_t sample = 0; sample < samples; ++sample)
            {
                for (std::size_t channel = 0; channel < channels; ++channel)
                    frame[channel] = highBlock.getSample(
                        static_cast<int>(channel), static_cast<int>(sample));

                const auto needsFullClipperOutput
                    = deltaMode == DeltaMode::Output
                    || deltaMode == DeltaMode::FullResidual
                    || (deltaMode == DeltaMode::TerminalClipResidual
                        && explicitPostClip);
                const auto needsClipperResidual
                    = deltaMode == DeltaMode::NonlinearResidual
                    || (deltaMode == DeltaMode::TerminalClipResidual
                        && !explicitPostClip);
                if (needsFullClipperOutput || needsClipperResidual)
                {
                    state.harmonicHardDetailClipper[oversamplingIndex]
                        .processFrame(frame.data(), channels);
                    for (std::size_t channel = 0; channel < channels; ++channel)
                    {
                        const auto output = needsClipperResidual
                            ? static_cast<Sample>(
                                state.harmonicHardDetailClipper[oversamplingIndex]
                                    .getLastResidual(channel))
                            : frame[channel];
                        highBlock.setSample(static_cast<int>(channel),
                                            static_cast<int>(sample), output);
                    }
                }
                else
                {
                    state.harmonicHardDetailClipper[oversamplingIndex]
                        .processFrameDelayOnly(frame.data(), channels);
                    for (std::size_t channel = 0; channel < channels; ++channel)
                        highBlock.setSample(static_cast<int>(channel),
                                            static_cast<int>(sample), Sample {});
                }
            }
        }
        else if (deltaMode == DeltaMode::NonlinearResidual)
        {
            // 第四轮M1条件器采用线性相位的FIR延迟。请求
            // DSP核心的残差可以避免Delta被输出减去未延
            // 迟参考信号所污染。
            state.harmonic[oversamplingIndex].processBlockNonlinearResidual(
                channelPointers.data(), channels, samples);
        }
        else
        {
            state.harmonic[oversamplingIndex].processBlock(
                channelPointers.data(), channels, samples);
            if (deltaMode == DeltaMode::GainModulationResidual)
                highBlock.clear();
        }

        // 非线性后置阶段属于所选的过采样域；重建后的固定宿
        // 主速率保护级拥有精确的公共0 dB上限。组件监视
        // 器仅遍历该阶段的延迟，因此Delta从未将一个延
        // 迟的分支与一个未延迟的分支进行比较。
        if (explicitPostClip)
        {
            std::array<Sample, maxSupportedChannels> frame {};
            for (std::size_t sample = 0; sample < samples; ++sample)
            {
                for (std::size_t channel = 0; channel < channels; ++channel)
                    frame[channel] = highBlock.getSample(
                        static_cast<int>(channel), static_cast<int>(sample));
                if (deltaMode == DeltaMode::Output
                    || deltaMode == DeltaMode::FullResidual
                    || deltaMode == DeltaMode::TerminalClipResidual)
                {
                    state.harmonicPostClipper[oversamplingIndex].processFrame(
                        frame.data(), channels);
                    for (std::size_t channel = 0; channel < channels; ++channel)
                    {
                        const auto output = deltaMode
                                == DeltaMode::TerminalClipResidual
                            ? static_cast<Sample>(
                                state.harmonicPostClipper[oversamplingIndex]
                                    .getLastResidual(channel))
                            : frame[channel];
                        highBlock.setSample(static_cast<int>(channel),
                                            static_cast<int>(sample), output);
                    }
                }
                else
                {
                    state.harmonicPostClipper[oversamplingIndex]
                        .processFrameDelayOnly(frame.data(), channels);
                    for (std::size_t channel = 0; channel < channels; ++channel)
                        highBlock.setSample(static_cast<int>(channel),
                                            static_cast<int>(sample), frame[channel]);
                }
            }
        }
        else if (deltaMode == DeltaMode::TerminalClipResidual)
            highBlock.clear();
    }

    else if (engine == Engine::RmsColor)
    {
        std::array<Sample, maxSupportedChannels> frame {};
        for (std::size_t sample = 0; sample < samples; ++sample)
        {
            for (std::size_t channel = 0; channel < channels; ++channel)
                frame[channel] = highBlock.getSample(static_cast<int>(channel),
                                                     static_cast<int>(sample));

            state.rmsColor[oversamplingIndex].processSampleFrame(frame.data(), channels);
            for (std::size_t channel = 0; channel < channels; ++channel)
            {
                auto output = frame[channel];
                if (deltaMode == DeltaMode::NonlinearResidual)
                    output = static_cast<Sample>(
                        state.rmsColor[oversamplingIndex].getLastNonlinearResidual(channel));
                else if (deltaMode == DeltaMode::GainModulationResidual)
                    output = static_cast<Sample>(
                        state.rmsColor[oversamplingIndex].getLastGainResidual(channel));
                else if (deltaMode == DeltaMode::TerminalClipResidual)
                    output = Sample {};
                highBlock.setSample(static_cast<int>(channel), static_cast<int>(sample), output);
            }
        }
    }

    state.applyOversamplingAlignmentDelay(highBlock, oversamplingIndex);
    oversampling.processSamplesDown(baseBlock);
}

template <typename Sample>
void HarmonicControlAudioProcessor::processKelvinM1Oversampled(
    ProcessingState<Sample>& state,
    juce::AudioBuffer<Sample>& buffer,
    DeltaMode deltaMode)
{
    const auto channels = std::min<std::size_t>(
        static_cast<std::size_t>(buffer.getNumChannels()),
        state.preparedChannels);
    const auto samples = buffer.getNumSamples();
    // Non-automatable topology is sampled once per host block.
    const auto postClipEnabled = value(round74HarmonicPostHardClip) >= 0.5f;

    // Kelvin条件器保持在宿主速率下运行，非线性生
    // 成器保持在固定的O8域中。Round82用与普通
    // HC路线相同的配对形状合同包裹该分割路线：Pre
    //-> Kelvin去模糊 -> N ->
    //   inverse(Pre)残差 -> 混合/扩展
    //       -> 延迟原始干净 + 残差 -> Post。
    //Pre、其实际系数的逆、混合、扩展和Post有意
    // 共享一个宿主速率的谐波控制状态。原始干净信号接收
    // 结合的条件器加上残差过采样延迟，且从不进入Pre
    // EQ或过采样器。
    //
    constexpr auto residualIndex = kelvinM1ResidualOversamplingIndex;
    const auto filterIndex = static_cast<std::size_t>(
        state.latchedOversamplingFilter);
    auto& residualOversampling
        = *state.oversamplers[filterIndex][residualIndex];
    const auto latencyExact = state.getEffectiveOversamplingLatency(
        residualIndex);
    const auto latencyRounded = std::llround(latencyExact);
    const auto conditionerDelay = state.kelvinM1HostKernel.getDelaySamples();
    const auto totalCleanDelay = latencyRounded >= 0
        ? conditionerDelay + static_cast<std::size_t>(latencyRounded)
        : kelvinM1CleanDelayCapacity;
    const auto latencyValid = std::isfinite(latencyExact)
        && latencyRounded >= 0
        && std::abs(latencyExact - static_cast<double>(latencyRounded)) <= 1.0e-9
        && totalCleanDelay < kelvinM1CleanDelayCapacity;
    if (! latencyValid)
    {
        buffer.clear();
        return;
    }

    auto residualBuffer = juce::dsp::AudioBlock<Sample>(buffer);
    std::array<double, maxSupportedChannels> rawInput {};
    std::array<double, maxSupportedChannels> residualFrame {};
    std::array<double, maxSupportedChannels> fullFrame {};

    // 一个宿主采样点保持流式调用单元。除了保留冻结的
    // JUCE-IIR分区合同外，这还允许Pre和匹配
    // 的宿主速率逆向前瞻一次围绕该帧生成的精确残差，而
    // 无需分配一个干净的过采样路径。
    for (int sample = 0; sample < samples; ++sample)
    {
        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            rawInput[channel] = static_cast<double>(buffer.getSample(
                static_cast<int>(channel), sample));
            const auto shaped = state.kelvinM1Shaping.beginPairedShapingSample(
                channel, rawInput[channel]);
            const auto conditioned = state.kelvinM1HostKernel.process(
                state.kelvinM1HostState[channel], shaped);
            const auto conditionedSample = static_cast<Sample>(
                conditioned.conditionedInput);
            state.kelvinConditioned.setSample(
                static_cast<int>(channel), sample, conditionedSample);
            buffer.setSample(static_cast<int>(channel), sample,
                             conditionedSample);

            auto& history = state.kelvinM1CleanDelay[channel];
            auto& write = state.kelvinM1CleanDelayWrite[channel];
            auto delayed = static_cast<Sample>(rawInput[channel]);
            if (totalCleanDelay > 0)
            {
                const auto read = (write + kelvinM1CleanDelayCapacity
                                   - totalCleanDelay)
                                % kelvinM1CleanDelayCapacity;
                delayed = history[read];
            }
            history[write] = static_cast<Sample>(rawInput[channel]);
            write = (write + 1) % kelvinM1CleanDelayCapacity;
            state.kelvinDelayedClean.setSample(
                static_cast<int>(channel), sample, delayed);
        }

        auto residualBase = residualBuffer.getSubBlock(
            static_cast<std::size_t>(sample), 1);
        auto highBlock = residualOversampling.processSamplesUp(residualBase);
        const auto highChannels = highBlock.getNumChannels();
        const auto highSamples = highBlock.getNumSamples();
        std::array<Sample*, maxSupportedChannels> pointers {};
        for (std::size_t channel = 0; channel < highChannels; ++channel)
            pointers[channel] = highBlock.getChannelPointer(channel);
        state.kelvinM1Residual[residualIndex]
            .processBlockConditionedNoiseAwareM1Residual(
                pointers.data(), highChannels, highSamples);
        state.applyOversamplingAlignmentDelay(highBlock, residualIndex);
        residualOversampling.processSamplesDown(residualBase);

        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            residualFrame[channel]
                = state.kelvinM1Shaping.compensatePairedShapingResidualSample(
                    channel, static_cast<double>(buffer.getSample(
                        static_cast<int>(channel), sample)));
        }
        state.kelvinM1Shaping.applyPairedShapingSpread(
            residualFrame.data(), channels);

        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            fullFrame[channel] = state.kelvinM1Shaping.finishPairedShapingSample(
                channel,
                static_cast<double>(state.kelvinDelayedClean.getSample(
                    static_cast<int>(channel), sample))
                    + residualFrame[channel]);

        }

        if (postClipEnabled
            && (deltaMode == DeltaMode::Output
                || deltaMode == DeltaMode::FullResidual
                || deltaMode == DeltaMode::TerminalClipResidual))
        {
            state.kelvinPostClipper.processFrame(fullFrame.data(), channels);
        }
        else if (postClipEnabled)
        {
            if (deltaMode == DeltaMode::NonlinearResidual)
                state.kelvinPostClipper.processFrameDelayOnly(
                    residualFrame.data(), channels);
            else
            {
                std::array<double, maxSupportedChannels> silence {};
                state.kelvinPostClipper.processFrameDelayOnly(
                    silence.data(), channels);
                fullFrame = silence;
            }
        }

        for (std::size_t channel = 0; channel < channels; ++channel)
        {
            auto output = 0.0;
            switch (deltaMode)
            {
                case DeltaMode::Output:
                case DeltaMode::FullResidual:
                    output = fullFrame[channel];
                    break;
                case DeltaMode::NonlinearResidual:
                    output = residualFrame[channel];
                    break;
                case DeltaMode::TerminalClipResidual:
                    output = postClipEnabled
                        ? state.kelvinPostClipper.getLastResidual(channel) : 0.0;
                    break;
                case DeltaMode::GainModulationResidual:
                    break;
            }
            buffer.setSample(static_cast<int>(channel), sample,
                             static_cast<Sample>(output));
        }
    }
}

template <typename Sample>
void HarmonicControlAudioProcessor::process(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    auto& state = [&]() -> ProcessingState<Sample>&
    {
        if constexpr (std::is_same_v<Sample, float>)
            return floatState;
        else
            return doubleState;
    }();

    const auto channels = std::min(buffer.getNumChannels(), static_cast<int>(state.preparedChannels));
    const auto samples = buffer.getNumSamples();
    for (int channel = channels; channel < buffer.getNumChannels(); ++channel)
        buffer.clear(channel, 0, samples);
    guardActive.store(false, std::memory_order_relaxed);
    if (channels <= 0 || samples <= 0)
        return;
    // 块长违反 prepareToPlay 合约时安全静音，实时线程不得扩容。
    if (samples > state.maximumBlockSize)
    {
        buffer.clear();
        return;
    }

    // 在这些样本可能污染IIR过采样器之前，拒绝无效的
    // 宿主样本。有限的保护级是故意宽松的，只影响那些远
    // 超出音频插件有意义操作范围的病态值。
    constexpr auto maximumFiniteAudio = static_cast<Sample>(1.0e6);
    for (int channel = 0; channel < channels; ++channel)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            auto input = buffer.getSample(channel, sample);
            if (!std::isfinite(input))
                input = Sample {};
            else
                input = std::clamp(input, -maximumFiniteAudio, maximumFiniteAudio);
            buffer.setSample(channel, sample, input);
        }
        state.dryInput.copyFrom(channel, 0, buffer, channel, 0, samples);
    }

    if (harmonicOrdersSelected() && state.harmonicOrders != nullptr)
    {
        if (!state.harmonicOrdersActive)
        {
            state.harmonicOrders->reset();
            state.harmonicOrdersActive = true;
        }
        activeOversamplingFilter.store(static_cast<int>(OversamplingFilter::LinearPhaseFIR), std::memory_order_relaxed);
        const auto settings = harmonicOrdersParameters();
        effectiveOversampling.store(state.harmonicOrders->effectiveOversampling(settings.adaptiveQuality),
                                    std::memory_order_relaxed);
        updateReportedLatency(state.harmonicOrders->latency(settings.peakProtection.enabled));
        state.harmonicOrders->process(buffer,settings);
        guardActive.store(state.harmonicOrders->peakProtectionActive(),std::memory_order_relaxed);
        return;
    }
    if (state.harmonicOrdersActive)
    {
        state.harmonicOrdersActive = false;
        state.activeEngine = -1;
        state.dryDelayWrite = 0;
        std::fill(state.dryDelay.begin(),state.dryDelay.end(),Sample{});
    }

    auto oversamplingIndex = static_cast<std::size_t>(
        std::clamp(static_cast<int>(value("oversampling")), 0, 3));
    const auto engine = static_cast<Engine>(
        std::clamp(static_cast<int>(value("hc_mode")), 0, 1));
    const auto deltaMode = static_cast<DeltaMode>(
        std::clamp(static_cast<int>(value("delta_mode")), 0, 4));
    const auto requestedOversamplingFilter = static_cast<OversamplingFilter>(
        std::clamp(static_cast<int>(value(round45OversamplingFilter)), 0, 1));

    // 两个滤波器组都在音频回调之外准备。因此，一个实时
    // 、不可编程的品质变化在此块中生效，而无需构建过采
    // 样器或分配实时内存。
    bool oversamplingFilterChanged = false;
    if (! state.oversamplingFilterLatched)
    {
        state.latchedOversamplingFilter = requestedOversamplingFilter;
        state.oversamplingFilterLatched = true;
        oversamplingFilterChanged = true;
    }
    else if (requestedOversamplingFilter != state.latchedOversamplingFilter)
    {
        state.latchedOversamplingFilter = requestedOversamplingFilter;
        oversamplingFilterChanged = true;
    }
    if (oversamplingFilterChanged)
    {
        const auto filterIndex = static_cast<std::size_t>(
            state.latchedOversamplingFilter);
        for (std::size_t index = 0; index < numOversamplingChoices; ++index)
        {
            if (state.oversamplers[filterIndex][index] != nullptr)
                state.oversamplers[filterIndex][index]->reset();
            state.resetOversamplingAlignment(filterIndex, index);
            state.harmonicHardDetailClipper[index].reset();
            state.harmonicPostClipper[index].reset();
            if (engine == Engine::RmsColor)
                state.rmsColor[index].reset();
        }
        state.kelvinPostClipper.reset();
    }
    activeOversamplingFilter.store(
        static_cast<int>(state.latchedOversamplingFilter),
        std::memory_order_relaxed);

    bool harmonicRound4Changed = false;
    {
        const auto requested = static_cast<amplab::HarmonicRound4Candidate>(
            std::clamp(static_cast<int>(value("hc_round4_candidate")), 0, 1));
        if (! state.harmonicRound4Latched)
        {
            state.latchedHarmonicRound4 = requested;
            state.harmonicRound4Latched = true;
        }
        else if (requested != state.latchedHarmonicRound4)
        {
            // 两种路由和过采样器都在音频线程外准备好了。接受此
            // 块中的不可编程UI拓扑请求，仅重置新选择的路由，
            // 更新PDC。这避免了以前的UI/状态不匹配情况，
            // 即参数发生变化但音频沉默地停留在旧的路由上，直到
            // 后来的准备。
            state.latchedHarmonicRound4 = requested;
            harmonicRound4Changed = engine == Engine::HarmonicControl;
        }
    }

    const auto harmonicHardDetailEnabled = engine == Engine::HarmonicControl && std::clamp(
        static_cast<int>(value(round91HarmonicSource)), 0, 4)
            == static_cast<int>(amplab::HarmonicSourceMode::HardDetail);
    const auto routeOversamplingIndex = engine == Engine::HarmonicControl && !harmonicHardDetailEnabled
            && value(round91HarmonicSource) < 0.5f
            && state.latchedHarmonicRound4
                == amplab::HarmonicRound4Candidate::NoiseAwareM1
        ? kelvinM1ResidualOversamplingIndex : oversamplingIndex;
    const auto kelvinRoute = engine == Engine::HarmonicControl && !harmonicHardDetailEnabled
        && value(round91HarmonicSource) < 0.5f
        && state.latchedHarmonicRound4
            == amplab::HarmonicRound4Candidate::NoiseAwareM1;

    updateEngineParameters(state, routeOversamplingIndex);
    const auto explicitHarmonicPostClip
        = engine == Engine::HarmonicControl
            && value(round74HarmonicPostHardClip) >= 0.5f;
    const auto harmonicPostClipEnabled = harmonicHardDetailEnabled
        || explicitHarmonicPostClip;
    const auto harmonicPostClipChanged
        = harmonicPostClipEnabled != state.activeHarmonicPostClip
            || harmonicHardDetailEnabled
                != state.activeHarmonicHardDetail;

    // 永远不要在引擎或过采样自动化之后重新激活一个陈旧
    // 的延迟/包络银行。仅在拓扑结构转换时重置；正常的
    // 音频路径保持无资源占用。
    if (harmonicRound4Changed
        || harmonicPostClipChanged
        || kelvinRoute != state.activeKelvinRoute
        || state.activeOversampling != routeOversamplingIndex
        || state.activeEngine != static_cast<int>(engine))
    {
        const auto filterIndex = static_cast<std::size_t>(
            state.latchedOversamplingFilter);
        if ((harmonicRound4Changed
             || kelvinRoute != state.activeKelvinRoute
             || state.activeOversampling != routeOversamplingIndex
             || state.activeEngine != static_cast<int>(engine))
            && state.oversamplers[filterIndex][routeOversamplingIndex]
                != nullptr)
        {
            state.oversamplers[filterIndex][routeOversamplingIndex]->reset();
            state.resetOversamplingAlignment(filterIndex,
                                             routeOversamplingIndex);
        }
        if (engine == Engine::RmsColor)
        {
            state.rmsColor[routeOversamplingIndex].reset();
        }
        else if (kelvinRoute)
        {
            state.kelvinM1Residual[kelvinM1ResidualOversamplingIndex].reset();
            state.kelvinM1Shaping.reset();
            for (auto& channel : state.kelvinM1HostState)
                state.kelvinM1HostKernel.reset(channel);
            for (auto& channel : state.kelvinM1CleanDelay)
                channel.fill(Sample {});
            state.kelvinM1CleanDelayWrite.fill(0);
            state.kelvinPostClipper.reset();
        }
        else
        {
            state.harmonic[routeOversamplingIndex].reset();
            state.harmonicHardDetailClipper[routeOversamplingIndex]
                .reset();
            state.harmonicPostClipper[routeOversamplingIndex].reset();
        }
        state.publicCeilingGuard.reset();
        state.activeSmartGuardFeed = -1;
        state.activeHarmonicPostClip = harmonicPostClipEnabled;
        state.activeHarmonicHardDetail = harmonicHardDetailEnabled;
        state.activeKelvinRoute = kelvinRoute;
        state.activeOversampling = routeOversamplingIndex;
        state.activeEngine = static_cast<int>(engine);
    }

    if (harmonicPostClipEnabled)
    {
        // 输出和全残差以相同的完整湿信号进入保护级（干声减
        // 法发生在之后）。三个组件监视器是不同的信号。只有
        // 在跨越那些馈送家族之间时才刷新共享对齐线；否则其
        // 前八个采样点将属于之前选择的监视器。
        //
        const auto engineFeedOffset = 16;
        const auto guardFeed = engineFeedOffset + (deltaMode == DeltaMode::Output
                || deltaMode == DeltaMode::FullResidual
            ? 0 : static_cast<int>(deltaMode));
        if (state.activeSmartGuardFeed >= 0
            && state.activeSmartGuardFeed != guardFeed)
            state.publicCeilingGuard.reset();
        state.activeSmartGuardFeed = guardFeed;
    }
    else
    {
        state.activeSmartGuardFeed = -1;
    }
    effectiveOversampling.store(1 << routeOversamplingIndex, std::memory_order_relaxed);
    const auto latency = calculateLatency(state, routeOversamplingIndex, engine);
    updateReportedLatency(latency);

    state.writeDelayedDry(state.dryInput, state.delayedDry, samples, latency);

    const auto bypassed = value("bypass") >= 0.5f;

    state.inputGain.setTargetValue(static_cast<Sample>(
        juce::Decibels::decibelsToGain(value("input_db"))));
    for (int sample = 0; sample < samples; ++sample)
    {
        const auto gain = state.inputGain.getNextValue();
        for (int channel = 0; channel < channels; ++channel)
            buffer.setSample(channel, sample, buffer.getSample(channel, sample) * gain);
    }

    // 一个输入增益变化可以使原本有限的病理值变为溢出。
    // 在进入过采样器之前再次对其进行限制。
    for (int channel = 0; channel < channels; ++channel)
        for (int sample = 0; sample < samples; ++sample)
            buffer.setSample(channel, sample, std::clamp(buffer.getSample(channel, sample),
                                                         -maximumFiniteAudio,
                                                         maximumFiniteAudio));

    if (kelvinRoute)
    {
        processKelvinM1Oversampled(state, buffer, deltaMode);
    }
    else
    {
        processOversampled(state, buffer, routeOversamplingIndex, engine, deltaMode);
    }

    // 保护公共上限立即在选定的引擎和降采样之后。因此，
    // 输入在该边界之前驱动效果，而增益匹配和输出仍保持
    // 为效果之后的真正控制。过采样限制器内部被限制，但
    // 选定的降采样器可能会产生稀疏的宿主速率削波。
    // Round20继续观察预保护表面；Round21
    // 应用一个完全链接的零延迟增益保护，然后将原始硬投
    // 影作为数值紧急情况保留。在公共安全和后效果增益之
    // 后计算完整残差。
    if (harmonicPostClipEnabled
        && (deltaMode == DeltaMode::Output || deltaMode == DeltaMode::FullResidual))
    {
        // 套件在此处为 Smart Limit 引擎累加 Round9/20/21 观察
        // 计数器；谐波路线从不落盘，产品略去纯观察计算。保护
        // 级本身（0 dBFS 上限、1.0 释放、恒启用自适应、谐波路
        // 线检测余量、SmartLimit=false）与套件逐字一致。
        const auto ceiling = static_cast<Sample>(1);
        state.publicCeilingGuard.setParameters(
            static_cast<double>(ceiling),
            1.0,
            true,
            harmonicHardDetailEnabled
                ? hardDetailTruePeakGuardReserveDb[
                    std::min<std::size_t>(routeOversamplingIndex,
                                          hardDetailTruePeakGuardReserveDb.size() - 1)]
                : postHardClipTruePeakGuardReserveDb,
            false);
        std::array<Sample, maxSupportedChannels> frame {};
        for (int sample = 0; sample < samples; ++sample)
        {
            for (int channel = 0; channel < channels; ++channel)
                frame[static_cast<std::size_t>(channel)]
                    = buffer.getSample(channel, sample);
            const auto guardResult = state.publicCeilingGuard.processFrame(
                frame.data(), static_cast<std::size_t>(channels));
            if (guardResult.active && !bypassed)
                guardActive.store(true, std::memory_order_relaxed);
            for (int channel = 0; channel < channels; ++channel)
                buffer.setSample(channel, sample,
                                 frame[static_cast<std::size_t>(channel)]);
        }

        for (int channel = 0; channel < channels; ++channel)
            for (int sample = 0; sample < samples; ++sample)
                buffer.setSample(channel, sample,
                                 juce::jlimit(-ceiling, ceiling,
                                              buffer.getSample(channel, sample)));
    }
    else if (harmonicPostClipEnabled)
    {
        std::array<Sample, maxSupportedChannels> frame {};
        for (int sample = 0; sample < samples; ++sample)
        {
            for (int channel = 0; channel < channels; ++channel)
                frame[static_cast<std::size_t>(channel)]
                    = buffer.getSample(channel, sample);
            state.publicCeilingGuard.processFrameDelayOnly(
                frame.data(), static_cast<std::size_t>(channels));
            for (int channel = 0; channel < channels; ++channel)
                buffer.setSample(channel, sample,
                    frame[static_cast<std::size_t>(channel)]);
        }
    }

    const auto matchedInputDb = value(round73GainMatch) >= 0.5f
        ? value("input_db") : 0.0f;
    state.outputGain.setTargetValue(static_cast<Sample>(
        juce::Decibels::decibelsToGain(
            value("output_db") - matchedInputDb)));
    for (int sample = 0; sample < samples; ++sample)
    {
        const auto gain = state.outputGain.getNextValue();
        for (int channel = 0; channel < channels; ++channel)
            buffer.setSample(channel, sample,
                             buffer.getSample(channel, sample) * gain);
    }

    if (deltaMode == DeltaMode::FullResidual)
    {
        for (int channel = 0; channel < channels; ++channel)
            for (int sample = 0; sample < samples; ++sample)
                buffer.setSample(channel, sample,
                                 buffer.getSample(channel, sample)
                                     - state.delayedDry.getSample(channel, sample));
    }

    // 在旁路时保持所选DSP状态的温暖，然后舍弃湿信号
    // ，改用与延迟对齐的干信号。
    if (bypassed)
        for (int channel = 0; channel < channels; ++channel)
            buffer.copyFrom(channel, 0, state.delayedDry, channel, 0, samples);
}

void HarmonicControlAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                 juce::MidiBuffer&)
{
    const bool captureTelemetry = editorActive.load(std::memory_order_relaxed);
    float inPeak = 0.0f;
    if (captureTelemetry)
    {
        inPeak = finiteInputPeak(buffer);
    }

    process(buffer);

    if (captureTelemetry)
    {
        float outPeak = 0.0f;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            outPeak = std::max(outPeak, buffer.getMagnitude(ch, 0, buffer.getNumSamples()));

        inPeakDb.store(juce::Decibels::gainToDecibels(std::max(inPeak, 1.0e-5f), -100.0f),
                       std::memory_order_relaxed);
        outPeakDb.store(juce::Decibels::gainToDecibels(std::max(outPeak, 1.0e-5f), -100.0f),
                        std::memory_order_relaxed);
    }
}

void HarmonicControlAudioProcessor::processBlock(juce::AudioBuffer<double>& buffer,
                                                 juce::MidiBuffer&)
{
    const bool captureTelemetry = editorActive.load(std::memory_order_relaxed);
    double inPeak = 0.0;
    if (captureTelemetry)
    {
        inPeak = finiteInputPeak(buffer);
    }

    process(buffer);

    if (captureTelemetry)
    {
        double outPeak = 0.0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            outPeak = std::max(outPeak, buffer.getMagnitude(ch, 0, buffer.getNumSamples()));

        inPeakDb.store(juce::Decibels::gainToDecibels(static_cast<float>(std::max(inPeak, 1.0e-5)), -100.0f),
                       std::memory_order_relaxed);
        outPeakDb.store(juce::Decibels::gainToDecibels(static_cast<float>(std::max(outPeak, 1.0e-5)), -100.0f),
                        std::memory_order_relaxed);
    }
}

HarmonicControlAudioProcessor::MeterSnapshot HarmonicControlAudioProcessor::getMeters() const noexcept
{
    MeterSnapshot snap;
    snap.inputPeakDb = inPeakDb.load(std::memory_order_relaxed);
    snap.outputPeakDb = outPeakDb.load(std::memory_order_relaxed);
    snap.guardActive = guardActive.load(std::memory_order_relaxed);
    snap.latencySamples = reportedLatency.load(std::memory_order_relaxed);
    snap.effectiveOversampling = effectiveOversampling.load(std::memory_order_relaxed);
    return snap;
}

juce::AudioProcessorEditor* HarmonicControlAudioProcessor::createEditor()
{
    return new HarmonicControlEditor(*this);
}

void HarmonicControlAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = parameters.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void HarmonicControlAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(parameters.state.getType()))
            restoreParameterState(juce::ValueTree::fromXml(*xml));
}

void HarmonicControlAudioProcessor::restoreParameterState(const juce::ValueTree& restored)
{
    if (! restored.isValid() || restored.getType() != parameters.state.getType())
        return;
    auto complete = restored.createCopy();
    // APVTS PARAM values are denormalised. Missing IDs use descriptor defaults,
    // so an old preset never inherits settings from the preset loaded before it.
    for (auto* base : getParameters())
    {
        auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(base);
        if (parameter == nullptr)
            continue;
        auto child = complete.getChildWithProperty("id", parameter->paramID);
        if (! child.isValid())
        {
            child = juce::ValueTree("PARAM");
            child.setProperty("id", parameter->paramID, nullptr);
            child.setProperty("value", parameter->convertFrom0to1(
                parameter->getDefaultValue()), nullptr);
            complete.addChild(child, -1, nullptr);
        }
    }
    parameters.replaceState(complete);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new HarmonicControlAudioProcessor();
}
