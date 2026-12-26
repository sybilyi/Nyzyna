#pragma once
#include "Tuner.h" // pitch::findPeriod
#include "core/Smooth.h"

namespace nyz
{

/** Octave pedal in the manner of the analogue dividers: a filter isolates the fundamental, a flip-flop halves its
    frequency, and the filtered wave with alternating sign is the sub voice. Monophonic, no latency, the dry signal is
    never touched.

    What the analogue ones lack is a guard: autocorrelation finds the period every 2.5 ms and keeps the filter on the
    fundamental, so a strong 2nd partial or a dying note does not throw the sub up an octave.
*/
class Octaver
{
public:
    struct Params { float oct1 = 70, oct2 = 0, dry = 100; }; // 0..100

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    static constexpr int kHistory = 320; // 72 ms at the thinned-out rate

    /** Low-pass whose cutoff moves every sample; g is tan (pi f / fs), shared by the sections of a filter. */
    struct Section
    {
        double s1 = 0.0, s2 = 0.0;
        double lowPass (double x, double g, double k) noexcept
        {
            const double a1 = 1.0 / (1.0 + g * (g + k)), v3 = x - s2;
            const double v1 = a1 * (s1 + g * v3), v2 = s2 + g * v1;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            return v2;
        }
    };

    struct Channel
    {
        // audio path of the control signal
        BiquadState rumble, thin1, thin2;
        Section track1, track2;
        double cutoff = 160.0, envelope = 0.0, whole = 0.0;

        // guard
        std::array<float, kHistory> history {};
        int thinPhase = 0, hopPhase = 0, unsure = 0;
        double period = 0.0; // in samples, 0 = unknown

        // divider
        bool rising = true;
        double crest = 0.0, trough = 0.0;           // extremes of the current half wave
        double crestLevel = 0.0, troughLevel = 0.0; // last complete ones, as positive heights
        double smoothCrest = 0.0, smoothTrough = 0.0;
        double sign1 = 1.0, sign2 = 1.0, smoothSign1 = 1.0, smoothSign2 = 1.0;
        int sinceFlip1 = 1 << 20, sinceFlip2 = 1 << 20;
        double match = 1.0;

        // output filters
        BiquadState low1b, low2b, sub1, sub2;
        OnePole low1a, low2a;
    };

    void guard (Channel&) noexcept;
    void divide (Channel&, const Channel& other, double t) noexcept;
    std::array<double, 2> voices (Channel&, const Channel& other, double x) noexcept;

    std::array<Channel, kMaxChannels> channels;
    std::array<Smoothed, 3> gains; // oct1, oct2, dry
    BiquadCoefs rumbleHp, thinLp1, thinLp2, low1, low2, subHp;
    double sr = 48000.0, thinRate = 4000.0;
    int every = 12;
    double cutoffStep = 0, envUp = 0, envDown = 0, signStep = 0, levelStep = 0, matchStep = 0, letGo = 0;
};

} // namespace nyz
