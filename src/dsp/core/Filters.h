#pragma once
#include "Common.h"

namespace nyz
{

/** Normalised second-order section: H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2). */
struct BiquadCoefs
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

    std::complex<double> response (double freq, double sampleRate) const noexcept
    {
        const auto z = std::polar (1.0, -kTwoPi * freq / sampleRate);
        return (b0 + z * (b1 + z * b2)) / (1.0 + z * (a1 + z * a2));
    }

    double magnitudeDb (double freq, double sampleRate) const noexcept
    {
        return gainToDb (std::abs (response (freq, sampleRate)));
    }
};

/** Transposed direct form II memory for one channel. */
struct BiquadState
{
    double z1 = 0.0, z2 = 0.0;

    void reset() noexcept { z1 = z2 = 0.0; }

    double process (const BiquadCoefs& c, double x) noexcept
    {
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
};

/** Bilinear designs after R. Bristow-Johnson's cookbook, plus first-order sections. Frequencies are kept below Nyquist. */
namespace design
{
    inline double safeFreq (double f, double sr) noexcept { return clamp (f, 1.0, 0.49 * sr); }

    inline BiquadCoefs normalise (double b0, double b1, double b2, double a0, double a1, double a2) noexcept
    {
        const double k = 1.0 / a0;
        return { b0 * k, b1 * k, b2 * k, a1 * k, a2 * k };
    }

    struct Common { double cw, alpha; };
    inline Common common (double sr, double f, double q) noexcept
    {
        const double w = kTwoPi * safeFreq (f, sr) / sr;
        return { std::cos (w), std::sin (w) / (2.0 * q) };
    }

    inline BiquadCoefs lowPass (double sr, double f, double q = std::numbers::sqrt2 / 2) noexcept
    {
        const auto [c, al] = common (sr, f, q);
        return normalise ((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }

    inline BiquadCoefs highPass (double sr, double f, double q = std::numbers::sqrt2 / 2) noexcept
    {
        const auto [c, al] = common (sr, f, q);
        return normalise ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }

    /** Band-pass with 0 dB peak. */
    inline BiquadCoefs bandPass (double sr, double f, double q) noexcept
    {
        const auto [c, al] = common (sr, f, q);
        return normalise (al, 0, -al, 1 + al, -2 * c, 1 - al);
    }

    inline BiquadCoefs notch (double sr, double f, double q) noexcept
    {
        const auto [c, al] = common (sr, f, q);
        return normalise (1, -2 * c, 1, 1 + al, -2 * c, 1 - al);
    }

    inline BiquadCoefs allPass (double sr, double f, double q) noexcept
    {
        const auto [c, al] = common (sr, f, q);
        return normalise (1 - al, -2 * c, 1 + al, 1 + al, -2 * c, 1 - al);
    }

    inline BiquadCoefs peak (double sr, double f, double q, double db) noexcept
    {
        const double A = std::pow (10.0, db / 40.0);
        const auto [c, al] = common (sr, f, q);
        return normalise (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }

    /** slope 1 is the steepest shelf without overshoot. */
    inline BiquadCoefs lowShelf (double sr, double f, double db, double slope = 1.0) noexcept
    {
        const double A = std::pow (10.0, db / 40.0);
        const double w = kTwoPi * safeFreq (f, sr) / sr, c = std::cos (w);
        const double al = std::sin (w) / 2 * std::sqrt ((A + 1 / A) * (1 / slope - 1) + 2), r = 2 * std::sqrt (A) * al;
        return normalise (A * ((A + 1) - (A - 1) * c + r), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - r),
                          (A + 1) + (A - 1) * c + r, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - r);
    }

    inline BiquadCoefs highShelf (double sr, double f, double db, double slope = 1.0) noexcept
    {
        const double A = std::pow (10.0, db / 40.0);
        const double w = kTwoPi * safeFreq (f, sr) / sr, c = std::cos (w);
        const double al = std::sin (w) / 2 * std::sqrt ((A + 1 / A) * (1 / slope - 1) + 2), r = 2 * std::sqrt (A) * al;
        return normalise (A * ((A + 1) + (A - 1) * c + r), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - r),
                          (A + 1) - (A - 1) * c + r, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - r);
    }

    inline BiquadCoefs onePoleLowPass (double sr, double f) noexcept
    {
        const double k = std::tan (kPi * safeFreq (f, sr) / sr), n = 1 / (1 + k);
        return { k * n, k * n, 0, (k - 1) * n, 0 };
    }

    inline BiquadCoefs onePoleHighPass (double sr, double f) noexcept
    {
        const double k = std::tan (kPi * safeFreq (f, sr) / sr), n = 1 / (1 + k);
        return { n, -n, 0, (k - 1) * n, 0 };
    }

    /** Bilinear transform of an analogue section (B0 + B1 s + B2 s^2) / (A0 + A1 s + A2 s^2), no prewarping. */
    inline BiquadCoefs fromAnalogue (double sr, double B0, double B1, double B2, double A0, double A1, double A2) noexcept
    {
        const double k = 2 * sr, k2 = k * k;
        return normalise (B0 + B1 * k + B2 * k2, 2 * B0 - 2 * B2 * k2, B0 - B1 * k + B2 * k2,
                          A0 + A1 * k + A2 * k2, 2 * A0 - 2 * A2 * k2, A0 - A1 * k + A2 * k2);
    }
}

/** Topology-preserving state-variable filter (Zavalishin). Cutoff and Q may change every sample. */
class Svf
{
public:
    struct Out { double lp, bp, hp; };

    void set (double f, double q, double sr) noexcept
    {
        g = std::tan (kPi * clamp (f, 1.0, 0.49 * sr) / sr);
        k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    /** lp and hp have unity pass-band gain, bp peaks at Q (multiply by 1/Q for 0 dB). */
    Out process (double x) noexcept
    {
        const double v3 = x - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        return { v2, v1, x - k * v1 - v2 };
    }

    double damping() const noexcept { return k; }
    void reset() noexcept { ic1 = ic2 = 0.0; }

private:
    double g = 0.1, k = 1.0, a1 = 1.0, a2 = 0.0, a3 = 0.0, ic1 = 0.0, ic2 = 0.0;
};

/** First-order topology-preserving low-pass; hp = x - lp. */
class OnePole
{
public:
    void set (double f, double sr) noexcept
    {
        const double g = std::tan (kPi * clamp (f, 0.01, 0.49 * sr) / sr);
        G = g / (1.0 + g);
    }

    double lowPass (double x) noexcept
    {
        const double v = (x - s) * G, y = v + s;
        s = y + v;
        return y;
    }

    double highPass (double x) noexcept { return x - lowPass (x); }
    void reset (double value = 0.0) noexcept { s = value; }

private:
    double G = 0.1, s = 0.0;
};

} // namespace nyz
