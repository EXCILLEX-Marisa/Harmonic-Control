#pragma once

#include "dsp/HarmonicOrderMagnetization.h"
#include "dsp/HarmonicOrderSensitivity.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
struct OrderDynamicsSettings
{
    bool enabled = false, stereoLink = true;
    float thresholdDb = -18.0f, ratio = 2.0f, kneeDb = 6.0f;
    float attackMs = 12.0f, releaseMs = 87.0f;
    float sag = 0.0f, bias = 0.0f;
    float detectorHz = 1000.0f, detectorHighDb = 0.0f, programRelease = 0.0f, transientSaturation = 0.0f;
    float memoryToThresholdDb = 0.0f;
};

struct OrderMemorySettings
{
    bool enabled = false;
    float amount = 0.0f, width = 1.0f, rateMs = 0.0f;
    OrderMemoryModel model = OrderMemoryModel::play;
    float coercivity = 1.0f, fieldBias = 0.0f, transientRate = 0.0f;
};

inline constexpr auto orderDynEnableId = "hc_orders_dynamics";
inline constexpr auto orderDynLinkId = "hc_orders_dynamics_link";
inline constexpr auto orderDynThresholdId = "hc_orders_dynamics_threshold";
inline constexpr auto orderDynRatioId = "hc_orders_dynamics_ratio";
inline constexpr auto orderDynKneeId = "hc_orders_dynamics_knee";
inline constexpr auto orderDynAttackId = "hc_orders_dynamics_attack";
inline constexpr auto orderDynReleaseId = "hc_orders_dynamics_release";
inline constexpr auto orderDynSagId = "hc_orders_dynamics_sag";
inline constexpr auto orderDynBiasId = "hc_orders_dynamics_bias";
inline constexpr auto orderMemEnableId = "hc_orders_memory";
inline constexpr auto orderMemAmountId = "hc_orders_memory_amount";
inline constexpr auto orderMemWidthId = "hc_orders_memory_width";
inline constexpr auto orderMemRateId = "hc_orders_memory_rate";
inline constexpr auto orderDynDetectorHzId = "hc_orders_detector_hz";
inline constexpr auto orderDynDetectorHighId = "hc_orders_detector_high";
inline constexpr auto orderDynProgramReleaseId = "hc_orders_program_release";
inline constexpr auto orderDynTransientId = "hc_orders_transient_saturation";
inline constexpr auto orderMemModelId = "hc_orders_memory_model";
inline constexpr auto orderMemCoercivityId = "hc_orders_memory_coercivity";
inline constexpr auto orderMemFieldBiasId = "hc_orders_memory_field_bias";
inline constexpr auto orderMemTransientId = "hc_orders_memory_transient_rate";
inline constexpr auto orderMemoryToThresholdId = "hc_orders_memory_to_threshold";

class HarmonicOrderState final
{
public:
    void prepare(double rate) noexcept
    {
        rate_ = rate;
        slowAttack_ = coefficient(0.080);
        slowRelease_ = coefficient(0.25);
        drift_ = coefficient(0.120);
        dcLeak_ = coefficient(1.0/(2.0*pi*5.0));
        automation_ = coefficient(0.010);
        attackMs_ = releaseMs_ = 0.0f;
        detectorHz_ = detectorHighDb_ = 0.0f;
        memoryRateMs_ = -1.0f;
        reset();
    }

    void reset() noexcept
    {
        state_.fill({});
        ready_ = false;
        peakMix_ = 0.0;
    }

