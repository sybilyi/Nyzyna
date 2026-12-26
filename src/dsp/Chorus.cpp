#include "Chorus.h"

namespace nyz
{
namespace
{
constexpr double kSplitHz = 180.0;
constexpr double kCentreMs = 7.0, kLongestSweepMs = 6.0;
constexpr double kDetune = 0.00874; // sweep times rate; keeps the detuning at 30 cents or less

double bell (double r) noexcept { return 0.5 - 0.5 * std::cos (kPi * r); }
double triangle (double phase) noexcept { return 4.0 * std::abs (phase - 0.5) - 1.0; }
}

void Chorus::prepare (const Spec& s)
{
    fs = s.sampleRate;
    lowPass = design::lowPass (fs, kSplitHz);
    highPass = design::highPass (fs, kSplitHz);
    for (auto& c : channels)
        c.line.prepare ((int) std::ceil ((kCentreMs + 0.5 * kLongestSweepMs) * 0.001 * fs) + 4);
    for (auto* k : { &dry, &wet, &own, &other })
        k->prepare (fs, 12.0);
    sweep.prepare (fs, 50.0);
    engaged.prepare (fs, 40.0);
    start.prepare (fs, 8.0);
    setParams ({});
    reset();
}

void Chorus::reset() noexcept
{
    for (auto& c : channels)
    {
        for (auto* pair : { &c.low, &c.high })
            for (auto& f : *pair)
                f.reset();
        c.line.reset();
    }
    phase = 0.25; // both taps in the middle
    lfo = 0.0;
    start.snap (0.0);
    start.target (1.0);
    fresh = true;
}

void Chorus::setParams (const Params& p) noexcept
{
    const double rate = clamp (p.rate, 0.05f, 8.0f), mix = clamp (p.mix * 0.01, 0.0, 1.0);
    phaseStep = rate / fs;
    rounding = 1.0 - std::exp (-kTwoPi * std::max (8.0 * rate, 4.0) / fs);
    sweep.target (clamp (p.depth * 0.01, 0.0, 1.0) * std::min (kLongestSweepMs * 0.001, kDetune / rate) * fs);

    dry.target (std::cos (0.5 * kPi * mix));
    wet.target (std::sin (0.5 * kPi * mix));
    engaged.target (mix > 0.0 ? 1.0 : 0.0);
    own.target (p.stereo ? 1.0 : std::numbers::sqrt2 / 2);
    other.target (p.stereo ? 0.0 : std::numbers::sqrt2 / 2);
}

void Chorus::process (Audio a) noexcept
{
    if (fresh)
    {
        for (auto* k : { &dry, &wet, &own, &other, &sweep })
            k->snap();
        engaged.snap (engaged.aim());
    }
    fresh = false;

    const double centre = kCentreMs * 0.001 * fs;
    for (int i = 0; i < a.n; ++i)
    {
        phase += phaseStep;
        if (phase >= 1.0)
            phase -= 1.0;
        lfo += (triangle (phase) - lfo) * rounding;

        const double half = 0.5 * sweep.next() * lfo;
        const double direct = dry.next(), effect = wet.next(), g1 = own.next(), g2 = other.next();
        const auto fadeIn = (float) (start.settled() ? 1.0 : bell (start.next()));
        const double on = engaged.settled() ? engaged.current() : bell (engaged.next());

        for (int c = 0; c < a.numCh; ++c)
        {
            auto& ch = channels[(size_t) c];
            float& x = a.ch[(size_t) c][i];
            x = sanitise (x);
            const double low = ch.low[1].process (lowPass, ch.low[0].process (lowPass, x));
            const double high = ch.high[1].process (highPass, ch.high[0].process (highPass, x));
            ch.line.write ((float) high * fadeIn);

            const double side = c == 0 ? half : -half; // left and right hear opposite taps first
            const double taps = g1 * ch.line.cubic (centre + side) + g2 * ch.line.cubic (centre - side);
            if (on > 0.0)
                x = (float) (x + on * (low + direct * high + effect * taps - x));
        }
    }
}

} // namespace nyz
