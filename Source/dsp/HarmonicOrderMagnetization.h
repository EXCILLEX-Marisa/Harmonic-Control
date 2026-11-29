#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace amplab
{
enum class OrderMemoryModel { play, stop, preisach, jilesAtherton };

class OrderMagnetization
{
public:
    double process(OrderMemoryModel model, double input, double width, double coercivity,
                   double fieldBias, double relaxation) noexcept
    {
        const auto field = std::clamp(input/width+fieldBias,-6.0,6.0);
        if (model == OrderMemoryModel::preisach)
        {
            double mean = 0.0;
            for (std::size_t i = 0; i < relays_.size(); ++i)
            {
                const auto threshold = coercivity*halfWidths_[i];
                if (field >= centres_[i]+threshold)
                    relays_[i] = 1;
                else if (field <= centres_[i]-threshold)
                    relays_[i] = -1;
                mean += weights_[i]*relays_[i];
            }
            value_ += relaxation*(mean-value_);
            return value_;
        }

        // The anhysteretic curve is Langevin((H + alpha*M)/a).
        // The reversible relation is solved by contraction. Irreversible
        // motion follows the active field direction and freezes on reversal.
        constexpr double alpha = 0.12, reversible = 0.25, a = 0.44;
        auto anhysteretic = langevin((field+alpha*value_)/a);
        const auto delta = field-previousField_;
        const auto direction = std::copysign(1.0,delta);
        const auto toward = anhysteretic-irreversible_;
        if (direction*toward > 0.0 && delta != 0.0)
        {
            const auto denominator = std::max(0.2,0.58*coercivity-alpha*direction*toward);
            const auto step = -std::expm1(-std::abs(delta)/denominator);
            irreversible_ += step*toward;
        }
        auto equilibrium = value_;
        for (int iteration = 0; iteration < 4; ++iteration)
        {
            anhysteretic = langevin((field+alpha*equilibrium)/a);
            equilibrium = (1.0-reversible)*irreversible_+reversible*anhysteretic;
        }
        value_ += relaxation*(equilibrium-value_);
        previousField_ = field;
        return value_;
    }

    double state() const noexcept { return value_; }

private:
    static double langevin(double x) noexcept
    {
        if (std::abs(x) < 0.05)
        {
            const auto square = x*x;
            return x*(1.0/3.0+square*(-1.0/45.0+square*(2.0/945.0)));
        }
        return 1.0/std::tanh(x)-1.0/x;
    }

    static constexpr std::array<double,7> centres_ {-0.36,-0.24,-0.12,0.0,0.12,0.24,0.36};
    static constexpr std::array<double,7> halfWidths_ {0.22,0.32,0.14,0.27,0.14,0.32,0.22};
    static constexpr std::array<double,7> weights_ {0.10,0.12,0.16,0.24,0.16,0.12,0.10};
    std::array<int,7> relays_ {};
    double previousField_ = 0.0, irreversible_ = 0.0, value_ = 0.0;
};
} // namespace amplab
