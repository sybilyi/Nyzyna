// SOURCES: Equaliser.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Equaliser.h"
#include <chrono>
#include <cstdlib>
#include <functional>
#include <new>
using namespace nyz;
using P = Equaliser::Params;
using sig::Buffer;

static long long allocations = 0;
void* operator new (std::size_t n) { ++allocations; if (void* p = std::malloc (n > 0 ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
P with (const std::function<void (P&)>& f) { P p; f (p); return p; }
P nine (std::array<float, 9> v, float hpf = 20, float lpf = 20000) { P p; p.nine = v; p.hpf = hpf; p.lpf = lpf; return p; }

Equaliser make (const P& p, double sr = 48000) { Equaliser e; e.setParams (p); e.prepare ({ sr, 512 }); e.setParams (p); e.reset(); return e; }

/** The analogue curves written down from their textbook formulas, s in units of the band's frequency. */
using C = std::complex<double>;
double peakDb (double f, double f0, double q, double db) { const double a = std::pow (10, db / 40); const C s (0, f / f0); return gainToDb (std::abs ((s * s + s * a / q + 1.0) / (s * s + s / (a * q) + 1.0))); }
double cutDb (double ratio) { return -10 * std::log10 (1 + std::pow (ratio, 4)); } // Butterworth, 12 dB per octave

double analogueDb (const P& p, double f, double sr)
{
    double db = 0;
    const auto gains = Equaliser::bandGains (p, sr);
    for (size_t i = 0; i < 9; ++i) db += peakDb (f, Equaliser::kNine[i], Equaliser::kQ[i], gains[i]);
    if (p.hpf > 20) db += cutDb (p.hpf / f);
    if (p.lpf < 20000) db += cutDb (f / p.lpf);
    return db;
}

/** Response from an impulse. */
double measuredDb (const P& p, double f, double sr)
{
    auto e = make (p, sr); Buffer x ((size_t) (0.6 * sr), 0.0f); x[0] = 1; sig::run (e, x);
    C sum = 0; for (size_t i = 0; i < x.size(); ++i) sum += (double) x[i] * std::polar (1.0, -kTwoPi * f * (double) i / sr);
    return gainToDb (std::abs (sum));
}
}

TEST (flat_settings_are_bit_transparent)
{
    const auto x = sig::noise (0.9, 0.5, 48000);
    for (const P& p : { P(), with ([] (P& q) { q.on = false; q.nine.fill (12); q.hpf = 300; q.lpf = 2000; }) })
    {
        auto e = make (p); auto l = x, r = sig::noise (0.5, 0.5, 48000, 4); const auto r0 = r;
        sig::runStereo (e, l, r, { 100, 37 }); CHECK (l == x); CHECK (r == r0);
    }
    Equaliser raw; auto y = x; raw.setParams (nine ({ 12 })); sig::run (raw, y); CHECK (y == x); // not prepared
    // and again after a visit elsewhere
    auto e = make (P()); auto z = sig::noise (0.9, 3.0, 48000); const auto z0 = z;
    for (size_t pos = 0; pos < z.size(); pos += 480) { e.setParams (pos < 48000 ? nine ({ 12, -12, 5, 3, 12, 12, 12, 12, -12 }, 300, 3000) : P()); e.process ({ { z.data() + pos, nullptr }, 1, 480 }); }
    CHECK (std::equal (z.begin() + 96000, z.end(), z0.begin() + 96000));
}

TEST (curves_follow_the_analogue_ones_up_to_the_top)
{
    double worst = 0, worstCut = 0, worstDeep = 0;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int i = 0; i <= 80; ++i)
        {
            const double f = expMap (i / 80.0, 20, 20000);
            for (float db : { 12.0f, 6.0f, -3.0f, -12.0f })
            {
                for (size_t b = 0; b < 9; ++b) { P p; p.nine[b] = db; worst = std::max (worst, std::abs (Equaliser::responseDb (p, f, sr) - analogueDb (p, f, sr))); }
            }
            for (float c : { 25.0f, 80.0f, 500.0f }) { const auto p = nine ({}, c); worstCut = std::max (worstCut, std::abs (Equaliser::responseDb (p, f, sr) - analogueDb (p, f, sr))); }
            for (float c : { 1000.0f, 5000.0f, 12000.0f, 19000.0f }) { const auto p = nine ({}, 20, c); const double a = analogueDb (p, f, sr); auto& w = a > -12 ? worstCut : worstDeep; if (a > -30) w = std::max (w, std::abs (Equaliser::responseDb (p, f, sr) - a)); }
        }
    INFO ("largest error against the analogue curve: peaks " << worst << " dB, cuts " << worstCut << " dB, low-pass below -12 dB " << worstDeep << " dB");
    // One second-order section cannot follow the low-pass better than this at 44.1 kHz; the bilinear one is off by over 10 dB.
    CHECK (worst < 0.6); CHECK (worstCut < 0.95); CHECK (worstDeep < 1.1);
}

TEST (centre_gains_and_cut_frequencies)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
    {
        for (size_t b = 0; b < 9; ++b) { P p; p.nine[b] = 12; CHECK_NEAR (Equaliser::responseDb (p, Equaliser::kNine[b], sr), 12, 0.02); p.nine[b] = -7; CHECK_NEAR (Equaliser::responseDb (p, Equaliser::kNine[b], sr), -7, 0.02); }
        CHECK_NEAR (Equaliser::responseDb (nine ({}, 200), 200, sr), -3.01, 0.05); CHECK_NEAR (Equaliser::responseDb (nine ({}, 200), 25, sr), -36.1, 0.2);
        CHECK_NEAR (Equaliser::responseDb (nine ({}, 20, 2000), 2000, sr), -3.01, 0.05); CHECK_NEAR (Equaliser::responseDb (nine ({}, 20, 1000), 8000, sr), -36.1, 0.5);
    }
    CHECK (Equaliser::responseDb (P(), 1000, 48000) == 0); CHECK (Equaliser::responseDb (with ([] (P& p) { p.on = false; p.nine.fill (12); }), 1000, 48000) == 0);
    CHECK_NEAR (Equaliser::responseDb (nine ({ 99 }), Equaliser::kNine[0], 48000), 12, 0.02); // out of range
}

