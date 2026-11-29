#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace amplab
{

/**
 * Round 10 的解析函数用于归一化的双曲正切残差。这个故意很小的银行只包含一个非线性单元。归一化的双曲正切具有偏置，其在原点处的斜率为单位，并以残差 r(x) = N
 * (x) - x 的形式暴露出来。residualAntiderivative() 是 R，使得 R'(x) = r(x)，而 firstOrderResidual() 评
 * 估 R 的两点 ADAA1 分差。调用方提供一个已经平滑的驱动快照。两个点 stencil 的两个节点都使用相同的快照进行评估；参数插值和平滑仍由外层 DSP 层负责。
 */
class NonlinearityAntiderivativeBank final
{
public:
    static constexpr double tanhBias = 0.12;
    static constexpr double minimumDrive = 0.01;
    static constexpr double maximumDrive = 64.0;
    static constexpr double maximumInputMagnitude = 64.0;
    static constexpr double argumentLimit = 20.0;

    [[nodiscard]] static bool isFinite(double value) noexcept
    {
        return std::isfinite(value);
    }

    [[nodiscard]] static double sanitiseDrive(double driveGain) noexcept
    {
        return std::clamp(isFinite(driveGain) ? driveGain : 1.0,
                          minimumDrive, maximumDrive);
    }

    [[nodiscard]] static double sanitiseInput(double input) noexcept
    {
        return std::clamp(isFinite(input) ? input : 0.0,
                          -maximumInputMagnitude, maximumInputMagnitude);
    }

    [[nodiscard]] static double normalisedTanh(double input,
                                                double driveGain) noexcept
    {
        const auto x = static_cast<long double>(sanitiseInput(input));
        const auto gain = static_cast<long double>(sanitiseDrive(driveGain));
        const auto bias = static_cast<long double>(tanhBias);
        const auto biasValue = std::tanh(bias);
        const auto linearNormalisation = 1.0L - biasValue * biasValue;
        const auto argument = std::clamp(gain * x + bias,
                                         -static_cast<long double>(argumentLimit),
                                         static_cast<long double>(argumentLimit));
        const auto value = (std::tanh(argument) - biasValue)
                         / (gain * linearNormalisation);
        return finiteOrZero(value);
    }

    [[nodiscard]] static double residual(double input,
                                          double driveGain) noexcept
    {
        const auto x = sanitiseInput(input);
        const auto value = normalisedTanh(x, driveGain) - x;
        return isFinite(value) ? value : 0.0;
    }

    /**
 * 返回残差()的任意常数原函数。
 */
    [[nodiscard]] static double residualAntiderivative(
        double input, double driveGain) noexcept
    {
        const auto x = static_cast<long double>(sanitiseInput(input));
        const auto gain = static_cast<long double>(sanitiseDrive(driveGain));
        const auto bias = static_cast<long double>(tanhBias);
        const auto biasValue = std::tanh(bias);
        const auto linearNormalisation = 1.0L - biasValue * biasValue;
        const auto argument = gain * x + bias;
        const auto nonlinearPrimitive =
            (clippedTanhPrimitive(argument) - biasValue * argument)
            / (gain * gain * linearNormalisation);
        return finiteOrZero(nonlinearPrimitive - 0.5L * x * x);
    }

    /**
 * 评估 [R(current)-R(previous)]/(current-previous)。在重复或数值共线的节点上，解析极限是 r((current + previous)/2
 * )。阈值恰好遵循 Round 10 音频自由 oracle：八个二进制64 epsilon 缩放后的节点幅度。非共线路径直接形成 log-cosh 差异，而不是减去两个大的原始值。
 */
    [[nodiscard]] static double firstOrderResidual(
        double currentInput, double previousInput, double driveGain) noexcept
    {
        const auto current = sanitiseInput(currentInput);
        const auto previous = sanitiseInput(previousInput);
        const auto delta = current - previous;
        const auto scale = std::max({ 1.0, std::abs(current),
                                      std::abs(previous) });
        const auto threshold = 8.0 * std::numeric_limits<double>::epsilon()
                             * scale;
        const auto driveSnapshot = sanitiseDrive(driveGain);
        if (std::abs(delta) <= threshold)
            return residual(0.5 * (current + previous), driveSnapshot);

        // MSVC将long double表示为二进制64。
        // 对于一个不同的但非常短的区间，计算闭式商时会从几乎
        // 相同的log-cosh割线中减去tanh(bias
        // )，然后除以增益。一个固定的四节点高斯评估对同一积
        // 分平均的计算避免了这种抵消。它仅在参数空间跨度很小
        // 时使用；注册的连贯阈值以上仍保持 exactly
        // 与Oracle的八epsilon规则完全一致。
        if (std::abs(driveSnapshot * delta) <= 1.0e-3)
            return shortIntervalResidualAverage(current, previous,
                                                driveSnapshot);

        const auto gain = static_cast<long double>(driveSnapshot);
        const auto bias = static_cast<long double>(tanhBias);
        const auto biasValue = std::tanh(bias);
        const auto linearNormalisation = 1.0L - biasValue * biasValue;
        const auto currentArgument = gain * static_cast<long double>(current)
                                   + bias;
        const auto previousArgument = gain * static_cast<long double>(previous)
                                    + bias;
        const auto primitiveDifference = clippedTanhPrimitiveDifference(
            currentArgument, previousArgument);
        const auto deltaLong = static_cast<long double>(delta);

        const auto value =
            (primitiveDifference / (gain * deltaLong) - biasValue)
            / (gain * linearNormalisation)
            - 0.5L * (static_cast<long double>(current)
                    + static_cast<long double>(previous));
        const auto fallback = residual(0.5 * (current + previous),
                                       driveSnapshot);
        return std::isfinite(value) ? static_cast<double>(value) : fallback;
    }

    /**
 * 评估p=1，三个点扩展的拉格朗日残差在x[n]处的值。这是Bilbao、Esqueda和Valimaki（WASPAA 2017）第17至22式中所描述的频谱平
 * 坦构造，其评估点固定为当前输入。写成差分形式为R[x0,x1] + (x0-x1) R[x0,x1,x2]，其中R' = residual()。其线性通过和非线
 * 性评估点均为D0。如果评估节点重复，二次插值变为赫尔米特插值，其导数为x0处的解析残差。近共线阈值由Round 15 Decimal oracle独立冻结。
 */
    [[nodiscard]] static double extendedFirstOrderResidualD0(
        double currentInput, double previousInput, double olderInput,
        double driveGain) noexcept
    {
        const auto current = sanitiseInput(currentInput);
        const auto previous = sanitiseInput(previousInput);
        const auto older = sanitiseInput(olderInput);
        const auto driveSnapshot = sanitiseDrive(driveGain);
        const auto scale = std::max({ 1.0, std::abs(current),
                                      std::abs(previous), std::abs(older) });
        const auto confluentThreshold =
            8.0 * std::sqrt(std::numeric_limits<double>::epsilon()) * scale;

        // firstOrderResidual() 已经处理了
        // x0 == x1 的情况，其二次贡献乘以 x0-x1。
        // 这里唯一的奇异分母是总跨度 x0-x2。当该评估节点重
        // 复时，Hermite 插值将导数固定为 R'(x0)。
        if (std::abs(current - older) <= confluentThreshold)
            return residual(current, driveSnapshot);

        const auto first = firstOrderResidual(current, previous, driveSnapshot);
        const auto secondInterval =
            firstOrderResidual(previous, older, driveSnapshot);
        const auto second = (first - secondInterval) / (current - older);
        const auto value = first + (current - previous) * second;
        const auto fallback = residual(current, driveSnapshot);
        return std::isfinite(value) ? value : fallback;
    }

private:
    [[nodiscard]] static double finiteOrZero(long double value) noexcept
    {
        return std::isfinite(value) ? static_cast<double>(value) : 0.0;
    }

    [[nodiscard]] static double shortIntervalResidualAverage(
        double current, double previous, double driveSnapshot) noexcept
    {
        constexpr long double outerNode = 0.86113631159405257522L;
        constexpr long double innerNode = 0.33998104358485626480L;
        constexpr long double outerWeight = 0.34785484513745385737L;
        constexpr long double innerWeight = 0.65214515486254614263L;
        const auto midpoint = 0.5 * (current + previous);
        const auto halfSpan = 0.5 * (current - previous);
        const auto outer = residual(
                               midpoint + halfSpan
                                        * static_cast<double>(outerNode),
                               driveSnapshot)
                         + residual(
                               midpoint - halfSpan
                                        * static_cast<double>(outerNode),
                               driveSnapshot);
        const auto inner = residual(
                               midpoint + halfSpan
                                        * static_cast<double>(innerNode),
                               driveSnapshot)
                         + residual(
                               midpoint - halfSpan
                                        * static_cast<double>(innerNode),
                               driveSnapshot);
        const auto average = 0.5L
            * (outerWeight * static_cast<long double>(outer)
             + innerWeight * static_cast<long double>(inner));
        return finiteOrZero(average);
    }

    [[nodiscard]] static long double stableLogCosh(long double value) noexcept
    {
        const auto magnitude = std::abs(value);
        if (magnitude <= static_cast<long double>(argumentLimit))
        {
            const auto halfSinh = std::sinh(0.5L * value);
            return std::log1p(2.0L * halfSinh * halfSinh);
        }
        return magnitude + std::log1p(std::exp(-2.0L * magnitude))
             - std::log(2.0L);
    }

    [[nodiscard]] static long double stableLogCoshDifference(
        long double current, long double previous) noexcept
    {
        if (current == previous)
            return 0.0L;

        const auto haveSameSign = (current >= 0.0L && previous >= 0.0L)
                               || (current <= 0.0L && previous <= 0.0L);
        if (haveSameSign)
        {
            const auto difference = current - previous;
            if (std::abs(difference) <= 0.5L)
            {
                const auto halfSinh = std::sinh(0.5L * difference);
                const auto relative = std::tanh(previous)
                                    * std::sinh(difference)
                                    + 2.0L * halfSinh * halfSinh;
                if (relative > -1.0L)
                    return std::log1p(relative);
            }

            const auto currentMagnitude = std::abs(current);
            const auto previousMagnitude = std::abs(previous);
            return currentMagnitude - previousMagnitude
                 + std::log1p(std::exp(-2.0L * currentMagnitude))
                 - std::log1p(std::exp(-2.0L * previousMagnitude));
        }

        return stableLogCosh(current) - stableLogCosh(previous);
    }

    [[nodiscard]] static long double clippedTanhPrimitive(
        long double argument) noexcept
    {
        const auto limit = static_cast<long double>(argumentLimit);
        const auto saturated = std::tanh(limit);
        if (argument >= limit)
            return stableLogCosh(limit) + saturated * (argument - limit);
        if (argument <= -limit)
            return stableLogCosh(limit) - saturated * (argument + limit);
        return stableLogCosh(argument);
    }

    [[nodiscard]] static long double clippedTanhPrimitiveDifference(
        long double current, long double previous) noexcept
    {
        if (current == previous)
            return 0.0L;
        if (current < previous)
            return -clippedTanhPrimitiveDifference(previous, current);

        const auto limit = static_cast<long double>(argumentLimit);
        const auto saturated = std::tanh(limit);
        auto difference = 0.0L;
        auto left = previous;
        if (left < -limit)
        {
            const auto right = std::min(current, -limit);
            difference -= saturated * (right - left);
            left = right;
        }
        if (left < current && left < limit)
        {
            const auto right = std::min(current, limit);
            difference += stableLogCoshDifference(right, left);
            left = right;
        }
        if (left < current)
            difference += saturated * (current - left);
        return difference;
    }
};

} // 命名空间 amplab
