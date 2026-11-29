#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
class HarmonicOrderOscillator
{
public:
    static constexpr double minimumResonanceHz = 20.0;
    static constexpr double maximumResonanceHz = 500.0;
    static constexpr double maximumDepth = 0.45;

    void prepare(double sampleRate) noexcept
    {
        const auto rate = std::isfinite(sampleRate) ? std::max(1000.0, sampleRate) : 48000.0;
        radiansPerHz = 6.28318530717958647692 / rate;
        rearmSamples = std::max(1.0, std::ceil(rate * 0.02));
        reset();
    }

    void reset() noexcept { states.fill({}); }

    // The input modulates spring stiffness. It never controls oscillator phase or frequency.
    double tick(double input, std::size_t channel, double resonanceHz, double depth) noexcept
    {
        auto& state = states[channel];
        const auto force = (std::isfinite(input) ? std::clamp(input, -1.0, 1.0) : 0.0)
                         * (std::isfinite(depth) ? std::clamp(depth, 0.0, maximumDepth) : 0.0);
        const auto previous = state.previousForce;
        state.previousForce = force;

        if (std::abs(force) < 1.0e-5)
        {
            state.idleSamples = std::min(state.idleSamples + 1.0, rearmSamples);
            if (state.idleSamples >= rearmSamples)
                state.seeded = false;
        }
        else
        {
            state.idleSamples = 0.0;
            if (!state.seeded && std::abs(force) >= 0.055)
            {
                // Exact zero is invariant under stiffness modulation. A finite startup
                // perturbation selects the attracting branch when the pump is strong enough.
                if (std::abs(state.position) + std::abs(state.velocity) < 0.002)
                    state.position = 0.002;

                state.seeded = true;
            }
        }

        if (std::abs(state.position) + std::abs(state.velocity) < 1.0e-10)
        {
            state.position = 0.0;
            state.velocity = 0.0;
            return 0.0;
        }

        const auto frequency = std::isfinite(resonanceHz)
            ? std::clamp(resonanceHz, minimumResonanceHz, maximumResonanceHz) : 80.0;
        const auto step = std::min(0.25, frequency * radiansPerHz);
        const auto halfStep = step * 0.5;
        const auto middleForce = (force + previous) * 0.5;
        const auto p = state.position;
        const auto v = state.velocity;

        const auto k1p = v;
        const auto k1v = acceleration(p, v, previous);
        const auto k2p = v + halfStep * k1v;
        const auto k2v = acceleration(p + halfStep * k1p, k2p, middleForce);
        const auto k3p = v + halfStep * k2v;
        const auto k3v = acceleration(p + halfStep * k2p, k3p, middleForce);
        const auto k4p = v + step * k3v;
        const auto k4v = acceleration(p + step * k3p, k4p, force);

        state.position += (step / 6.0) * (k1p + 2.0 * (k2p + k3p) + k4p);
        state.velocity += (step / 6.0) * (k1v + 2.0 * (k2v + k3v) + k4v);

        if (!(std::abs(state.position) <= 2.0 && std::abs(state.velocity) <= 4.0))
        {
            state.position = 0.0;
            state.velocity = 0.0;
        }
        return state.position;
    }

private:
    struct State
    {
        double position = 0.0;
        double velocity = 0.0;
        double previousForce = 0.0;
        double idleSamples = 0.0;
        bool seeded = false;
    };

    static double acceleration(double position, double velocity, double modulation) noexcept
    {
        return -0.04 * velocity - ((1.0 + modulation) + position * position) * position;
    }

    std::array<State, 2> states;
    double radiansPerHz = 6.28318530717958647692 / 48000.0;
    double rearmSamples = 960.0;
};
} // namespace amplab
