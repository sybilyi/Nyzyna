#include "Reverb.h"

namespace nyz
{
namespace
{
constexpr double kLowCutHz = 200.0;
constexpr double kLongestLineMs = 62.0;  // times 2^(i/7) for line i
constexpr double kWanderMs = 0.2;        // keeps the tail from ringing on fixed pitches
constexpr double kFadeMs = 100.0;        // from one room to the next
constexpr double kMakeupDb = 19.0;       // the low cut and the network take that much out of a bass, see updateLoss()

constexpr double kTrim[] { 1.0, 1.013, 0.988, 1.007, 0.991, 1.011, 0.994, 1.0 };
constexpr double kWanderHz[] { 0.31, 0.47, 0.62, 0.83 };
constexpr double kDiffuserMs[] { 4.0, 8.0, 16.0 };
constexpr double kOffset[3][8] { { .06, .19, .31, .44, .55, .69, .82, .97 },
                                 { .11, .23, .36, .42, .58, .71, .84, .93 },
                                 { .05, .17, .33, .47, .61, .68, .86, .99 } };
constexpr size_t kFrom[3][8] { { 3, 0, 6, 1, 7, 4, 2, 5 }, { 5, 2, 7, 0, 1, 6, 3, 4 }, { 1, 4, 0, 5, 3, 7, 6, 2 } };
constexpr float kSign[3][8] { { 1, -1, 1, 1, -1, 1, -1, -1 }, { -1, 1, 1, -1, 1, -1, 1, -1 }, { 1, 1, -1, 1, -1, -1, -1, 1 } };
constexpr float kLeft[8] { 1, 1, -1, -1, 1, 1, -1, -1 }, kRight[8] { 1, -1, 1, -1, 1, -1, 1, -1 };
constexpr float kNorm = 0.35355339f;     // 1 / sqrt (8)

double bell (double r) noexcept { return 0.5 - 0.5 * std::cos (kPi * r); }

/** Hadamard matrix of size 8, scaled to keep the energy. */
void scatter (std::array<float, 8>& v) noexcept
{
    for (size_t half = 1; half < 8; half *= 2)
        for (size_t start = 0; start < 8; start += 2 * half)
            for (size_t k = start; k < start + half; ++k)
            {
                const float a = v[k], b = v[k + half];
                v[k] = a + b;
                v[k + half] = a - b;
            }
    for (auto& x : v)
        x *= kNorm;
}

/** Pole of a one-pole low-pass that takes `high` (against 1 at DC) off at the Nyquist frequency of a 48 kHz system,
    moved to another sample rate so that both agree at 5 kHz. */
double poleFor (double high, double fs) noexcept
{
    const double p = (1.0 - high) / (1.0 + high), c48 = std::cos (kTwoPi * 5000.0 / 48000.0), c = std::cos (kTwoPi * 5000.0 / fs);
    const double power = (1.0 - p) * (1.0 - p) / (1.0 - 2.0 * p * c48 + p * p);
    const double a = 1.0 - power, b = 1.0 - power * c;
    return a / (b + std::sqrt (std::max (0.0, b * b - a * a)));
}
}

void Reverb::prepare (const Spec& s)
{
    fs = s.sampleRate;
    step = std::max (8, (int) std::lround (fs / 1500.0));
    lowCut = design::highPass (fs, kLowCutHz);
    const auto largest = build (1.0);
    for (size_t i = 0; i < kLines; ++i)
    {
        for (size_t k = 0; k < kSteps; ++k)
            diffusers[k][i].prepare (largest.diffuser[k][i]);
        lines[i].prepare (largest.line[i] + (int) std::ceil (kWanderMs * 0.001 * fs) + 2);
    }
    for (auto* k : { &dry, &wet })
        k->prepare (fs, 12.0);
    tone.prepare (fs, 15.0);
    follow = (float) (1.0 - timeCoef (4.0, fs));
    fadeStep = 1000.0 / (kFadeMs * fs);
    start.prepare (fs, 8.0);
    setParams ({});
    reset();
}

void Reverb::reset() noexcept
{
    for (auto& row : diffusers)
        for (auto& d : row)
            d.reset();
    for (auto& l : lines)
        l.reset();
    for (auto& f : cut)
        f.reset();
    for (auto& f : colour)
        f.reset();
    damped.fill (0.0f);
    start.snap (0.0);
    start.target (1.0);
    time = 0;
    phase = 0;
    fresh = true;
}

void Reverb::setParams (const Params& p) noexcept
{
    const double mix = clamp (p.mix * 0.01, 0.0, 1.0);
    dry.target (std::min (1.0, 2.0 - 2.0 * mix));
    wet.target (std::min (1.0, 2.0 * mix));
    tone.target (clamp (p.tone * 0.01, 0.0, 1.0));
    size = clamp (p.size * 0.01, 0.0, 1.0);
}

Reverb::Room Reverb::build (double roomSize) const noexcept
{
    const double ms = 0.001 * fs;
    Room l;
    l.size = roomSize;
    for (size_t i = 0; i < kLines; ++i)
    {
        for (size_t k = 0; k < kSteps; ++k)
            l.diffuser[k][i] = std::max (1, (int) std::lround (kDiffuserMs[k] * (0.4 + 0.6 * roomSize) * kOffset[k][i] * ms));
        l.line[i] = (int) std::lround (kLongestLineMs * std::exp2 ((double) i / 7.0) * kTrim[i] * (0.25 + 0.75 * roomSize) * ms);
    }
    return l;
}

/** What every line loses per round: 60 dB in `low` seconds for the low notes and in `high` seconds at the top. */
void Reverb::updateLoss (Room& room) const noexcept
{
    const double low = 0.4 * std::pow (12.5, room.size), high = low * 0.08 * std::pow (7.5, tone.current());
    double mean = 0.0;
    for (size_t i = 0; i < kLines; ++i)
    {
        const double d = room.line[i] / fs, g = std::pow (10.0, -3.0 * d / low);
        mean += d / kLines;
        room.gain[i] = (float) g;
        room.pole[i] = (float) poleFor (std::pow (10.0, -3.0 * d / high) / g, fs);
    }
    room.makeup = dbToGain (kMakeupDb + 1.0 - 2.0 * room.size) * std::sqrt (mean / low); // equally loud in every room
}

void Reverb::updateControls() noexcept
{
    if (fresh)
    {
        for (auto* k : { &dry, &wet, &tone })
            k->snap();
        for (auto& f : colour)
            f.set (expMap (tone.current(), 1500.0, 12000.0), fs);
        current = build (size);
        updateLoss (current);
        fading = false;
    }
    else if (fading && fade >= 1.0)
    {
        current = next;
        fading = false;
    }

    if (! fading && size != current.size)
    {
        next = build (size);
        updateLoss (next);
        fade = 0.0;
        fading = true;
    }

    if (! tone.settled())
    {
        updateLoss (current);
        if (fading)
            updateLoss (next);
    }

    const auto w = (float) (fading ? bell (fade) : 0.0);
    for (size_t i = 0; i < kLines; ++i)
    {
        gainGoal[i] = lerp (current.gain[i], next.gain[i], w);
        poleGoal[i] = lerp (current.pole[i], next.pole[i], w);
    }

    for (size_t k = 0; k < wander.size(); ++k)
    {
        const auto place = [&] (std::int64_t when) { return kWanderMs * 0.001 * fs * std::sin (kTwoPi * kWanderHz[k] * (double) when / fs); };
        if (fresh)
            wander[k] = place (time);
        wanderSlope[k] = (place (time + step) - wander[k]) / step;
    }

    if (fresh)
    {
        gain = gainGoal;
        pole = poleGoal;
        fresh = false;
    }
}

void Reverb::process (Audio a) noexcept
{
    for (int n = 0; n < a.n; ++n)
    {
        if (phase == 0)
            updateControls();
        phase = (phase + 1) % step;
        ++time;

        float w = 0.0f;
        if (fading)
        {
            fade = std::min (1.0, fade + fadeStep);
            w = (float) bell (fade);
        }
        if (! tone.settled())
        {
            const double hz = expMap (tone.next(), 1500.0, 12000.0);
            for (auto& f : colour)
                f.set (hz, fs);
        }

        // Left feeds the even lines, right the odd ones; a single channel feeds all.
        const double soft = 0.5 * (start.settled() ? 1.0 : bell (start.next()));
        std::array<float, kMaxChannels> x {}, in {};
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
        {
            x[c] = sanitise (a.ch[c][n]);
            in[c] = (float) (soft * cut[c].process (lowCut, x[c]));
        }
        if (a.numCh == 1)
            in[1] = in[0];
        Row v { in[0], in[1], in[0], in[1], in[0], in[1], in[0], in[1] };

        for (size_t k = 0; k < kSteps; ++k)
        {
            Row u;
            for (size_t i = 0; i < kLines; ++i)
            {
                auto& d = diffusers[k][i];
                d.write (v[i]);
                u[i] = d.at (current.diffuser[k][i]);
                if (fading)
                    u[i] = lerp (u[i], d.at (next.diffuser[k][i]), w);
            }
            for (size_t i = 0; i < kLines; ++i)
                v[i] = kSign[k][i] * u[kFrom[k][i]];
            scatter (v);
        }

        // The lines are read before they are written, so a delay of d samples is d - 1 back.
        Row r;
        for (size_t i = 0; i < kLines; ++i)
        {
            const auto& l = lines[i];
            if (i % 2 == 0)
            {
                r[i] = l.at (current.line[i] - 1);
                if (fading)
                    r[i] = lerp (r[i], l.at (next.line[i] - 1), w);
            }
            else
            {
                const double off = wander[i / 2] - 1.0;
                r[i] = l.cubic (current.line[i] + off);
                if (fading)
                    r[i] = lerp (r[i], l.cubic (next.line[i] + off), w);
            }
        }
        for (size_t k = 0; k < wander.size(); ++k)
            wander[k] += wanderSlope[k];

        float sum = 0.0f, left = 0.0f, right = 0.0f;
        for (size_t i = 0; i < kLines; ++i)
        {
            gain[i] += (gainGoal[i] - gain[i]) * follow;
            pole[i] += (poleGoal[i] - pole[i]) * follow;
            damped[i] = r[i] + (damped[i] - r[i]) * pole[i];
            r[i] = gain[i] * damped[i];
            sum += r[i];
            left += kLeft[i] * r[i];
            right += kRight[i] * r[i];
        }
        for (size_t i = 0; i < kLines; ++i)
            lines[i].write (r[i] - 0.25f * sum + v[i]);

        const double gDry = dry.next(), gWet = wet.next() * lerp (current.makeup, next.makeup, (double) w) * kNorm;
        const std::array<float, kMaxChannels> out { left, right };
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
            a.ch[c][n] = (float) (gDry * x[c] + gWet * colour[c].lowPass (out[c]));
    }
}

} // namespace nyz
