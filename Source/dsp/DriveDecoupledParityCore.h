#pragma once

#include "ParityResidualCore.h"

#include <algorithm>
#include <cmath>

namespace amplab
{

/**
 * 仅直接信号的共享奇偶校验实验，Round 50。节目状态增益计算器保持公共驱动不变。仅以下的无记忆非线性残差看到 driveRatio *
 * drive。偶残差和奇残差分别通过其领先 H2 和 H3 项的分析驱动功率进行归一化。这是一个共享原语，而不是谐波阶银行，且不包含跨采样状态。
 */
[[nodiscard]] inline ParityResidual evaluateDriveDecoupledParityResidual(
    double input, double driveGain, double bias, double driveRatio) noexcept
{
    if (!std::isfinite(input) || !std::isfinite(driveGain)
        || !std::isfinite(bias) || !std::isfinite(driveRatio))
        return {};

    const auto drive = std::clamp(driveGain, 0.01, 64.0);
    const auto ratio = std::clamp(driveRatio, 0.25, 1.0);
    const auto effectiveDrive = std::max(0.01, ratio * drive);
    const auto driveScale = drive / effectiveDrive;
    const auto reference = evaluateSharedParityResidual(
        input, effectiveDrive, bias);

    // 归一化的tanh展开式为x + c2*d*x^2
    // + c3*d^2*x^3 + ...。这些因子
    // 因此保留了领先的偶次和奇次系数，而更高阶项则保留
    // 逐渐增强的非线性驱动的幂次。
    const auto even = driveScale * reference.even;
    const auto odd = driveScale * driveScale * reference.odd;
    constexpr auto residualLimit = 4096.0;
    return {
        std::isfinite(odd) ? std::clamp(odd, -residualLimit, residualLimit) : 0.0,
        std::isfinite(even) ? std::clamp(even, -residualLimit, residualLimit) : 0.0
    };
}

} // 命名空间 amplab
