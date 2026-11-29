#pragma once

#include "ParityResidualCore.h"

#include <algorithm>
#include <cmath>

namespace amplab
{

/**
 * 原有限制、无记忆的共享奇偶残差。两个系数是原点处公共标准化偏置双曲正切展开的二次和三次项。一个饱和坐标可以在不引入谐波阶银行或任何跨采样状态
 * 的情况下保持两个分支有限。只有在调用setParameters()时才评估参数依赖的双曲正切；processSample()使用一个平方根。
 */
class BoundedTaylorParityCore
{
public:
    void setParameters(double driveGain, double bias) noexcept
    {
        drive_ = sanitiseDrive(driveGain);
        bias_ = sanitiseBias(bias);
        const auto tangent = std::tanh(bias_);
        evenScale_ = -tangent / drive_;
        oddScale_ = (tangent * tangent - (1.0 / 3.0)) / drive_;
    }

    [[nodiscard]] ParityResidual processSample(double input) const noexcept
    {
        if (! std::isfinite(input))
            return {};

        const auto boundedInput = std::clamp(input, -64.0, 64.0);
        const auto u = drive_ * boundedInput;
        const auto z = u / std::sqrt(1.0 + u * u);
        const auto zSquared = z * z;
        const auto even = evenScale_ * zSquared;
        const auto odd = oddScale_ * zSquared * z;
        return {
            std::isfinite(odd) ? odd : 0.0,
            std::isfinite(even) ? even : 0.0
        };
    }

    [[nodiscard]] double getDrive() const noexcept { return drive_; }
    [[nodiscard]] double getBias() const noexcept { return bias_; }
    [[nodiscard]] double getOddScale() const noexcept { return oddScale_; }
    [[nodiscard]] double getEvenScale() const noexcept { return evenScale_; }

    [[nodiscard]] static double sanitiseDrive(double value) noexcept
    {
        return std::isfinite(value) ? std::clamp(value, 1.0, 64.0) : 5.0;
    }

    [[nodiscard]] static double sanitiseBias(double value) noexcept
    {
        return std::isfinite(value) ? std::clamp(value, -3.0, 3.0) : 0.12;
    }

private:
    double drive_ = 5.0;
    double bias_ = 0.12;
    double oddScale_ = (std::tanh(0.12) * std::tanh(0.12) - (1.0 / 3.0)) / 5.0;
    double evenScale_ = -std::tanh(0.12) / 5.0;
};

} // 命名空间 amplab
