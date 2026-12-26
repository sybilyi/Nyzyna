#include "Octaver.h"

namespace nyz
{
namespace
{
constexpr double kQ1 = 0.5412, kQ2 = 1.3066;    // fourth-order Butterworth
constexpr double kFreeCutoff = 160.0;           // Hz, while no period is known
constexpr double kSilence = 2.0e-4;             // the divider rests below -74 dBFS
constexpr double kUnit1 = 0.59, kUnit2 = 0.29;  // f/2 and f/4 come out as loud as the filtered fundamental
constexpr int kHop = 10;                        // thinned-out samples between two guard runs, 2.5 ms
}

void Octaver::prepare (const Spec& s)
{
    sr = s.sampleRate;
    every = std::max (1, (int) std::lround (sr / 4000.0));
    thinRate = sr / every;

    rumbleHp = design::highPass (sr, 20.0);
    thinLp1 = design::lowPass (sr, 700.0, kQ1);
    thinLp2 = design::lowPass (sr, 700.0, kQ2);
    low1 = design::lowPass (sr, 330.0, 1.0);
    low2 = design::lowPass (sr, 150.0, 1.0);
    subHp = design::highPass (sr, 18.0);

    cutoffStep = 1.0 - timeCoef (1.2, sr);
    envUp = 1.0 - timeCoef (2.0, sr);
    envDown = 1.0 - timeCoef (40.0, sr);
    signStep = 1.0 - timeCoef (0.4, sr);
    levelStep = 1.0 - timeCoef (1.0, sr);
    matchStep = 1.0 - timeCoef (10.0, sr);
    letGo = timeCoef (15.0, sr);

    for (auto& g : gains)
        g.prepare (sr, 12.0);
    setParams ({});
    for (auto& g : gains)
        g.snap (g.aim());
    reset();
}

void Octaver::reset() noexcept
{
    for (auto& c : channels)
    {
        c = {};
        c.low1a.set (330.0, sr);
        c.low2a.set (150.0, sr);
    }
    for (auto& g : gains)
        g.snap (g.aim());
}

void Octaver::setParams (const Params& p) noexcept
{
    const float values[] { p.oct1, p.oct2, p.dry };
    for (size_t k = 0; k < gains.size(); ++k)
        gains[k].target (clamp (values[k] * 0.01, 0.0, 1.0));
}

/** Finds the period of the note from the last 72 ms, or from less when it has just begun. */
void Octaver::guard (Channel& c) noexcept
{
    for (double ms : { 72.0, 50.0, 30.0, 14.0 })
    {
        const int n = (int) (ms * 0.001 * thinRate);
        const auto p = pitch::findPeriod (c.history.data() + kHistory - n, n, 0.0022 * thinRate, (int) (0.036 * thinRate), 0.95);
        if (p.lag > 0.0 && p.clarity > 0.9)
        {
            c.period = p.lag * every;
            c.unsure = 0;
            return;
        }
    }
    if (++c.unsure > 48) // 120 ms
        c.period = 0.0;
}

/** Two flip-flops. The first one flips where the wave touches its trough, the second one at a crest: there the
    voices are zero, so a change of sign makes no step. */
void Octaver::divide (Channel& c, const Channel& other, double t) noexcept
{
    ++c.sinceFlip1;
    ++c.sinceFlip2;
    const double e = c.envelope;
    if (e < kSilence)
        return;

    // Two channels of one instrument must not end up in opposite polarity: a flip that follows one of the other channel
    // within a quarter of a period copies its sign.
    const bool sameNote = c.period > 0.0 && std::abs (c.period - other.period) < 0.03 * c.period;
    const auto flipped = [&] (double mine, double theirs, int since) { return sameNote && since < 0.25 * c.period ? theirs : -mine; };

    if (c.rising)
    {
        c.crest = std::max (c.crest, t);
        if (c.crest > 0.33 * e && t < c.crest - 0.04 * e)
        {
            c.crestLevel = c.crest;
            c.trough = 1.0e9;
            c.rising = false;
            if (c.sign1 < 0.0)
            {
                c.sign2 = flipped (c.sign2, other.sign2, other.sinceFlip2);
                c.sinceFlip2 = 0;
            }
        }
    }
    else
    {
        c.trough = std::min (c.trough, t);
        if (c.trough < -0.33 * e && t > c.trough + 0.04 * e && c.sinceFlip1 > (c.period > 0.0 ? 0.75 * c.period : 0.0022 * sr))
        {
            c.troughLevel = -c.trough;
            c.crest = -1.0e9;
            c.rising = true;
            c.sign1 = flipped (c.sign1, other.sign1, other.sinceFlip1);
            c.sinceFlip1 = 0;
        }
    }
}

std::array<double, 2> Octaver::voices (Channel& c, const Channel& other, double x) noexcept
{
    const double hx = c.rumble.process (rumbleHp, x);

    const double thin = c.thin2.process (thinLp2, c.thin1.process (thinLp1, hx));
    if (++c.thinPhase >= every)
    {
        c.thinPhase = 0;
        std::memmove (c.history.data(), c.history.data() + 1, sizeof (float) * (kHistory - 1));
        c.history.back() = (float) thin;
        if (++c.hopPhase >= kHop)
        {
            c.hopPhase = 0;
            guard (c);
        }
    }

    // fourth-order low-pass right on the fundamental: the 2nd partial is 21 dB down
    const double goal = c.period > 0.0 ? clamp (sr / c.period, 28.0, 400.0) : kFreeCutoff;
    c.cutoff += (goal - c.cutoff) * cutoffStep;
    const double w = kPi * c.cutoff / sr, g = w * (1.0 + w * w / 3.0);
    const double t = c.track2.lowPass (c.track1.lowPass (hx, g, 1.0 / kQ1), g, 1.0 / kQ2);

    const double at = std::abs (t), ax = std::abs (hx);
    c.envelope += (at - c.envelope) * (at > c.envelope ? envUp : envDown);
    c.whole += (ax - c.whole) * (ax > c.whole ? envUp : envDown);

    divide (c, other, t);
    if (c.sinceFlip1 > (c.period > 0.0 ? 1.6 * c.period : 0.05 * sr)) // the wave has stopped: let the offsets go
    {
        c.crestLevel *= letGo;
        c.troughLevel *= letGo;
    }

    c.smoothSign1 += (c.sign1 - c.smoothSign1) * signStep;
    c.smoothSign2 += (c.sign2 - c.smoothSign2) * signStep;
    c.smoothCrest += (c.crestLevel - c.smoothCrest) * levelStep;
    c.smoothTrough += (c.troughLevel - c.smoothTrough) * levelStep;
    c.match += (clamp (c.whole / std::max (c.envelope, 1.0e-6), 0.5, 4.0) - c.match) * matchStep;

    const double u1 = c.smoothSign1 * (t + c.smoothTrough);
    const double u2 = c.smoothSign2 * (u1 + c.smoothCrest + c.smoothTrough);
    return { c.sub1.process (subHp, c.low1b.process (low1, c.low1a.lowPass (kUnit1 * c.match * u1))),
             c.sub2.process (subHp, c.low2b.process (low2, c.low2a.lowPass (kUnit2 * c.match * u2))) };
}

void Octaver::process (Audio a) noexcept
{
    for (int i = 0; i < a.n; ++i)
    {
        const double g1 = gains[0].next(), g2 = gains[1].next(), dry = gains[2].next();
        for (int ch = 0; ch < a.numCh; ++ch)
        {
            auto& y = a.ch[(size_t) ch][i];
            const double x = sanitise (y);
            const auto v = voices (channels[(size_t) ch], channels[(size_t) (ch ^ 1)], x);
            y = (float) (dry * x + g1 * v[0] + g2 * v[1]);
        }
    }
}

} // namespace nyz
