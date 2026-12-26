// SOURCES: Octaver.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Octaver.h"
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
constexpr double kB0 = 30.8677, kE1 = 41.2034, kA1 = 55.0, kD2 = 73.4162, kG2 = 97.9989;
const Octaver::Params kSub1 { 100, 0, 0 }, kSub2 { 0, 100, 0 };

/** Plucked string: stretched partials, treble that dies first, pick noise. `second` is the level of the
    2nd partial against the fundamental in dB; `release` mutes the string at the end. */
struct Pluck
{
    double freq = 41.2, seconds = 1.0, sr = 48000, stiff = 1.5e-4, second = 0, peak = 0.3, release = 0;
    std::uint32_t seed = 1;

    Buffer make() const
    {
        std::mt19937 rng (seed);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        const double pick = 0.12 + 0.15 * u (rng), pickup = 0.1 + 0.12 * u (rng);
        std::vector<double> x ((size_t) std::lround (seconds * sr), 0.0);
        for (int k = 1; k <= 60; ++k)
        {
            const double f = freq * k * std::sqrt ((1 + stiff * k * k) / (1 + stiff));
            if (f > 6000) break;
            const double khz = f / 1000, rate = 0.8 + 2.63 * khz + 1.17 * khz * khz;
            const auto natural = [&] (int n) { return std::abs (std::sin (kPi * n * pick) * std::sin (kPi * n * pickup)) / n + 0.004 / n; };
            const double a = k == 2 ? natural (1) * dbToGain (second) : natural (k);
            const double phase = 0.6 * (u (rng) - 0.5) + (u (rng) < 0.5 ? 0 : kPi);
            const auto turn = std::polar (std::exp (-rate / sr), kTwoPi * f / sr);
            auto z = std::polar (a, phase);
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

/** Steady tone: partials 1/k, the 2nd one at `second` dB against the fundamental. */
Buffer rich (double freq, double seconds, double sr = 48000, double second = 0, double ampl = 0.15)
{
    Buffer b = sig::silence (seconds, sr);
    for (int k = 1; k <= 8; ++k)
    {
        const auto s = sig::sine (freq * k, ampl * (k == 2 ? dbToGain (second) : 1.0 / k), seconds, sr, 0.9 * k * k);
        for (size_t i = 0; i < b.size(); ++i) b[i] += s[i];
    }
    return b;
}

Buffer play (const Octaver::Params& p, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    Octaver fx;
    fx.prepare ({ sr, 2048 });
    fx.setParams (p);
    fx.reset();
    sig::run (fx, x, blocks);
    return x;
}

/** Cycles of the sub voice against the ideal length. A wrong flip of the divider makes one cycle too short or too long. */
struct Track { int cycles = 0, wrong = 0; double locked = 0; };
Track track (const Buffer& sub, double freq, double sr, double from, double to = 1e9)
{
    const auto lp = design::lowPass (sr, 0.55 * freq);
    BiquadState a, b;
    double last = 0, lastCross = -1;
    Track t;
    for (size_t i = 0; i < sub.size() && (double) i / sr < to; ++i)
    {
        const double y = b.process (lp, a.process (lp, sub[i]));
        if (last < 0 && y >= 0)
        {
            const double now = ((double) i - y / (y - last)) / sr;
            if (lastCross >= 0)
            {
                const bool bad = std::abs ((now - lastCross) * 0.5 * freq - 1) > 0.2;
                if (lastCross >= from) { ++t.cycles; t.wrong += bad; }
                if (bad) t.locked = now;
            }
            lastCross = now;
        }
        last = y;
    }
    return t;
}
}

TEST (sub_follows_every_note)
{
    // 14 notes from B0 to G4 with a 2nd partial that is stronger than the fundamental, five spectra each.
    // Lock: the design counts single flips of the divider and asks for 3 periods (median) and 7 (worst). Only the sub voice is
    // visible here: its cycles are two periods long and the measuring filter needs one more, so a flip shows up later and the
    // median limit is 4. The highest notes get 35 ms, 7 periods of them are shorter than any window that tells octaves apart.
    for (double second : { 3.0, 9.0, 15.0 })
    {
        int cycles = 0, wrong = 0, late = 0;
        std::vector<double> locks;
        for (int note : { 23, 28, 31, 33, 36, 38, 41, 43, 48, 50, 55, 57, 62, 67 })
            for (unsigned seed = 1; seed <= 5; ++seed)
            {
                const double f = 440 * std::pow (2.0, (note - 69) / 12.0), settled = std::max (0.06, 3 / f);
                const auto sub = play (kSub1, Pluck { f, 1.2, 48000, 1.5e-4, second, 0.3, 0, seed * 100 + (unsigned) note }.make());
                const auto t = track (sub, f, 48000, settled);
                cycles += t.cycles; wrong += t.wrong;
                locks.push_back (track (sub, f, 48000, 0).locked * f);
                late += locks.back() > std::max (7.0, 0.035 * f);
                CHECK_MSG (t.cycles >= (int) (0.5 * f * (1.2 - settled)) - 3, "note " << note << ": only " << t.cycles << " cycles");
            }
        std::sort (locks.begin(), locks.end());
        INFO ("2nd partial +" << second << " dB: " << wrong << " wrong of " << cycles << " cycles; locked after " << locks[35]
              << " periods (median), " << locks[62] << " (90 %), " << locks[69] << " (worst); " << late << " of 70 notes late");
        CHECK (wrong <= (second < 12 ? 2 : 6));
        CHECK (locks[35] <= 4);
        CHECK (late <= (second < 12 ? 1 : 7));
    }
}

TEST (low_strings_decay_without_flips)
{
    // long notes, many spectra: the upper octave must not take over when the note dies away
    int cycles = 0, wrong = 0;
    for (double f : { kB0, kE1, kE1 * 1.189, kA1 })
        for (unsigned seed = 1; seed <= 8; ++seed)
        {
            const auto t = track (play (kSub1, Pluck { f, 5.0, 48000, 1.5e-4, 2.0 * (seed % 5), 0.3, 0, seed }.make()), f, 48000, 0.12);
            cycles += t.cycles; wrong += t.wrong;
            CHECK_MSG (t.wrong <= 1, f << " Hz, seed " << seed << ": " << t.wrong << " of " << t.cycles);
        }
    INFO (wrong << " wrong of " << cycles << " cycles on 32 decaying notes of 5 s");
    CHECK (wrong <= 2);
}

TEST (sub_one_spectrum)
{
    for (double f : { kE1, kA1, kD2, kG2, 146.8, 196.0 })
        for (double second : { -6.0, 9.0 })
        {
            const auto y = play (kSub1, rich (f, 2, 48000, second));
            const double half = sig::toneDb (y, f / 2, 48000, 48000);
            const double third = sig::toneDb (y, 1.5 * f, 48000, 48000) - half, same = sig::toneDb (y, f, 48000, 48000) - half;
            INFO (f << " Hz, 2nd " << second << " dB: 3f/2 at " << third << " dB, f at " << same << " dB");
            CHECK (third <= -12);
            CHECK (same <= -50);
        }
}

TEST (sub_two_spectrum)
{
    for (double f : { kE1, kA1, kD2, kG2, 146.8, 196.0 })
    {
        const auto y = play (kSub2, rich (f, 3));
        const double quarter = sig::toneDb (y, f / 4, 48000, 48000);
        const double third = sig::toneDb (y, 0.75 * f, 48000, 48000) - quarter, half = sig::toneDb (y, f / 2, 48000, 48000) - quarter;
        INFO (f << " Hz: 3f/4 at " << third << " dB, f/2 at " << half << " dB");
        CHECK_MSG (third <= (f < 50 ? -5 : -9), f);
        CHECK_MSG (half <= -20, f);
    }
}

TEST (sub_level)
{
    // at 100 the voice is about as loud as the note, whatever the spectrum
    for (double f : { kE1, kA1, kD2, kG2 })
        for (double second : { 0.0, 9.0 })
        {
            const auto x = rich (f, 1.5, 48000, second);
            const double diff = sig::rmsDb (play (kSub1, x), 24000) - sig::rmsDb (x, 24000);
            CHECK_MSG (diff > -5 && diff < 3, f << " Hz, 2nd " << second << " dB: sub against note " << diff << " dB");
        }

    // no pumping while the note decays: level in 100 ms steps against a straight line
    double worst = 0;
    for (double f : { kE1, kA1, kD2, kG2, 146.8 })
    {
        const auto y = play (kSub1, Pluck { f, 1.6, 48000, 1.5e-4, 3, 0.3, 0, 5 }.make());
        std::vector<double> db;
        for (double t = 0.15; t < 1.45; t += 0.1) db.push_back (sig::rmsDb (y, (size_t) (t * 48000), (size_t) ((t + 0.1) * 48000)));
        const double n = (double) db.size();
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < db.size(); ++i) { const double x = (double) i; sx += x; sy += db[i]; sxx += x * x; sxy += x * db[i]; }
        const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx), base = (sy - slope * sx) / n;
        double lo = 99, hi = -99;
        for (size_t i = 0; i < db.size(); ++i) { const double d = db[i] - base - slope * (double) i; lo = std::min (lo, d); hi = std::max (hi, d); }
        worst = std::max (worst, hi - lo);
    }
    INFO ("largest swing of the sub level around a smooth decay: " << worst << " dB");
    CHECK (worst <= 3);
}

