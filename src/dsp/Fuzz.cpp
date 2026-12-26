#include "Fuzz.h"

namespace nyz
{
using namespace shaper;

namespace
{
constexpr double kVolts = 4.467;    // 1.0 in the signal is this many volts at the jack
constexpr int kControlStep = 64;    // internal samples between two control updates
constexpr double kHeadroom = 4.2;   // swing of the booster in volts
constexpr double kSeries = 10.0e3, kFeedback = 150.0e3; // each clipping stage: 23.5 dB
constexpr double kMakeup = 0.54;    // the default settings are as loud as the input

double taper (double x) noexcept { return (std::pow (32.1, x) - 1.0) / 31.1; }
}

void Fuzz::prepare (const Spec& s)
{
    const int stages = s.sampleRate < 66000.0 ? 2 : (s.sampleRate < 132000.0 ? 1 : 0);
    const double fs = s.sampleRate * (1 << stages);
    step = kControlStep >> stages;

    if (! tablesReady)
    {
        booster.build (1.0, 6, [] (double u) { return std::tanh (u); });
        cell.build (5.0e-7, 11, [] (double i) { return diodeCell (i, kFeedback, 1.752 * kVt, 2.1 * kVt); });
        tablesReady = true;
    }

    for (auto& c : channels)
    {
        c.os.prepare (stages, step);
        c.hpA.set (48.0, fs);
        c.hpB.set (106.0, fs);
        c.lpA.set (3930.0, fs);
        c.lpB.set (3930.0, fs);
        c.dark.set (380.0, fs);
        c.bright.set (950.0, fs);
        c.out.set (15.0, fs);
        c.turn.set (65.0, fs);
    }

    for (auto& k : knobs)
        k.prepare (fs / kControlStep, 10.0);
    for (auto& r : ramps)
        r.prepare (kControlStep * 1000.0, 1.0);
    setParams ({});
    reset();
}

void Fuzz::reset() noexcept
{
    for (auto& c : channels)
    {
        c.os.reset();
        for (auto* s : { &c.boost, &c.first, &c.second })
            s->reset();
        for (auto* f : { &c.hpA, &c.lpA, &c.hpB, &c.lpB, &c.dark, &c.bright, &c.out, &c.turn })
            f->reset();
        c.dry1 = c.dry2 = 0.0;
    }
    phase = 0;
    fresh = true;
}

void Fuzz::setParams (const Params& p) noexcept
{
    const float values[] { p.gain, p.level, p.tone, p.mix };
    for (size_t k = 0; k < knobs.size(); ++k)
        knobs[k].target (clamp (values[k] * 0.01, 0.0, 1.0));
}

void Fuzz::updateControls() noexcept
{
    std::array<double, 4> turn;
    for (size_t k = 0; k < knobs.size(); ++k)
    {
        if (fresh)
            knobs[k].snap (knobs[k].aim());
        turn[k] = knobs[k].next();
    }

    // Level: silent at 0, 0 dB at noon, +12 dB at the end.
    const double goals[] { (0.7 + 39.3 * taper (turn[0])) / kHeadroom, 4.0 * turn[1] * turn[1] * kMakeup, turn[2], turn[3] };
    for (size_t k = 0; k < ramps.size(); ++k)
    {
        if (fresh)
            ramps[k].snap (goals[k]);
        ramps[k].target (goals[k]);
    }
    fresh = false;
}

void Fuzz::process (Audio a) noexcept
{
    for (int pos = 0; pos < a.n;)
    {
        if (phase == 0)
            updateControls();
        const int n = std::min (step - phase, a.n - pos);
        auto moved = ramps;
        for (int c = 0; c < a.numCh; ++c)
        {
            moved = ramps;
            render (channels[(size_t) c], a.ch[(size_t) c] + pos, n, moved);
        }
        ramps = moved;
        phase = (phase + n) % step;
        pos += n;
    }
}

void Fuzz::render (Channel& c, float* x, int n, std::array<Ramp, 4>& ramp) noexcept
{
    for (int i = 0; i < n; ++i)
        x[i] = clamp (sanitise (x[i]), -8.0f, 8.0f);

    double* hi = c.os.up (x, n);
    const int count = n * c.os.factor();
    for (int i = 0; i < count; ++i)
    {
        const double in = hi[i] * kVolts, gain = ramp[0].next(), level = ramp[1].next(), tone = ramp[2].next(), mix = ramp[3].next();

        const double boosted = kHeadroom * c.boost.process (booster, in * gain);
        // Two inverting stages. The second one has its diodes the other way round, which is the same table mirrored.
        const double a = -c.first.process (cell, c.lpA.lowPass (c.hpA.highPass (boosted)) / kSeries);
        const double b = c.second.process (cell, -c.lpB.lowPass (c.hpB.highPass (a)) / kSeries);
        const double wet = c.out.highPass (lerp (c.dark.lowPass (b), c.bright.highPass (b), tone));

        // The three curves above delay by half a sample each, and so does the clean signal. The high-passes of the
        // fuzz path also turn low notes by up to 140 degrees; an all-pass turns the clean signal with them, otherwise
        // the two would cancel the fundamental of the low E near the middle of Mix.
        const double late = 0.5 * (c.dry1 + c.dry2), dry = late - 2.0 * c.turn.lowPass (late);
        c.dry2 = c.dry1;
        c.dry1 = in;

        hi[i] = lerp (dry, wet * level, mix) / kVolts;
    }
    c.os.down (hi, x, n);
}

} // namespace nyz
