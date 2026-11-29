#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace amplab
{

/**
 * 精确的反导数银行用于AmplitudeLab的干净房间M1多项式。残差是已经冻结的切比雪夫分支T2-T9的加权和，在去除每个分支在原点处的值和斜率之后。输入的钳位是原始残差定义
 * 的一部分。其原始形式在[-1, 1]区间上是解析的，并且在任一边界外线性延伸，因此在除两个预期的钳位角落外的整个区域上保持连续且可导。extendedP1D0()在当前输入x0
 * 处评估三个节点、一阶扩展ADAA公式Q[x0,x1] + (x0-x1) Q[x0,x1,x2]。因此，完整的通过和残差网格标签都是D0。该组件中没有拟合的常数或运行时分配。
 */
class KelvinM1PolynomialAntiderivative final
{
public:
    static constexpr std::size_t branchCount = 8;
    static constexpr double completeThroughTimeTagSamples = 0.0;
    static constexpr double residualStencilTimeTagSamples = 0.0;
    static constexpr double maximumInputMagnitude = 1.0e6;

    inline static constexpr std::array<double, branchCount> coefficients {
        -0.080, -0.060, 0.025, 0.015, -0.008, -0.004, 0.002, 0.001
    };

    struct State
    {
        double previousInput = 0.0;
        double olderInput = 0.0;
        bool historyValid = false;
    };

    struct Result
    {
        double residual = 0.0;
        double throughTimeTagSamples = completeThroughTimeTagSamples;
        double stencilTimeTagSamples = residualStencilTimeTagSamples;
        bool valid = false;
    };

    static void reset(State& state) noexcept
    {
        state = {};
    }

    [[nodiscard]] static double sanitiseInput(double input) noexcept
    {
        return std::clamp(std::isfinite(input) ? input : 0.0,
                          -maximumInputMagnitude, maximumInputMagnitude);
    }

    [[nodiscard]] static double sanitiseDriveAmount(double amount) noexcept
    {
        return std::clamp(std::isfinite(amount) ? amount : 0.0, 0.0, 1.0);
    }

    [[nodiscard]] static double evaluate(double input,
                                         double driveAmount) noexcept
    {
        const auto x = std::clamp(sanitiseInput(input), -1.0, 1.0);
        const auto amount = sanitiseDriveAmount(driveAmount);
        auto value = 0.0;
        for (std::size_t branch = 0; branch < branchCount; ++branch)
        {
            const auto order = static_cast<int>(branch) + 2;
            value += coefficients[branch] * basisResidual(order, x);
        }
        value *= amount;
        return std::isfinite(value) ? value : 0.0;
    }

    [[nodiscard]] static double antiderivative(double input,
                                                double driveAmount) noexcept
    {
        const auto x = sanitiseInput(input);
        const auto amount = sanitiseDriveAmount(driveAmount);
        auto value = 0.0;
        for (std::size_t branch = 0; branch < branchCount; ++branch)
        {
            const auto order = static_cast<int>(branch) + 2;
            value += coefficients[branch] * basisAntiderivative(order, x);
        }
        value *= amount;
        return std::isfinite(value) ? value : 0.0;
    }

    [[nodiscard]] static double firstOrder(double currentInput,
                                           double previousInput,
                                           double driveAmount) noexcept
    {
        const auto current = sanitiseInput(currentInput);
        const auto previous = sanitiseInput(previousInput);
        const auto amount = sanitiseDriveAmount(driveAmount);
        const auto delta = current - previous;
        const auto scale = std::max({ 1.0, std::abs(current),
                                      std::abs(previous) });
        const auto repeatedThreshold =
            8.0 * std::numeric_limits<double>::epsilon() * scale;
        if (std::abs(delta) <= repeatedThreshold)
            return evaluate(0.5 * (current + previous), amount);

        // 避免减去几乎相等的原始值。此固定八节点高斯-勒让
        // 德平均值没有候选参数，并且对于非限定的九次多项式
        // 是精确的。
        if (std::abs(delta) <= 1.0e-3 * scale)
            return shortIntervalAverage(current, previous, amount);

        const auto value = (antiderivative(current, amount)
                          - antiderivative(previous, amount)) / delta;
        const auto fallback = evaluate(0.5 * (current + previous), amount);
        return std::isfinite(value) ? value : fallback;
    }

    [[nodiscard]] static double extendedP1D0(double currentInput,
                                              double previousInput,
                                              double olderInput,
                                              double driveAmount) noexcept
    {
        const auto current = sanitiseInput(currentInput);
        const auto previous = sanitiseInput(previousInput);
        const auto older = sanitiseInput(olderInput);
        const auto amount = sanitiseDriveAmount(driveAmount);
        const auto scale = std::max({ 1.0, std::abs(current),
                                      std::abs(previous), std::abs(older) });
        const auto confluentThreshold =
            8.0 * std::sqrt(std::numeric_limits<double>::epsilon()) * scale;
        if (std::abs(current - older) <= confluentThreshold)
            return evaluate(current, amount);

        const auto first = firstOrder(current, previous, amount);
        const auto previousInterval = firstOrder(previous, older, amount);
        const auto second = (first - previousInterval) / (current - older);
        const auto value = first + (current - previous) * second;
        const auto fallback = evaluate(current, amount);
        return std::isfinite(value) ? value : fallback;
    }

    [[nodiscard]] static Result process(State& state, double input,
                                        double driveAmount) noexcept
    {
        if (!std::isfinite(input) || !std::isfinite(driveAmount))
        {
            reset(state);
            return {};
        }

        const auto current = sanitiseInput(input);
        const auto previous = state.historyValid ? state.previousInput : current;
        const auto older = state.historyValid ? state.olderInput : previous;
        const auto residual = extendedP1D0(current, previous, older,
                                           driveAmount);
        if (!std::isfinite(residual))
        {
            reset(state);
            return {};
        }

        state.olderInput = previous;
        state.previousInput = current;
        state.historyValid = true;
        return { residual, completeThroughTimeTagSamples,
                 residualStencilTimeTagSamples, true };
    }

private:
    [[nodiscard]] static double chebyshev(int order, double x) noexcept
    {
        if (order <= 0)
            return 1.0;
        if (order == 1)
            return x;
        auto previous = 1.0;
        auto current = x;
        for (int index = 2; index <= order; ++index)
        {
            const auto next = 2.0 * x * current - previous;
            previous = current;
            current = next;
        }
        return current;
    }

    [[nodiscard]] static double chebyshevDerivativeAtOrigin(int order) noexcept
    {
        if (order <= 0)
            return 0.0;
        if (order == 1)
            return 1.0;
        auto previousValue = 1.0;
        auto currentValue = 0.0;
        auto previousDerivative = 0.0;
        auto currentDerivative = 1.0;
        for (int index = 2; index <= order; ++index)
        {
            const auto nextValue = -previousValue;
            const auto nextDerivative =
                2.0 * currentValue - previousDerivative;
            previousValue = currentValue;
            currentValue = nextValue;
            previousDerivative = currentDerivative;
            currentDerivative = nextDerivative;
        }
        return currentDerivative;
    }

    [[nodiscard]] static double basisResidual(int order, double x) noexcept
    {
        return chebyshev(order, x) - chebyshev(order, 0.0)
             - chebyshevDerivativeAtOrigin(order) * x;
    }

    [[nodiscard]] static double chebyshevAntiderivative(int order,
                                                         double x) noexcept
    {
        // 该银行只使用订单2到9。保持n=1的限制明确，以
        // 便辅助器保持数学上的完整性。
        if (order == 1)
            return 0.5 * x * x;
        return 0.5 * (chebyshev(order + 1, x)
                            / static_cast<double>(order + 1)
                     - chebyshev(order - 1, x)
                            / static_cast<double>(order - 1));
    }

    [[nodiscard]] static double basisPrimitiveInside(int order,
                                                       double x) noexcept
    {
        return chebyshevAntiderivative(order, x)
             - chebyshev(order, 0.0) * x
             - 0.5 * chebyshevDerivativeAtOrigin(order) * x * x;
    }

    [[nodiscard]] static double basisAntiderivative(int order,
                                                     double input) noexcept
    {
        if (input > 1.0)
            return basisPrimitiveInside(order, 1.0)
                 + basisResidual(order, 1.0) * (input - 1.0);
        if (input < -1.0)
            return basisPrimitiveInside(order, -1.0)
                 + basisResidual(order, -1.0) * (input + 1.0);
        return basisPrimitiveInside(order, input);
    }

    [[nodiscard]] static double shortIntervalAverage(
        double current, double previous, double amount) noexcept
    {
        constexpr std::array<double, 4> nodes {
            0.96028985649753623168, 0.79666647741362673959,
            0.52553240991632898582, 0.18343464249564980494
        };
        constexpr std::array<double, 4> weights {
            0.10122853629037625915, 0.22238103445337447054,
            0.31370664587788728734, 0.36268378337836198297
        };
        const auto midpoint = 0.5 * (current + previous);
        const auto halfSpan = 0.5 * (current - previous);
        auto sum = 0.0;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            sum += weights[index]
                 * (evaluate(midpoint + halfSpan * nodes[index], amount)
                  + evaluate(midpoint - halfSpan * nodes[index], amount));
        }
        const auto result = 0.5 * sum;
        return std::isfinite(result) ? result : evaluate(midpoint, amount);
    }
};

static_assert(KelvinM1PolynomialAntiderivative::completeThroughTimeTagSamples
                  == KelvinM1PolynomialAntiderivative::residualStencilTimeTagSamples,
              "Round35 composite extended P1D0 must have one D0 time contract");

} // 命名空间 amplab