TEST (sub_comes_early)
{
    for (double f : { kE1, kA1, kD2, kG2 })
    {
        auto x = sig::silence (0.1, 48000);
        const auto note = Pluck { f, 0.5, 48000, 1.5e-4, 3, 0.3, 0, 3 }.make();
        x.insert (x.end(), note.begin(), note.end());
        const auto y = play (kSub1, x);
        const double full = sig::peak (y);
        size_t i = 4800;
        while (i < y.size() && std::abs (y[i]) < 0.25 * full) ++i;
        INFO (f << " Hz: sub at a quarter of its peak after " << (double) (i - 4800) / 48 << " ms");
        CHECK_MSG ((double) (i - 4800) / 48 < 16, f);
    }
}

TEST (dry_is_untouched)
{
    const auto x = Pluck { kA1, 1.0 }.make();
    CHECK (play ({ 0, 0, 100 }, x) == x);
    CHECK (sig::peak (play ({ 0, 0, 0 }, x)) == 0);
    // the voices are simply added to it
    const auto all = play ({ 80, 40, 100 }, x), wet = play ({ 80, 40, 0 }, x);
    double worst = 0;
    for (size_t i = 0; i < x.size(); ++i) worst = std::max (worst, (double) std::abs (all[i] - wet[i] - x[i]));
    CHECK_MSG (worst < 1e-6, worst);
}

