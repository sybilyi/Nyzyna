#include "Compressor.h"

namespace nyz
{
namespace
{
constexpr double kReference = -23.5;  // dBFS peak of an ordinary note; the make-up gain is set for it
constexpr double kKnee = 10.0;        // dB
constexpr double kHoldMs = 16.5, kAttackMs = 5.0, kReleaseMs = 80.0;
constexpr double kPerDb = 0.11512925464970228; // ln (10) / 20

/** Reduction in dB for a level that lies `over` dB above the threshold. */
double curve (double over, double slope) noexcept
{
    const double knee = over + 0.5 * kKnee;
    if (knee <= 0.0)
        return 0.0;
    return slope * (knee < kKnee ? knee * knee / (2.0 * kKnee) : over);
}
}

void Compressor::prepare (const Spec& s)
{
    const double fs = s.sampleRate;
    held.prepare (fs, kHoldMs);
    attack = timeCoef (kAttackMs, fs);
    release = timeCoef (kReleaseMs, fs);
    for (auto* k : { &comp, &level, &blend })
        k->prepare (fs, 12.0);
    setParams ({});
    reset();
}

void Compressor::reset() noexcept
{
    held.reset();
    wanted = reduction = 0.0;
    fresh = true;
}

void Compressor::setParams (const Params& p) noexcept
{
    comp.target (clamp (p.comp * 0.01, 0.0, 1.0));
    level.target (clamp ((double) p.level, -12.0, 12.0));
    blend.target (clamp (p.blend * 0.01, 0.0, 1.0));
}

void Compressor::process (Audio a) noexcept
{
    if (fresh)
        for (auto* k : { &comp, &level, &blend })
            k->snap();
    fresh = false;

    for (int i = 0; i < a.n; ++i)
    {
        double peak = 0.0;
        for (int c = 0; c < a.numCh; ++c)
        {
            float& x = a.ch[(size_t) c][i];
            x = sanitise (x);
            peak = std::max (peak, (double) std::abs (x));
        }

        const double c = comp.next();
        const double threshold = kReference + 2.0 - 20.0 * c;
        const double slope = 1.0 - 1.0 / (1.0 + 5.0 * c * std::sqrt (c));
        const double makeup = 0.9 * curve (kReference - threshold, slope);

        // Instant attack and smooth release first, then the attack time: the least distorting order.
        const double now = curve (gainToDb (held.process (peak)) - threshold, slope);
        wanted = std::max (now, now + (wanted - now) * release);
        reduction = wanted + (reduction - wanted) * attack;

        const double wet = std::exp (kPerDb * (makeup - reduction + level.next()));
        const auto gain = (float) (1.0 + blend.next() * (wet - 1.0));
        for (int ch = 0; ch < a.numCh; ++ch)
            a.ch[(size_t) ch][i] *= gain;
    }
}

} // namespace nyz
