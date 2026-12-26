#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <vector>

#if defined (_M_X64) || defined (__x86_64__)
 #include <immintrin.h>
 #define NYZ_X64 1
#endif

/** Nyzyna DSP core. Plain C++20, no framework, no global state.

    Rules every block follows:
    - prepare() may allocate and is never called on the audio thread; everything else is real-time safe:
      no allocation, no lock, no system call, no exception.
    - process() works in place on 1 or 2 channels and accepts any block length from 1 to Spec::maxBlock.
    - setParams() takes user units (percent, dB, Hz, ms), may be called before every block, and never clicks:
      smoothing is the block's own job.
    - reset() clears audio memory only; parameters stay.
*/
namespace nyz
{

inline constexpr double kPi = std::numbers::pi;
inline constexpr double kTwoPi = 2.0 * std::numbers::pi;
inline constexpr int kMaxChannels = 2;

struct Spec
{
    double sampleRate = 48000.0;
    int maxBlock = 512;
};

/** Non-owning view of up to two channels. */
struct Audio
{
    std::array<float*, kMaxChannels> ch {};
    int numCh = 0;
    int n = 0;

    Audio slice (int start, int length) const noexcept
    {
        Audio a = *this;
        for (int c = 0; c < numCh; ++c)
            a.ch[(size_t) c] += start;
        a.n = length;
        return a;
    }
};

inline double dbToGain (double db) noexcept { return std::pow (10.0, db * 0.05); }
inline double gainToDb (double g, double floorDb = -160.0) noexcept
{
    return g > 0.0 ? std::max (floorDb, 20.0 * std::log10 (g)) : floorDb;
}

template <typename T> constexpr T clamp (T v, T lo, T hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
template <typename T> constexpr T lerp (T a, T b, T t) noexcept { return a + (b - a) * t; }

/** Exponential mapping of 0..1 to lo..hi, for frequencies and times. */
inline double expMap (double t, double lo, double hi) noexcept { return lo * std::pow (hi / lo, t); }

/** Coefficient of a one-pole follower that covers 63 % of a step in the given time. */
inline double timeCoef (double ms, double sampleRate) noexcept
{
    return ms <= 0.0 ? 0.0 : std::exp (-1.0 / (0.001 * ms * sampleRate));
}

/** Bit test, so it survives any floating-point compiler mode. */
inline bool isFinite (float x) noexcept
{
    return (std::bit_cast<std::uint32_t> (x) & 0x7f800000u) != 0x7f800000u;
}
inline bool isFinite (double x) noexcept
{
    return (std::bit_cast<std::uint64_t> (x) & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

/** Replaces NaN, infinity and absurd values that would otherwise live forever inside recursive filters. */
inline float sanitise (float x) noexcept { return isFinite (x) ? clamp (x, -64.0f, 64.0f) : 0.0f; }

/** Flush-to-zero for the lifetime of the object. The chain and the test runner hold one around processing. */
class ScopedFlushDenormals
{
public:
   #if NYZ_X64
    ScopedFlushDenormals() noexcept : saved (_mm_getcsr()) { _mm_setcsr (saved | 0x8040u); }
    ~ScopedFlushDenormals() noexcept { _mm_setcsr (saved); }
   private:
    unsigned int saved;
   #else
    ScopedFlushDenormals() noexcept = default;
   #endif
};

/** tanh accurate to about 1e-4 for |x| < 5 and exactly bounded; cheap enough for oversampled loops. */
inline double fastTanh (double x) noexcept
{
    x = clamp (x, -4.97, 4.97);
    const double x2 = x * x;
    return x * (135135.0 + x2 * (17325.0 + x2 * (378.0 + x2)))
             / (135135.0 + x2 * (62370.0 + x2 * (3150.0 + x2 * 28.0)));
}

} // namespace nyz
