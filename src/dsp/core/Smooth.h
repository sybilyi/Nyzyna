#pragma once
#include "Common.h"

namespace nyz
{

/** One-pole smoother for control values. next() once per sample (or per sub-block with a matching rate). */
class Smoothed
{
public:
    void prepare (double rate, double ms) noexcept { coef = timeCoef (ms, rate); }
    void snap (double v) noexcept { value = goal = v; }
    void target (double v) noexcept { goal = v; }

    double next() noexcept
    {
        value = goal + (value - goal) * coef;
        if (std::abs (value - goal) < 1.0e-7)
            value = goal;
        return value;
    }

    /** Advances n steps at once and returns the new value. */
    double skip (int n) noexcept
    {
        value = goal + (value - goal) * std::pow (coef, (double) n);
        if (std::abs (value - goal) < 1.0e-7)
            value = goal;
        return value;
    }

    bool settled() const noexcept { return value == goal; }
    double current() const noexcept { return value; }
    double aim() const noexcept { return goal; }

private:
    double value = 0.0, goal = 0.0, coef = 0.0;
};

/** Linear ramp with a fixed duration; ends exactly on the target. */
class Ramp
{
public:
    void prepare (double rate, double ms) noexcept { steps = std::max (1, (int) std::lround (rate * ms * 0.001)); }
    void snap (double v) noexcept { value = goal = v; left = 0; }

    void target (double v) noexcept
    {
        if (v == goal)
            return;
        goal = v;
        left = steps;
        inc = (goal - value) / steps;
    }

    double next() noexcept
    {
        if (left > 0)
        {
            value += inc;
            if (--left == 0)
                value = goal;
        }
        return value;
    }

    bool settled() const noexcept { return left == 0; }
    double current() const noexcept { return value; }
    double aim() const noexcept { return goal; }

private:
    double value = 0.0, goal = 0.0, inc = 0.0;
    int steps = 1, left = 0;
};

/** Runs a block between "off" (dry signal, no CPU) and "on" with an equal-gain crossfade.

    Use:  sw.setOn (x);  sw.process (audio, [&] (Audio a) { fx.process (a); }, [&] { fx.reset(); });
*/
class Switcher
{
public:
    void prepare (const Spec& s, double ms = 12.0)
    {
        mix.prepare (s.sampleRate, ms);
        for (auto& d : dry)
            d.assign ((size_t) s.maxBlock, 0.0f);
    }

    void snap (bool on) noexcept { mix.snap (on ? 1.0 : 0.0); wasIdle = ! on; }
    void setOn (bool on) noexcept { mix.target (on ? 1.0 : 0.0); }
    bool isIdle() const noexcept { return mix.settled() && mix.current() == 0.0; }

    template <typename Process, typename Reset>
    void process (Audio a, Process&& run, Reset&& resetFx) noexcept
    {
        if (isIdle())
        {
            wasIdle = true;
            return;
        }

        if (wasIdle)
        {
            resetFx();
            wasIdle = false;
        }

        if (mix.settled())
        {
            run (a);
            return;
        }

        for (int c = 0; c < a.numCh; ++c)
            std::memcpy (dry[(size_t) c].data(), a.ch[(size_t) c], sizeof (float) * (size_t) a.n);

        run (a);

        for (int i = 0; i < a.n; ++i)
        {
            const auto m = (float) mix.next();
            for (int c = 0; c < a.numCh; ++c)
            {
                auto& y = a.ch[(size_t) c][i];
                y = lerp (dry[(size_t) c][(size_t) i], y, m);
            }
        }
    }

private:
    Ramp mix;
    std::array<std::vector<float>, kMaxChannels> dry;
    bool wasIdle = true;
};

} // namespace nyz
