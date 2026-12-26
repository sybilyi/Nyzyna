// SOURCES: Doubler.cpp
#include "../../src/dsp/Doubler.h"
#include "../../src/dsp/core/Filters.h"
#include "../harness/Signal.h"
#include "../harness/Check.h"
#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>

using namespace nyz;
using sig::Buffer;

static long allocations = 0;
void* operator new (size_t n) { ++allocations; if (void* p = std::malloc (n)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, size_t) noexcept { std::free (p); }

namespace
{
constexpr float kFull = 100.0f, kUsual = 87.5f; // kUsual: g = 0.7

/** A driven bass line, 16 notes of 250 ms. */
Buffer riff (double sr = 48000)
{
    Buffer out;
    for (int n : { 28, 31, 33, 28, 35, 33, 40, 38, 23, 26, 28, 43, 40, 35, 31, 28 })
    {
        const auto b = sig::pluck (440 * std::pow (2.0, (n - 69) / 12.0), 0.5, 0.25, sr);
        for (size_t i = 0; i < b.size(); ++i)
            out.push_back ((float) (0.4 * std::tanh (3.0 * b[i]) * std::min (1.0, (double) (b.size() - i) / (0.005 * sr))));
    }
    return out;
}

/** A driven note that does not decay. */
Buffer held (double f, double seconds, double sr = 48000)
{
    Buffer b ((size_t) (seconds * sr));
    for (int h = 1; h <= 20; ++h)
        for (size_t i = 0; i < b.size(); ++i)
            b[i] += (float) (0.2 / h * std::sin (kTwoPi * f * h * (double) i / sr + h * h));
    return b;
}

struct Pair { Buffer l, r; };

Pair play (float spread, Pair x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    Doubler fx;
    fx.prepare ({ sr, 4096 });
    fx.setParams ({ spread });
    fx.reset();
    sig::runStereo (fx, x.l, x.r, blocks);
    return x;
}
Pair widen (float spread, const Buffer& x, double sr = 48000) { return play (spread, { x, x }, sr); }

double correlation (const Buffer& a, const Buffer& b, size_t from = 0, size_t to = ~size_t (0))
{
    double ab = 0, aa = 1e-20, bb = 1e-20;
    for (size_t i = from; i < std::min (to, a.size()); ++i) { ab += (double) a[i] * b[i]; aa += (double) a[i] * a[i]; bb += (double) b[i] * b[i]; }
    return ab / std::sqrt (aa * bb);
}

/** Fourth order, so that nothing of the other side of the corner is left. */
Buffer filtered (const Buffer& x, const BiquadCoefs& c)
{
    BiquadState a, b;
    Buffer y;
    for (float v : x) y.push_back ((float) b.process (c, a.process (c, v)));
    return y;
}

double mix (const Pair& p, size_t i) { return 0.5 * ((double) p.l[i] + p.r[i]); }
double balance (const Pair& p, size_t from = 0, size_t to = ~size_t (0)) { return sig::rmsDb (p.l, from, to) - sig::rmsDb (p.r, from, to); }
}

TEST (zero_is_the_input)
{
    const auto x = riff();
    const auto y = widen (0, x);
    CHECK (y.l == x && y.r == x);
}

TEST (mono_sum_is_the_dry_signal)
{
    const auto x = riff();
    Buffer other (x.size());
    for (size_t i = 7; i < x.size(); ++i) other[i] = 0.6f * x[i - 7]; // the second microphone
    for (const auto& in : { Pair { x, x }, Pair { x, other } })
    {
        const auto y = play (kFull, in);
        double worst = 0;
        for (size_t i = 0; i < x.size(); ++i) worst = std::max (worst, std::abs (mix (y, i) - mix (in, i)));
        INFO ("mono sum off by " << gainToDb (worst / sig::peak (x)) << " dB");
        CHECK (gainToDb (worst / sig::peak (x)) <= -100);
    }
}

TEST (width)
{
    const auto x = riff();
    const auto low = design::lowPass (48000, 120.0), high = design::highPass (48000, 200.0);
    double last = 1.0;
    for (float s : { 25.0f, 50.0f, kUsual, kFull })
    {
        const auto y = widen (s, x);
        const double all = correlation (y.l, y.r), bass = correlation (filtered (y.l, low), filtered (y.r, low));
        const double top = correlation (filtered (y.l, high), filtered (y.r, high));
        INFO ("spread " << s << ": correlation " << all << ", below 120 Hz " << bass << ", above 200 Hz " << top);
        CHECK (all < last && top < all);
        CHECK (top <= (s >= kUsual ? 0.6 : 1.0)); // most of a bass line lies below 150 Hz; the width is up here
        CHECK (bass >= 0.9);
        if (s == kUsual) CHECK (all >= 0.6 && all <= 0.95);
        CHECK (all >= 0.5); // less than this sounds thin when a room adds both speakers
        last = all;
    }
}

TEST (width_does_not_come_and_go)
{
    // The side signal of a held note is a moving comb of two copies. It must never close, and no speaker may win for long:
    // at one moment the partials of a single note always lean to a side.
    const auto high = design::highPass (48000, 300.0);
    for (double f : { 41.2034, 46.2493, 55.0, 65.4064, 73.4162, 82.4069, 97.9989, 123.4708, 146.8324, 195.9977 })
    {
        const auto y = widen (kUsual, held (f, 12));
        Buffer side;
        for (size_t i = 0; i < y.l.size(); ++i) side.push_back (0.5f * (y.l[i] - y.r[i]));
        side = filtered (side, high);
        std::vector<double> level;
        for (size_t at = 48000; at + 2400 <= side.size(); at += 1200) level.push_back (sig::rmsDb (side, at, at + 2400));
        auto sorted = level;
        std::sort (sorted.begin(), sorted.end());
        const double hole = sorted[sorted.size() / 2] - sorted[0];
        double lean = 0;
        for (size_t at = 48000; at + 9600 <= side.size(); at += 4800) lean = std::max (lean, std::abs (balance (y, at, at + 9600)));
        INFO (f << " Hz: deepest hole of 50 ms " << hole << " dB, left against right " << balance (y, 48000) << " dB, for 0.2 s up to " << lean << " dB");
        CHECK (hole <= 10);
        // The limit of 1 dB is for a riff (next test). The drift of 7 ms is not a whole number of cycles of every single
        // note, so what one fundamental adds to a side does not average out completely: 1.07 dB for G3.
        CHECK (std::abs (balance (y, 48000)) <= 1.5);
    }
}

TEST (both_sides_are_equally_loud)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto x = riff (sr);
        const auto y = widen (kUsual, x, sr);
        INFO (sr << " Hz: left against right " << balance (y) << " dB, correlation " << correlation (y.l, y.r));
        CHECK (std::abs (balance (y)) <= 1);
        CHECK (correlation (y.l, y.r) >= 0.6 && correlation (y.l, y.r) <= 0.95);
    }
}

