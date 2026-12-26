#include "Doubler.h"

namespace nyz
{
namespace
{
// One read position covers 7 ms with a short blend at its end, so the last copy of a pick is over after 26 ms. The two
// ranges do not overlap: when both copies have the same delay they cancel, and the width is gone for a moment.
constexpr double kCents = 7.0;
constexpr double kNearDelay = 11.0, kFarDelay = 19.0, kRange = 7.0; // ms
constexpr double kBlend = 100.0;      // ms
constexpr double kLowCut = 150.0;     // Hz
constexpr double kMostSide = 0.8;     // side against mid at spread 100
}

void Doubler::Voice::start (double part) noexcept
{
    delay = old = from + (to - from) * part;
    fade = 0;
}

double Doubler::Voice::process (const DelayLine& line, int fadeLength) noexcept
{
    delay += step;
    old += step;
    if (step > 0.0 ? delay >= to : delay <= to)
    {
        old = delay;
        delay = from;
        fade = fadeLength;
    }
    if (fade == 0)
        return line.cubic (delay);
    const double phase = 0.5 * kPi * (double) fade-- / fadeLength;
    return std::cos (phase) * line.cubic (delay) + std::sin (phase) * line.cubic (old);
}

void Doubler::prepare (const Spec& s)
{
    const double ms = 0.001 * s.sampleRate, up = std::exp2 (kCents / 1200.0) - 1.0, down = 1.0 - std::exp2 (-kCents / 1200.0);
    fadeLength = std::max (1, (int) std::lround (kBlend * ms));
    line.prepare ((int) ((kFarDelay + kRange) * ms + down * fadeLength) + 8); // the old position drifts on while it fades
    voices[0] = { (kNearDelay + kRange) * ms, kNearDelay * ms, -up }; // higher: the delay shrinks
    voices[1] = { kFarDelay * ms, (kFarDelay + kRange) * ms, down };  // lower: it grows
    cut = design::highPass (s.sampleRate, kLowCut); // twice: Linkwitz-Riley, 24 dB per octave
    powerCoef = timeCoef (100.0, s.sampleRate);
    amount.prepare (s.sampleRate, 25.0);
    fill.prepare (s.sampleRate, 10.0);
    reset();
}

void Doubler::reset() noexcept
{
    line.reset();
    for (auto& f : lowCut)
        f.reset();
    power = {};
    voices[0].start (0.25); // the two never jump at the same time
    voices[1].start (0.75);
    amount.snap (amount.aim());
    fill.snap (0.0);
    fill.target (1.0);
}

void Doubler::setParams (const Params& p) noexcept
{
    amount.target (kMostSide * clamp (p.spread * 0.01f, 0.0f, 1.0f));
}

void Doubler::process (Audio a) noexcept
{
    if (a.numCh < 2)
        return;

    for (int i = 0; i < a.n; ++i)
    {
        float &l = a.ch[0][i], &r = a.ch[1][i];
        l = sanitise (l);
        r = sanitise (r);
        // The delay line starts with a short ramp, so that switching on in the middle of a note does not click.
        line.write ((float) (0.5 * ((double) l + r) * fill.next()));

        // A quieter channel gets less than its share, or the side signal would pull the image back to the middle.
        const double pl = (double) l * l, pr = (double) r * r;
        power[0] = pl + (power[0] - pl) * powerCoef;
        power[1] = pr + (power[1] - pr) * powerCoef;

        const double g = amount.next();
        double side = (voices[0].process (line, fadeLength) - voices[1].process (line, fadeLength)) * (std::numbers::sqrt2 / 2);
        for (auto& f : lowCut)
            side = f.process (cut, side);
        if (g == 0.0)
            continue; // the output is the input
        const auto [low, high] = std::minmax (power[0], power[1]);
        side *= g * (low + 1.0e-12) / (high + 1.0e-12);
        l = (float) (l + side);
        r = (float) (r - side);
    }
}

} // namespace nyz
