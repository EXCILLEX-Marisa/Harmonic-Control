#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace amplab
{

/**
 * 共享的、无需分配的残差ADAA评估器，用于所有三个引擎。公开的ADAA策略是一种一阶反导数构造。其稳态形式使用三个输入节点，并在当前采样点处评估频谱平坦的扩展
 * P1-D0窗格。因此，它保留了精确的当前干净路径，并不添加宿主PDC。第一个有效的历史采样点使用两点除法差分；空的历史使用点残差。调用者通过两个函数提供一个冻结的
 * 参数快照：residualAt(x) = q(x)，和primitiveAt(x) = Q1(x)，Q1' = q。窗格中的每个节点都通过这些相同的调用方式评估。
 */
class ResidualAdaaCore final
{
public:
    template <typename ResidualAt, typename PrimitiveAt>
    [[nodiscard]] static double firstOrder(
        double current, double previous,
        const ResidualAt& residualAt,
        const PrimitiveAt& primitiveAt) noexcept
    {
        const auto difference = current - previous;
        const auto scale = std::max(
            { 1.0, std::abs(current), std::abs(previous) });
        const auto confluentThreshold = 8.0
            * std::numeric_limits<double>::epsilon() * scale;
        const auto midpoint = 0.5 * (current + previous);
        if (std::abs(difference) <= confluentThreshold)
            return finiteOr(residualAt(midpoint), 0.0);

        // 一个固定的四点高斯区间平均可以避免减去几乎相等的
        // 原始数据，同时又不依赖于任何引擎的驱动或曲线参数
        // 化。
        if (std::abs(difference) <= 1.0e-3 * scale)
        {
            constexpr double outerNode = 0.86113631159405257522;
            constexpr double innerNode = 0.33998104358485626480;
            constexpr double outerWeight = 0.34785484513745385737;
            constexpr double innerWeight = 0.65214515486254614263;
            const auto halfSpan = 0.5 * difference;
            const auto outer = residualAt(midpoint + halfSpan * outerNode)
                             + residualAt(midpoint - halfSpan * outerNode);
            const auto inner = residualAt(midpoint + halfSpan * innerNode)
                             + residualAt(midpoint - halfSpan * innerNode);
            const auto average = 0.5
                * (outerWeight * outer + innerWeight * inner);
            return finiteOr(average, residualAt(midpoint));
        }

        const auto divided = (primitiveAt(current) - primitiveAt(previous))
                           / difference;
        return finiteOr(divided, residualAt(midpoint));
    }

    template <typename ResidualAt, typename PrimitiveAt>
    [[nodiscard]] static double evaluate(
        double current, double previous, double older,
        std::uint8_t historyCount,
        const ResidualAt& residualAt,
        const PrimitiveAt& primitiveAt) noexcept
    {
        if (historyCount == 0)
            return finiteOr(residualAt(current), 0.0);

        const auto currentPrevious = firstOrder(
            current, previous, residualAt, primitiveAt);
        if (historyCount == 1)
            return currentPrevious;

        const auto scale = std::max(
            { 1.0, std::abs(current), std::abs(previous), std::abs(older) });
        const auto confluentThreshold = 8.0
            * std::sqrt(std::numeric_limits<double>::epsilon()) * scale;
        if (std::abs(current - older) <= confluentThreshold)
            return finiteOr(residualAt(current), 0.0);

        const auto previousOlder = firstOrder(
            previous, older, residualAt, primitiveAt);
        const auto second = (currentPrevious - previousOlder)
                          / (current - older);
        const auto extended = currentPrevious
                            + (current - previous) * second;
        return finiteOr(extended, residualAt(current));
    }

private:
    [[nodiscard]] static double finiteOr(double value,
                                         double fallback) noexcept
    {
        return std::isfinite(value) ? value
            : (std::isfinite(fallback) ? fallback : 0.0);
    }
};

} // 命名空间 amplab
