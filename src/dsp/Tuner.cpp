#include "Tuner.h"

namespace nyz
{
namespace
{
constexpr double kThinRate = 4000.0, kHopMs = 8.0;
constexpr double kOpenDb = -50.0, kCloseDb = -60.0;     // mains hum of an idle input stays below
constexpr double kClear = 0.90, kKeep = 0.95;           // 0.95 holds the octave up to +15 dB of 2nd harmonic
constexpr double kMinPeriodMs = 2.2, kMaxPeriodMs = 45.0;    // down to 22.2 Hz: F sharp 0, 69 cents flat; half of the longest window
constexpr double kFirstReadingMs = 76.0;                // two periods of the low B, so no note can be taken for its octave
constexpr double kNeedleMs = 40.0;

double toPitch (double hz) noexcept { return 69.0 + 12.0 * std::log2 (hz / 440.0); }
double toHz (double pitch) noexcept { return 440.0 * std::exp2 ((pitch - 69.0) / 12.0); }
}

void Tuner::prepare (double sampleRate)
{
    every = std::max (1, (int) std::lround (sampleRate / kThinRate));
    filter = { design::onePoleHighPass (sampleRate, 8.0), design::lowPass (sampleRate, 900.0, 0.5412), design::lowPass (sampleRate, 900.0, 1.3066) };
    for (auto& m : memory)
        m.reset();
    phase = 0;
    thinRate.store (sampleRate / every);
    ++generation; // the analysing thread clears its own memory when it sees this
}

void Tuner::push (const float* x, int n) noexcept
{
    std::array<float, 64> out;
    int count = 0;
    for (int i = 0; i < n; ++i)
    {
        double y = sanitise (x[i]);
        for (size_t k = 0; k < filter.size(); ++k)
            y = memory[k].process (filter[k], y);
        if (++phase < every)
            continue;
        phase = 0;
        out[(size_t) count++] = (float) y;
        if (count == (int) out.size())
        {
            fifo.push (out.data(), count);
            count = 0;
        }
    }
    if (count > 0)
        fifo.push (out.data(), count);
}

void Tuner::startOver() noexcept
{
    history.fill (0.0f);
    hopLevels.fill (0.0f);
    level = 0.0;
    open = shown = false;
    age = missing = jumps = recentCount = 0;
}

Tuner::Result Tuner::analyse()
{
    std::array<float, 64> in;
    const int now = generation.load();
    // A full ring has lost samples: whatever is in it is old, and what follows does not continue it.
    if (now != seen || fifo.available() >= kFifo)
    {
        seen = now;
        rate = thinRate.load();
        hop = std::min ((int) in.size(), samples (kHopMs));
        while (fifo.pull (in.data(), (int) in.size()) > 0) {}
        startOver();
    }

    while (fifo.available() >= hop)
    {
        fifo.pull (in.data(), hop);
        std::memmove (history.data(), history.data() + hop, sizeof (float) * (size_t) (kHistory - hop));
        std::copy_n (in.data(), hop, history.data() + kHistory - hop);
        step();
    }

    Result r;
    r.levelDb = (float) (0.5 * gainToDb (level, -320.0));
    if (! shown)
        return r;

    const double shift = toPitch (reference.load()) - 69.0, played = needle - shift;
    if (std::abs (played - note) > 0.55)
        note = (int) std::lround (played);
    r.valid = true;
    r.frequency = (float) toHz (needle);
    r.midiNote = note;
    r.cents = (float) (100.0 * (played - note));
    const auto& strings = kTunings[(size_t) tuning.load()];
    double nearest = strings.count == 0 ? played - note : 1.0e9;
    r.string = -1;
    for (int s = 0; s < strings.count; ++s)
        if (const double off = played - strings.strings[(size_t) s]; std::abs (off) < std::abs (nearest))
        {
            nearest = off;
            r.string = s;
        }
    r.stringCents = (float) (100.0 * nearest);
    return r;
}

/** One hop of 8 ms: level, coarse period, exact pitch, needle. */
void Tuner::step() noexcept
{
    const float* newest = history.data() + kHistory;
    const float energy = pitch::dot (newest - hop, newest - hop, hop) / (float) hop;
    const float before = *std::max_element (hopLevels.begin(), hopLevels.begin() + 5);
    std::copy_backward (hopLevels.begin(), hopLevels.end() - 1, hopLevels.end());
    hopLevels[0] = energy;
    level = 0.0;
    for (int i = 0; i < 5; ++i)
        level += hopLevels[(size_t) i] / 5.0;

    const double db = 0.5 * gainToDb (level, -320.0);
    const bool wasOpen = open;
    open = db > (open ? kCloseDb : kOpenDb);
    if (! open)
    {
        shown = false;
        recentCount = jumps = 0;
        return;
    }
    age = std::min (kHistory, age + hop);
    if (! wasOpen || (energy > 2.5f * before && age > samples (60.0)))
        age = hop; // a new pick

    int window = 0;
    const double coarse = findCoarse (window);
    double exact = 0.0;
    if (coarse > 0.0)
    {
        // Another string without a new pick (or a softer one): the period jumps while the old note is still in the window.
        const double p = toPitch (coarse);
        const bool jumped = shown && std::abs (p - needle) > 0.6;
        jumps = jumped ? (std::abs (p - jumpPitch) < 0.4 ? jumps + 1 : 0) : 0;
        jumpPitch = p;
        if (jumps == 2) // once: the new note is as old as the window that showed it first
            age = std::min (age, window + hop);
        if (! jumped || jumps >= 2)
            exact = findFine (coarse);
    }

    if (exact > 0.0)
    {
        missing = 0;
        show (toPitch (exact));
    }
    else if (++missing > 15)
    {
        shown = false;
        recentCount = 0;
    }
}

/** Frequency from the longest window that fits into the note; shorter ones only when the long one is not clear. */
double Tuner::findCoarse (int& window) noexcept
{
    const float* end = history.data() + kHistory;
    for (double ms : { 90.0, 72.0, 50.0, 30.0 })
    {
        const int n = samples (ms);
        if (n > age + samples (6.0))
            continue;
        const auto p = pitch::findPeriod (end - n, n, kMinPeriodMs * 0.001 * rate, std::min (samples (kMaxPeriodMs), n / 2), kKeep);
        if (p.lag > 0.0 && p.clarity >= kClear)
        {
            window = n;
            return rate / p.lag;
        }
    }
    return 0.0;
}

/** Phase difference of one partial between two windows. Returns 0 while the note is too young or when the result
    contradicts the period. */
double Tuner::findFine (double coarse) const noexcept
{
    if (age < samples (kFirstReadingMs))
        return 0.0;
    // Three periods at least. The window grows with the note up to 110 ms, which separates it better from another string
    // that is still ringing.
    const int usable = age - samples (2.0), wanted = (int) std::lround (4.0 / coarse * rate);
    const int least = (int) std::lround (std::max (3.0 / coarse, 0.036) * rate);
    const int length = std::max (least, std::min (usable - wanted, samples (110.0)));
    const int distance = std::min (wanted, usable - length);
    if (distance < rate / coarse || length + distance > kHistory)
        return 0.0;

    // Blackman window: at three periods the neighbouring partials fall on its zeros, longer it reaches less far.
    const float* late = history.data() + kHistory - length;
    const float* early = late - distance;
    const auto measure = [&] (double hz, double& amplitude)
    {
        const auto turn = std::polar (1.0, -kTwoPi * hz / rate), slow = std::polar (1.0, kTwoPi / length);
        std::complex<double> w = std::polar (1.0, kPi / length), z = 1.0, a = 0.0, b = 0.0;
        for (int i = 0; i < length; ++i)
        {
            const double c = w.real(), g = 0.42 - 0.5 * c + 0.08 * (2.0 * c * c - 1.0);
            a += g * late[i] * z;
            b += g * early[i] * z;
            z *= turn;
            w *= slow;
        }
        amplitude = std::abs (a) + std::abs (b);
        // both windows count time from their own start, so the later one has turned by hz * distance more
        const double angle = std::arg (a * std::conj (b) * std::polar (1.0, -std::fmod (kTwoPi * hz * distance / rate, kTwoPi)));
        return hz + angle * rate / (kTwoPi * distance);
    };

    // The lowest partial that is not lost under the others. On most strings that is the fundamental.
    std::array<double, 4> strength {};
    double top = 0.0;
    for (int k = 1; k <= 4; ++k)
    {
        measure (k * coarse, strength[(size_t) k - 1]);
        top = std::max (top, strength[(size_t) k - 1]);
    }
    int partial = 1;
    while (strength[(size_t) partial - 1] < 0.03 * top)
        ++partial;

    double f = coarse, unused = 0.0;
    for (int pass = 0; pass < 2; ++pass)
        f = measure (partial * f, unused) / partial;
    return f > 0.0 && std::abs (std::log2 (f / coarse)) < 60.0 / 1200.0 ? f : 0.0;
}

/** Median of five readings, then a critically damped follower. A new note is shown at once. */
void Tuner::show (double pitch) noexcept
{
    if (recentCount > 0 && std::abs (pitch - recent[0]) > 0.6)
        recentCount = 0;
    std::copy_backward (recent.begin(), recent.end() - 1, recent.end());
    recent[0] = pitch;
    recentCount = std::min (recentCount + 1, (int) recent.size());

    auto sorted = recent;
    std::sort (sorted.begin(), sorted.begin() + recentCount);
    const double median = 0.5 * (sorted[(size_t) (recentCount - 1) / 2] + sorted[(size_t) recentCount / 2]);

    if (! shown || std::abs (needle - median) > 0.6)
    {
        // Two readings in a row have to agree, a lucky moment in noise does not count.
        if (recentCount < 2 || std::abs (recent[0] - recent[1]) > 0.25)
            return;
        shown = true;
        needle = median;
        needleSpeed = 0.0;
        needleMs = 10.0;
        note = (int) std::lround (median - (toPitch (reference.load()) - 69.0));
        return;
    }
    // Fast at first, because the first readings may still contain the previous string, calm after 120 ms.
    needleMs = std::min (kNeedleMs, needleMs + 0.25 * kHopMs);
    const double off = needle - median, dt = hop / rate, w = 1000.0 / needleMs, decay = std::exp (-w * dt);
    const double c = needleSpeed + w * off;
    needle = median + (off + c * dt) * decay;
    needleSpeed = (needleSpeed - w * c * dt) * decay;
}

} // namespace nyz
