#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace amplab
{

struct ParityResidual
{
    double odd = 0.0;
    double even = 0.0;
};

/**
 * 评估一个共享的低维奇偶残差。这是一种奇偶分解，用于一个有偏的归一化tanh原语；它不是一个H2--H9运行时银行。
 * 从奇分量中减去输入会保留一个单位斜率的干净路径，而从偶分量中减去f(0)会消除其在现有残差直流块之前的静态偏移。
 */
[[nodiscard]] inline ParityResidual evaluateSharedParityResidual(
    double input, double driveGain, double bias = 0.12) noexcept
{
    if (!std::isfinite(input) || !std::isfinite(driveGain) || !std::isfinite(bias))
        return {};
    // 残差原语具有故意有限的运算域。周围的引擎可能保留
    // 一个精确的干声路径，但不允许任何极端有限的采样点
    // 在该分支内溢出奇偶减法。
    const auto boundedInput = std::clamp(input, -64.0, 64.0);
    const auto gain = std::clamp(driveGain, 0.01, 64.0);
    const auto boundedBias = std::clamp(bias, -3.0, 3.0);
    const auto atZero = std::tanh(boundedBias);
    const auto slope = gain * std::max(1.0e-9, 1.0 - atZero * atZero);
    const auto evaluate = [=](double x) noexcept
    {
        return (std::tanh(std::clamp(gain * x + boundedBias, -20.0, 20.0))
                - atZero) / slope;
    };
    const auto positive = evaluate(boundedInput);
    const auto negative = evaluate(-boundedInput);
    auto odd = 0.5 * (positive - negative) - boundedInput;
    auto even = 0.5 * (positive + negative); // evaluate(0) 是精确的零
    // 使数学原点精确，并保持微小的残差舍入不被下游门控
    // 误认为是低级别的非线性事件。
    constexpr auto numericalZero = 64.0
        * std::numeric_limits<double>::epsilon();
    if (std::abs(odd) <= numericalZero)
        odd = 0.0;
    if (std::abs(even) <= numericalZero)
        even = 0.0;
    return {
        std::isfinite(odd) ? odd : 0.0,
        std::isfinite(even) ? even : 0.0
    };
}

} // 命名空间 amplab
