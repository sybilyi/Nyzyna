#pragma once
// Signals and measurements shared by the DSP tests.
#include "../../src/dsp/core/Common.h"
#include "../../src/dsp/core/Fft.h"
#include <functional>

namespace sig
{
using Buffer = std::vector<float>;

inline Buffer sine (double freq, double ampl, double seconds, double sr, double phase = 0.0)
{
    Buffer b ((size_t) std::lround (seconds * sr));
    for (size_t i = 0; i < b.size(); ++i)
        b[i] = (float) (ampl * std::sin (phase + nyz::kTwoPi * freq * (double) i / sr));
    return b;
}

inline Buffer silence (double seconds, double sr) { return Buffer ((size_t) std::lround (seconds * sr), 0.0f); }

/** Deterministic white noise. */
inline Buffer noise (double ampl, double seconds, double sr, std::uint32_t seed = 1)
{
    Buffer b ((size_t) std::lround (seconds * sr));
    for (auto& x : b)
    {
        seed = seed * 1664525u + 1013904223u;
        x = (float) (ampl * ((double) seed / 2147483648.0 - 1.0));
    }
    return b;
}

/** Decaying harmonic tone, a stand-in for a plucked bass string. */
inline Buffer pluck (double freq, double ampl, double seconds, double sr)
{
    Buffer b ((size_t) std::lround (seconds * sr));
    for (int h = 1; h <= 14; ++h)
        for (size_t i = 0; i < b.size(); ++i)
        {
            const double t = (double) i / sr;
            b[i] += (float) (ampl * 0.55 / h * std::min (1.0, t / 0.003) * std::exp (-t * (0.8 + 0.7 * h)) * std::sin (nyz::kTwoPi * freq * h * t));
        }
    return b;
}

inline double rms (const Buffer& b, size_t from = 0, size_t to = ~size_t (0))
{
    to = std::min (to, b.size());
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) b[i] * b[i];
    return to > from ? std::sqrt (s / (double) (to - from)) : 0.0;
}

inline double rmsDb (const Buffer& b, size_t from = 0, size_t to = ~size_t (0)) { return nyz::gainToDb (rms (b, from, to)); }
inline double peak (const Buffer& b, size_t from = 0)
{
    double p = 0.0;
    for (size_t i = from; i < b.size(); ++i)
        p = std::max (p, (double) std::abs (b[i]));
    return p;
}

inline bool allFinite (const Buffer& b)
{
    for (float x : b)
        if (! nyz::isFinite (x))
            return false;
    return true;
}

/** Amplitude of one frequency, measured with a Hann window over [from, end). A sine of amplitude A gives A. */
inline double tone (const Buffer& b, double freq, double sr, size_t from = 0)
{
    const size_t n = b.size() - from;
    std::complex<double> acc = 0.0;
    double norm = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (nyz::kTwoPi * ((double) i + 0.5) / (double) n);
        acc += w * (double) b[from + i] * std::polar (1.0, -nyz::kTwoPi * freq * (double) i / sr);
        norm += w;
    }
    return 2.0 * std::abs (acc) / norm;
}
inline double toneDb (const Buffer& b, double freq, double sr, size_t from = 0) { return nyz::gainToDb (tone (b, freq, sr, from)); }

/** Total harmonic distortion as a ratio (harmonics 2..last below 20 kHz against the fundamental). */
inline double thd (const Buffer& b, double freq, double sr, size_t from = 0, int last = 20)
{
    double s = 0.0;
    for (int h = 2; h <= last && h * freq < std::min (20000.0, sr * 0.49); ++h)
        s += std::pow (tone (b, freq * h, sr, from), 2.0);
    return std::sqrt (s) / tone (b, freq, sr, from);
}

/** Amplitude spectrum in dB of the last `size` samples, bin k is k * sr / size. Blackman-Harris window: its side lobes
    stay below -92 dB, a Hann window would hide aliasing under its own skirts. */
