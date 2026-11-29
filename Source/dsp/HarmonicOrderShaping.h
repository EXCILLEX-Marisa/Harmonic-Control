#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
enum class OrderEqType { off, bell, lowShelf, highShelf, lowPass, highPass };
enum class OrderClipType { off, soft, hard };

struct OrderEqSettings
{
    OrderEqType type = OrderEqType::off;
    float frequencyHz = 1000.0f, gainDb = 0.0f, quality = 0.70710678f;

    bool operator==(const OrderEqSettings& other) const noexcept
    {
        return type == other.type && frequencyHz == other.frequencyHz
            && gainDb == other.gainDb && quality == other.quality;
    }
};

struct OrderShapingSettings
{
    bool enabled = false, compensate = false;
    std::array<OrderEqSettings,4> pre {};
    OrderEqSettings post;
    OrderClipType clip = OrderClipType::off;
    float positiveCeiling = 1.0f, negativeCeiling = 1.0f;
};

inline constexpr auto orderShapingEnableId = "hc_orders_shaping";
inline constexpr auto orderShapingCompensationId = "hc_orders_deemphasis";
inline constexpr auto orderShapingClipId = "hc_orders_clip";
inline constexpr auto orderShapingPositiveId = "hc_orders_clip_positive";
inline constexpr auto orderShapingNegativeId = "hc_orders_clip_negative";
struct OrderEqIds
{
    const char* type;
    const char* frequency;
    const char* gain;
    const char* quality;
};
inline constexpr std::array<OrderEqIds,5> orderEqIds {{
    { "hc_orders_pre1_type", "hc_orders_pre1_hz", "hc_orders_pre1_db", "hc_orders_pre1_q" },
    { "hc_orders_pre2_type", "hc_orders_pre2_hz", "hc_orders_pre2_db", "hc_orders_pre2_q" },
    { "hc_orders_pre3_type", "hc_orders_pre3_hz", "hc_orders_pre3_db", "hc_orders_pre3_q" },
    { "hc_orders_pre4_type", "hc_orders_pre4_hz", "hc_orders_pre4_db", "hc_orders_pre4_q" },
    { "hc_orders_post_type", "hc_orders_post_hz", "hc_orders_post_db", "hc_orders_post_q" },
}};

class HarmonicOrderShaping final
{
public:
    using BiquadCoefficients = std::array<double,5>; // b0, b1, b2, a1, a2
    static constexpr BiquadCoefficients identity {1.0,0.0,0.0,0.0,0.0};

    void prepare(double rate, int oversamplingFactor) noexcept
    {
        rate_ = rate;
        rampSamples_ = std::max(1,static_cast<int>(rate*0.01));
        wideRampSamples_ = rampSamples_*oversamplingFactor;
        reset();
    }

    void reset() noexcept
    {
        for (auto& filter : pre_) filter = {};
        for (auto& filter : de_) filter = {};
        post_ = {};
        previous_ = {};
        initialized_ = false;
        clipRemaining_ = 0;
    }

    void set(const OrderShapingSettings& settings) noexcept
    {
        const auto force = !initialized_ || settings.enabled != previous_.enabled;
        if (!settings.enabled)
        {
            if (previous_.enabled)
                reset();
            return;
        }
        for (std::size_t i = 0; i < pre_.size(); ++i)
            if (force || !(previous_.pre[i] == settings.pre[i]) || previous_.compensate != settings.compensate)
            {
                const auto preCoefficients = coefficients(settings.pre[i],rate_);
                pre_[i].set(preCoefficients,force ? 0 : rampSamples_);
                de_[i].set(settings.compensate ? inverse(preCoefficients) : identity,
                           force ? 0 : rampSamples_);
            }
        if (force || !(previous_.post == settings.post))
            post_.set(coefficients(settings.post,rate_),force ? 0 : rampSamples_);

        if (force || previous_.clip != settings.clip || previous_.positiveCeiling != settings.positiveCeiling
                  || previous_.negativeCeiling != settings.negativeCeiling)
        {
            clipTarget_ = {settings.clip == OrderClipType::soft ? 1.0 : 0.0,
                           settings.clip == OrderClipType::hard ? 1.0 : 0.0,
                           valid(settings.positiveCeiling,0.05,1.0,1.0),
                           valid(settings.negativeCeiling,0.05,1.0,1.0)};
            clipRemaining_ = force ? 0 : wideRampSamples_;
            if (force)
                clip_ = clipTarget_;
            else
                for (std::size_t i = 0; i < clip_.size(); ++i)
                    clipDelta_[i] = (clipTarget_[i] - clip_[i])/clipRemaining_;
        }
        previous_ = settings;
        initialized_ = true;
    }

    void advancePre() noexcept
    {
        for (auto& filter : pre_) filter.advance();
    }

    void advancePost() noexcept
    {
        for (auto& filter : de_) filter.advance();
        post_.advance();
    }

    void advanceClip() noexcept
    {
        if (clipRemaining_ > 0)
        {
            for (std::size_t i = 0; i < clip_.size(); ++i)
                clip_[i] += clipDelta_[i];
            if (--clipRemaining_ == 0)
                clip_ = clipTarget_;
        }
    }