TEST (balance_of_the_input_is_kept)
{
    // two microphones panned apart: the right channel is quieter and a little late
    const auto x = riff();
    for (double db : { -1.5, -3.0, -6.0, -12.0 })
        for (bool swap : { false, true })
        {
            Pair in { x, Buffer (x.size()) };
            for (size_t i = 9; i < x.size(); ++i) in.r[i] = (float) dbToGain (db) * x[i - 9];
            if (swap) std::swap (in.l, in.r);
            const double before = balance (in), after = balance (play (kFull, in));
            INFO ("balance " << before << " dB before, " << after << " dB after");
            CHECK (std::abs (after - before) <= 1);
        }
    // hard to one side: nothing may appear on the other
    const auto y = play (kFull, { x, sig::silence ((double) x.size() / 48000, 48000) });
    CHECK_MSG (sig::peak (y.r) < 1.0e-4 && std::abs (sig::rmsDb (y.l) - sig::rmsDb (x)) < 0.01, sig::peak (y.r));
}

TEST (switching_and_turning)
{
    const auto x = held (55, 3.0);
    const auto hp = design::highPass (48000, 6000);
    // the note itself has nothing above 6 kHz
    struct Knob { Doubler& fx; const std::vector<float>& values; int each, block = 0; void process (Audio a) { fx.setParams ({ values[(size_t) (block++ / each) % values.size()] }); fx.process (a); } };
    for (const auto& values : { std::vector<float> { 0, 100 }, std::vector<float> { 50 }, std::vector<float> { 0, 80, 20, 100, 60 } })
    {
        Doubler fx;
        fx.prepare ({ 48000, 480 });
        fx.setParams ({ values[0] });
        fx.reset();
        Knob knob { fx, values, 9 };
        Pair y { x, x };
        sig::runStereo (knob, y.l, y.r, { 480 });
        const double residue = gainToDb (sig::peak (filtered (y.l, hp), 1000) / sig::peak (x));
        INFO (values.size() << " settings: residue above 6 kHz " << residue << " dB");
        CHECK (residue <= -50);
    }

    // switched on in the middle of a note, the way the chain does it: reset, then process
    Doubler fx;
    fx.prepare ({ 48000, 480 });
    fx.setParams ({ kFull });
    Buffer line;
    for (int k = 0; k < 6; ++k)
    {
        Pair y { x, x };
        const auto skip = (std::ptrdiff_t) (3777 * (k + 1));
        y.l.erase (y.l.begin(), y.l.begin() + skip);
        y.r = y.l;
        fx.reset();
        sig::runStereo (fx, y.l, y.r, { 480 });
        for (size_t i = 0; i < 9600; ++i) y.l[i] -= y.r[i]; // the side signal alone starts from nothing
        y.l.resize (9600);
        line = filtered (y.l, hp);
        CHECK_MSG (gainToDb (sig::peak (line) / sig::peak (x)) <= -50, gainToDb (sig::peak (line) / sig::peak (x)));
    }
}