    void set(OrderDynamicsSettings dynamics, OrderMemorySettings memory,
             OrderDetectorSettings detector = {}, bool observeDynamics = false) noexcept
    {
        if (!ready_)
            state_.fill({});
        else if (dynamics.enabled != useDynamics_ || memory.enabled != useMemory_ || memory.model != model_)
        {
            for (auto& channel : state_)
            {
                if (dynamics.enabled != useDynamics_)
                    channel.fast = channel.slow = channel.bias = channel.detectorLow = 0.0;
                if (memory.enabled != useMemory_ || memory.model != model_)
                {
                    channel.play.fill(0.0);
                    channel.magnet = {};
                    channel.memory = 0.0;
                    channel.dc = 0.0;
                }
            }
        }

        useDynamics_ = dynamics.enabled;
        useMemory_ = memory.enabled;
        observeDynamics_ = observeDynamics;
        model_ = memory.model;
        link_ = dynamics.stereoLink;
        const auto peakAttack = finite(detector.peakAttackMs,0.02,25.0,0.25);
        const auto peakRelease = finite(detector.peakReleaseMs,1.0,1000.0,30.0);
        if (peakAttackMs_ != peakAttack || peakReleaseMs_ != peakRelease || !ready_)
        {
            peakAttackMs_ = peakAttack;
            peakReleaseMs_ = peakRelease;
            peakAttack_ = coefficient(0.001*peakAttack);
            peakRelease_ = coefficient(0.001*peakRelease);
        }
        detectorMode_ = detector.mode;
        peakMixTarget_ = detector.mode == OrderDetectorMode::peak ? 1.0
                       : detector.mode == OrderDetectorMode::hybrid ? 0.5 : 0.0;
        if (dynamics.attackMs != attackMs_ || dynamics.releaseMs != releaseMs_)
        {
            attackMs_ = dynamics.attackMs;
            releaseMs_ = dynamics.releaseMs;
            fastAttack_ = coefficient(finite(attackMs_,0.1,500.0,12.0)*0.001);
            fastRelease_ = coefficient(finite(releaseMs_,1.0,2000.0,87.0)*0.001);
            longRelease_ = coefficient(finite(releaseMs_,1.0,2000.0,87.0)*0.004);
        }
        if (!ready_ || dynamics.detectorHz != detectorHz_ || dynamics.detectorHighDb != detectorHighDb_)
        {
            detectorHz_ = dynamics.detectorHz;
            detectorHighDb_ = dynamics.detectorHighDb;
            detectorPole_ = coefficient(1.0/(2*pi*finite(detectorHz_,40.0,0.45*rate_,1000.0)));
            detectorTarget_ = std::pow(10.0,finite(detectorHighDb_,-18.0,18.0,0.0)/20.0)-1.0;
        }
        if (memory.rateMs != memoryRateMs_)
        {
            memoryRateMs_ = memory.rateMs;
            const auto milliseconds = finite(memory.rateMs,0.0,150.0,0.0);
            memoryStep_ = milliseconds > 0.0 ? coefficient(milliseconds*0.001) : 1.0;
        }
        target_ = {finite(dynamics.thresholdDb,-48.0,0.0,-18.0),
                   1.0-1.0/finite(dynamics.ratio,1.0,12.0,2.0),
                   finite(dynamics.kneeDb,0.0,18.0,6.0),
                   finite(dynamics.sag,0.0,1.0,0.0),
                   finite(dynamics.bias,0.0,1.0,0.0),
                   finite(memory.amount,0.0,1.0,0.0),
                   finite(memory.width,0.2,2.0,1.0),
                   finite(dynamics.programRelease,0,1,0),
                   finite(dynamics.transientSaturation,0,1,0),
                   neutral(finite(memory.coercivity,0.4,2.0,1.0),1.0),
                   neutral(finite(memory.fieldBias,-0.3,0.3,0),0.0),
                   neutral(finite(memory.transientRate,-1,1,0),0.0),
                   neutral(finite(dynamics.memoryToThresholdDb,-12,12,0),0.0)};
        if (!ready_)
        {
            live_ = target_;
            detectorGain_ = detectorTarget_;
            peakMix_ = peakMixTarget_;
        }
        ready_ = true;
    }

