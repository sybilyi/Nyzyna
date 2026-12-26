#pragma once
#include "Gate.h"
#include "core/DelayLine.h"

namespace nyz
{

/** Chorus for bass: only the band above 180 Hz is modulated, so the low end stays in tune, in place and in mono.
    Two taps move against each other; Stereo sends one to each side, otherwise both sides get both.
*/
class Chorus
{
public:
    struct Params { float rate = 0.8f, depth = 45.0f, mix = 40.0f; bool stereo = true; }; // Hz 0.05..8, 0..100, 0..100

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    struct Channel
    {
        std::array<BiquadState, 2> low, high;
        DelayLine line;
    };

    std::array<Channel, kMaxChannels> channels;
    BiquadCoefs lowPass, highPass;
    fx::Knob dry, wet, own, other, sweep; // gains of the direct sound, the effect, both taps; travel in samples
    Ramp engaged, start;                  // true dry signal at Mix 0; soft start of the taps after reset()
    double fs = 48000.0, phaseStep = 0.0, phase = 0.0, lfo = 0.0, rounding = 0.0;
    bool fresh = true;
};

} // namespace nyz