TEST (riff)
{
    // 220 ms per note, the string is damped just before the next one
    const int notes[] { 28, 31, 33, 35, 33, 40, 38, 28, 43, 40, 35, 31, 33, 28, 29, 30, 23, 26, 28, 38, 45, 43, 36, 28 };
    int cycles = 0, wrong = 0;
    for (double second : { 0.0, 6.0 })
    {
        Buffer x;
        unsigned seed = 1;
        for (int n : notes)
        {
            const auto b = Pluck { 440 * std::pow (2.0, (n - 69) / 12.0), 0.22, 48000, 1.5e-4, second, 0.3, 0.012, ++seed }.make();
            x.insert (x.end(), b.begin(), b.end());
        }
        const auto y = play (kSub1, x);
        double start = 0;
        for (int n : notes)
        {
            const Buffer part (y.begin() + (int) (start * 48000), y.begin() + (int) ((start + 0.22) * 48000));
            const double f = 440 * std::pow (2.0, (n - 69) / 12.0);
            const auto t = track (part, f, 48000, 1.5 / f); // the measuring filter needs a moment as well
            cycles += t.cycles; wrong += t.wrong;
            start += 0.22;
        }
    }
    INFO ("riff: " << wrong << " irregular of " << cycles << " cycles");
    CHECK (wrong <= 0.1 * cycles);
}

TEST (quiet_input_makes_no_noise)
{
    CHECK (sig::peak (play ({ 100, 100, 100 }, sig::silence (0.5, 48000))) == 0);
    const auto hiss = sig::noise (dbToGain (-65), 2, 48000);
    const auto y = play ({ 100, 100, 0 }, hiss);
    CHECK_MSG (sig::rmsDb (y) < -75, sig::rmsDb (y));

    // a damped string leaves no thump and no offset behind
    auto x = Pluck { kE1, 0.5, 48000, 1.5e-4, 3, 0.3, 0.02, 2 }.make();
    const size_t end = x.size();
    x.resize (end + 48000);
    const auto z = play (kSub1, x);
    CHECK_MSG (sig::rmsDb (z, end + 7200, end + 9600) < -50, sig::rmsDb (z, end + 7200, end + 9600));
    CHECK_MSG (sig::rmsDb (z, end + 24000) < -80, sig::rmsDb (z, end + 24000));
}

TEST (all_sample_rates)
{
    const auto reference = play (kSub1, Pluck { kE1, 1.0, 48000, 1.5e-4, 6, 0.3, 0, 4 }.make());
    for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        for (double f : { kB0, kE1, kG2, 196.0 })
        {
            const auto y = play (kSub1, Pluck { f, 1.0, sr, 1.5e-4, 6, 0.3, 0, 4 }.make(), sr);
            const auto t = track (y, f, sr, std::max (0.06, 3 / f));
            CHECK_MSG (t.wrong == 0, sr << " Hz, note " << f << ": " << t.wrong << " of " << t.cycles);
            if (f == kE1)
            {
                CHECK_NEAR (sig::rmsDb (y, (size_t) (0.1 * sr)), sig::rmsDb (reference, 4800), 0.5);
            }
        }
}

