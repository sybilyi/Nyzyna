#pragma once
#include "Overdrive.h"

namespace nyz
{

/** Fuzz pedal: a booster into two silicon clipping stages with a mild mid scoop. Sustains for a long time, the
    output hardly depends on how hard the string is hit.
*/
class Fuzz
{
public:
    struct Params { float gain = 60, level = 50, tone = 50, mix = 100; }; // 0..100

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    struct Channel
    {
        Oversampler os;
        shaper::Smear boost, first, second;
        OnePole hpA, lpA, hpB, lpB, dark, bright, out, turn;
        double dry1 = 0.0, dry2 = 0.0;
    };

    void updateControls() noexcept;
    void render (Channel&, float* x, int n, std::array<Ramp, 4>&) noexcept;

    shaper::SegmentCurve booster, cell;
    std::array<Channel, kMaxChannels> channels;
    std::array<Smoothed, 4> knobs; // gain, level, tone, mix; advance once per control step
    std::array<Ramp, 4> ramps;          // straight lines between two control steps
    int step = 16, phase = 0;
    bool fresh = true, tablesReady = false;
};

} // namespace nyz
