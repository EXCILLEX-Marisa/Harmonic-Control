#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace amplab
{
// Band-limited analytic FIR. I and Q share the same window and group delay.
// The pre-power cutoff keeps ten-fold products below the Nyquist rate of
// the eight-times processing bank, while the downsampler rejects out-of-band output.
class HarmonicQuadrature final
{
public:
    using Complex = std::complex<double>;
    static constexpr double cutoffFraction = 0.36;
    static constexpr double halfSeconds = 0.027;
    static constexpr std::size_t partitionSize = 256;
    static constexpr std::size_t transformSize = partitionSize * 2;

    void prepare(double sampleRate)
    {
        const auto half = static_cast<int>(std::ceil(sampleRate * halfSeconds));
        latency_ = half + static_cast<int>(partitionSize);
        const auto tapCount = static_cast<std::size_t>(2 * half + 1);
        std::vector<Complex> taps(tapCount);
        double gain = 0.0;
        for (std::size_t i = 0; i < tapCount; ++i)
        {
            const int n = static_cast<int>(i) - half;
            const auto fraction = static_cast<double>(n) / half;
            const auto window = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - fraction*fraction)))
                              / besselI0(beta);
            const auto angle = 2.0*pi*cutoffFraction*n;
            const auto inPhase = n == 0 ? 2.0*cutoffFraction : std::sin(angle)/(pi*n);
            const auto quadrature = n == 0 ? 0.0 : (1.0-std::cos(angle))/(pi*n);
            taps[i] = window * Complex(inPhase, quadrature);
            gain += taps[i].real();
        }

        bitReversed_[0] = 0;
        for (std::size_t i = 1; i < transformSize; ++i)
            bitReversed_[i] = (bitReversed_[i/2] >> 1)
                            | ((i & 1) != 0 ? transformSize/2 : 0);
        for (std::size_t i = 0; i < twiddles_.size(); ++i)
            twiddles_[i] = std::polar(1.0, -2.0*pi*static_cast<double>(i)/transformSize);

        filters_.resize((tapCount+partitionSize-1)/partitionSize);
        spectra_.resize(filters_.size());
        for (std::size_t partition = 0; partition < filters_.size(); ++partition)
        {
            auto& h = filters_[partition];
            h.fill({});
            for (std::size_t offset = 0; offset < partitionSize; ++offset)
            {
                const auto tap = partition*partitionSize + offset;
                if (tap < tapCount)
                    h[offset] = taps[tap] / gain;
            }
            transform(h, false);
        }
        reset();
    }

    void reset() noexcept
    {
        previous_.fill(0.0);
        output_.fill({});
        position_ = 0;
        newest_ = 0;
        filled_ = 0;
    }

    int latency() const noexcept { return latency_; }

    Complex process(double input) noexcept
    {
        const auto sample = output_[position_];
        current_[position_++] = input;
        if (position_ == partitionSize)
        {
            processPartition();
            position_ = 0;
        }
        return sample;
    }

private:
    using Spectrum = std::array<Complex, transformSize>;
    static constexpr double pi = 3.1415926535897932384626433832795;
    static constexpr double beta = 9.0;

    static double besselI0(double x) noexcept
    {
        const auto x2 = x*x/4;
        double term = 1.0;
        double sum = term;
        for (int k = 1; k <= 24; ++k)
        {
            term *= x2/(k*k);
            sum += term;
        }
        return sum;
    }

    void transform(Spectrum& spectrum, bool inverse) const noexcept
    {
        for (std::size_t i = 0; i < transformSize; ++i)
            if (i < bitReversed_[i])
                std::swap(spectrum[i], spectrum[bitReversed_[i]]);

        for (std::size_t length = 2; length <= transformSize; length *= 2)
        {
            const auto half = length/2;
            const auto step = transformSize/length;
            for (std::size_t start = 0; start < transformSize; start += length)
                for (std::size_t j = 0; j < half; ++j)
                {
                    const auto w = twiddles_[j*step];
                    const auto v = spectrum[start+j+half]*(inverse ? std::conj(w) : w);
                    const auto u = spectrum[start+j];
                    spectrum[start+j] = u+v;
                    spectrum[start+j+half] = u-v;
                }
        }
    }

    void processPartition() noexcept
    {
        auto& input = spectra_[newest_];
        for (std::size_t i = 0; i < partitionSize; ++i)
        {
            input[i] = previous_[i];
            input[i+partitionSize] = current_[i];
        }
        previous_ = current_;
        transform(input,false);
        sum_.fill({});
        filled_ = std::min(filled_+1, filters_.size());
        auto history = newest_;
        for (std::size_t j = 0; j < filled_; ++j)
        {
            const auto& x = spectra_[history];
            const auto& h = filters_[j];
            for (std::size_t bin = 0; bin < transformSize; ++bin)
                sum_[bin] += x[bin]*h[bin];
            history = history == 0 ? spectra_.size()-1 : history-1;
        }
        transform(sum_,true);
        for (std::size_t i = 0; i < partitionSize; ++i)
            output_[i] = sum_[i+partitionSize]/static_cast<double>(transformSize);
        newest_ = (newest_+1)%spectra_.size();
    }

    std::array<std::size_t, transformSize> bitReversed_ {};
    std::array<Complex, transformSize/2> twiddles_ {};
    std::vector<Spectrum> filters_, spectra_;
    Spectrum sum_ {};
    std::array<double, partitionSize> previous_ {}, current_ {};
    std::array<Complex, partitionSize> output_ {};
    std::size_t position_ = 0, newest_ = 0, filled_ = 0;
    int latency_ = 0;
};

inline constexpr std::size_t harmonicOrderCount = 10;
} // namespace amplab