TEST (block_size_does_not_matter)
{
    const auto x = Pluck { kA1, 0.6 }.make();
    const auto a = play ({ 70, 50, 100 }, x), b = play ({ 70, 50, 100 }, x, 48000, { 1, 7, 64, 333, 2048 });
    CHECK (a == b);
}

TEST (stereo_channels)
{
    Octaver fx;
    const auto run = [&] (Buffer& l, Buffer& r)
    {
        fx.prepare ({ 48000, 512 });
        fx.setParams (kSub1);
        fx.reset();
        sig::runStereo (fx, l, r);
    };
    const auto x = Pluck { kA1, 1.0, 48000, 1.5e-4, 3 }.make();

    auto l = x, r = x;
    run (l, r);
    CHECK (l == r);
    CHECK (l == play (kSub1, x));

    l = x; r = sig::silence (1, 48000);
    run (l, r);
    CHECK (sig::peak (r) == 0 && l == play (kSub1, x));

    // Two pickups of one bass: other spectrum, other level, a little later. Dividers that run on their own may start in
    // opposite polarity, and the sub would vanish in mono.
    double worst = 1;
    for (unsigned seed = 1; seed <= 10; ++seed)
        for (double f : { kE1, kA1, kG2 })
        {
            l = Pluck { f, 1.0, 48000, 1.5e-4, 0, 0.3, 0, seed }.make();
            const auto other = Pluck { f, 1.0, 48000, 1.5e-4, 8, 0.2, 0, seed }.make();
            r.assign (l.size(), 0);
            for (size_t i = 20; i < r.size(); ++i) r[i] = other[i - 20];
            run (l, r);
            double lr = 0, ll = 0, rr = 0;
            for (size_t i = 9600; i < l.size(); ++i) { lr += (double) l[i] * r[i]; ll += (double) l[i] * l[i]; rr += (double) r[i] * r[i]; }
            worst = std::min (worst, lr / std::sqrt (ll * rr));
        }
    INFO ("lowest correlation between the subs of two pickups: " << worst);
    CHECK (worst > 0.7);
}

TEST (knobs_do_not_click)
{
    const auto x = sig::sine (110, 0.25, 1.0, 48000);
    const auto still = play ({ 100, 100, 100 }, x);
    Octaver fx;
    fx.prepare ({ 48000, 480 });
    fx.setParams ({ 0, 0, 0 });
    fx.reset();
    auto y = x;
    int i = 0;
    struct Jump { Octaver& fx; int& i; void process (Audio a) { fx.setParams (i++ / 10 % 2 ? Octaver::Params { 100, 100, 100 } : Octaver::Params { 0, 0, 0 }); fx.process (a); } } jump { fx, i };
    sig::run (jump, y, { 480 });
    CHECK_MSG (sig::clickDb (y, 48000, 4800) < sig::clickDb (still, 48000, 4800) + 6, sig::clickDb (y, 48000, 4800) << " against " << sig::clickDb (still, 48000, 4800));
}

TEST (bad_samples_leave_no_trace)
{
    const auto x = rich (kA1, 2.0);
    const auto good = play ({ 100, 100, 100 }, x);
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 3e38f })
    {
        auto y = x;
        for (size_t i = 24000; i < 24004; ++i) y[i] = bad;
        CHECK (track (play (kSub1, y), kA1, 48000, 1.5).wrong == 0);
        y = play ({ 100, 100, 100 }, y);
        CHECK (sig::allFinite (y));
        CHECK_NEAR (sig::rmsDb (y, 72000), sig::rmsDb (good, 72000), 0.5);
    }
}

TEST (allocations_and_cpu_load)
{
    const auto note = Pluck { kE1, 2.0, 48000, 1.5e-4, 6 }.make();
    Octaver fx;
    fx.prepare ({ 48000, 64 });
    fx.setParams ({ 100, 100, 100 });
    double best = 1e9, spike = 1e9;
    long made = 0;
    for (int pass = 0; pass < 6; ++pass)
    {
        auto l = note, r = Pluck { kE1, 2.0, 48000, 1.5e-4, 0, 0.3, 0, 2 }.make();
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
        best = std::min (best, sum / 2.0);
        spike = std::min (spike, worst / (64 / 48000.0));
    }
    INFO ("stereo load at 48 kHz: " << 100 * best << " % on average, " << 100 * spike << " % in the worst block of 64");
    CHECK (made == 0);
    CHECK (best < 0.04);
}
