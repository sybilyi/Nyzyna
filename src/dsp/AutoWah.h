#pragma once
#include "Gate.h"

namespace nyz
{

/** Voice of both wah pedals: a resonant low-pass, because a band-pass would take the bottom out of a bass. */
class WahFilter
{
public:
    void prepare (double sampleRate) noexcept { fs = sampleRate; reset(); }
    void reset() noexcept { for (auto& f : filters) f.reset(); }

    /** Both channels, every sample. The resonance is lower where it would sit on the fundamentals of the strings. */
    void tune (double hz, double resonance) noexcept
    {
        const double q = lerp (2.0, resonance, clamp (std::log2 (hz / 90.0) / 1.5, 0.0, 1.0));
        for (auto& f : filters)
            f.set (hz, q, fs);
    }

    double process (int channel, double x) noexcept { return limit (filters[(size_t) channel].process (x).lp); }

    /** Untouched up to half scale, never above full scale. */
    static double limit (double x) noexcept
    {
        const double m = std::abs (x);
        return m <= 0.5 ? x : std::copysign (0.5 + 0.5 * fastTanh (2.0 * m - 1.0), x);
    }

private:
    std::array<Svf, kMaxChannels> filters;
    double fs = 48000.0;
};

/** Envelope filter: the harder the string is hit, the further the low-pass opens. Both channels move together. */
class AutoWah
{
public:
    struct Params { float sensitivity = 50.0f, range = 60.0f, attack = 10.0f, decay = 200.0f; }; // 0..100, 0..100, ms, ms

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    WahFilter filter;
    fx::PeakHold held;
    fx::Knob sensitivity, range;
    double fs = 48000.0, attack = 0.0, decay = 0.0, position = 0.0;
    bool fresh = true;
};

} // namespace nyz
