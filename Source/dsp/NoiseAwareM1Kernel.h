#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>

namespace amplab
{

/**
 * 由Kelvin启发的M1工程代表使用的主机或内部速率线性处理单元。十个复数响应锚点是已经冻结的第三轮M1 p_shared观测结果。该类仅集中现有的
 * AmplitudeLab FIR构造和状态，因此产品可以在主机速率下将处理单元放置在宿主中而不复制私有实现内容。它不是一个恢复的电路或唯一的重建。一个通道的
 * State拥有所有流式处理的历史。不可变的半/全FIR是共享的，自动化是一个十毫秒的单极插值，用于三个可观察的锚点输出（身份、半和全）。每次通道采样推进一次，使结果独立于主机块划分。
 */
class NoiseAwareM1Kernel
{
public:
    static constexpr std::size_t maximumTaps = 512;
    static constexpr double maximumQualifiedRateHz = 192000.0;

    struct State
    {
        std::array<double, maximumTaps> history {};
        std::size_t writeIndex = 0;
        double currentAmount = 0.0;
    };

    struct Result
    {
        double conditionedInput = 0.0;
        double delayedInput = 0.0;
    };

    void prepare(double newSampleRate) noexcept
    {
        sampleRate = std::max(1.0, std::isfinite(newSampleRate)
            ? newSampleRate : 48000.0);
        rateSupported = sampleRate <= maximumQualifiedRateHz + 0.5;
        smoothingCoefficient = 1.0 - std::exp(-1.0 / (0.010 * sampleRate));
        design();
    }

    void setTargetAmount(double amount) noexcept
    {
        targetAmount = std::isfinite(amount)
            ? std::clamp(amount, 0.0, 1.0) : 0.0;
    }

    void reset(State& state) const noexcept
    {
        state.history.fill(0.0);
        state.writeIndex = 0;
        state.currentAmount = targetAmount;
    }

    [[nodiscard]] Result process(State& state, double input) const noexcept
    {
        const auto x = std::isfinite(input)
            ? std::clamp(input, -1.0e6, 1.0e6) : 0.0;
        const auto write = state.writeIndex;
        state.history[write] = x;

        double half = 0.0;
        double full = 0.0;
        for (std::size_t tap = 0; tap <= write; ++tap)
        {
            const auto sample = state.history[write - tap];
            half += halfKernel[tap] * sample;
            full += fullKernel[tap] * sample;
        }
        for (std::size_t tap = write + 1; tap < tapCount; ++tap)
        {
            const auto sample = state.history[tapCount + write - tap];
            half += halfKernel[tap] * sample;
            full += fullKernel[tap] * sample;
        }

        const auto dryIndex = write >= delaySamples
            ? write - delaySamples
            : write + tapCount - delaySamples;
        const auto delayed = state.history[dryIndex];
        state.writeIndex = write + 1 == tapCount ? 0 : write + 1;

        state.currentAmount += smoothingCoefficient
                             * (targetAmount - state.currentAmount);
        if (! std::isfinite(state.currentAmount))
            state.currentAmount = targetAmount;
        const auto amount = std::clamp(state.currentAmount, 0.0, 1.0);

        double conditioned = 0.0;
        if (amount <= 0.5)
        {
            const auto halfWeight = 2.0 * amount;
            conditioned = (1.0 - halfWeight) * delayed + halfWeight * half;
        }
        else
        {
            const auto fullWeight = 2.0 * amount - 1.0;
            conditioned = (1.0 - fullWeight) * half + fullWeight * full;
        }

        return {
            std::isfinite(conditioned) ? conditioned : 0.0,
            std::isfinite(delayed) ? delayed : 0.0
        };
    }

    [[nodiscard]] bool isRateSupported() const noexcept { return rateSupported; }
    [[nodiscard]] double getSampleRate() const noexcept { return sampleRate; }
    [[nodiscard]] std::size_t getTapCount() const noexcept { return tapCount; }
    [[nodiscard]] std::size_t getDelaySamples() const noexcept { return delaySamples; }
    [[nodiscard]] double getTargetAmount() const noexcept { return targetAmount; }
    [[nodiscard]] double getSmoothingCoefficient() const noexcept
    {
        return smoothingCoefficient;
    }

    [[nodiscard]] static std::size_t tapCountForRate(double rate) noexcept
    {
        if (rate <= 50000.0)
            return 128;
        if (rate <= 100000.0)
            return 256;
        return maximumTaps;
    }

private:
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr std::size_t nodeCount = 10;

    inline static constexpr std::array<double, nodeCount> nodesHz {
        518.6666666667, 2017.3333333333, 3516.0, 5014.6666666667,
        6513.3333333333, 8012.0, 9510.6666666667, 11009.3333333333,
        12508.0, 14006.6666666667
    };

