#pragma once
#include "core/Fifo.h"
#include "core/Filters.h"

namespace nyz
{

/** Period detection by normalised autocorrelation, shared by the tuner, the octaver and the transposer. */
namespace pitch
{
    /** Sum of a[i] * b[i]. Written with intrinsics because the compiler keeps the order of float additions. */
    inline float dot (const float* a, const float* b, int n) noexcept
    {
        int i = 0;
        float sum = 0.0f;
       #if NYZ_X64
        __m128 s0 = _mm_setzero_ps(), s1 = s0;
        for (; i + 8 <= n; i += 8)
        {
            s0 = _mm_add_ps (s0, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));
            s1 = _mm_add_ps (s1, _mm_mul_ps (_mm_loadu_ps (a + i + 4), _mm_loadu_ps (b + i + 4)));
        }
        alignas (16) float part[4];
        _mm_store_ps (part, _mm_add_ps (s0, s1));
        sum = (part[0] + part[1]) + (part[2] + part[3]);
       #endif
        for (; i < n; ++i)
            sum += a[i] * b[i];
        return sum;
    }

    /** Vertex of the parabola through three equally spaced points: x is relative to the middle one, y the height. */
    struct Vertex { double x, y; };
    inline Vertex vertex (double left, double mid, double right) noexcept
    {
        const double bend = left - 2.0 * mid + right;
        if (bend >= 0.0)
            return { 0.0, mid };
        const double x = clamp (0.5 * (left - right) / bend, -1.0, 1.0);
        return { x, mid - 0.25 * (left - right) * x };
    }

    /** Value between equally spaced points, x in -1..1 from the middle one of five (fourth-order polynomial). */
    inline double between (const float* mid, double x) noexcept
    {
        const double a = mid[-2], b = mid[-1], c = mid[0], d = mid[1], e = mid[2];
        const double odd1 = (d - b) / 2, odd2 = (e - a) / 4, even1 = (d + b) / 2 - c, even2 = ((e + a) / 2 - c) / 4;
        const double c3 = (odd2 - odd1) / 3, c4 = (even2 - even1) / 3;
        return c + x * ((odd1 - c3) + x * ((even1 - c4) + x * (c3 + x * c4)));
    }

    /** lag 0 means that nothing periodic was found; clarity is 1 for an exactly repeating signal. */
    struct Period { double lag = 0.0, clarity = 0.0; };

    inline constexpr int kMaxLag = 256;

    /** McLeod's method on x[0..n): the first peak that is at least `keep` times as high as the highest one.
        Only lags minLag..maxLag count (maxLag < kMaxLag); a shorter period gives no result instead of a wrong octave. */
    inline Period findPeriod (const float* x, int n, double minLag, int maxLag, double keep) noexcept
    {
        std::array<float, kMaxLag + 1> r;
        maxLag = std::min ({ maxLag, kMaxLag - 2, n - 3 });
        double energy = 2.0 * dot (x, x, n);
        if (energy < 1.0e-12 || maxLag < 3)
            return {};
        r[0] = 1.0f;
        for (int lag = 1; lag <= maxLag + 2; ++lag)
        {
            energy -= (double) x[lag - 1] * x[lag - 1] + (double) x[n - lag] * x[n - lag];
            r[(size_t) lag] = energy > 1.0e-12 ? (float) (2.0 * dot (x, x + lag, n - lag) / energy) : 0.0f;
        }

        // one candidate per positive hump; the hump around lag 0 does not count
        std::array<Period, kMaxLag / 2 + 1> peaks;
        int count = 0, lag = 1;
        double best = 0.0;
        while (lag <= maxLag && r[(size_t) lag] > 0.0f)
            ++lag;
        while (lag <= maxLag)
        {
            while (lag <= maxLag && r[(size_t) lag] <= 0.0f)
                ++lag;
            int top = 0;
            for (; lag <= maxLag && r[(size_t) lag] > 0.0f; ++lag)
                if (r[(size_t) lag] >= r[(size_t) lag - 1] && r[(size_t) lag] > r[(size_t) lag + 1] && (top == 0 || r[(size_t) lag] > r[(size_t) top]))
                    top = lag;
            if (top > 0)
            {
                const auto v = vertex (r[(size_t) top - 1], r[(size_t) top], r[(size_t) top + 1]);
                // The parabola finds the place well but not the height: at five samples per cycle it is 5 % too low.
                const double height = std::min (1.0, between (&r[(size_t) top], v.x));
                peaks[(size_t) count++] = { top + v.x, height };
                best = std::max (best, height);
            }
        }
        for (int i = 0; i < count; ++i)
        {
            auto p = peaks[(size_t) i];
            if (p.clarity < keep * best)
                continue;
            // Weak odd partials: the signal almost repeats after half a period as well. Measured on plucked strings, the
            // misfit at the true period is less than 0.2 of the one at its half, but more than 1.1 of it at its double.
            // The floor is what noise and, at short lags, the interpolation can add.
            const double misfit = 1.0 - p.clarity, floor = std::max (0.008, 2.5 / (p.lag * p.lag));
            for (int j = i + 1; j < count && misfit > floor; ++j)
                if (const auto q = peaks[(size_t) j]; std::abs (q.lag - 2.0 * p.lag) < 0.06 * p.lag && 1.0 - q.clarity < 0.3 * misfit)
                {
                    p = q;
                    break;
                }
            return p.lag >= minLag ? p : Period {};
        }
        return {};
    }
}