TEST (one_channel_block_size_and_reset)
{
    const auto x = riff();
    Doubler fx;
    fx.prepare ({ 48000, 4096 });
    fx.setParams ({ kFull });
    fx.reset();
    auto mono = x;
    sig::run (fx, mono);
    CHECK (mono == x);

    const auto a = widen (kFull, x), b = play (kFull, { x, x }, 48000, { 1, 7, 64, 333, 4096 });
    CHECK (a.l == b.l && a.r == b.r);

    Pair again { x, x };
    fx.reset();
    sig::runStereo (fx, again.l, again.r);
    CHECK (again.l == a.l && again.r == a.r);
}

TEST (silence_and_bad_samples)
{
    const auto quiet = widen (kFull, sig::silence (0.5, 48000));
    CHECK (sig::peak (quiet.l) == 0 && sig::peak (quiet.r) == 0);
    const auto x = held (55, 2.0);
    const auto good = widen (kFull, x);
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 3e38f })
        for (float s : { 0.0f, kFull })
        {
            Pair in { x, x };
            for (size_t i = 24000; i < 24004; ++i) in.r[i] = bad;
            const auto y = play (s, in);
            CHECK (sig::allFinite (y.l) && sig::allFinite (y.r));
            CHECK_NEAR (sig::rmsDb (y.r, 72000), sig::rmsDb (s > 0 ? good.r : x, 72000), 0.5);
            CHECK_NEAR (sig::rmsDb (y.l, 72000), sig::rmsDb (s > 0 ? good.l : x, 72000), 0.5);
        }
}

TEST (allocations_and_cpu_load)
{
    const auto x = riff();
    double best = 1e9, spike = 1e9;
    long made = 0;
    for (int pass = 0; pass < 5; ++pass)
    {
        Doubler fx;
        fx.prepare ({ 48000, 64 });
        fx.setParams ({ kFull });
        fx.reset();
        auto l = x, r = x;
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
        fx.setParams ({ 10 });
        fx.reset();
        made += allocations - before;
        best = std::min (best, sum / ((double) x.size() / 48000));
        spike = std::min (spike, worst / (64 / 48000.0));
    }
    INFO ("stereo load at 48 kHz " << 100 * best << " % on average, " << 100 * spike << " % in the worst block of 64");
    CHECK (made == 0);
    CHECK (best < 0.04);
}
