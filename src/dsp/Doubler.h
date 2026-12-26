#pragma once
#include "core/DelayLine.h"
#include "core/Filters.h"
#include "core/Smooth.h"

namespace nyz
{

/** Widens a mono source to a stereo pair, as if the part had been played twice.

    Two copies of the mono sum, one 7 cents higher and one 7 cents lower and both a few ms late, form a side signal that is
    added to the left and subtracted from the right channel. The sum of both outputs is therefore exactly the sum of both
    inputs, and the lows stay in the middle. The dry signal is not delayed.
*/
class Doubler
{
public:
    struct Params { float spread = 50; }; // 0..100

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;

    /** One channel passes unchanged: there is nothing to widen. */
    void process (Audio) noexcept;

private:
    /** A read position that drifts through its range and jumps back with a crossfade. */
    struct Voice
    {
        double from = 0.0, to = 0.0, step = 0.0; // delays in samples
        double delay = 0.0, old = 0.0;
        int fade = 0;                            // samples left

        void start (double part) noexcept;
        double process (const DelayLine&, int fadeLength) noexcept;
    };

    DelayLine line;
    std::array<Voice, 2> voices;
    std::array<BiquadState, 2> lowCut;
    BiquadCoefs cut;
    Ramp amount, fill;
    double powerCoef = 0.0;
    std::array<double, 2> power {};
    int fadeLength = 1;
};

} // namespace nyz
