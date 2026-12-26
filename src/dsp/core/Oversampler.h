#pragma once
#include "Common.h"

namespace nyz
{

/** Coefficients of a two-path polyphase IIR half-band filter (elliptic design after Valenzuela and Constantinides).

    transition is the full width of the transition band relative to the higher sample rate, centred on a quarter of it.
    More coefficients give more stop-band attenuation. Even indices belong to path 0, odd ones to path 1.
*/
inline std::vector<double> designHalfBand (int numCoefs, double transition)
{
    double k = std::tan ((1.0 - transition * 2.0) * kPi / 4.0);
    k *= k;
    const double root = std::pow (1.0 - k * k, 0.25);
    const double e = 0.5 * (1.0 - root) / (1.0 + root);
    const double e4 = e * e * e * e;
    const double q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
    const int order = numCoefs * 2 + 1;

    std::vector<double> coefs;
    for (int index = 0; index < numCoefs; ++index)
    {
        const int c = index + 1;
        double num = 0.0, den = 0.5;
        for (int i = 0, sign = 1; i < 32; ++i, sign = -sign)
            num += sign * std::pow (q, i * (i + 1)) * std::sin ((2 * i + 1) * c * kPi / order);
        for (int i = 1, sign = -1; i < 32; ++i, sign = -sign)
            den += sign * std::pow (q, i * i) * std::cos (2 * i * c * kPi / order);

        const double w = num * std::pow (q, 0.25) / den, w2 = w * w;
        const double x = std::sqrt ((1.0 - w2 * k) * (1.0 - w2 / k)) / (1.0 + w2);
        coefs.push_back ((1.0 - x) / (1.0 + x));
    }
    return coefs;
}

/** One 2x stage, one direction, one channel. */
class HalfBand
{
public:
    void prepare (int numCoefs, double transition)
    {
        coefs = designHalfBand (numCoefs, transition);
        x1.assign (coefs.size(), 0.0);
        y1.assign (coefs.size(), 0.0);
    }

    void reset() noexcept
    {
        std::fill (x1.begin(), x1.end(), 0.0);
        std::fill (y1.begin(), y1.end(), 0.0);
    }

    void up (double in, double& out0, double& out1) noexcept
    {
        out0 = path (0, in);
        out1 = path (1, in);
    }

    double down (double in0, double in1) noexcept { return 0.5 * (path (0, in1) + path (1, in0)); }

private:
    double path (size_t first, double v) noexcept
    {
        for (size_t i = first; i < coefs.size(); i += 2)
        {
            const double y = (v - y1[i]) * coefs[i] + x1[i];
            x1[i] = v;
            y1[i] = y;
            v = y;
        }
        return v;
    }

    std::vector<double> coefs, x1, y1;
};

/** 1x, 2x, 4x or 8x oversampling for one channel with a delay of only a few samples.

    double* hi = os.up (x, n);        // n * factor() samples at rate * factor()
    ... non-linear work on hi ...
    os.down (hi, x, n);

    Dry paths that are blended with the result must go through the same up/down pair, otherwise they comb-filter.
*/
class Oversampler
{
public:
    /** Not real-time safe. factorLog2: 0 = off, 1 = 2x, 2 = 4x, 3 = 8x. */
    void prepare (int factorLog2, int maxBlock)
    {
        stages = clamp (factorLog2, 0, 3);
        // 12/6/4 coefficients: pass band to 0.46 fs, more than 100 dB rejection.
        static constexpr int numCoefs[] { 12, 6, 4 };
        static constexpr double width[] { 0.04, 0.21, 0.35 };
        for (int s = 0; s < stages; ++s)
        {
            upStage[(size_t) s].prepare (numCoefs[s], width[s]);
            downStage[(size_t) s].prepare (numCoefs[s], width[s]);
        }
        for (auto& b : work)
            b.assign ((size_t) (maxBlock << stages), 0.0);
        reset();
    }

    void reset() noexcept
    {
        for (int s = 0; s < stages; ++s)
        {
            upStage[(size_t) s].reset();
            downStage[(size_t) s].reset();
        }
    }

    int factor() const noexcept { return 1 << stages; }

    double* up (const float* in, int n) noexcept
    {
        double* a = work[0].data();
        double* b = work[1].data();
        for (int i = 0; i < n; ++i)
            a[i] = in[i];

        for (int s = 0; s < stages; ++s, n *= 2, std::swap (a, b))
            for (int i = 0; i < n; ++i)
                upStage[(size_t) s].up (a[i], b[2 * i], b[2 * i + 1]);
        return a;
    }

    /** hi is overwritten; n is the number of samples at the base rate. */
    void down (double* hi, float* out, int n) noexcept
    {
        for (int s = stages - 1; s >= 0; --s)
        {
            const int half = n << s;
            for (int i = 0; i < half; ++i)
                hi[i] = downStage[(size_t) s].down (hi[2 * i], hi[2 * i + 1]);
        }
        for (int i = 0; i < n; ++i)
            out[i] = (float) hi[i];
    }

private:
    int stages = 0;
    std::array<HalfBand, 3> upStage, downStage;
    std::array<std::vector<double>, 2> work;
};

} // namespace nyz