    void process(std::array<double,2>& frame, int channels) noexcept
    {
        for (std::size_t i = 0; i < live_.size(); ++i)
            live_[i] += automation_*(target_[i]-live_[i]);

        detectorGain_ += automation_*(detectorTarget_-detectorGain_);
        peakMix_ += automation_*(peakMixTarget_-peakMix_);
        if (std::abs(peakMix_-peakMixTarget_) < 1.0e-9)
            peakMix_ = peakMixTarget_;
        const bool readPeak = detectorMode_ != OrderDetectorMode::legacy || peakMix_ != 0.0;
        const auto leftEnergy = detectionEnergy(frame[0],state_[0]);
        const auto rightEnergy = channels > 1 ? detectionEnergy(frame[1],state_[1]) : leftEnergy;
        const double linkedEnergy = std::max(leftEnergy,rightEnergy);
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto i = static_cast<std::size_t>(channel);
            auto& x = frame[i];
            auto& s = state_[i];
            if (useDynamics_ || readPeak || observeDynamics_)
            {
                const auto energy = link_ ? linkedEnergy : (i == 0 ? leftEnergy : rightEnergy);
                const auto program = live_[7]*std::min(1.0,4.0*s.slow/(1.0+s.slow));
                const auto effectiveRelease = fastRelease_+program*(longRelease_-fastRelease_);
                follow(s.fast,energy,fastAttack_,effectiveRelease);
                follow(s.slow,energy,slowAttack_,slowRelease_);
                if (readPeak)
                    follow(s.peak,std::sqrt(energy),peakAttack_,peakRelease_);
                s.onset = std::clamp((s.fast-s.slow)/(0.035+s.slow),0.0,1.0);
            }
            if (useDynamics_)
            {
                const auto threshold = useMemory_ ? live_[0]+live_[12]*std::clamp(s.memory,-1.0,1.0) : live_[0];
                const auto reading = detectorReading(i);
                auto levelDb = reading.rmsDb();
                if (peakMix_ > 0.0)
                    levelDb += peakMix_*(reading.peakDb()-levelDb);
                const auto level = levelDb - threshold;
                const auto over = softKnee(level,live_[2]);
                const auto gain = std::pow(10.0,-over*live_[1]/20.0)
                                * (1.0-0.8*live_[3]*s.slow/(1.0+s.slow));
                const auto bounded = std::clamp(x,-1.0,1.0);
                s.bias += drift_*(bounded*std::abs(bounded)-s.bias);
                s.gainResidual = x*(gain-1.0);
                x *= gain;
                if (live_[8] > 0.0 && s.onset > 0.0)
                {
                    const auto drive = 1.0+4.0*live_[8]*s.onset;
                    x += live_[8]*s.onset*(std::tanh(x*drive)/drive-x);
                }
                if (live_[4] > 0)
                {
                    const auto shift = 0.35*live_[4]*s.bias;
                    const auto curve = std::tanh(x+shift)-std::tanh(shift);
                    x += live_[4]*(curve-x);
                }
            }

            if (useMemory_)
            {
                const auto drive = std::clamp(x,-1.0,1.0);
                const auto coupling = useDynamics_ ? live_[11]*s.onset : 0.0;
                auto step = memoryStep_;
                if (coupling < 0.0)
                    step *= 1.0+0.9*coupling;
                else if (coupling > 0.0)
                    step += coupling*(1.0-memoryStep_);
                double result = 0.0;
                if (model_ == OrderMemoryModel::play || model_ == OrderMemoryModel::stop)
                {
                    const auto field = live_[10] == 0.0 ? drive : std::clamp(drive+live_[10],-1.0,1.0);
                    for (std::size_t j = 0; j < widths.size(); ++j)
                    {
                        const auto width = widths[j]*live_[6]*live_[9];
                        const auto target = std::clamp(s.play[j],field-width,field+width);
                        s.play[j] += step*(target-s.play[j]);
                        result += weights[j]*s.play[j];
                    }
                    if (model_ == OrderMemoryModel::stop)
                        result = field-result;
                }
                else
                    result = s.magnet.process(model_,drive,live_[6],live_[9],live_[10],step);
                s.memory = result;
                const auto residual = result-drive;
                // Keep the magnetic history, while removing residual DC
                // from the audio path after excitation is withdrawn.
                s.dc += dcLeak_*(residual-s.dc);
                x += live_[5]*(residual-s.dc);
            }
        }
    }

    double sagState(std::size_t channel) const noexcept
    {
        const auto slow = state_[channel].slow;
        return useDynamics_ ? slow/(1.0+slow) : 0.0;
    }

    bool detectorActive() const noexcept
    {
        return detectorMode_ != OrderDetectorMode::legacy || peakMix_ != 0.0 || observeDynamics_;
    }

    double onsetState(std::size_t channel) const noexcept { return state_[channel].onset; }

    double phaseDynamicsState(std::size_t channel) const noexcept
    {
        const auto slow = state_[channel].slow;
        return slow/(1.0+slow);
    }

    OrderDetectorReading detectorReading(std::size_t channel) const noexcept
    {
        return {state_[channel].peak,state_[channel].fast};
    }

    double gainResidual(std::size_t channel) const noexcept
    {
        return useDynamics_ ? state_[channel].gainResidual : 0.0;
    }

    double memoryState(std::size_t channel) const noexcept
    {
        if (!useMemory_)
            return 0.0;
        if (model_ != OrderMemoryModel::play)
            return state_[channel].memory;
        double value = 0.0;
        for (std::size_t j = 0; j < weights.size(); ++j)
            value += weights[j]*state_[channel].play[j];
        return value;
    }

