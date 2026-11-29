#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace amplab
{

enum class ResidualAdaaQuality : std::uint8_t
{
    ExtendedP1D0 = 0,
    Adaa2D1
};

/**
 * 无分配的二阶抗导数抗混叠评估器。这是一个具有一个采样延迟的残差ADAA2结构。调用者通过residualAt()、residualPrimitiveAt()和
 * residualSecondPrimitiveAt()传递一个冻结的参数快照，其中R1' = r和R2' = R1对于r = f - x。精确的延迟干净采样然后在残差窗格之外
 * 添加。因此返回的采样因此与之前对齐，而不是当前：y[n - 1] = x[n - 1] + 2 * (D2r(x[n], x[n - 1]) - D2r(x[n - 1],
 * x[n - 2])) / (x[n] - x[n - 2])。近稠密的除差商被评估为固定高斯-勒让德区间平均值。完全稠密的极限是前一个的点wise残差。启动是显式的：没有历史
 * 返回静音，一个历史采样返回前一个的点wise传输。这种残差域形式保留了一个精确的线性传输作为纯粹的一个采样延迟，不同于将原始ADAA2窗格应用于完整的传输。每个调用者仍必须报告并对齐该延迟。
 */
class ResidualAdaa2Core final
{
public:
    template <typename ResidualAt, typename ResidualPrimitiveAt,
              typename ResidualSecondPrimitiveAt>
    [[nodiscard]] static double evaluate(
        double current, double previous, double older,
        std::uint8_t historyCount,
        const ResidualAt& residualAt,
        const ResidualPrimitiveAt& residualPrimitiveAt,
        const ResidualSecondPrimitiveAt& residualSecondPrimitiveAt) noexcept
    {
        if (historyCount == 0)
            return 0.0;
        if (historyCount == 1)
            return finiteOr(previous + residualAt(previous), 0.0);

        // 每个可调用的对象在其一个 stencil 中都是其参
        // 数的纯函数，因此只有在确实需要时才会进行回退处理。
        const auto pointwisePrevious = [&]() noexcept
        {
            return previous + residualAt(previous);
        };

        const auto scale = std::max(
            { 1.0, std::abs(current), std::abs(previous), std::abs(older) });
        const auto confluentThreshold = 8.0
            * std::sqrt(std::numeric_limits<double>::epsilon()) * scale;
        const auto outerDifference = current - older;
        if (std::abs(outerDifference) <= confluentThreshold)
        {
            const auto outer = 0.5 * (current + older);
            const auto residual = repeatedOuterResidual(
                outer, previous, confluentThreshold,
                residualAt, residualPrimitiveAt,
                residualSecondPrimitiveAt);
            return finiteOrElse(previous + residual, pointwisePrevious);
        }

        const auto currentPrevious = secondPrimitiveInterval(
            current, previous, residualPrimitiveAt,
            residualSecondPrimitiveAt);
        const auto previousOlder = secondPrimitiveInterval(
            previous, older, residualPrimitiveAt,
            residualSecondPrimitiveAt);
        const auto residual = 2.0 * (currentPrevious - previousOlder)
                            / outerDifference;
        const auto result = previous + residual;
        return finiteOrElse(result, pointwisePrevious);
    }

private:
    template <typename ResidualAt, typename PrimitiveAt,
              typename SecondPrimitiveAt>
    [[nodiscard]] static double repeatedOuterResidual(
        double outer, double middle, double confluentThreshold,
        const ResidualAt& residualAt,
        const PrimitiveAt& primitiveAt,
        const SecondPrimitiveAt& secondPrimitiveAt) noexcept
    {
        const auto span = outer - middle;
        if (std::abs(span) <= confluentThreshold)
            return finiteOr(residualAt(middle), 0.0);

        const auto scale = std::max({ 1.0, std::abs(outer),
                                      std::abs(middle) });
        if (std::abs(span) > 1.0e-3 * scale)
        {
            // 精确重复节点差分：2 * (R1(a) - [a
            // ,b]R2) / (a-b)。一旦剩余区间本身不
            // 接近共线，这将是良好条件的。
            const auto interval = secondPrimitiveInterval(
                outer, middle, primitiveAt, secondPrimitiveAt);
            const auto exact = 2.0 * (primitiveAt(outer) - interval) / span;
            if (std::isfinite(exact))
                return exact;
        }

        // 对于一个接近的剩余跨度，评估相同的加权限制，而不
        // 减去两个几乎相等的原始值：2 * 从0到1积分t
        //r(中间 + t(外层-中间)) dt。八点高
        //   斯-勒让德法对于十四次多项式残差是精确的，并且能
        //防止低级的周期性外节点重复被替换为中间节点处无关
        // 的残差。
        //
        //
        constexpr std::array<double, 4> nodes {
            0.18343464249564980494, 0.52553240991632898582,
            0.79666647741362673959, 0.96028985649753623168
        };
        constexpr std::array<double, 4> weights {
            0.36268378337836198297, 0.31370664587788728734,
            0.22238103445337447054, 0.10122853629037625915
        };
        auto weighted = 0.0;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const auto lowerT = 0.5 * (1.0 - nodes[index]);
            const auto upperT = 0.5 * (1.0 + nodes[index]);
            weighted += weights[index]
                * (lowerT * residualAt(middle + lowerT * span)
                   + upperT * residualAt(middle + upperT * span));
        }
        return finiteOr(weighted, residualAt(middle));
    }

    template <typename PrimitiveAt, typename SecondPrimitiveAt>
    [[nodiscard]] static double secondPrimitiveInterval(
        double upper, double lower,
        const PrimitiveAt& primitiveAt,
        const SecondPrimitiveAt& secondPrimitiveAt) noexcept
    {
        const auto difference = upper - lower;
        const auto scale = std::max({ 1.0, std::abs(upper), std::abs(lower) });
        const auto midpoint = 0.5 * (upper + lower);
        const auto confluentThreshold = 8.0
            * std::numeric_limits<double>::epsilon() * scale;
        if (std::abs(difference) <= confluentThreshold)
            return finiteOr(primitiveAt(midpoint), 0.0);

        // Q2(b)除以Q2(a)得到的是Q1的区间平均值
        // 。使用显式二次项来处理近邻节点，以避免大的Q2项
        // 掩盖一个小但具有物理意义的差异。
        if (std::abs(difference) <= 1.0e-3 * scale)
        {
            constexpr double outerNode = 0.86113631159405257522;
            constexpr double innerNode = 0.33998104358485626480;
            constexpr double outerWeight = 0.34785484513745385737;
            constexpr double innerWeight = 0.65214515486254614263;
            const auto halfSpan = 0.5 * difference;
            const auto outer = primitiveAt(midpoint + halfSpan * outerNode)
                             + primitiveAt(midpoint - halfSpan * outerNode);
            const auto inner = primitiveAt(midpoint + halfSpan * innerNode)
                             + primitiveAt(midpoint - halfSpan * innerNode);
            const auto average = 0.5
                * (outerWeight * outer + innerWeight * inner);
            return finiteOrElse(average,
                [&]() noexcept { return primitiveAt(midpoint); });
        }

        const auto divided = (secondPrimitiveAt(upper)
                            - secondPrimitiveAt(lower)) / difference;
        return finiteOrElse(divided,
            [&]() noexcept { return primitiveAt(midpoint); });
    }

    template <typename Fallback>
    [[nodiscard]] static double finiteOrElse(double value,
                                             const Fallback& fallback) noexcept
    {
        return std::isfinite(value) ? value : finiteOr(fallback(), 0.0);
    }

    [[nodiscard]] static double finiteOr(double value,
                                         double fallback) noexcept
    {
        return std::isfinite(value) ? value
            : (std::isfinite(fallback) ? fallback : 0.0);
    }
};

} // 命名空间 amplab
