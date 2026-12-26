#include "DigitalWah.h"

namespace nyz
{
namespace
{
constexpr double kLowestHz = 100.0, kHighestHz = 2500.0;
constexpr double kResonance = 5.0;
constexpr double kGlideMs = 3.0;   // an instant step would click
constexpr double kCycle = 8.0;     // quarter notes; whole number of rounds for every interval

double wrap (double quarter) noexcept
{
    const double r = quarter - kCycle * std::floor (quarter / kCycle);
    return r < kCycle ? r : 0.0;
}
}

void DigitalWah::prepare (const Spec& s)
{
    fs = s.sampleRate;
    filter.prepare (fs);
    glide = timeCoef (kGlideMs, fs);
    setParams ({});
    reset();
}

void DigitalWah::reset() noexcept
{
    filter.reset();
    clock = 0.0;
    shown.store (0, std::memory_order_relaxed);
    fresh = true;
}

void DigitalWah::setParams (const Params& p) noexcept
{
    for (size_t k = 0; k < pitch.size(); ++k)
        pitch[k] = std::log2 (expMap (clamp (p.step[k] * 0.01, 0.0, 1.0), kLowestHz, kHighestHz));
    stepsPerQuarter = 1 << clamp (p.interval, 0, 2);
    perSample = clamp (p.bpm, 10.0, 1000.0) / (60.0 * fs);
}

void DigitalWah::setPosition (double quarterNotes, bool playing) noexcept
{
    if (! playing || ! isFinite (quarterNotes))
        return;

    // Differences below half a sample are rounding of the host; following them would make an edge flicker.
    const double p = wrap (quarterNotes), off = std::abs (p - clock);
    if (std::min (off, kCycle - off) > 0.5 * perSample)
        clock = p;
}

void DigitalWah::process (Audio a) noexcept
{
    int step = 0;
    for (int i = 0; i < a.n; ++i)
    {
        step = (int) (clock * stepsPerQuarter + 1.0e-7) & 7;
        clock += perSample;
        if (clock >= kCycle)
            clock -= kCycle;

        const double goal = pitch[(size_t) step];
        current = fresh ? goal : goal + (current - goal) * glide;
        fresh = false;

        filter.tune (std::exp2 (current), kResonance);
        for (int c = 0; c < a.numCh; ++c)
        {
            float& x = a.ch[(size_t) c][i];
            x = (float) filter.process (c, sanitise (x));
        }
    }
    if (a.n > 0)
        shown.store (step, std::memory_order_relaxed);
}

} // namespace nyz
