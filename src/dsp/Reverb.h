#pragma once
#include "Gate.h"
#include "core/DelayLine.h"

namespace nyz
{

/** Hall for bass: 200 Hz low cut, three diffusion steps and a network of eight delay lines whose loss depends on
    frequency. Size changes every delay with a slow fade, so it neither clicks nor bends the pitch.
*/
class Reverb
{
public:
    struct Params { float size = 45.0f, tone = 50.0f, mix = 20.0f; }; // 0..100

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    static constexpr size_t kLines = 8, kSteps = 3;
    using Row = std::array<float, kLines>;

    /** Everything that depends on Size. The loss also depends on Tone. */
    struct Room
    {
        double size = 0.0, makeup = 0.0;
        std::array<std::array<int, kLines>, kSteps> diffuser {};
        std::array<int, kLines> line {};
        Row gain {}, pole {};
    };

    Room build (double roomSize) const noexcept;
    void updateLoss (Room&) const noexcept;
    void updateControls() noexcept;

    std::array<std::array<DelayLine, kLines>, kSteps> diffusers;
    std::array<DelayLine, kLines> lines;
    std::array<BiquadState, kMaxChannels> cut;
    std::array<OnePole, kMaxChannels> colour;
    BiquadCoefs lowCut;

    Room current, next;
    Row gain {}, gainGoal {}, pole {}, poleGoal {}, damped {};
    fx::Knob dry, wet, tone;
    Ramp start;
    std::array<double, 4> wander {}, wanderSlope {}; // slow movement of every second line, samples
    double fs = 48000.0, size = 0.0, fade = 0.0, fadeStep = 0.0;
    float follow = 0.0f;
    std::int64_t time = 0;       // samples since reset()
    int step = 32, phase = 0;    // samples between two control updates
    bool fading = false, fresh = true;
};

} // namespace nyz
