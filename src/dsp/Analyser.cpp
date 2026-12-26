#include "Analyser.h"

namespace nyz
{
namespace
{
constexpr double kLowWindow = 0.256, kHighWindow = 0.043; // seconds
constexpr double kLowOnly = 400.0, kHighOnly = 1000.0;    // Hz, the two transforms blend in between
constexpr double kThinnedRate = 5500.0, kThinningCut = 1500.0;
constexpr double kAttackMs = 12.0, kFallPerSecond = 30.0; // dB
constexpr double kGoneAfter = 0.5;                        // seconds without a sample: the audio has stopped
} // namespace

void Analyser::Spectrum::prepare (int windowLength, double sampleRate)
{
    const int size = (int) std::bit_ceil ((unsigned) (2 * windowLength));
    fft = RealFft (size);
    window.resize ((size_t) windowLength);
    double sum = 0.0;
    for (int i = 0; i < windowLength; ++i)
        sum += window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (kTwoPi * (i + 0.5) / windowLength));
    for (auto& w : window)
        w *= (float) (2.0 / sum); // a sine of amplitude 1 gives 1
    frame.assign ((size_t) size, 0.0f);
    bins.assign ((size_t) size / 2 + 1, {});
    magnitude.assign (bins.size(), 0.0f);
    binsPerHz = size / sampleRate;
}

void Analyser::Spectrum::measure (const std::vector<float>& ring, size_t end)
{
    const size_t mask = ring.size() - 1, length = window.size();
    for (size_t i = 0; i < length; ++i)
        frame[i] = window[i] * ring[(end - length + i) & mask];
    fft.forward (frame.data(), bins.data());
    for (size_t k = 0; k < bins.size(); ++k)
        magnitude[k] = std::abs (bins[k]);
}

/** Highest magnitude within half a point to both sides, in dB. */
double Analyser::Spectrum::level (double freq) const noexcept
{
    static const double half = std::pow (1000.0, 0.5 / (kPoints - 1));
    const double from = freq / half * binsPerHz, to = freq * half * binsPerHz;
    if (to >= (double) (magnitude.size() - 1))
        return kFloorDb;
    auto between = [this] (double x)
    {
        const auto k = (size_t) x;
        return lerp ((double) magnitude[k], (double) magnitude[k + 1], x - (double) k);
    };
    double top = std::max (between (from), between (to));
    for (auto k = (size_t) from + 1; (double) k < to; ++k)
        top = std::max (top, (double) magnitude[k]);
    return gainToDb (top);
}

void Analyser::prepareRate (double sampleRate)
{
    rate = sampleRate;
    keepEvery = std::max (1, (int) (rate / kThinnedRate));
    untilKept = 0;
    const double slowRate = rate / keepEvery;
    const int lowLength = (int) std::lround (kLowWindow * slowRate), highLength = (int) std::lround (kHighWindow * rate);
    low.prepare (lowLength, slowRate);
    high.prepare (highLength, rate);
    slowRing.assign (std::bit_ceil ((size_t) lowLength), 0.0f);
    ring.assign (std::bit_ceil ((size_t) highLength), 0.0f);
    pos = slowPos = 0;
    for (size_t i = 0; i < thinning.size(); ++i) // Butterworth, order 8
        thinning[i] = design::lowPass (rate, kThinningCut, 0.5 / std::cos (kPi * (2.0 * (double) i + 1.0) / 16.0));
    thinningState = {};

    float old[1024]; // samples of the old rate
    while (fifo.pull (old, 1024) == 1024) {}
}

void Analyser::take (float x) noexcept
{
    x = sanitise (x);
    ring[pos++ & (ring.size() - 1)] = x;
    double y = x;
    for (size_t i = 0; i < thinning.size(); ++i)
        y = thinningState[i].process (thinning[i], y);
    if (untilKept-- == 0)
    {
        untilKept = keepEvery - 1;
        slowRing[slowPos++ & (slowRing.size() - 1)] = (float) y;
    }
}

const std::vector<float>& Analyser::update()
{
    const auto now = std::chrono::steady_clock::now();
    const double seconds = last == std::chrono::steady_clock::time_point {} ? 0.0 : std::chrono::duration<double> (now - last).count();
    last = now;
    return update (seconds);
}

const std::vector<float>& Analyser::update (double seconds)
{
    seconds = isFinite (seconds) ? clamp (seconds, 0.0, 10.0) : 0.0;
    double wanted = wantedRate.load (std::memory_order_relaxed);
    if (! isFinite (wanted) || wanted < 8000.0 || wanted > 768000.0)
        wanted = 48000.0;
    if (levels.empty())
    {
        levels.assign ((size_t) kPoints, kFloorDb);
        goal = levels;
    }
    if (wanted != rate)
        prepareRate (wanted);

    float chunk[1024];
    bool news = false;
    for (int left = fifo.available(); left > 0;) // not more than was there at the start, the audio goes on
    {
        const int n = fifo.pull (chunk, std::min (left, 1024));
        for (int i = 0; i < n; ++i)
            take (chunk[i]);
        news = true;
        left -= n;
    }

    if (news)
    {
        silentFor = 0.0;
        low.measure (slowRing, slowPos);
        high.measure (ring, pos);
        for (int i = 0; i < kPoints; ++i)
        {
            const double f = frequency (i), share = clamp (std::log (f / kLowOnly) / std::log (kHighOnly / kLowOnly), 0.0, 1.0);
            const double a = share < 1.0 ? low.level (f) : 0.0, b = share > 0.0 ? high.level (f) : 0.0;
            goal[(size_t) i] = std::max (kFloorDb, (float) lerp (a, b, share));
        }
    }
    else if ((silentFor += seconds) > kGoneAfter)
    {
        std::fill (goal.begin(), goal.end(), kFloorDb);
        std::fill (ring.begin(), ring.end(), 0.0f); // or the old sound would come back with the next sample
        std::fill (slowRing.begin(), slowRing.end(), 0.0f);
        thinningState = {};
    }

    const auto rise = (float) (1.0 - std::exp (-1000.0 * seconds / kAttackMs)), fall = (float) (kFallPerSecond * seconds);
    for (size_t i = 0; i < levels.size(); ++i)
        levels[i] = goal[i] > levels[i] ? levels[i] + rise * (goal[i] - levels[i]) : std::max (goal[i], levels[i] - fall);
    return levels;
}

} // namespace nyz
