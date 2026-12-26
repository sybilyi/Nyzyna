#pragma once
#include "Common.h"

namespace nyz
{

/** Band-limited conversion of a stream from one sample rate to another. Kaiser-windowed sinc from a table with 512 steps
    between two samples and a straight line between the steps: errors stay below -80 dB. push() takes any number of samples,
    pull() gives what can be computed from them. */
class RateConverter
{
public:
    /** Samples of the source that are needed on each side of an output sample. */
    static int reach (double from, double to) noexcept { return (int) std::ceil (kReach / std::min (1.0, to / from)); }

    /** Not real-time safe. maxPush: longest push(). backlog: most samples that wait here between push() and pull(). */
    void prepare (double from, double to, int maxPush, int backlog)
    {
        step = from / to;
        half = reach (from, to);
        const double cut = 0.94 * std::min (1.0, to / from), norm = 1.0 / bessel (kBeta);
        table.resize ((size_t) ((kSteps + 1) * 2 * half));
        for (int s = 0; s <= kSteps; ++s)
        {
            double sum = 0.0;
            float* const row = table.data() + (size_t) s * (size_t) (2 * half);
            for (int t = 0; t < 2 * half; ++t)
            {
                const double x = t - half + 1 - (double) s / kSteps, r = x / half;
                const double sinc = x == 0.0 ? cut : std::sin (kPi * cut * x) / (kPi * x);
                const double h = std::abs (r) < 1.0 ? sinc * bessel (kBeta * std::sqrt (1.0 - r * r)) * norm : 0.0;
                row[t] = (float) h;
                sum += h;
            }
            for (int t = 0; t < 2 * half; ++t)
                row[t] = (float) (row[t] / sum); // a constant stays the same constant
        }
        buffer.assign ((size_t) (2 * (2 * half + maxPush + backlog + 8)), 0.0f);
        reset (0.0);
    }

    /** start: where the first output sample lies, in source samples from the first one pushed; may be negative. */
    void reset (double start) noexcept
    {
        std::fill (buffer.begin(), buffer.end(), 0.0f);
        const int before = half - 1 + (int) std::ceil (std::max (0.0, -start));
        count = before;
        position = before + start;
    }

    void push (const float* x, int n) noexcept
    {
        if (count + n > (int) buffer.size())
        {
            const int drop = (int) position - half + 1;
            std::memmove (buffer.data(), buffer.data() + drop, sizeof (float) * (size_t) (count - drop));
            count -= drop;
            position -= drop;
        }
        std::copy_n (x, n, buffer.data() + count);
        count += n;
    }

    /** Returns how many samples were written, at most `most`. */
    int pull (float* y, int most) noexcept
    {
        int n = 0;
        for (; n < most && (int) position + half < count; ++n)
        {
            const int at = (int) position;
            const double fine = (position - at) * kSteps;
            const int row = (int) fine;
            const auto between = (float) (fine - row);
            const float* const x = buffer.data() + (at - half + 1);
            const float* const a = table.data() + (size_t) row * (size_t) (2 * half);
            const float* const b = a + 2 * half;
            float sum = 0.0f;
            int i = 0;
           #if NYZ_X64
            const __m128 w = _mm_set1_ps (between);
            __m128 acc = _mm_setzero_ps();
            for (; i + 4 <= 2 * half; i += 4)
            {
                const __m128 h = _mm_loadu_ps (a + i);
                acc = _mm_add_ps (acc, _mm_mul_ps (_mm_loadu_ps (x + i), _mm_add_ps (h, _mm_mul_ps (w, _mm_sub_ps (_mm_loadu_ps (b + i), h)))));
            }
            alignas (16) float part[4];
            _mm_store_ps (part, acc);
            sum = (part[0] + part[1]) + (part[2] + part[3]);
           #endif
            for (; i < 2 * half; ++i)
                sum += x[i] * lerp (a[i], b[i], between);
            y[n] = sum;
            position += step;
        }
        return n;
    }

private:
    static constexpr int kSteps = 512;
    static constexpr double kReach = 24.0, kBeta = 7.9;

    static double bessel (double x) noexcept
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 40; ++k)
        {
            term *= 0.25 * x * x / (k * k);
            sum += term;
        }
        return sum;
    }

    std::vector<float> table, buffer;
    double step = 1.0, position = 0.0;
    int half = 1, count = 0;
};

} // namespace nyz