TEST (the_curve_goes_through_every_fader)
{
    // Neighbours overlap; without a balance nine faders at +12 dB would give +18, and +12 between two at -12 only +8.
    auto cases = std::vector<P> { nine ({ 12, 12, 12, 12, 12, 12, 12, 12, 12 }), nine ({ 12, -12, 12, -12, 12, -12, 12, -12, 12 }), nine ({ 0, 0, 0, 0, 0, 0, 0, 12, -12 }), nine ({ 0, 0, 0, -2, -7.3f, 0, -5.1f, 10.2f, -5.8f }) };
    const auto r = sig::noise (12, 0.1, 48000, 9);
    for (size_t i = 0; i + 9 <= r.size() && cases.size() < 300; i += 9) { P p; std::copy_n (r.begin() + (std::ptrdiff_t) i, 9, p.nine.begin()); cases.push_back (p); }
    double miss = 0, beyond = 0, strongest = 0;
    for (double sr : { 44100.0, 96000.0 })
        for (const auto& p : cases)
        {
            const Equaliser::Curve curve (p, sr); double top = 0;
            for (size_t b = 0; b < 9; ++b) { miss = std::max (miss, std::abs (curve.db (Equaliser::kNine[b]) - clamp (p.nine[b], -12.0f, 12.0f))); top = std::max (top, (double) std::abs (p.nine[b])); }
            for (int i = 0; i <= 200; ++i) beyond = std::max (beyond, std::abs (curve.db (expMap (i / 200.0, 20, 20000))) - top);
            for (double g : Equaliser::bandGains (p, sr)) strongest = std::max (strongest, std::abs (g));
        }
    INFO ("misses a fader by up to " << miss << " dB, rises above the highest one by " << beyond << " dB, strongest filter " << strongest << " dB");
    CHECK (cases.size() == 300); CHECK (miss < 0.02); CHECK (beyond < 1.0); CHECK (strongest < 26);
}

