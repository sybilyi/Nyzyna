#pragma once
#include "core/Common.h"

namespace nyz
{

/** Nyzyna Split: compressed low band, overdriven mid band around 400 Hz, overdriven high band.

    All three bands share one phase curve for every handle position, so they add up without notches.
    Level reference: 1.0 is 4.467 V at the jack.

    Cabinet: the low band must not pass through it. The chain calls processSplit(), sends mid + high through the
    cabinet, delays the low band by the cabinet's latency (if any) and adds it back before the equaliser.
*/
class AmpSplit
{
public:
    struct Params
    {
        bool lowOn = true;
        float comp = 50, lowPass = 200, lowLevel = 0; // 0..100, 70..400 Hz, -24..12 dB
        bool midOn = true;
        float midDrive = 50, midLevel = -6;           // 0..100, -24..12 dB
        bool highOn = true;
        float highDrive = 50, highPass = 800, highLevel = -6; // 0..100, 100..2000 Hz, -24..12 dB
    };

    AmpSplit();
    ~AmpSplit();

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;

    /** The sum of all bands, in place. */
    void process (Audio) noexcept;

    /** a: input, replaced by mid + high. low: receives the low band; same channels and length, other buffers.
        Both outputs have the same delay. a + low equals the result of process(). */
    void processSplit (Audio a, Audio low) noexcept;

    /** Gain reduction of the low band's compressor in dB, 0 or positive, the larger of two channels. Any thread. */
    float gainReductionDb() const noexcept;

    /** Linear response in dB for the graph: crossover filters, levels and switches, without compression and drive.
        The drives are level-matched at a normal playing level, so that is also where the bands sit when played.
        A band that is off reads -120 dB. Any thread. */
    struct Response { float low, mid, high, sum; };
    static Response response (double freq, const Params&) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace nyz
