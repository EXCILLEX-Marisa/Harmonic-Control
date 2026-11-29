#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace amplab
{
enum class OrderTopologyMode { serial, parallel, feedback };

inline constexpr auto orderTopologyModeId = "hc_orders_topology";
inline constexpr auto orderTopologyParallelBlendId = "hc_orders_topology_parallel";
inline constexpr auto orderTopologySagCurvatureId = "hc_orders_topology_sag_to_curvature";
inline constexpr auto orderTopologyMemoryAmplitudeId = "hc_orders_topology_memory_to_amp";
inline constexpr auto orderTopologyMemoryPhaseId = "hc_orders_topology_memory_to_phase";
inline constexpr auto orderTopologyFeedbackGainId = "hc_orders_topology_feedback_gain";
inline constexpr auto orderTopologyFeedbackMixId = "hc_orders_topology_feedback_mix";

struct OrderTopologySettings
{
    OrderTopologyMode mode = OrderTopologyMode::serial;
    float parallelBlend = 0.5f;
    float sagCurvature = 0.0f;
    float memoryAmplitude = 0.0f;
    float memoryPhaseDegrees = 0.0f;
    float feedbackGain = 0.0f;
    float feedbackMix = 1.0f;
};

struct OrderTopologyModifiers
{
    double curvature = 1.0;
    double amplitude = 1.0;
    double phaseCos = 1.0;
    double phaseSin = 0.0;
};

struct OrderTopologyCapabilities
{
    // Latencies describe the two inputs of the final parallel summation.
    // Serial uses the main lane, with the same declared output latency.
    int wetLatency = 0;
    int sideLatency = 0;
    int outputLatency = 0;
    int controlDelay = 0;
    double maxAbsFeedbackGain = 0.8;
};

// Wires explicit feed-forward lanes and a bounded scalar wet feedback
// element. Processing methods do not allocate; prepare is the only owner of
// the delay and block-scratch allocations.
class HarmonicOrderTopology final
{
public:
    using Frame = std::array<double,2>;

    void prepare(double rate, int maxBlock, int wetLatency, int sideLatency = 0,
                 int oversamplingFactor = 8, int controlDelay = -1)
    {
        const auto sampleRate = std::isfinite(rate) && rate > 0.0 ? rate : 48000.0;
        const auto factor = static_cast<double>(std::max(oversamplingFactor,1));
        capabilities_.wetLatency = std::max(wetLatency,0);
        capabilities_.sideLatency = std::max(sideLatency,0);
        capabilities_.outputLatency = std::max(capabilities_.wetLatency,capabilities_.sideLatency);
        capabilities_.controlDelay = controlDelay < 0 ? capabilities_.wetLatency : controlDelay;

        const auto block = static_cast<std::size_t>(std::max(1,maxBlock));
        sideFrames_.resize(block);
        blendFrames_.resize(block);
        modifierFrames_.resize(block);
        wetDelay_.prepare(capabilities_.outputLatency-capabilities_.wetLatency);
        sideDelay_.prepare(capabilities_.outputLatency-capabilities_.sideLatency);
        observed_.prepare(capabilities_.controlDelay);

        nativeSlew_ = -std::expm1(-1.0/(0.010*sampleRate));
        wideSlew_ = -std::expm1(-1.0/(0.010*sampleRate*factor));
        reset();
    }

    void reset() noexcept
    {
        wetDelay_.reset();
        sideDelay_.reset();
        observed_.reset();
        std::fill(sideFrames_.begin(),sideFrames_.end(),Frame{});
        std::fill(blendFrames_.begin(),blendFrames_.end(),0.0);
        std::fill(modifierFrames_.begin(),modifierFrames_.end(),std::array<OrderTopologyModifiers,2>{});
        feedbackState_.fill(0.0);
        mode_ = OrderTopologyMode::serial;
        hasTarget_ = false;
        mix_ = {};
        native_ = {};
        wide_ = {};
        wideTarget_ = {};
        nativeTarget_ = {};
    }

    void set(const OrderTopologySettings& settings) noexcept
    {
        const auto hadCoupling = hasCoupling();
        const auto hadFeedback = usesFeedback();
        if (settings.mode != mode_)
        {
            // Never rejoin a side lane carrying samples from its old epoch.
            sideDelay_.reset();
            if (settings.mode == OrderTopologyMode::feedback)
                feedbackState_.fill(0.0);
            mode_ = settings.mode;
            mix_ = clamp(settings.parallelBlend,0.0,1.0,0.5);
        }

        mixTarget_ = clamp(settings.parallelBlend,0.0,1.0,0.5);
        nativeTarget_ = {clamp(settings.sagCurvature,-1.0,1.0,0.0),
                         clamp(settings.memoryAmplitude,-1.0,1.0,0.0),
                         clamp(settings.memoryPhaseDegrees,-45.0,45.0,0.0)};
        wideTarget_ = {clamp(settings.feedbackGain,-capabilities_.maxAbsFeedbackGain,
                             capabilities_.maxAbsFeedbackGain,0.0),
                       mode_ == OrderTopologyMode::feedback
                           ? clamp(settings.feedbackMix,0.0,1.0,1.0) : 0.0};
        // An inactive path may have stopped advancing its state. Start a
        // fresh observation or feedback history when it resumes.
        if (!hadCoupling && hasCoupling())
            observed_.reset();
        if (!hadFeedback && usesFeedback())
            feedbackState_.fill(0.0);
        if (!hasTarget_)
        {
            native_ = nativeTarget_;
            wide_ = wideTarget_;
            mix_ = mixTarget_;
            hasTarget_ = true;
        }
    }

    const OrderTopologyCapabilities& capabilities() const noexcept { return capabilities_; }
    int latency() const noexcept { return capabilities_.outputLatency; }
    bool isParallel() const noexcept { return mode_ == OrderTopologyMode::parallel; }

    void setWideRate(double processingRate) noexcept
    {
        wideSlew_ = -std::expm1(-1.0/(0.010*processingRate));
    }

    bool hasCoupling() const noexcept
    {
        return std::any_of(nativeTarget_.begin(),nativeTarget_.end(),nonzero)
            || std::any_of(native_.begin(),native_.end(),nonzero);
    }

    bool usesFeedback() const noexcept
    {
        return nonzero(wideTarget_[1]) || nonzero(wide_[1]);
    }

    // Called once per native frame. The caller owns the conditioned history
    // and always computes it from the same unconditioned input.
    void processInput(std::size_t sample, Frame& unconditioned, const Frame& conditioned,
                      int channels) noexcept
    {
        for (std::size_t i = 0; i < native_.size(); ++i)
            native_[i] += nativeSlew_*(nativeTarget_[i]-native_[i]);
        if (!isParallel())
        {
            unconditioned = conditioned;
            return;
        }
        if (sample >= sideFrames_.size())
            return;

        mix_ += nativeSlew_*(mixTarget_-mix_);
        blendFrames_[sample] = mix_;
        for (int ch = 0; ch < std::min(channels,2); ++ch)
        {
            const auto channel = static_cast<std::size_t>(ch);
            sideFrames_[sample][channel] = sideDelay_.process(channel,conditioned[channel]);
        }
    }

    double processOutput(std::size_t sample, std::size_t channel, double wet,
                         bool includeSide = true) noexcept
    {
        const auto aligned = wetDelay_.process(channel,wet);
        if (!isParallel() || sample >= sideFrames_.size())
            return aligned;

        // Linear interpolation keeps correlated unity lanes at unity.
        const auto blend = blendFrames_[sample];
        if (!includeSide) return (1.0-blend)*aligned;
        const auto side = sideFrames_[sample][channel];
        if (blend == 0.0) return aligned;
        if (blend == 1.0) return side;
        return (1.0-blend)*aligned + blend*side;
    }

    // Sag in [0,1] and signed memory in [-1,1] come from the state engine
    // after its native frame update. This is a one-way state edge.
    void observe(std::size_t sample, std::size_t channel, double sag, double memory) noexcept
    {
        if (sample >= modifierFrames_.size())
            return;
        const auto observation = observed_.process(
            channel,Frame{clamp(sag,0.0,1.0,0.0),clamp(memory,-1.0,1.0,0.0)});
        const auto radians = native_[2]*observation[1]*pi/180.0;
        modifierFrames_[sample][channel] = {
            1.0 + 0.5*native_[0]*observation[0],
            1.0 + 0.5*native_[1]*observation[1],
            std::cos(radians), std::sin(radians)
        };
    }

    OrderTopologyModifiers modifiers(std::size_t sample, std::size_t channel) const noexcept
    {
        if (sample < modifierFrames_.size())
            return modifierFrames_[sample][channel];
        return {};
    }

    void advanceWide() noexcept
    {
        for (std::size_t i = 0; i < wide_.size(); ++i)
            wide_[i] += wideSlew_*(wideTarget_[i]-wide_[i]);
    }

    double processFeedback(double wet, std::size_t channel) noexcept
    {
        if (!std::isfinite(wet))
        {
            feedbackState_[channel] = 0.0;
            return 0.0;
        }
        if (!usesFeedback())
            return wet;

        // With the same input, |dy[n]/dy[n-1]| <= |g| <= 0.8. This loop
        // has a unique zero-input equilibrium and cannot self-oscillate.
        const auto next = std::tanh(wet + wide_[0]*feedbackState_[channel]);
        feedbackState_[channel] = next;
        if (wide_[1] == 1.0) return next;
        return (1.0-wide_[1])*wet + wide_[1]*next;
    }

private:
    template<class Item>
    class Delay final
    {
    public:
        void prepare(int samples)
        {
            for (auto& bank : data_)
                bank.resize(static_cast<std::size_t>(samples));
            reset();
        }

        void reset() noexcept
        {
            for (auto& bank : data_)
                std::fill(bank.begin(),bank.end(),Item{});
            cursor_.fill(0);
        }

        Item process(std::size_t channel, const Item& input) noexcept
        {
            auto& bank = data_[channel];
            if (bank.empty())
                return input;
            auto& cursor = cursor_[channel];
            const auto output = bank[cursor];
            bank[cursor] = input;
            if (++cursor == bank.size())
                cursor = 0;
            return output;
        }

    private:
        std::array<std::vector<Item>,2> data_;
        std::array<std::size_t,2> cursor_ {};
    };

    static constexpr double pi = 3.1415926535897932384626433832795;
    static bool nonzero(double value) noexcept { return std::abs(value) > 1.0e-12; }
    static double clamp(double value, double low, double high, double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(value,low,high) : fallback;
    }

    OrderTopologyCapabilities capabilities_;
    OrderTopologyMode mode_ = OrderTopologyMode::serial;
    Delay<double> wetDelay_, sideDelay_;
    Delay<Frame> observed_;
    std::vector<Frame> sideFrames_;
    std::vector<double> blendFrames_;
    std::vector<std::array<OrderTopologyModifiers,2>> modifierFrames_;
    Frame feedbackState_ {};
    std::array<double,3> native_ {}, nativeTarget_ {};
    Frame wide_ {}, wideTarget_ {};
    double nativeSlew_ = 0.0, wideSlew_ = 0.0;
    double mix_ = 0.0, mixTarget_ = 0.0;
    bool hasTarget_ = false;
};
} // namespace amplab