    double pre(double value, std::size_t channel) noexcept
    {
        for (auto& filter : pre_)
            value = filter.process(value,channel);
        return value;
    }

    double post(double value, std::size_t channel) noexcept
    {
        for (std::size_t i = de_.size(); i-- > 0;)
            value = de_[i].process(value,channel);
        return post_.process(value,channel);
    }

    double clip(double value, double curvature = 1.0) const noexcept
    {
        const auto [soft,hard,positive,negative] = clip_;
        if (soft == 0.0 && hard == 0.0)
            return value;
        const auto ceiling = value >= 0.0 ? positive : negative;
        const auto hardOutput = std::copysign(std::min(std::abs(value),ceiling),value);
        const auto knee = ceiling*(0.66-0.30*(curvature-1.0));
        const auto span = ceiling-knee;
        const auto excess = std::max(0.0,std::abs(value)-knee);
        const auto softOutput = excess == 0.0 ? value :
            std::copysign(knee + span*excess/(span+excess),value);
        return value + soft*(softOutput-value) + hard*(hardOutput-value);
    }

    static BiquadCoefficients coefficients(OrderEqSettings settings, double rate) noexcept
    {
        if (settings.type == OrderEqType::off)
            return identity;

        // RBJ / W3C Audio EQ Cookbook, with Q used for shelf slope as well.
        constexpr double pi = 3.1415926535897932384626433832795;
        const auto hz = valid(settings.frequencyHz,20.0,0.45*rate,1000.0);
        const auto gain = std::pow(10.0,valid(settings.gainDb,-18,18,0)/40);
        const auto alpha = std::sin(2*pi*hz/rate)/(2*valid(settings.quality,0.3,4,0.70710678));
        const auto cosine = std::cos(2*pi*hz/rate);
        if (settings.type == OrderEqType::lowPass || settings.type == OrderEqType::highPass)
        {
            const auto high = settings.type == OrderEqType::highPass;
            const auto denominator = 1.0+alpha;
            const auto edge = 0.5*(high ? 1.0+cosine : 1.0-cosine)/denominator;
            return {edge,(high ? -2.0 : 2.0)*edge,edge,-2.0*cosine/denominator,(1.0-alpha)/denominator};
        }
        if (settings.gainDb == 0.0f)
            return identity;
        if (settings.type == OrderEqType::bell)
        {
            const auto a0 = 1 + alpha/gain;
            return {(1+alpha*gain)/a0,-2*cosine/a0,(1-alpha*gain)/a0,
                    -2*cosine/a0,(1-alpha/gain)/a0};
        }

        const auto direction = settings.type == OrderEqType::highShelf ? 1.0 : -1.0;
        const auto plus = gain+1;
        const auto minus = gain-1;
        const auto beta = 2*std::sqrt(gain)*alpha;
        const auto a0 = plus-direction*minus*cosine+beta;
        return {gain*(plus+direction*minus*cosine+beta)/a0,
                -2*gain*direction*(minus+direction*plus*cosine)/a0,
                gain*(plus+direction*minus*cosine-beta)/a0,
                2*direction*(minus-direction*plus*cosine)/a0,
                (plus-direction*minus*cosine-beta)/a0};
    }

    static BiquadCoefficients inverse(const BiquadCoefficients& c) noexcept
    {
        return {1.0/c[0],c[3]/c[0],c[4]/c[0],c[1]/c[0],c[2]/c[0]};
    }

private:
    static double valid(float value,double lo,double hi,double fallback) noexcept
    {
        return std::isfinite(value) ? std::clamp(static_cast<double>(value),lo,hi) : fallback;
    }

public:
    struct Biquad
    {
        void set(const BiquadCoefficients& coefficients, int samples) noexcept
        {
            target = coefficients;
            remaining = samples;
            if (samples == 0)
            {
                current = target;
                z1.fill(0.0);
                z2.fill(0.0);
            }
            else
                for (std::size_t i = 0; i < current.size(); ++i)
                    delta[i] = (target[i] - current[i])/samples;
        }

        void advance() noexcept
        {
            if (remaining > 0)
            {
                // The real second-order Schur region is convex in a1/a2.
                // Interpolation preserves stability between valid endpoints.
                for (std::size_t i = 0; i < current.size(); ++i)
                    current[i] += delta[i];
                if (--remaining == 0)
                    current = target;
            }
        }

        double process(double input,std::size_t channel) noexcept
        {
            const auto [b0,b1,b2,a1,a2] = current;
            const auto output = b0*input+z1[channel];
            z1[channel] = b1*input-a1*output+z2[channel];
            z2[channel] = b2*input-a2*output;
            return output;
        }

        BiquadCoefficients current = identity, target = identity, delta {};
        std::array<double,2> z1 {}, z2 {};
        int remaining = 0;
    };

private:
    std::array<Biquad,4> pre_, de_;
    Biquad post_;
    OrderShapingSettings previous_;
    std::array<double,4> clip_ {0.0,0.0,1.0,1.0}, clipTarget_ {}, clipDelta_ {};
    double rate_ = 48000.0;
    int rampSamples_ = 0, wideRampSamples_ = 0, clipRemaining_ = 0;
    bool initialized_ = false;
};
} // namespace amplab
