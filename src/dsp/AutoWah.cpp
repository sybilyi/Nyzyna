#include "AutoWah.h"

namespace nyz
{
namespace
{
const double kClosed = std::log2 (90.0);                                              // octaves; near the low strings
const double kTopLow = std::log2 (300.0), kTopSpan = std::log2 (3200.0 / 300.0);       // highest cutoff over Range
constexpr double kResonance = 4.0;
constexpr double kSpanDb = 36.0;      // from closed to fully open
constexpr double kHoldMs = 33.0;      // one period of a low B, so the filter does not purr
}

void AutoWah::prepare (const Spec& s)
{
    fs = s.sampleRate;
    filter.prepare (fs);
    held.prepare (fs, kHoldMs);
    for (auto* k : { &sensitivity, &range })
        k->prepare (fs, 12.0);
    setParams ({});
    reset();
}

void AutoWah::reset() noexcept
{
    filter.reset();
    held.reset();
    position = 0.0;
    fresh = true;
}

void AutoWah::setParams (const Params& p) noexcept
{
    sensitivity.target (clamp (p.sensitivity * 0.01, 0.0, 1.0));
    range.target (clamp (p.range * 0.01, 0.0, 1.0));
    attack = timeCoef (clamp (p.attack, 1.0f, 100.0f), fs);
    decay = timeCoef (clamp (p.decay, 30.0f, 1000.0f), fs);
}

void AutoWah::process (Audio a) noexcept
{
    if (fresh)
        for (auto* k : { &sensitivity, &range })
            k->snap();
    fresh = false;

    for (int i = 0; i < a.n; ++i)
    {
        double peak = 0.0;
        for (int c = 0; c < a.numCh; ++c)
        {
            float& x = a.ch[(size_t) c][i];
            x = sanitise (x);
            peak = std::max (peak, (double) std::abs (x));
        }

        // 100 % sensitivity opens fully on a gentle note, 0 % only starts to move on a very hard one.
        const double closedDb = -26.0 - 40.0 * sensitivity.next();
        const double goal = clamp ((gainToDb (held.process (peak)) - closedDb) / kSpanDb, 0.0, 1.0);
        position = goal + (position - goal) * (goal > position ? attack : decay);

        const double top = kTopLow + kTopSpan * range.next();
        filter.tune (std::exp2 (lerp (kClosed, top, position)), kResonance);
        for (int c = 0; c < a.numCh; ++c)
        {
            float& x = a.ch[(size_t) c][i];
            x = (float) filter.process (c, x);
        }
    }
}

} // namespace nyz