inline std::vector<double> spectrumDb (const Buffer& b, int size)
{
    nyz::RealFft fft (size);
    Buffer x ((size_t) size, 0.0f);
    const size_t from = b.size() > (size_t) size ? b.size() - (size_t) size : 0;
    for (size_t i = 0; i < (size_t) size && from + i < b.size(); ++i)
    {
        const double p = nyz::kTwoPi * (double) i / size;
        x[i] = b[from + i] * (float) (0.35875 - 0.48829 * std::cos (p) + 0.14128 * std::cos (2 * p) - 0.01168 * std::cos (3 * p));
    }
    std::vector<std::complex<float>> bins ((size_t) fft.numBins());
    fft.forward (x.data(), bins.data());
    std::vector<double> out;
    for (auto c : bins)
        out.push_back (nyz::gainToDb ((double) std::abs (c) * 2.0 / (0.35875 * size)));
    return out;
}

/** Highest component that is not a harmonic of `freq`, relative to the fundamental, in dB. Shows aliasing.
    Choose freq so that no harmonic folds onto another harmonic, for example 1234.5 Hz at 48 kHz. */
inline double aliasDb (const Buffer& b, double freq, double sr, double from = 20.0, double to = 20000.0)
{
    const int size = 1 << 15;
    const auto s = spectrumDb (b, size);
    const double bin = sr / size;
    double worst = -200.0, fundamental = -200.0;
    for (size_t k = 1; k < s.size(); ++k)
    {
        const double f = (double) k * bin;
        const double distance = std::abs (f - std::round (f / freq) * freq);
        if (std::abs (f - freq) < 4 * bin)
            fundamental = std::max (fundamental, s[k]);
        if (f >= from && f <= to && distance > 8 * bin)
            worst = std::max (worst, s[k]);
    }
    return worst - fundamental;
}

/** Runs any in-place processor over a buffer in blocks (sizes cycle through `blocks`), mono. */
template <typename Fx>
void run (Fx& fx, Buffer& b, std::vector<int> blocks = { 512 })
{
    size_t pos = 0, k = 0;
    while (pos < b.size())
    {
        const int n = (int) std::min ((size_t) blocks[k++ % blocks.size()], b.size() - pos);
        nyz::Audio a { { b.data() + pos, nullptr }, 1, n };
        fx.process (a);
        pos += (size_t) n;
    }
}

template <typename Fx>
void runStereo (Fx& fx, Buffer& l, Buffer& r, std::vector<int> blocks = { 512 })
{
    size_t pos = 0, k = 0;
    while (pos < l.size())
    {
        const int n = (int) std::min ((size_t) blocks[k++ % blocks.size()], l.size() - pos);
        nyz::Audio a { { l.data() + pos, r.data() + pos }, 2, n };
        fx.process (a);
        pos += (size_t) n;
    }
}

/** Largest energy of the second difference in any 1 ms window, in dB. A click stands far above a smooth signal:
    compare a run with a parameter jump against the same run without it. */
inline double clickDb (const Buffer& b, double sr, size_t from = 8, size_t to = ~size_t (0))
{
    to = std::min (to, b.size());
    const size_t win = (size_t) std::max (8.0, sr * 0.001);
    double worst = 0.0;
    for (size_t s = std::max<size_t> (from, 2); s + win <= to; s += win / 2)
    {
        double e = 0.0;
        for (size_t i = s; i < s + win; ++i)
        {
            const double d = (double) b[i] - 2.0 * b[i - 1] + b[i - 2];
            e += d * d;
        }
        worst = std::max (worst, std::sqrt (e / (double) win));
    }
    return nyz::gainToDb (worst);
}

/** Magnitude response in dB of a linear block at one frequency, measured with a quiet sine. */
template <typename Fx>
double gainAt (Fx& fx, double freq, double sr, double ampl = 0.05)
{
    auto x = sine (freq, ampl, std::max (0.5, 24.0 / freq), sr);
    fx.reset();
    run (fx, x);
    return nyz::gainToDb (tone (x, freq, sr, x.size() / 2) / ampl);
}
} // namespace sig
