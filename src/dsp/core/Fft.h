#pragma once
#include "Common.h"

namespace nyz
{

/** In-place complex FFT for power-of-two sizes. forward: exp(-i...), unscaled; inverse divides by the size. */
class ComplexFft
{
public:
    explicit ComplexFft (int size = 2) : n (size), twiddle ((size_t) size / 2), swapWith ((size_t) size)
    {
        for (int i = 0; i < n / 2; ++i)
            twiddle[(size_t) i] = std::polar (1.0f, (float) (-kTwoPi * i / n));
        for (int i = 0, j = 0; i < n; ++i)
        {
            swapWith[(size_t) i] = j;
            int bit = n >> 1;
            for (; bit > 0 && (j & bit) != 0; bit >>= 1)
                j ^= bit;
            j |= bit;
        }
    }

    int size() const noexcept { return n; }

    void forward (std::complex<float>* x) const noexcept
    {
        for (int i = 0; i < n; ++i)
            if (const int j = swapWith[(size_t) i]; i < j)
                std::swap (x[i], x[j]);

        for (int half = 1, stride = n / 2; half < n; half *= 2, stride /= 2)
            for (int start = 0; start < n; start += 2 * half)
                for (int k = 0; k < half; ++k)
                {
                    const auto w = twiddle[(size_t) (k * stride)];
                    auto& a = x[start + k];
                    auto& b = x[start + k + half];
                    const float br = b.real() * w.real() - b.imag() * w.imag();
                    const float bi = b.real() * w.imag() + b.imag() * w.real();
                    b = { a.real() - br, a.imag() - bi };
                    a = { a.real() + br, a.imag() + bi };
                }
    }

    void inverse (std::complex<float>* x) const noexcept
    {
        for (int i = 0; i < n; ++i)
            x[i] = std::conj (x[i]);
        forward (x);
        const float g = 1.0f / (float) n;
        for (int i = 0; i < n; ++i)
            x[i] = { x[i].real() * g, -x[i].imag() * g };
    }

private:
    int n;
    std::vector<std::complex<float>> twiddle;
    std::vector<int> swapWith;
};

/** Real FFT of an even power-of-two size through a complex FFT of half the size. Spectra have size/2 + 1 bins.
    inverse (forward (x)) == x. The object holds work memory, so one instance belongs to one thread. */
class RealFft
{
public:
    explicit RealFft (int size = 4)
        : n (size), half (size / 2), twiddle ((size_t) size / 2 + 1), work ((size_t) size / 2)
    {
        for (int k = 0; k <= n / 2; ++k)
            twiddle[(size_t) k] = std::polar (1.0f, (float) (-kTwoPi * k / n));
    }

    int size() const noexcept { return n; }
    int numBins() const noexcept { return n / 2 + 1; }

    void forward (const float* in, std::complex<float>* bins) noexcept
    {
        const int m = n / 2;
        for (int i = 0; i < m; ++i)
            work[(size_t) i] = { in[2 * i], in[2 * i + 1] };
        half.forward (work.data());

        for (int k = 0; k <= m; ++k)
        {
            const auto a = work[(size_t) (k % m)], b = std::conj (work[(size_t) ((m - k) % m)]);
            const auto even = 0.5f * (a + b), odd = std::complex<float> (0.0f, -0.5f) * (a - b);
            bins[k] = even + twiddle[(size_t) k] * odd;
        }
    }

    void inverse (const std::complex<float>* bins, float* out) noexcept
    {
        const int m = n / 2;
        for (int k = 0; k < m; ++k)
        {
            const auto a = bins[k], b = std::conj (bins[m - k]);
            const auto even = 0.5f * (a + b), odd = 0.5f * (a - b) * std::conj (twiddle[(size_t) k]);
            work[(size_t) k] = even + std::complex<float> (0.0f, 1.0f) * odd;
        }
        half.inverse (work.data());
        for (int i = 0; i < m; ++i)
        {
            out[2 * i] = work[(size_t) i].real();
            out[2 * i + 1] = work[(size_t) i].imag();
        }
    }

private:
    int n;
    ComplexFft half;
    std::vector<std::complex<float>> twiddle, work;
};

} // namespace nyz
