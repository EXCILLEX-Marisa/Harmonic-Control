#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
class HarmonicOrderThirdOscillator
{
public:
    static constexpr double tailSeconds = 30.0;

    void prepare(double sampleRate) noexcept
    {
        const auto rate = std::isfinite(sampleRate) ? std::max(1000.0, sampleRate) : 48000.0;
        radiansPerHz = 6.28318530717958647692 / rate;
        rearmSamples = std::max(1.0, std::ceil(rate * 0.02));
        reset();
    }

    void reset() noexcept { states.fill({}); }

    double tick(double input, std::size_t channel, double resonanceHz, double depth) noexcept
    {
        auto& state = states[channel];
        const auto gain = std::isfinite(depth) ? std::clamp(depth, 0.0, 0.45) / 0.35 : 0.0;
        const auto pump = std::isfinite(input) ? std::clamp(input * gain, -1.0, 1.0) : 0.0;
        const auto previous = state.previousPump;
        state.previousPump = pump;

        if (std::abs(pump) < 1.0e-5)
        {
            state.idleSamples = std::min(state.idleSamples + 1.0, rearmSamples);
            if (state.idleSamples >= rearmSamples)
                state.seeded = false;
        }
        else
        {
            state.idleSamples = 0.0;
            if (!state.seeded && std::abs(pump) >= 0.055)
            {
                // The zero state is invariant. A small startup perturbation lets a
                // sufficiently strong pump select one of the three locked branches.
                constexpr double startup = 0.01;
                if (radiusSquared(state.position) < startup * startup)
                    state.position.x = startup;
                state.seeded = true;
            }
        }

        constexpr double idleRadiusSquared = 1.0e-20;
        if (radiusSquared(state.position) < idleRadiusSquared)
        {
            state.position = {};
            return 0.0;
        }

        const auto frequency = std::isfinite(resonanceHz) ? std::clamp(resonanceHz, 20.0, 500.0) : 80.0;
        const auto step = std::min(0.20, frequency * radiansPerHz);
        const auto halfStep = step * 0.5;
        const auto middle = (previous + pump) * 0.5;
        const auto initial = state.position;
        const auto a = derivative(initial, previous);
        const auto b = derivative(advance(initial, a, halfStep), middle);
        const auto c = derivative(advance(initial, b, halfStep), middle);
        const auto d = derivative(advance(initial, c, step), pump);

        state.position.x += (step / 6.0) * (a.x + 2.0 * (b.x + c.x) + d.x);
        state.position.y += (step / 6.0) * (a.y + 2.0 * (b.y + c.y) + d.y);

        // For |pump| <= 1, radial velocity is negative beyond coupling / loss.
        // The margin only accommodates discretization and catches invalid state.
        constexpr double guardRadius = coupling / loss + 0.01;
        const auto radius2 = radiusSquared(state.position);
        if (!(radius2 <= guardRadius * guardRadius) || radius2 < idleRadiusSquared)
            state.position = {};

        return state.position.x;
    }

private:
    static constexpr double damping = 0.006;
    static constexpr double coupling = 15.0;
    static constexpr double loss = 45.0;

    struct Position { double x = 0.0, y = 0.0; };
    struct State
    {
        Position position;
        double previousPump = 0.0;
        double idleSamples = 0.0;
        bool seeded = false;
    };

    static double radiusSquared(Position p) noexcept { return p.x * p.x + p.y * p.y; }

    static Position derivative(Position p, double pump) noexcept
    {
        // Normalized equation dz/dt = (-d + i)z - c|z|²z + g*pump*conj(z)².
        const auto decay = damping + loss * radiusSquared(p);
        return {-decay * p.x - p.y + coupling * pump * (p.x * p.x - p.y * p.y),
                p.x - decay * p.y - 2.0 * coupling * pump * p.x * p.y};
    }

    static Position advance(Position p, Position slope, double dt) noexcept
    {
        return {p.x + dt * slope.x, p.y + dt * slope.y};
    }

    std::array<State, 2> states;
    double radiansPerHz = 6.28318530717958647692 / 48000.0;
    double rearmSamples = 960.0;
};
} // namespace amplab