private:
    struct State
    {
        double fast = 0.0, slow = 0.0, bias = 0.0, dc = 0.0, gainResidual = 0.0;
        double detectorLow = 0.0, onset = 0.0, memory = 0.0;
        double peak = 0.0;
        std::array<double,3> play {};
        OrderMagnetization magnet;
    };
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr std::array<double,3> widths {0.03,0.15,0.29};
    static constexpr std::array<double,3> weights {0.18,0.44,0.38};

    static double finite(float value,double lo,double hi,double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(static_cast<double>(value),lo,hi) : fallback;
    }

    static double neutral(double value, double centre) noexcept
    {
        // APVTS snap-to-step is performed in float. Preserve exact neutral
        // coefficients for older projects when its raw value is one ULP away.
        return std::abs(value-centre) < 1.0e-6 ? centre : value;
    }

    static double squared(double value) noexcept
    {
        const auto bounded = std::clamp(value,-16.0,16.0);
        return bounded*bounded;
    }

    double detectionEnergy(double value, State& state) const noexcept
    {
        if (detectorGain_ == 0.0)
            return squared(value);
        state.detectorLow += detectorPole_*(value-state.detectorLow);
        return squared(value+detectorGain_*(value-state.detectorLow));
    }

    static void follow(double& state,double target,double attack,double release) noexcept
    {
        state += (target > state ? attack : release)*(target-state);
    }

    static double softKnee(double level,double knee) noexcept
    {
        if (knee <= 0.0 || std::abs(level) >= 0.5*knee)
            return std::max(0.0,level);
        const auto offset = level+0.5*knee;
        return offset*offset/(2.0*knee);
    }

    double coefficient(double seconds) const noexcept
    {
        return -std::expm1(-1.0/(rate_*seconds));
    }

    std::array<State,2> state_ {};
    std::array<double,13> target_ {}, live_ {};
    OrderMemoryModel model_ = OrderMemoryModel::play;
    OrderDetectorMode detectorMode_ = OrderDetectorMode::legacy;
    double rate_ = 48000.0;
    float attackMs_ = 0.0f, releaseMs_ = 0.0f;
    float memoryRateMs_ = -1.0f;
    float detectorHz_ = 0.0f, detectorHighDb_ = 0.0f;
    double fastAttack_ = 0.0, fastRelease_ = 0.0, slowAttack_ = 0.0, slowRelease_ = 0.0;
    double longRelease_ = 0.0, detectorPole_ = 0.0, detectorGain_ = 0.0, detectorTarget_ = 0.0;
    double drift_ = 0.0, dcLeak_ = 0.0, automation_ = 0.0;
    double memoryStep_ = 1.0;
    double peakAttackMs_ = 0.0, peakReleaseMs_ = 0.0, peakAttack_ = 0.0, peakRelease_ = 0.0;
    double peakMix_ = 0.0, peakMixTarget_ = 0.0;
    bool ready_ = false, useDynamics_ = false, useMemory_ = false, link_ = true, observeDynamics_ = false;
};
} // namespace amplab
