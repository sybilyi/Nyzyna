#pragma once
#include "Common.h"

namespace nyz
{

/** Ring buffer with fractional reads. A delay of 0 is the sample written last. */
class DelayLine
{
public:
    /** Not real-time safe. */
    void prepare (int maxDelaySamples)
    {
        buffer.assign (std::bit_ceil ((size_t) std::max (8, maxDelaySamples + 8)), 0.0f);
        mask = buffer.size() - 1;
        pos = 0;
        longest = maxDelaySamples;
    }

    void reset() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }
    int maxDelay() const noexcept { return longest; }

    void write (float x) noexcept
    {
        pos = (pos + 1) & mask;
        buffer[pos] = x;
    }

    float at (int delay) const noexcept { return buffer[(pos - (size_t) delay) & mask]; }

    float linear (double delay) const noexcept
    {
        const int i = (int) delay;
        const auto f = (float) (delay - i);
        return at (i) + f * (at (i + 1) - at (i));
    }

    /** Four-point third-order Hermite; needs delay >= 1. */
    float cubic (double delay) const noexcept
    {
        const int i = (int) delay;
        const auto f = (float) (delay - i);
        const float a = at (i - 1), b = at (i), c = at (i + 1), d = at (i + 2);
        const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
        return ((c3 * f + c2) * f + c1) * f + b;
    }

private:
    std::vector<float> buffer;
    size_t mask = 0, pos = 0;
    int longest = 0;
};

} // namespace nyz
