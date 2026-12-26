#include "Gate.h"

namespace nyz
{
namespace
{
constexpr double kHysteresis = 0.501;  // closes 6 dB below the threshold
constexpr double kPeriodMs = 40.0;     // longer than one period of a low B
constexpr double kHoldMs = 50.0;
constexpr double kQuickMs = 0.3;       // opening for a new note
constexpr double kGentleMs = 25.0;     // opening because the knob moved in the middle of a sound
constexpr double kFadeDbPerMs = -60.0 / 250.0;
constexpr double kSilent = 1.0e-4;
}

void Gate::prepare (const Spec& s)
{
    const double fs = s.sampleRate;
    rumble = design::highPass (fs, 30.0);
    for (auto& c : channels)
        c.hiss.set (6000.0, fs);
    recent.prepare (fs, kPeriodMs);
    hold = (int) std::lround (fs * kHoldMs * 0.001);
    quick = timeCoef (kQuickMs, fs);
    gentle = timeCoef (kGentleMs, fs);
    closing = dbToGain (kFadeDbPerMs * 1000.0 / fs);
    setParams ({});
    reset();
}

void Gate::reset() noexcept
{
    for (auto& c : channels)
    {
        c.rumble.reset();
        c.hiss.reset();
    }
    recent.reset();
    recentLevel = gain = 0.0;
    holdLeft = 0;
    open = false;
}

void Gate::setParams (const Params& p) noexcept
{
    threshold = dbToGain (clamp (p.threshold, -80.0f, -20.0f));
}

void Gate::process (Audio a) noexcept
{
    for (int i = 0; i < a.n; ++i)
    {
        double level = 0.0;
        for (int c = 0; c < a.numCh; ++c)
        {
            float& x = a.ch[(size_t) c][i];
            x = sanitise (x);
            auto& ch = channels[(size_t) c];
            level = std::max (level, std::abs (ch.hiss.lowPass (ch.rumble.process (rumble, x))));
        }

        const double before = recentLevel;
        recentLevel = recent.process (level);

        if (level > threshold)
        {
            if (! open)
                opening = before > threshold ? gentle : quick; // already this loud: the threshold came down
            open = true;
            holdLeft = hold;
        }
        else if (open)
        {
            if (recentLevel >= threshold * kHysteresis)
                holdLeft = hold;
            else if (--holdLeft <= 0)
                open = false;
        }

        if (open)
        {
            gain = 1.0 + (gain - 1.0) * opening;
            if (gain > 1.0 - 1.0e-6)
                gain = 1.0;
        }
        else
        {
            gain *= closing;
            if (gain < kSilent)
                gain = 0.0;
        }

        for (int c = 0; c < a.numCh; ++c)
            a.ch[(size_t) c][i] *= (float) gain;
    }
}

} // namespace nyz