TEST (the_drawn_curve_is_what_is_heard)
{
    for (double sr : { 44100.0, 96000.0 })
        for (const P& p : { nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000), nine ({ 0, 0, 0, 0, 0, 0, 0, 0, 12 }), nine ({ 0, 0, 0, 0, 0, 0, 0, 12, -12 }) })
            for (double f : { 30.0, 41.0, 100.0, 315.0, 1000.0, 3300.0, 9000.0, 15000.0 })
                CHECK_NEAR (measuredDb (p, f, sr), Equaliser::responseDb (p, f, sr), 0.02);
}

TEST (no_latency)
{
    auto e = make (nine ({ 3, 3, 3, 3, 3, 3, 3, 3, 3 })); Buffer x (100, 0.0f); x[10] = 1; sig::run (e, x);
    CHECK (x[9] == 0); CHECK (x[10] > 0.5);
}

TEST (nothing_clicks)
{
    const auto x = sig::sine (55, 0.5, 1.5, 48000);
    const P base = nine ({ 6, 0, -6, 0, 3, 0, 0, 3, 0 });
    auto change = [&] (const std::function<void (P&)>& f) { P p = base; f (p); return p; };
    struct { const char* what; P from, to; } cases[] {
        { "32 Hz from end to end", change ([] (P& p) { p.nine[0] = -12; }), change ([] (P& p) { p.nine[0] = 12; }) }, { "65 Hz", base, change ([] (P& p) { p.nine[1] = 12; }) },
        { "1 kHz", base, change ([] (P& p) { p.nine[5] = 12; }) }, { "5 kHz", base, change ([] (P& p) { p.nine[8] = -12; }) },
        { "all bands", change ([] (P& p) { p.nine.fill (-12); }), change ([] (P& p) { p.nine.fill (12); }) },
        { "high-pass in", base, change ([] (P& p) { p.hpf = 21; }) }, { "high-pass far", base, change ([] (P& p) { p.hpf = 500; }) }, { "high-pass moves", change ([] (P& p) { p.hpf = 40; }), change ([] (P& p) { p.hpf = 300; }) },
        { "low-pass in", base, change ([] (P& p) { p.lpf = 19000; }) }, { "low-pass far", base, change ([] (P& p) { p.lpf = 1000; }) }, { "low-pass moves", change ([] (P& p) { p.lpf = 15000; }), change ([] (P& p) { p.lpf = 1000; }) },
        { "off", base, change ([] (P& p) { p.on = false; }) } };
    double worst = -200;
    for (auto& k : cases)
    {
        auto e = make (k.from); auto y = x;
        for (size_t pos = 0; pos < x.size(); pos += 100) { e.setParams (pos >= 24000 && pos < 48000 ? k.to : k.from); e.process ({ { y.data() + pos, nullptr }, 1, 100 }); }
        auto steady = [&] (const P& p) { auto s = make (p); auto z = x; sig::run (s, z); return sig::clickDb (z, 48000, 36000); };
        const double at = sig::clickDb (y, 48000, 20000), usual = std::max (steady (k.from), steady (k.to));
        worst = std::max (worst, at - usual);
        INFO (k.what << ": " << at << " dB, steady " << usual);
        CHECK_MSG (at < std::max (usual + 3, -75.0), k.what);
    }
}

TEST (dragging_a_band_makes_no_zipper_noise)
{
    // a 55 Hz sine while the 65 Hz band runs up and down: nothing may appear far above the sine
    auto e = make (P()); auto x = sig::sine (55, 0.5, 2.0, 48000);
    for (size_t pos = 0, k = 0; pos + 512 <= x.size(); pos += 512, ++k) { P p; p.nine[1] = (float) (12 * std::sin (0.2 * (double) k)); p.hpf = (float) (40 + 15 * std::sin (0.17 * (double) k)); e.setParams (p); e.process ({ { x.data() + pos, nullptr }, 1, 512 }); }
    x.resize (x.size() / 512 * 512);
    const auto s = sig::spectrumDb (x, 1 << 15); double loudest = -200;
    for (size_t i = 0; i < s.size(); ++i) if ((double) i * 48000 / (1 << 15) > 700) loudest = std::max (loudest, s[i]);
    INFO ("loudest above 700 Hz: " << loudest << " dB"); CHECK (loudest < -90);
}

