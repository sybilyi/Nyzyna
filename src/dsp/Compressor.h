#pragma once
#include "Gate.h"

namespace nyz
{

/** Compressor pedal. One knob lowers the threshold, raises the ratio and adds make-up gain together.
    Both channels share one detector, so the stereo image stands still. No delay, so Blend never comb-filters.
*/
class Compressor
{
public:
    struct Params { float comp = 40.0f, level = 0.0f, blend = 100.0f; }; // 0..100, dB -12..12, 0..100

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    fx::PeakHold held;
    fx::Knob comp, level, blend;
    double attack = 0.0, release = 0.0, wanted = 0.0, reduction = 0.0; // dB
    bool fresh = true;
};

} // namespace nyz
