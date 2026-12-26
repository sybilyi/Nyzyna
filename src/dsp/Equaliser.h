#pragma once
#include "core/Filters.h"
#include "core/Smooth.h"
#include <numbers>

namespace nyz
{

/** Graphic equaliser: nine bands with a high and a low cut. The bands are balanced against each other: whatever the
    neighbours do, the response at the frequency of a fader is what the fader says. The filters follow their analogue
    curves up to the end of the spectrum instead of being squeezed there. Flat settings pass the signal bit by bit.
*/
class Equaliser
{
public:
    static constexpr std::array<double, 9> kNine { 32, 65, 125, 250, 500, 1000, 2000, 3500, 5000 };
    static constexpr double kOctave = std::numbers::sqrt2;
    static constexpr std::array<double, 9> kQ { kOctave, kOctave, kOctave, kOctave, kOctave, kOctave, 1.6, 2.2, 1.8 }; // the top ones stand closer

    struct Params
    {
        bool on = true;
        std::array<float, 9> nine {};     // -12..12 dB
        float hpf = 20.0f;                // 20 (out) .. 500 Hz, 12 dB per octave
        float lpf = 20000.0f;             // 1000 .. 20000 (out) Hz, 12 dB per octave

        bool operator== (const Params&) const = default;
    };

    /** The response for the graph, exactly what the filters do. Any thread. */
    class Curve
    {
    public:
        Curve (const Params&, double sampleRate) noexcept;
        double db (double freq) const noexcept;

    private:
        std::array<BiquadCoefs, 11> filter;
        int count = 0;
        double rate;
    };

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

    /** One point of the curve. */
    static double responseDb (const Params& p, double freq, double sampleRate) noexcept { return Curve (p, sampleRate).db (freq); }

    /** What each filter has to do so that all of them together give the values of the faders, dB. */
    static std::array<double, 9> bandGains (const Params&, double sampleRate) noexcept;

private:
    static constexpr int kTick = 8;              // samples between two filter designs while a control moves
    static constexpr int kHighPass = 9, kLowPass = 10; // places of the cuts in the bank of nine

    /** One filter. While its control moves, the coefficients glide in straight lines from one design to the next. */
    struct Band
    {
        Smoothed first, value;   // one after the other, so the movement starts without a corner; dB, or log frequency of a cut
        Ramp mix;                // cuts only: 0 = out
        BiquadCoefs now, slope, next;
        std::array<BiquadState, kMaxChannels> state;
        bool moving = false, resting = true;
    };

    static Params tidy (const Params&) noexcept;
    static BiquadCoefs design (int index, double value, double sampleRate) noexcept;
    void aim() noexcept;
    void snap() noexcept;
    void tick() noexcept;
    void run (float* const* x, int numCh, int n) noexcept;

    Params params;
    std::array<Band, 11> bands;
    Ramp weight;                 // share of the output
    bool running = false;
    double rate = 48000.0;
    int tickPos = 0;
    bool fresh = true, ready = false;
};

} // namespace nyz
