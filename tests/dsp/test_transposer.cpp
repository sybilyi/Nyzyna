// SOURCES: Transposer.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Transposer.h"
#include "../../src/dsp/core/Filters.h"
#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>
#include <random>
using namespace nyz;

// Every allocation of this program is counted, so a test can show that process() makes none.
static std::atomic<long> allocations { 0 };
void* operator new (size_t n) { ++allocations; if (void* p = std::malloc (n)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, size_t) noexcept { std::free (p); }

namespace
{
using sig::Buffer;
constexpr double kNotes[] { 30.8677, 41.2034, 55.0, 73.4162, 97.9989, 195.9977 };
double ratioOf (int semitones) { return std::pow (2.0, semitones / 12.0); }
double partial (double freq, int k, double stiff) { return freq * k * std::sqrt ((1 + stiff * k * k) / (1 + stiff)); }

/** Plucked string: stretched partials, treble that dies first, pick noise. release mutes the end. */
struct Pluck
{
    double freq = 41.2, seconds = 1.0, sr = 48000, stiff = 1.5e-4, peak = 0.3, release = 0;
    std::uint32_t seed = 1;

    Buffer make() const
    {
        std::mt19937 rng (seed);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        const double pick = 0.12 + 0.15 * u (rng), pickup = 0.1 + 0.12 * u (rng);
        std::vector<double> x ((size_t) std::lround (seconds * sr), 0.0);
        for (int k = 1; k <= 60; ++k)
        {
            const double f = partial (freq, k, stiff);
            if (f > 6000) break;
            const double khz = f / 1000, rate = 0.8 + 2.63 * khz + 1.17 * khz * khz;
            const double a = std::abs (std::sin (kPi * k * pick) * std::sin (kPi * k * pickup)) / k + 0.004 / k;
            const auto turn = std::polar (std::exp (-rate / sr), kTwoPi * f / sr);
            auto z = std::polar (a, 0.6 * (u (rng) - 0.5) + (u (rng) < 0.5 ? 0 : kPi));
            for (auto& v : x) { v += z.imag(); z *= turn; }
        }
        double top = 0;
        const double rise = 0.0015 * sr, fall = release * sr;
        for (size_t i = 0; i < x.size(); ++i)
        {
            if ((double) i < rise) x[i] *= (double) i / rise;
            if ((double) (x.size() - i) < fall) x[i] *= (double) (x.size() - i) / fall;
            top = std::max (top, std::abs (x[i]));
        }
        const auto hiss = sig::noise (0.15, seconds, sr, seed * 7 + 3);
        Buffer out (x.size());
        for (size_t i = 0; i < x.size(); ++i)
            out[i] = (float) (peak * (x[i] / top + hiss[i] * std::exp (-(double) i / sr / 0.003)));
        return out;
    }
};

/** Steady tone with stretched partials falling as 1/k. */
Buffer rich (double freq, double seconds, double sr = 48000, double stiff = 1.5e-4)
{
    std::vector<double> x ((size_t) std::lround (seconds * sr), 0.0);
    for (int k = 1; k <= 12; ++k)
    {
        const auto turn = std::polar (1.0, kTwoPi * partial (freq, k, stiff) / sr);
        auto z = std::polar (0.12 / k, 0.9 * k * k);
        for (auto& v : x) { v += z.imag(); z *= turn; }
    }
    Buffer out;
    for (double v : x) out.push_back ((float) v);
    return out;
}

Buffer mix (Buffer a, const Buffer& b) { for (size_t i = 0; i < a.size(); ++i) a[i] += b[i]; return a; }

Transposer& prepared (int semitones, double sr = 48000)
{
    static Transposer fx;
    fx.prepare ({ sr, 2048 });
    fx.setParams ({ semitones });
    fx.reset();
    return fx;
}

Buffer play (int semitones, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    sig::run (prepared (semitones, sr), x, blocks);
    return x;
}

/** Mean frequency of the component near f: phase slope between two windows of 1 s that are 0.5 s apart. */
double measuredPitch (const Buffer& b, double f, double sr, double from)
{
    const auto n = (size_t) sr, first = (size_t) (from * sr), step = (size_t) (0.5 * sr);
    const auto bin = [&] (size_t start)
    {
        std::complex<double> acc = 0;
        for (size_t i = 0; i < n && start + i < b.size(); ++i)
            acc += (0.5 - 0.5 * std::cos (kTwoPi * (double) i / (double) n)) * (double) b[start + i] * std::polar (1.0, -kTwoPi * f * (double) (start + i) / sr);
        return acc;
    };
    return f + std::arg (bin (first + step) * std::conj (bin (first))) / (kTwoPi * 0.5);
}
double centsOff (double f, double ref) { return 1200 * std::log2 (f / ref); }

/** Energy outside +/- 4 Hz of the expected partials against the energy inside, 8 Hz to 8 kHz, in dB. */
double sidebands (const Buffer& b, const std::vector<double>& expected, double sr)
{
    const int size = sr > 130000 ? 1 << 18 : (sr > 60000 ? 1 << 17 : 1 << 16);
    const auto s = sig::spectrumDb (b, size);
    double in = 0, out = 0;
    for (size_t k = 1; k < s.size(); ++k)
    {
        const double f = (double) k * sr / size;
        if (f < 8 || f > 8000) continue;
        bool wanted = false;
        for (double e : expected) wanted = wanted || std::abs (f - e) <= 4;
        (wanted ? in : out) += std::pow (10.0, s[k] / 10);
    }
    return 10 * std::log10 (out / in);
}
std::vector<double> partialsOf (std::initializer_list<double> notes, double ratio, double stiff = 1.5e-4)
{
    std::vector<double> e;
    for (double f : notes) for (int k = 1; k <= 12; ++k) e.push_back (ratio * partial (f, k, stiff));
    return e;
}

/** Envelope of the pick noise: energy above a corner frequency, 0.5 ms average. */
Buffer pickEnvelope (const Buffer& b, double corner, double sr)
{
    const auto hp1 = design::highPass (sr, corner, 0.5412), hp2 = design::highPass (sr, corner, 1.3066);
    BiquadState s1, s2;
    const double c = timeCoef (0.5, sr);
    double e = 0;
    Buffer out;
    for (float x : b)
    {
        const double y = s2.process (hp2, s1.process (hp1, x));
        e = c * e + (1 - c) * y * y;
        out.push_back ((float) std::sqrt (e));
    }
    return out;
}

/** A riff: 16 notes, 220 ms each, damped before the next pick. */
struct Riff
{
    Buffer x;
    std::vector<double> picks;
    explicit Riff (double sr = 48000, double spacing = 0.22)
    {
        const int notes[] { 28, 31, 33, 28, 35, 33, 40, 38, 23, 26, 28, 43, 40, 35, 31, 28 };
        unsigned seed = 11;
        x = sig::silence (0.1, sr);
        for (int n : notes)
        {
            picks.push_back ((double) x.size() / sr);
            const auto b = Pluck { 440 * std::pow (2.0, (n - 69) / 12.0), spacing, sr, 1.5e-4, 0.3, 0.012, ++seed }.make();
            x.insert (x.end(), b.begin(), b.end());
        }
        const auto rest = sig::silence (0.1, sr);
        x.insert (x.end(), rest.begin(), rest.end());
    }
};

struct Arrival { double median = 0, near = 0; int doubled = 0; double lowest = 99, highest = -99; };
/** When each pick comes out, how many come out twice, and the level of the note body. */
Arrival arrivals (const Riff& riff, const Buffer& y, int semitones, double latencyMs, double sr)
{
    const auto in = pickEnvelope (riff.x, 3000, sr), out = pickEnvelope (y, 3000 * ratioOf (std::min (0, semitones)), sr);
    Arrival a;
    std::vector<double> late;
    for (double t : riff.picks)
    {
        const auto rise = [&] (const Buffer& e, double length)
        {
            const auto from = (size_t) (t * sr), to = std::min (e.size(), (size_t) ((t + length) * sr));
            const float top = *std::max_element (e.begin() + (std::ptrdiff_t) from, e.begin() + (std::ptrdiff_t) to);
            size_t i = from;
            while (e[i] < 0.5f * top) ++i;
            // a second burst after a clear gap is the same pick again
            int bursts = 0;
            size_t quiet = to;
            for (size_t k = i; k < to; ++k)
            {
                if (e[k] > 0.35f * top && k > quiet + (size_t) (0.004 * sr)) { ++bursts; quiet = to; }
                if (e[k] > 0.2f * top) quiet = to; else if (quiet == to) quiet = k;
            }
            return std::pair { (double) i / sr, bursts };
        };
        const auto [start, unused] = rise (in, 0.04);
        const auto [heard, again] = rise (y.empty() ? in : out, 0.08);
        late.push_back (1000 * (heard - start));
        a.doubled += again > 0;
        const auto level = [&] (const Buffer& b, double shift) { return sig::rmsDb (b, (size_t) ((t + shift + 0.005) * sr), (size_t) ((t + shift + 0.1) * sr)); };
        const double change = level (y, late.back() / 1000) - level (riff.x, 0);
        a.lowest = std::min (a.lowest, change);
        a.highest = std::max (a.highest, change);
    }
    for (double l : late) a.near += std::abs (l - latencyMs) <= 1.5 ? 1.0 / (double) late.size() : 0;
    std::sort (late.begin(), late.end());
    a.median = late[late.size() / 2];
    return a;
}
}

TEST (zero_is_the_input)
{
    const auto x = Pluck { 41.2, 1.0 }.make();
    CHECK (play (0, x) == x);
    CHECK (prepared (0).latencySamples() == 0);
}

TEST (steady_tones)
{
    double worstCents = 0, worstBands = -99;
    for (int st = -12; st <= 12; ++st)
    {
        if (st == 0) continue;
        double cents = 0, bands = -99;
        for (double f : kNotes)
        {
            const auto y = play (st, rich (f, 2.2));
            cents = std::max (cents, std::abs (centsOff (measuredPitch (y, f * ratioOf (st), 48000, 0.6), f * ratioOf (st))));
            bands = std::max (bands, sidebands (y, partialsOf ({ f }, ratioOf (st)), 48000));
        }
        INFO ((st > 0 ? "+" : "") << st << " st: worst pitch error " << cents << " cents, sidebands " << bands << " dB");
        CHECK (cents <= 3);
        CHECK (bands <= (std::abs (st) <= 2 ? -15 : -10));
        worstCents = std::max (worstCents, cents);
        worstBands = std::max (worstBands, bands);
    }
    INFO ("all intervals, B0 to G3: " << worstCents << " cents, " << worstBands << " dB");
}

TEST (picks_arrive_on_time)
{
    const Riff riff;
    int largest = 0;
    for (int st = -12; st <= 12; ++st)
    {
        if (st == 0) continue;
        const auto y = play (st, riff.x);
        const int reported = prepared (st).latencySamples();
        largest = std::max (largest, reported);
        const auto a = arrivals (riff, y, st, reported / 48.0, 48000);
        INFO ((st > 0 ? "+" : "") << st << " st: reported " << reported / 48.0 << " ms, median " << a.median << " ms, " << 100 * a.near
              << " % within 1.5 ms, " << a.doubled << " of 16 doubled, body " << a.lowest << " to " << a.highest << " dB");
        CHECK (std::abs (a.median - reported / 48.0) <= 1);
        CHECK (a.near >= 0.9);
        CHECK (a.doubled == 0); // the design allows 8 from +6 on
        CHECK (a.lowest >= -2 && a.highest <= 2);
        CHECK (reported > 0 && reported <= 13 * 48);
    }
    CHECK (prepared (0).maxLatencySamples() == largest);
}

TEST (dark_strings_arrive_on_time)
{
    // Old strings with the tone control down: nothing is left above the hiss where the bright pick would be. 0.1 s between notes.
    const int notes[] { 28, 31, 33, 28, 35, 33, 40, 38, 23, 26, 28, 43, 40, 35, 31, 28 };
    struct Case { double tone, hissDb; };
    for (auto c : { Case { 800, -75 }, Case { 500, -70 }, Case { 400, -60 } })
        for (int st : { -5, 3 })
        {
            Buffer x = sig::silence (0.1, 48000);
            std::vector<size_t> picks;
            unsigned seed = 60;
            for (int n : notes)
            {
                x.resize (x.size() + 4800);
                picks.push_back (x.size());
                const auto b = Pluck { 440 * std::pow (2.0, (n - 69) / 12.0), 0.25, 48000, 1.5e-4, 0.3, 0.012, ++seed }.make();
                x.insert (x.end(), b.begin(), b.end());
            }
            x.resize (x.size() + 4800);
            const auto lp = design::lowPass (48000, c.tone);
            BiquadState f;
            const auto hiss = sig::noise (dbToGain (c.hissDb) * std::sqrt (3.0), (double) x.size() / 48000, 48000);
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = (float) f.process (lp, x[i]) + (i < hiss.size() ? hiss[i] : 0.0f);

            // the moment the slope of the wave has reached half of its largest value, over 2 ms
            const auto slope = [] (const Buffer& b)
            {
                Buffer e;
                double v = 0, last = 0;
                for (float s : b) { v += ((s - last) * (s - last) - v) * (1 - timeCoef (2, 48000)); last = s; e.push_back ((float) std::sqrt (v)); }
                return e;
            };
            const auto in = slope (x), out = slope (play (st, x));
            const double reported = prepared (st).latencySamples();
            int onTime = 0;
            double worst = 0;
            for (size_t t : picks)
            {
                const auto rise = [t] (const Buffer& e, size_t length)
                {
                    const float top = *std::max_element (e.begin() + (std::ptrdiff_t) t, e.begin() + (std::ptrdiff_t) (t + length));
                    size_t i = t;
                    while (e[i] < 0.5f * top) ++i;
                    return (double) i;
                };
                const double late = (rise (out, 3000) - rise (in, 1500) - reported) / 48;
                onTime += std::abs (late) <= 4;
                worst = std::max (worst, std::abs (late));
            }
            INFO (c.tone << " Hz, hiss " << c.hissDb << " dBFS, " << st << " st: " << onTime << " of 16 within 4 ms, worst " << worst << " ms");
            CHECK (onTime >= 15);
        }
}

TEST (two_note_chords)
{
    // root and fifth, fourth, octave and tenth on a bass; sidebands against the partials of both notes
    struct Chord { const char* name; double low, high; };
    for (auto c : { Chord { "E1+B1", 41.2034, 61.7354 }, { "A1+E2", 55, 82.4069 }, { "E1+E2", 41.2034, 82.4069 }, { "E1+A1", 41.2034, 55 }, { "A1+D2", 55, 73.4162 }, { "A1+C#3", 55, 138.5913 } })
    {
        std::ostringstream line;
        for (int st : { -12, -5, -2, 2, 5, 12 })
        {
            const auto y = play (st, mix (rich (c.low, 2.2), rich (c.high, 2.2)));
            const double s = sidebands (y, partialsOf ({ c.low, c.high }, ratioOf (st)), 48000);
            line << "  " << st << ": " << std::round (s * 10) / 10;
            CHECK_MSG (s <= (std::abs (st) <= 2 ? -20 : (std::abs (st) <= 5 ? -17 : -12)), c.name << " at " << st << ": " << s);
        }
        INFO (c.name << " sidebands in dB," << line.str());
    }
}

TEST (changing_the_interval)
{
    // a new interval every 150 ms while a note rings, zero included
    const auto x = rich (55, 3.0);
    const int steps[] { 0, -5, -2, 0, 7, 12, -12, 0, 1, -1, 3, 0, -7, 5 };
    Transposer fx;
    fx.prepare ({ 48000, 480 });
    fx.reset();
    auto y = x;
    int block = 0;
    struct Moving { Transposer& fx; const int* steps; int& block; void process (Audio a) { fx.setParams ({ steps[(block++ / 15) % 14] }); fx.process (a); } } moving { fx, steps, block };
    sig::run (moving, y, { 480 });
    const auto hp = design::highPass (48000, 6000);
    BiquadState a, b;
    double top = 0;
    for (size_t i = 0; i < y.size(); ++i)
    {
        const double v = b.process (hp, a.process (hp, y[i]));
        if (i > 1000) top = std::max (top, std::abs (v));
    }
    const double residue = gainToDb (top) - gainToDb (sig::peak (y));
    INFO ("residue above 6 kHz: " << residue << " dB");
    CHECK (residue <= -50);
    CHECK_MSG (sig::clickDb (y, 48000, 1000) < sig::clickDb (play (12, x), 48000, 1000) + 3, sig::clickDb (y, 48000, 1000) << " against " << sig::clickDb (play (12, x), 48000, 1000));

    // back at zero the output is the input again, exactly
    fx.setParams ({ 0 });
    auto z = x;
    sig::run (fx, z, { 480 });
    CHECK (std::equal (z.begin() + 9600, z.end(), x.begin() + 9600));
    CHECK (fx.latencySamples() == 0);
}

TEST (all_sample_rates)
{
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        for (int st : { -12, -5, 2, 12 })
        {
            double cents = 0, bands = -99;
            for (double f : { 30.8677, 41.2034, 97.9989 })
            {
                const auto y = play (st, rich (f, 2.2, sr), sr);
                cents = std::max (cents, std::abs (centsOff (measuredPitch (y, f * ratioOf (st), sr, 0.6), f * ratioOf (st))));
                bands = std::max (bands, sidebands (y, partialsOf ({ f }, ratioOf (st)), sr));
            }
            const Riff riff (sr);
            const auto y = play (st, riff.x, sr);
            const double reported = prepared (st, sr).latencySamples() / sr * 1000;
            const auto a = arrivals (riff, y, st, reported, sr);
            INFO (sr << " Hz, " << st << " st: " << cents << " cents, " << bands << " dB, picks after " << a.median << " ms (reported " << reported << ")");
            CHECK (cents <= 3);
            CHECK (bands <= (std::abs (st) <= 2 ? -15 : -10));
            CHECK (std::abs (a.median - reported) <= 1);
            CHECK (a.near >= 0.9);
        }
}

TEST (stereo_stays_together)
{
    // Both channels move with one control. The right one is a quieter, inverted copy, 0.5 ms late (two pickups): what
    // relates the channels at the input must relate them at the output.
    const auto x = rich (41.2034, 1.5);
    Buffer l = x, r (x.size());
    for (size_t i = 24; i < r.size(); ++i) r[i] = -0.5f * x[i - 24];
    const auto relation = [&]
    {
        double lr = 0, ll = 0, rr = 0;
        for (size_t i = 24000; i < l.size(); ++i) { lr += (double) l[i] * r[i]; ll += (double) l[i] * l[i]; rr += (double) r[i] * r[i]; }
        return std::pair { lr / std::sqrt (ll * rr), 10 * std::log10 (rr / ll) };
    };
    const auto before = relation();
    sig::runStereo (prepared (-5), l, r);
    const auto after = relation();
    INFO ("correlation " << before.first << " before, " << after.first << " after");
    CHECK_NEAR (after.first, before.first, 0.02);
    CHECK_NEAR (after.second, before.second, 0.3);

    l = r = x;
    sig::runStereo (prepared (-5), l, r);
    CHECK (l == r && l == play (-5, x));

    // a silent right channel stays silent
    l = x; r = sig::silence (1.5, 48000);
    sig::runStereo (prepared (7), l, r);
    CHECK (sig::peak (r) == 0 && sig::rmsDb (l) > -25);
}

TEST (block_size_does_not_matter)
{
    const Riff riff;
    for (int st : { -5, 5 })
        CHECK (play (st, riff.x) == play (st, riff.x, 48000, { 1, 7, 64, 333, 2048 }));
}

TEST (silence_and_bad_samples)
{
    for (int st : { -12, 7 })
    {
        CHECK (sig::peak (play (st, sig::silence (0.5, 48000))) == 0);
        const auto x = rich (55, 2.0);
        const auto good = play (st, x);
        for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 3e38f })
        {
            auto y = x;
            for (size_t i = 24000; i < 24004; ++i) y[i] = bad;
            y = play (st, y);
            CHECK (sig::allFinite (y) && sig::peak (y, 36000) < 1);
            CHECK_NEAR (sig::rmsDb (y, 48000), sig::rmsDb (good, 48000), 0.5);
        }
    }
    auto y = rich (55, 0.5);
    y[12000] = std::numeric_limits<float>::quiet_NaN();
    CHECK (sig::allFinite (play (0, y)));
}

TEST (allocations_and_cpu_load)
{
    const Riff riff;
    for (int st : { 0, -5, 5, 12 })
    {
        double best = 1e9, spike = 1e9;
        long made = 0;
        for (int pass = 0; pass < 5; ++pass)
        {
            auto& fx = prepared (st);
            auto l = riff.x, r = riff.x;
            for (size_t i = 0; i < r.size(); ++i) r[i] *= 0.7f;
            const long before = allocations;
            double sum = 0, worst = 0;
            for (size_t pos = 0; pos + 64 <= l.size(); pos += 64)
            {
                const auto start = std::chrono::steady_clock::now();
                fx.process ({ { l.data() + pos, r.data() + pos }, 2, 64 });
                const double t = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
                sum += t;
                worst = std::max (worst, t);
            }
            made += allocations - before;
            best = std::min (best, sum * 48000 / (double) l.size());
            spike = std::min (spike, worst / (64 / 48000.0));
        }
        INFO (st << " st: stereo load at 48 kHz " << 100 * best << " % on average, " << 100 * spike << " % in the worst block of 64");
        CHECK (made == 0);
        CHECK (best < 0.02);  // the design asks for 1 % in mono
        CHECK (spike < 0.1);
    }
}
