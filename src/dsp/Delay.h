#pragma once
#include "Gate.h"
#include "core/DelayLine.h"

namespace nyz
{

/** Tape-style echo. Filters and tape saturation sit inside the loop; its gain never exceeds one.

    A new time fades from the old tap to the new one. With Tape Mod up, a change of at most 300 ms glides instead,
    like a machine changing speed.
*/
class Delay
{
public:
    struct Params
    {
        float mix = 25.0f, timeMs = 380.0f, feedback = 30.0f, tone = 50.0f, sat = 20.0f, mod = 15.0f; // time 7..6000 ms, rest 0..100
        bool pingPong = false;
    };

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    struct Channel
    {
        DelayLine line;
        OnePole lows, highs;
    };

    /** One reading position, in samples. The wobble moves in straight lines between two control steps. */
    struct Tap
    {
        double length = 0.0, speed = 0.0, wobble = 0.0, slope = 0.0;
        double delay() const noexcept { return length + wobble; }
    };

    void updateControls() noexcept;
    void glide() noexcept;
    double wobble (double length, std::int64_t when) const noexcept;
    float read (const DelayLine&, double delay) const noexcept;

    std::array<Channel, kMaxChannels> channels;
    Tap current, next;
    fx::Knob dry, wet, feedback, ceiling; // once per sample
    fx::Knob tone, mod;                   // once per control step
    Ramp pingPong, start;
    double fs = 48000.0, target = 0.0, fade = 0.0, fadeStep = 0.0, inertia = 0.0, pull = 0.0, push = 0.0, depth = 0.0;
    std::int64_t time = 0; // samples written since reset(); older ones are never read, so reset() need not clear them
    int step = 32, phase = 0;
    bool fading = false, gliding = false, fresh = true;
};

} // namespace nyz
