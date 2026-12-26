#pragma once
#include "core/Common.h"

namespace nyz
{

/** Nyzyna Drive: a bass preamp with an overdriven path next to a clean one.

    Both paths live inside one oversampled region (about 192 kHz at every host rate). The clean path carries an
    all-pass with the phase of the driven path's low-pass, so the two add up without notches at any blend.
    Level reference: 1.0 is 4.467 V at the jack.
*/
class AmpDrive
{
public:
    struct Params
    {
        bool vintage = false;                             // character switch: Modern / Vintage
        float master = 5, blend = 50, level = 5, drive = 4; // 0..10, blend 0..100 %
        int attack = 1, grunt = 1;                        // 0 cut, 1 flat, 2 boost

        struct Eq
        {
            float bass = 0, loMid = 0, hiMid = 0, treble = 0; // dB, +/-12
            int loMidFreq = 1;                                // 200 / 400 / 800 Hz
            int hiMidFreq = 1;                                // 1 / 2 / 4 kHz
        };
        Eq eq, distEq;
        bool distortion = true; // off: only the clean path is heard, blend is ignored
        bool eqLink = true;     // on: eq works on both paths; off: distEq works on the driven one
    };

    AmpDrive();
    ~AmpDrive();

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

    /** How hard the overdrive works, 0..1, smoothed. Any thread. */
    float glow() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace nyz