    inline static constexpr std::array<std::complex<double>, nodeCount>
        halfLogResponse {{
        { -0.24459489697671524, 0.00009163695171309546 },
        { -0.10816766072634998, -0.00005582572191174753 },
        { 0.013314579345736002, 0.00004403035810547577 },
        { 0.11107989975085426, -0.0001195629059311669 },
        { 0.17768993512948278, -0.00006588887102298188 },
        { 0.20162705351704685, 0.00004532307926655179 },
        { 0.1740202420141404, -0.000020494427123916975 },
        { 0.08430734298582006, -0.0000983976048127183 },
        { -0.07861939705373214, 0.0004374686677704389 },
        { -0.3306570979862874, -0.0002582895260530835 }
    }};

    inline static constexpr std::array<std::complex<double>, nodeCount>
        fullLogResponse {{
        { -0.5781196881829213, -0.001978674293155039 },
        { -0.252110202191823, -0.005006232332813757 },
        { 0.029663245696490006, 0.0031843987342625663 },
        { 0.2531900065863747, -0.00798886855933731 },
        { 0.40929889741297376, 0.0007256877465726768 },
        { 0.4722036991493564, 0.002432424127125556 },
        { 0.41567811005717115, 0.017034669195196153 },
        { 0.23152529618556292, -0.006413709871888917 },
        { -0.15221815441781186, 0.03186562443391319 },
        { -0.8291112102953845, -0.03385531917987545 }
    }};

    [[nodiscard]] static std::complex<double> interpolate(
        double frequencyHz,
        const std::array<std::complex<double>, nodeCount>& values) noexcept
    {
        if (frequencyHz <= nodesHz.front())
            return values.front();
        if (frequencyHz >= nodesHz.back())
            return values.back();
        const auto upper = std::upper_bound(nodesHz.begin(), nodesHz.end(),
                                            frequencyHz);
        const auto high = static_cast<std::size_t>(upper - nodesHz.begin());
        const auto low = high - 1;
        const auto fraction = (frequencyHz - nodesHz[low])
                            / (nodesHz[high] - nodesHz[low]);
        return values[low] + fraction * (values[high] - values[low]);
    }

    void design() noexcept
    {
        tapCount = rateSupported ? tapCountForRate(sampleRate) : 1;
        delaySamples = rateSupported ? tapCount / 2 : 0;
        halfKernel.fill(0.0);
        fullKernel.fill(0.0);
        if (! rateSupported)
        {
            halfKernel[0] = 1.0;
            fullKernel[0] = 1.0;
            return;
        }

        const auto makeKernel = [this](
            const std::array<std::complex<double>, nodeCount>& response,
            std::array<double, maximumTaps>& destination) noexcept
        {
            std::array<std::complex<double>, maximumTaps / 2 + 1> bins {};
            const auto half = tapCount / 2;
            for (std::size_t bin = 0; bin <= half; ++bin)
            {
                const auto frequency = static_cast<double>(bin) * sampleRate
                                     / static_cast<double>(tapCount);
                const auto omega = 2.0 * pi * static_cast<double>(bin)
                                 / static_cast<double>(tapCount);
                bins[bin] = std::exp(interpolate(frequency, response))
                          * std::polar(1.0, -omega
                                * static_cast<double>(delaySamples));
            }
            bins.front() = { bins.front().real(), 0.0 };
            bins[half] = { bins[half].real(), 0.0 };

            const auto inverseSize = 1.0 / static_cast<double>(tapCount);
            for (std::size_t sample = 0; sample < tapCount; ++sample)
            {
                auto value = bins.front().real()
                           + bins[half].real()
                               * (sample % 2 == 0 ? 1.0 : -1.0);
                for (std::size_t bin = 1; bin < half; ++bin)
                {
                    const auto angle = 2.0 * pi
                                     * static_cast<double>(bin * sample)
                                     / static_cast<double>(tapCount);
                    value += 2.0 * (bins[bin].real() * std::cos(angle)
                                  - bins[bin].imag() * std::sin(angle));
                }
                destination[sample] = value * inverseSize;
            }
        };

        makeKernel(halfLogResponse, halfKernel);
        makeKernel(fullLogResponse, fullKernel);
    }

    std::array<double, maximumTaps> halfKernel {};
    std::array<double, maximumTaps> fullKernel {};
    double sampleRate = 48000.0;
    double targetAmount = 0.0;
    double smoothingCoefficient = 1.0;
    std::size_t tapCount = 128;
    std::size_t delaySamples = 64;
    bool rateSupported = true;
};

} // 命名空间 amplab