/** Tuner for bass, low B (30.9 Hz) to about 400 Hz.

    push() filters and thins out the signal to about 4 kHz and passes it through a lock-free ring. analyse() finds the
    note by autocorrelation and then measures the pitch from the phase of the lowest strong partial. The phase is needed
    because the upper partials of a real string are sharp and pull a period detector up by 2 to 14 cents.

    Threads: push() on the audio thread, analyse() on one other thread, setReference() on any. prepare() may run while
    analyse() is working, but not at the same time as push().
*/
class Tuner
{
public:
    /** Open strings as MIDI notes, the lowest one first. No strings: every note counts. */
    struct Tuning { const char* name; int count; std::array<int, 6> strings; };
    static constexpr std::array<Tuning, 27> kTunings { {
        { "Standard",        4, { 28, 33, 38, 43 } },
        { "Half step down",  4, { 27, 32, 37, 42 } },
        { "Whole step down", 4, { 26, 31, 36, 41 } },
        { "C♯ standard",     4, { 25, 30, 35, 40 } },
        { "C standard",      4, { 24, 29, 34, 39 } },
        { "B standard",      4, { 23, 28, 33, 38 } },
        { "Drop D",          4, { 26, 33, 38, 43 } },
        { "Drop C♯",         4, { 25, 32, 37, 42 } },
        { "Drop C",          4, { 24, 31, 36, 41 } },
        { "Drop B",          4, { 23, 30, 35, 40 } },
        { "Drop A♯",         4, { 22, 29, 34, 39 } },
        { "Drop A",          4, { 21, 28, 33, 38 } },
        { "Tenor",           4, { 33, 38, 43, 48 } },
        { "Fifths",          4, { 24, 31, 38, 45 } },
        { "Standard",        5, { 23, 28, 33, 38, 43 } },
        { "Half step down",  5, { 22, 27, 32, 37, 42 } },
        { "Whole step down", 5, { 21, 26, 31, 36, 41 } },
        { "Drop A",          5, { 21, 28, 33, 38, 43 } },
        { "Drop G♯",         5, { 20, 27, 32, 37, 42 } },
        { "Drop G",          5, { 19, 26, 31, 36, 41 } },
        { "High C",          5, { 28, 33, 38, 43, 48 } },
        { "Standard",        6, { 23, 28, 33, 38, 43, 48 } },
        { "Half step down",  6, { 22, 27, 32, 37, 42, 47 } },
        { "Whole step down", 6, { 21, 26, 31, 36, 41, 46 } },
        { "Drop A",          6, { 21, 28, 33, 38, 43, 48 } },
        { "Low F♯",          6, { 18, 23, 28, 33, 38, 43 } },
        { "Chromatic",       0, {} } } };

    struct Result
    {
        bool valid = false;
        float frequency = 0.0f;
        int midiNote = 0;           // 69 is the reference A
        float cents = 0.0f;         // deviation from midiNote
        float levelDb = -160.0f;    // RMS over 40 ms, also given without a note
        int string = 0;             // nearest string of the tuning, 0 is the lowest; -1 without strings
        float stringCents = 0.0f;   // deviation from that string, or from midiNote; positive is too high, loosen it
    };

    void prepare (double sampleRate);
    void push (const float*, int n) noexcept;
    Result analyse();
    void setReference (float hz) noexcept { reference.store (clamp (isFinite (hz) ? hz : 440.0f, 420.0f, 460.0f)); }
    void setTuning (int index) noexcept { tuning.store (index >= 0 && index < (int) kTunings.size() ? index : 0); }

private:
    static constexpr int kFifo = 1 << 13, kHistory = 1536;

    void startOver() noexcept;
    void step() noexcept;
    double findCoarse (int& window) noexcept;
    double findFine (double coarse) const noexcept;
    void show (double pitch) noexcept;
    int samples (double ms) const noexcept { return (int) std::lround (ms * 0.001 * rate); }

    // audio thread
    std::array<BiquadCoefs, 3> filter;
    std::array<BiquadState, 3> memory;
    int every = 12, phase = 0;

    SampleFifo fifo { kFifo };
    std::atomic<double> thinRate { 4000.0 };
    std::atomic<int> generation { 0 };
    std::atomic<float> reference { 440.0f };
    std::atomic<int> tuning { 0 };

    // analysing thread
    std::array<float, kHistory> history {}; // newest sample last
    std::array<float, 8> hopLevels {};
    double rate = 4000.0, level = 0.0;      // level: mean square over 40 ms
    int hop = 32, seen = -1;
    bool open = false;
    int age = 0, missing = 0, jumps = 0;    // in samples, hops, hops
    double jumpPitch = 0.0;
    std::array<double, 5> recent {};        // last fine readings in semitones, 69 = 440 Hz
    int recentCount = 0;
    bool shown = false;
    double needle = 0.0, needleSpeed = 0.0, needleMs = 0.0; // semitones, semitones per second, time constant
    int note = 0;
};

} // namespace nyz
