#include "Transposer.h"

namespace nyz
{
namespace
{
// Times in ms, frequencies in Hz, measured with this code on synthetic strings.
constexpr double kSteer = 200.0;            // higher up, sharp upper partials pull the splices off the fundamental
constexpr double kNearest = 1.0;            // smallest delay of the read position after a jump
constexpr double kLast = 0.25;              // shifting up, a jump is complete this close to the present
constexpr double kRoom = 40.0;              // room for one period of the low B
constexpr double kDeepRoom = 76.0;          // the common period of a fifth on E1 is 48.5 ms, of a fourth 72.8 ms
constexpr double kGoodMatch = 0.9;          // below this the deep room is used
constexpr double kShortestJump = 2.4, kWindow = 25.0;
constexpr double kEarlyWindow = 6.0;        // right after a pick there is no more material
constexpr double kPickFade = 2.0, kDownLanding = 3.0;
constexpr double kPeriodFactor = 1.3, kLongestPeriod = 24.3; // 24.3 is E1. With 1.2 single notes on E1 break up
constexpr double kMostLatency = 12.0;
constexpr double kPickOffset = 1.5;         // the attack begins this long before the detector sees it
constexpr double kGlide = 20.0, kBypassFade = 25.0;

double shortestFade (double ratio) noexcept { return ratio < 1.58 ? 6.0 : 3.0; } // 3 ms from +8 semitones
}

void Transposer::Onset::prepare (double sampleRate, double corner, double averageMs, double riseFactor) noexcept
{
    high = design::highPass (sampleRate, corner);
    coef = timeCoef (averageMs, sampleRate);
    rise = riseFactor;
    length = std::max (1, (int) std::lround (0.001 * sampleRate));
}

void Transposer::Onset::reset() noexcept
{
    for (auto& s : state)
        s.reset();
    cells.fill (0.0);
    energy = top = loudest = softest = 0.0;
    pos = phase = 0;
}

bool Transposer::Onset::process (const std::array<double, kMaxChannels>& x, int numCh) noexcept
{
    double now = 0.0;
    for (int k = 0; k < numCh; ++k)
    {
        const double h = state[(size_t) k].process (high, x[(size_t) k]);
        now += h * h;
    }
    energy = now + (energy - now) * coef;
    top = std::max (top, energy);
    if (++phase >= length)
    {
        phase = 0;
        cells[(size_t) pos] = top;
        top = 0.0;
        pos = (pos + 1) % kCells;
        loudest = 0.0;
        softest = 1.0e9;
        for (int i = 0; i < kCells - 5; ++i) // the last 5 ms may already contain the attack
        {
            const double c = cells[(size_t) ((pos + i) % kCells)];
            loudest = std::max (loudest, c);
            softest = std::min (softest, c);
        }
    }
    return energy > rise * loudest && energy > 4.0 * softest && energy > 3.0e-9;
}

/** Where the read position lands after a pick, in ms behind the newest sample. Shifting up, the position catches up with
    the present and must jump back by a period before it gets there; landing closer would play the attack twice. */
double Transposer::landing (double r) const noexcept
{
    if (r <= 1.0)
        return kDownLanding;
    return r * std::min (kMostLatency, kLast + shortestFade (r) * (r - 1.0) + kPeriodFactor * (1.0 - 1.0 / r) * kLongestPeriod);
}

void Transposer::prepare (const Spec& s)
{
    sr = s.sampleRate;
    ms = 0.001 * sr;
    every = std::max (1, (int) std::lround (sr / 4000.0));
    low1 = design::lowPass (sr, kSteer, 0.5412);
    low2 = design::lowPass (sr, kSteer, 1.3066);
    wide1 = design::lowPass (sr, 900.0, 0.5412);
    wide2 = design::lowPass (sr, 900.0, 1.3066);
    // The upper band sees the pick even between equally loud notes. The lower one is for dark strings, whose treble is
    // below the noise; sustained notes and chords reach +2.5 dB there, a pick has to bring +4 dB.
    onsets[0].prepare (sr, 2500.0, 0.7, 2.0);
    onsets[1].prepare (sr, 800.0, 1.0, 2.5);
    intervalStep = 12.0 / (kGlide * ms);
    wet.prepare (sr, kBypassFade);
    for (auto& c : channels)
        c.wave.prepare ((int) (140.0 * ms) + 8);

    for (int st = -12; st <= 12; ++st)
    {
        const double r = std::exp2 (st / 12.0);
        latencies[(size_t) (st + 12)] = st == 0 ? 0 : (int) std::lround (ms * landing (r) / r);
    }
    target = 0;
    reset();
}

void Transposer::reset() noexcept
{
    for (auto& c : channels)
    {
        c.wave.reset();
        for (auto* f : { &c.low1, &c.low2, &c.wide1, &c.wide2 })
            f->reset();
        c.thin.fill (0.0f);
        c.wide.fill (0.0f);
    }
    for (auto& o : onsets)
        o.reset();
    thinPos = thinPhase = 0;
    sincePick = 1 << 24;
    pick = false;
    start();
    wet.snap (target != 0 ? 1.0 : 0.0);
}

void Transposer::setParams (const Params& p) noexcept
{
    target.store (clamp (p.semitones, -12, 12), std::memory_order_relaxed);
}

void Transposer::start() noexcept
{
    interval = target;
    ratio = std::exp2 (interval / 12.0);
    delay = ms * landing (ratio);
    fading = false;
    heldGain = 0.0;
    ownGain = 1.0;
    retry = 0.0;
}

/** Feeds the slow copies used for the search and the pick detectors. */
void Transposer::listen (const std::array<double, kMaxChannels>& x, int numCh) noexcept
{
    const bool keep = ++thinPhase >= every;
    if (keep)
    {
        thinPhase = 0;
        thinPos = (thinPos + 1) & (kThin - 1);
    }
    for (int k = 0; k < numCh; ++k)
    {
        auto& c = channels[(size_t) k];
        const double low = c.low2.process (low2, c.low1.process (low1, x[(size_t) k]));
        const double mid = c.wide2.process (wide2, c.wide1.process (wide1, x[(size_t) k]));
        if (keep)
        {
            c.thin[(size_t) thinPos] = c.thin[(size_t) (thinPos + kThin)] = (float) low;
            c.wide[(size_t) thinPos] = c.wide[(size_t) (thinPos + kThin)] = (float) mid;
        }
    }

    sincePick = std::min (sincePick + 1, 1 << 24);
    const bool bright = onsets[0].process (x, numCh), dark = onsets[1].process (x, numCh);
    pick = (bright || dark) && sincePick > 40.0 * ms;
    if (pick)
        sincePick = 0;
}

void Transposer::beginFade (double newDelay, double length, double match) noexcept
{
    next = newDelay;
    fadeLength = std::max (1, (int) std::lround (length));
    fadePos = 0;
    fadeMatch = match;
    fading = true;
    retry = 0.0;
}

/** After a pick: read the attack at once. A fade that is still running goes on as a frozen mixture. */
void Transposer::land() noexcept
{
    if (fading)
    {
        const double b = 0.5 - 0.5 * std::cos (kPi * (fadePos + 1) / fadeLength), a = 1.0 - b;
        const double norm = 1.0 / std::sqrt (a * a + b * b + 2.0 * a * b * fadeMatch);
        heldDelay = delay;
        heldGain = a * norm;
        delay = next;
        ownGain = b * norm;
    }
    beginFade (ms * landing (ratio), kPickFade * ms, 0.0);
}

/** Lag between two windows of the slow copy that gives the best match for its length. Long jumps are preferred: they are
    needed less often, and only they fit all notes of a chord. Distances in samples. */
Transposer::Jump Transposer::search (double shortest, double longest, double window, bool towardsNew, bool useWide, int numCh) const noexcept
{
    std::array<float, 336> r;
    const int n = (int) (window / every), at = (int) std::lround (delay / every);
    const int lo = std::max (3, (int) std::ceil (shortest / every)), hi = std::min ((int) (longest / every), (int) r.size() - 3);
    if (hi < lo || n < 8)
        return {};

    std::array<double, 336> cross {}, energy {};
    double own = 1.0e-12;
    for (int k = 0; k < numCh; ++k)
    {
        const auto& c = channels[(size_t) k];
        const float* end = (useWide ? c.wide : c.thin).data() + thinPos + kThin + 1;
        const float* a = end - at - n;
        own += pitch::dot (a, a, n);
        const int dir = towardsNew ? 1 : -1;
        const float* b = a + dir * (lo - 2);
        double e = pitch::dot (b, b, n);
        for (int j = lo - 2; j <= hi + 2; ++j, b += dir)
        {
            cross[(size_t) j] += pitch::dot (a, b, n);
            energy[(size_t) j] += e;
            e += towardsNew ? (double) b[n] * b[n] - (double) b[0] * b[0] : (double) b[-1] * b[-1] - (double) b[n - 1] * b[n - 1];
        }
    }
    for (int j = lo - 2; j <= hi + 2; ++j)
        r[(size_t) j] = (float) (cross[(size_t) j] / std::sqrt (own * std::max (energy[(size_t) j], 1.0e-12)));

    Jump best;
    double cost = 1.0e9;
    for (int j = lo; j <= hi; ++j)
        if (const float* p = &r[(size_t) j]; p[0] >= p[-1] && p[0] > p[1] && p[0] > 0.0f)
        {
            const double x = pitch::vertex (p[-1], p[0], p[1]).x, match = std::min (1.0, pitch::between (p, x));
            if (const double c = (1.0 - match) / (j + x); c < cost)
            {
                cost = c;
                best = { (j + x) * every, match };
            }
        }
    if (cost > 1.0e8) // no peak at all: noise, silence or a very short range
        best = { (double) hi * every, clamp ((double) r[(size_t) hi], 0.0, 1.0) };
    return best;
}

/** Full-band match of the signal at two delays. */
double Transposer::similarity (double from, double to, double window, int numCh) const noexcept
{
    const int a = (int) std::lround (from), b = (int) std::lround (to), step = std::max (1, (int) std::lround (sr / 24000.0));
    double cross = 0.0, ea = 1.0e-12, eb = 1.0e-12;
    for (int k = 0; k < numCh; ++k)
        for (int i = 0; i < (int) window; i += step)
        {
            const double x = channels[(size_t) k].wave.at (a + i), y = channels[(size_t) k].wave.at (b + i);
            cross += x * y;
            ea += x * x;
            eb += y * y;
        }
    return clamp (cross / std::sqrt (ea * eb), 0.0, 1.0);
}

/** The read position is at the end of its room: jump. */
void Transposer::splice (int numCh) noexcept
{
    const bool down = ratio < 1.0;
    const double speed = std::abs (ratio - 1.0), least = shortestFade (ratio), shortest = kShortestJump * ms;
    double room = down ? delay - kNearest * ms : (kNearest + kRoom) * ms - delay, window = kWindow * ms;
    double deep = (kNearest + kDeepRoom) * ms - delay;
    bool early = false;

    // Never jump back over a fresh attack, it would be heard twice.
    if (const double back = sincePick + kPickOffset * ms - delay; ! down && back > shortest + ms)
    {
        if (back < room)
        {
            window = kEarlyWindow * ms;
            early = true;
        }
        room = std::min (room, back);
        deep = std::min (deep, back);
    }

    auto jump = search (shortest, room, window, down, early, numCh);
    if (jump.match < kGoodMatch)
    {
        // A chord whose common period is longer than the room: wait or look further back.
        if (down && deep > 0.0)
        {
            retry = delay + 2.0 * ms;
            return;
        }
        if (! down && deep > room)
            jump = search (shortest, deep, window, false, early, numCh);
    }

    const double to = delay + (down ? -jump.distance : jump.distance);
    const double match = similarity (delay, to, (early ? kEarlyWindow : 12.0) * ms, numCh);
    double fade = 30.0 + 90.0 * clamp ((0.95 - match) / 0.35, 0.0, 1.0);
    if (down)
        fade = std::min (fade, std::max (least, 0.45 * jump.distance / ms / speed));
    else
        fade = std::min ({ fade, std::max (least, kRoom / (6.0 * speed)), std::max (1.5, (delay / ms - 0.5 * kLast) / speed) });
    beginFade (to, fade * ms, match);
}

void Transposer::process (Audio a) noexcept
{
    std::array<double, kMaxChannels> x {};
    const int goal = target.load (std::memory_order_relaxed);
    if (goal != 0 && wet.settled() && wet.current() == 0.0)
        start();
    wet.target (goal != 0 ? 1.0 : 0.0);

    for (int i = 0; i < a.n; ++i)
    {
        for (int k = 0; k < a.numCh; ++k)
        {
            auto& s = a.ch[(size_t) k][i];
            s = sanitise (s);
            x[(size_t) k] = s;
            channels[(size_t) k].wave.write (s);
        }
        listen (x, a.numCh);
        const double w = wet.next();
        if (w == 0.0 && goal == 0)
            continue; // the output is the input

        if (goal != 0 && interval != goal)
        {
            interval += clamp (goal - interval, -intervalStep, intervalStep);
            ratio = std::exp2 (interval / 12.0);
        }

        const double drift = 1.0 - ratio;
        delay = std::max (2.0, delay + drift);
        next = std::max (2.0, next + drift);
        heldDelay = std::max (2.0, heldDelay + drift);

        if (pick)
            land();
        else if (! fading && (ratio < 1.0 ? delay >= std::max ((kNearest + kRoom) * ms, retry)
                                          : ratio > 1.0 && delay <= (kLast + shortestFade (ratio) * (ratio - 1.0)) * ms + 4.0))
            splice (a.numCh);

        double ga = 1.0, gb = 0.0;
        if (fading)
        {
            const double b = 0.5 - 0.5 * std::cos (kPi * (fadePos + 1) / fadeLength), c = 1.0 - b;
            const double norm = 1.0 / std::sqrt (c * c + b * b + 2.0 * c * b * fadeMatch);
            ga = c * norm;
            gb = b * norm;
        }
        for (int k = 0; k < a.numCh; ++k)
        {
            const auto& wave = channels[(size_t) k].wave;
            double y = ga * ownGain * wave.cubic (delay);
            if (heldGain != 0.0)
                y += ga * heldGain * wave.cubic (heldDelay);
            if (fading)
                y += gb * wave.cubic (next);
            a.ch[(size_t) k][i] = (float) (x[(size_t) k] + (y - x[(size_t) k]) * w);
        }
        if (fading && ++fadePos >= fadeLength)
        {
            fading = false;
            delay = next;
            heldGain = 0.0;
            ownGain = 1.0;
        }
    }
}

} // namespace nyz
