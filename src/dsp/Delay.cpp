#include "Delay.h"

namespace nyz
{
namespace
{
constexpr double kShortestMs = 7.0, kLongestMs = 6000.0;
constexpr double kFadeMs = 50.0;        // from the old time to the new one
constexpr double kGlideRangeMs = 300.0; // largest change that glides
constexpr double kGlideMs = 80.0, kInertiaMs = 10.0; // the last part of the way; softness of the speed change
constexpr double kLowCutHz = 60.0;      // inside the loop, so repeats do not pile up under the next note

/** Speed errors of the transport at full Tape Mod: slow drift, wow, capstan, flutter. The delay moves by the
    difference between the tape position at the playback and at the record head, so short times wobble less. */
struct Error { double hz, amount, phase; };
constexpr Error kErrors[] { { 0.11, 0.42e-3, 0.3 }, { 0.23, 0.42e-3, 2.1 }, { 0.41, 0.42e-3, 4.0 }, { 0.67, 0.42e-3, 5.2 },
                            { 0.8, 2.2e-3, 0.0 }, { 3.5, 1.0e-3, 1.0 }, { 24.0, 0.6e-3, 2.0 } };

double bell (double r) noexcept { return 0.5 - 0.5 * std::cos (kPi * r); }
}

void Delay::prepare (const Spec& s)
{
    fs = s.sampleRate;
    step = std::max (8, (int) std::lround (fs / 1500.0));
    for (auto& c : channels)
    {
        c.line.prepare ((int) std::ceil ((kLongestMs + 20.0) * 0.001 * fs));
        c.lows.set (kLowCutHz, fs);
    }
    for (auto* k : { &dry, &wet, &feedback, &ceiling })
        k->prepare (fs, 12.0);
    for (auto* k : { &tone, &mod })
        k->prepare (fs / step, 25.0);
    pingPong.prepare (fs, 50.0);
    start.prepare (fs, 8.0);
    fadeStep = 1000.0 / (kFadeMs * fs);
    inertia = timeCoef (kInertiaMs, fs);
    pull = 1000.0 / (kGlideMs * fs);
    setParams ({});
    reset();
}

void Delay::reset() noexcept
{
    for (auto& c : channels)
    {
        c.lows.reset();
        c.highs.reset();
    }
    time = 0;
    phase = 0;
    start.snap (0.0);
    start.target (1.0);
    fresh = true;
}

void Delay::setParams (const Params& p) noexcept
{
    const double mix = clamp (p.mix * 0.01, 0.0, 1.0);
    dry.target (std::min (1.0, 2.0 - 2.0 * mix));
    wet.target (std::min (1.0, 2.0 * mix));
    // Whole samples: at rest the repeats lose no treble to interpolation.
    target = std::round (clamp ((double) p.timeMs, kShortestMs, kLongestMs) * 0.001 * fs);
    feedback.target (clamp (p.feedback * 0.01, 0.0, 1.0));
    tone.target (std::log2 (expMap (clamp (p.tone * 0.01, 0.0, 1.0), 800.0, 12000.0)));
    ceiling.target (dbToGain (6.0 - 30.0 * clamp (p.sat * 0.01, 0.0, 1.0)));
    mod.target (clamp (p.mod * 0.01, 0.0, 1.0));
    pingPong.target (p.pingPong ? 1.0 : 0.0);
}

double Delay::wobble (double length, std::int64_t when) const noexcept
{
    if (depth == 0.0)
        return 0.0;
    const double t = (double) when / fs, seconds = length / fs;
    double sum = 0.0;
    for (const auto& e : kErrors)
    {
        const double half = kPi * e.hz * seconds;
        sum += e.amount / (kPi * e.hz) * std::sin (half) * std::sin (kTwoPi * e.hz * t + e.phase - half);
    }
    return sum * depth * fs;
}

void Delay::updateControls() noexcept
{
    if (fresh)
        for (auto* k : { &dry, &wet, &feedback, &ceiling, &tone, &mod })
            k->snap();

    if (fresh || ! tone.settled())
    {
        const double hz = std::exp2 (tone.next());
        for (auto& c : channels)
            c.highs.set (hz, fs);
    }
    depth = mod.next();

    if (fresh)
    {
        pingPong.snap (pingPong.aim());
        current = { target, 0.0, wobble (target, time), 0.0 };
        push = 0.0;
        fading = gliding = false;
        fresh = false;
    }
    else if (fading && fade >= 1.0)
    {
        current = next;
        push = 0.0;
        fading = gliding = false;
    }

    if (! fading && (target != current.length || current.speed != 0.0))
    {
        const bool inReach = mod.aim() > 0.0 && std::abs (target - current.length) <= kGlideRangeMs * 0.001 * fs;
        gliding = inReach || current.speed != 0.0;
        if (! inReach)
        {
            next = { target, 0.0, wobble (target, time), 0.0 };
            fade = 0.0;
            fading = true;
        }
    }

    for (auto* tap : { &current, &next })
        tap->slope = (wobble (tap->length, time + step) - tap->wobble) / step;
}

/** The current tap follows the wanted time like a machine changing speed; during a fade it coasts to a stop. */
void Delay::glide() noexcept
{
    const double wanted = fading ? 0.0 : clamp ((target - current.length) * pull, -0.5, 0.5);
    push = wanted + (push - wanted) * inertia;
    current.speed = push + (current.speed - push) * inertia;
    current.length += current.speed;
    if (! fading && std::abs (target - current.length) < 1.0e-4 && std::abs (current.speed) < 1.0e-6)
    {
        current.length = target;
        current.speed = push = 0.0;
        gliding = false;
    }
}

/** Delay counted from the sample that is about to be written. */
float Delay::read (const DelayLine& line, double delay) const noexcept
{
    return delay + 2.0 < (double) time ? line.cubic (delay - 1.0) : 0.0f;
}

void Delay::process (Audio a) noexcept
{
    for (int i = 0; i < a.n; ++i)
    {
        if (phase == 0)
            updateControls();
        phase = phase + 1 < step ? phase + 1 : 0;

        float w = 0.0f;
        if (fading)
        {
            fade = std::min (1.0, fade + fadeStep);
            w = (float) bell (fade);
        }

        std::array<double, kMaxChannels> x {}, echo {};
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
        {
            auto& ch = channels[c];
            x[c] = sanitise (a.ch[c][i]);
            float r = read (ch.line, current.delay());
            if (fading)
                r = lerp (r, read (ch.line, next.delay()), w);
            echo[c] = ch.highs.lowPass (ch.lows.highPass (r));
        }
        current.wobble += current.slope;
        next.wobble += next.slope;
        if (gliding)
            glide();

        const double g = feedback.next(), top = ceiling.next(), cross = pingPong.next();
        const double fadeIn = start.settled() ? 1.0 : bell (start.next());
        auto in = x, back = echo;
        if (a.numCh == 2 && cross > 0.0) // both sides enter on the left, then every repeat changes sides
        {
            in = { lerp (x[0], 0.5 * (x[0] + x[1]), cross), x[1] * (1.0 - cross) };
            back = { lerp (echo[0], echo[1], cross), lerp (echo[1], echo[0], cross) };
        }

        const double gDry = dry.next(), gWet = wet.next();
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
        {
            channels[c].line.write ((float) (top * fastTanh ((in[c] * fadeIn + g * back[c]) / top)));
            a.ch[c][i] = (float) (gDry * x[c] + gWet * echo[c]);
        }
        ++time;
    }
}

} // namespace nyz