TEST (the_block_size_does_not_matter)
{
    const auto x = sig::noise (0.3, 0.5, 48000); const auto p = nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000);
    auto e = make (p); auto one = x; sig::run (e, one);
    for (auto& blocks : std::vector<std::vector<int>> { { 1 }, { 64 }, { 8192 }, { 13, 480, 7, 1000 } }) { e.reset(); auto y = x; sig::run (e, y, blocks); CHECK (y == one); }
}

TEST (broken_samples_and_settings)
{
    auto e = make (nine ({ 12, 12, 12, 12, 12, 12, 12, 12, 12 }, 30, 15000)); auto x = sig::noise (0.3, 2.0, 48000); const auto clean = [&] { auto y = x; auto c = make (nine ({ 12, 12, 12, 12, 12, 12, 12, 12, 12 }, 30, 15000)); sig::run (c, y); return y; }();
    for (size_t i = 1000; i < 1050; ++i) x[i] = i % 2 ? std::nanf ("") : -INFINITY;
    x[1100] = 1e30f; sig::run (e, x);
    CHECK (sig::allFinite (x)); double d = 0; for (size_t i = 60000; i < x.size(); ++i) d = std::max (d, (double) std::abs (x[i] - clean[i])); CHECK_MSG (d < 1e-5, d);
    const float nan = std::nanf (""); P p; p.nine.fill (nan); p.hpf = nan; p.lpf = -INFINITY;
    { e.setParams (p); auto y = sig::noise (0.3, 1.0, 48000); sig::run (e, y); CHECK (sig::allFinite (y)); CHECK (isFinite (Equaliser::responseDb (p, 1000, 48000))); }
    e.setParams (P()); auto y = sig::noise (0.3, 2.0, 48000); const auto y0 = y; sig::run (e, y); CHECK (std::equal (y.end() - 1000, y.end(), y0.end() - 1000));
}

TEST (channels_are_independent)
{
    const auto p = nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000); const auto a = sig::noise (0.3, 0.2, 48000, 1), b = sig::noise (0.3, 0.2, 48000, 2);
    auto e = make (p); auto l = a, r = b; sig::runStereo (e, l, r); auto m = b; e.reset(); sig::run (e, m); CHECK (r == m);
}

TEST (cost_and_no_allocation)
{
    using Clock = std::chrono::steady_clock;
    double load[2];
    for (bool moving : { false, true })
    {
        auto e = make (nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000)); auto l = sig::noise (0.1, 1.0, 48000, 1), r = sig::noise (0.1, 1.0, 48000, 2);
        P p = nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000); double best = 1e9; long long made = 0;
        for (int pass = 0; pass < 5; ++pass)
        {
            const auto before = allocations; const auto start = Clock::now();
            for (size_t i = 0, k = 0; i + 64 <= l.size(); i += 64, ++k) { if (moving) { for (auto& g : p.nine) g = (float) (k % 24) - 12; p.hpf = 30 + (float) (k % 50); p.lpf = 5000 + (float) (k % 500); } e.setParams (p); e.process ({ { l.data() + i, r.data() + i }, 2, 64 }); }
            best = std::min (best, 100 * std::chrono::duration<double> (Clock::now() - start).count()); made += allocations - before;
        }
        CHECK (made == 0); load[moving] = best;
    }
    const auto start = Clock::now(); double sum = 0; const auto p = nine ({ 12, -6, 3, -12, 9, 5, -7, 12, -3 }, 60, 9000);
    for (int i = 0; i < 500; ++i) sum += Equaliser::responseDb (p, 20 + i * 30, 48000);
    INFO ("48 kHz stereo, all bands in use: " << load[0] << " %, everything moving " << load[1] << " % of real time; a curve of 500 points " << 1000 * std::chrono::duration<double> (Clock::now() - start).count() << " ms");
    CHECK (isFinite (sum)); CHECK (load[0] < 1); CHECK (load[1] < 3);
}
