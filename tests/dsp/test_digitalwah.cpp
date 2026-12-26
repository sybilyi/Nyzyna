// SOURCES: DigitalWah.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/DigitalWah.h"
#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>
using namespace nyz;

// Every allocation of this program is counted, so a test can show that the audio thread makes none.
static std::atomic<long> allocations { 0 };
void* operator new (size_t n) { ++allocations; if (void* p = std::malloc (n)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, size_t) noexcept { std::free (p); }

namespace
{
using Fx = DigitalWah;
using Params = Fx::Params;
using sig::Buffer;
struct Stereo { Buffer l, r; };
constexpr double kDesign = 0.067; // peak of an ordinary note, 0.3 V at the jack = -23.5 dBFS

Buffer play (const Params& p, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    Fx fx;
    fx.prepare ({ sr, 8192 });
    fx.setParams (p);
    sig::run (fx, x, blocks);
    return x;
}

Stereo playStereo (const Params& p, Stereo x, double sr = 48000)
{
    Fx fx;
    fx.prepare ({ sr, 512 });
    fx.setParams (p);
    sig::runStereo (fx, x.l, x.r);
    return x;
}

/** The knobs jump to the next setting every `every` seconds, in the middle of the sound. */
Stereo jump (Stereo x, const std::vector<Params>& settings, double every, double sr = 48000)
{
    Fx fx;
    fx.prepare ({ sr, 64 });
    const size_t period = (size_t) (every * sr) / 64;
    for (size_t k = 0; (k + 1) * 64 <= x.l.size(); ++k)
    {
        fx.setParams (settings[(k / period) % settings.size()]);
        fx.process ({ { x.l.data() + k * 64, x.r.data() + k * 64 }, 2, 64 });
    }
    return x;
}

void scale (Buffer& b, double peak)
{
    const auto g = (float) (peak / sig::peak (b));
    for (auto& v : b) v *= g;
}

/** Four plucked notes on the open strings. */
Buffer bassLine (double peak = kDesign, double sr = 48000)
{
    Buffer all;
    for (double f : { 41.2, 55.0, 73.4, 98.0 })
    {
        const auto note = sig::pluck (f, 1.0, 0.6, sr);
        all.insert (all.end(), note.begin(), note.end());
    }
    scale (all, peak);
    return all;
}

/** Level of a - b against b in dB. */
double differenceDb (const Buffer& a, const Buffer& b, size_t from = 0)
{
    Buffer d (a.size());
    for (size_t i = 0; i < a.size(); ++i) d[i] = a[i] - b[i];
    return sig::rmsDb (d, from) - sig::rmsDb (b, from);
}

/** Highest sample above a corner frequency (8th order) against the highest sample of the whole signal, in dB. */
double residueDb (const Buffer& b, double hz, double sr, size_t from)
{
    std::array<BiquadState, 4> s;
    std::array<BiquadCoefs, 4> c;
    for (size_t k = 0; k < 4; ++k) c[k] = design::highPass (sr, hz, 0.5 / std::cos (kPi * (2.0 * (double) k + 1) / 16));
    double top = 0;
    for (size_t i = 0; i < b.size(); ++i)
    {
        double y = b[i];
        for (size_t k = 0; k < 4; ++k) y = s[k].process (c[k], y);
        if (i >= from) top = std::max (top, std::abs (y));
    }
    return gainToDb (top / sig::peak (b, from));
}

/** NaN, infinity and absurd numbers in the middle of a phrase: always finite, and the same as the clean run later. */
double traceOfBadSamplesDb (const Params& p, double seconds)
{
    auto x = bassLine();
    const auto more = bassLine();
    while ((double) x.size() < seconds * 48000) x.insert (x.end(), more.begin(), more.end());
    auto bad = x;
    size_t at = 20000;
    for (float v : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                     -std::numeric_limits<float>::infinity(), 1e30f, -1e30f, 1e-40f })
        bad[at += 7] = v;
    const auto clean = play (p, x), after = play (p, bad);
    CHECK (sig::allFinite (after));
    return differenceDb (after, clean, clean.size() - 24000);
}

/** Real-time share in percent for stereo blocks of 64 samples, best of three runs. */
double load (const std::vector<Params>& settings, double sr = 48000)
{
    Fx fx;
    fx.prepare ({ sr, 64 });
    const auto l = bassLine (0.3, sr), r = sig::noise (0.1, (double) l.size() / sr, sr);
    double best = 1e9;
    for (int run = 0; run < 3; ++run)
    {
        std::array<float, 64> a, b;
        const auto start = std::chrono::steady_clock::now();
        for (size_t k = 0; (k + 1) * 64 <= l.size(); ++k)
        {
            std::copy_n (l.data() + k * 64, 64, a.data());
            std::copy_n (r.data() + k * 64, 64, b.data());
            fx.setParams (settings[(k / 8) % settings.size()]);
            fx.process ({ { a.data(), b.data() }, 2, 64 });
        }
        best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
    }
    return 100.0 * best * sr / (double) l.size();
}

long allocationsWhilePlaying (const std::vector<Params>& settings)
{
    Fx fx;
    fx.prepare ({ 48000, 64 });
    Buffer l (64), r (64);
    const long before = allocations;
    for (size_t k = 0; k < 4000; ++k)
    {
        fx.setParams (settings[k / 40 % settings.size()]);
        fx.process ({ { l.data(), r.data() }, 2, k % 3 == 0 ? 17 : 64 });
        if (k % 1000 == 999) fx.reset();
    }
    return allocations - before;
}

double cutoffHz (double height) { return 100.0 * std::pow (25.0, height / 100.0); }

Params pattern (std::array<float, 8> steps, int interval = 1, double bpm = 120) { return { steps, interval, bpm }; }
Params flat (float h) { Params p; p.step.fill (h); return p; }

/** Runs like inside a host: every block starts with its position on the timeline. */
Buffer hosted (const Params& p, Buffer x, double startQuarter, std::vector<int> blocks)
{
    Fx fx;
    fx.prepare ({ 48000, 8192 });
    fx.setParams (p);
    size_t pos = 0, k = 0;
    while (pos < x.size())
    {
        const int n = (int) std::min ((size_t) blocks[k++ % blocks.size()], x.size() - pos);
        fx.setPosition (startQuarter + (double) pos * p.bpm / (60 * 48000.0), true);
        fx.process ({ { x.data() + pos, nullptr }, 1, n });
        pos += (size_t) n;
    }
    return x;
}
}

TEST (step_edges_sit_on_the_grid)
{
    static_assert (std::atomic<int>::is_always_lock_free);
    for (double sr : { 44100.0, 48000.0 })
        for (double bpm : { 40.0, 97.0, 120.0, 240.0 })
            for (int interval : { 0, 1, 2 })
            {
                Fx fx;
                fx.prepare ({ sr, 1 });
                fx.setParams (pattern ({ 10, 20, 30, 40, 50, 60, 70, 80 }, interval, bpm));
                const double length = 60.0 * sr / bpm / (1 << interval);
                double worst = 0;
                int shown = 0, edges = 0;
                bool order = true;
                for (int i = 0; i < (int) (std::min (17 * length, 6 * sr)); ++i)
                {
                    float v = 0;
                    fx.process ({ { &v, nullptr }, 1, 1 });
                    if (const int now = fx.currentStep(); now != shown)
                    {
                        order = order && now == (shown + 1) % 8;
                        shown = now;
                        worst = std::max (worst, std::abs (i - ++edges * length));
                    }
                }
                CHECK_MSG (order && edges >= 3 && worst <= 1.0, bpm << " BPM, interval " << interval << ", " << sr << " Hz: " << worst << " samples, " << edges << " edges");
            }
}

TEST (any_block_size_gives_the_same_steps)
{
    const auto x = sig::noise (0.05, 4.0, 48000);
    for (double bpm : { 40.0, 97.0, 120.0, 240.0 })
    {
        const auto p = pattern ({ 10, 80, 30, 100, 50, 0, 70, 20 }, 2, bpm);
        const auto own = play (p, x, 48000, { 1 });
        CHECK (play (p, x, 48000, { 517, 3, 8192 }) == own);
        for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } })
            CHECK_MSG (differenceDb (hosted (p, x, 0.0, blocks), own) < -100, bpm << " BPM, host blocks of " << blocks[0]);
    }
}

TEST (locks_to_the_host)
{
    Fx fx;
    fx.prepare ({ 48000, 64 });
    fx.setParams (pattern ({}, 1, 120));
    float v[64] {};
    const Audio a { { v, nullptr }, 1, 64 };
    const auto stepAt = [&] (double quarter) { fx.setPosition (quarter, true); fx.process (a); return fx.currentStep(); };
    CHECK (stepAt (0.0) == 0);
    CHECK (stepAt (1.6) == 3);
    CHECK (stepAt (1234.0) == 2468 % 8);
    CHECK (stepAt (0.1) == 0);    // loop
    CHECK (stepAt (-0.2) == 7);   // count-in before zero
    CHECK (stepAt (-4.0) == 0);

    // stopped host: the steps go on from where they were
    CHECK (stepAt (1.0) == 2);
    int seen = 0, last = 2;
    for (int k = 0; k < 48000 / 64; ++k)
    {
        fx.setPosition (1.0, false);
        fx.process (a);
        if (fx.currentStep() != last) { ++seen; CHECK (fx.currentStep() == (last + 1) % 8); last = fx.currentStep(); }
    }
    CHECK (seen == 4); // one second at 120 BPM in eighths

    // nonsense from the host does not get in
    fx.setPosition (std::numeric_limits<double>::quiet_NaN(), true);
    fx.process (a);
    fx.setPosition (1e300, true);
    fx.process (a);
    CHECK (fx.currentStep() >= 0 && fx.currentStep() < 8);
    CHECK (stepAt (1.6) == 3);
}

TEST (equal_heights_are_a_still_filter)
{
    const auto x = bassLine();
    for (float h : { 0.0f, 30.0f, 65.0f, 100.0f })
    {
        const double fc = cutoffHz (h), q = lerp (2.0, 5.0, clamp (std::log2 (fc / 90.0) / 1.5, 0.0, 1.0));
        Svf f;
        f.set (fc, q, 48000);
        auto still = x;
        for (auto& v : still) v = (float) f.process (v).lp;
        const double d = differenceDb (play (flat (h), x), still);
        CHECK_MSG (d < -100, "height " << h << ": " << d << " dB");
    }
}

TEST (steps_do_not_click)
{
    auto tone = sig::silence (3, 48000);
    for (int h = 1; h <= 12; ++h)
    {
        const auto s = sig::sine (41.2 * h, 0.03 / h, 3, 48000, 0.7 * h * h);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] += s[i];
    }
    const auto p = pattern ({ 6, 93, 6, 93, 6, 93, 6, 93 }, 2, 120); // 120 Hz to 2 kHz
    const double plain = residueDb (play (p, sig::sine (41.2, kDesign, 3, 48000)), 6000, 48000, 4800), rich = residueDb (play (p, tone), 6000, 48000, 4800);
    INFO ("residue above 6 kHz: sine " << plain << " dB, low E with harmonics " << rich << " dB");
    CHECK (plain <= -55);
    CHECK (rich <= -55);
}

TEST (each_step_height_acts_on_its_own_time)
{
    const auto x = sig::noise (0.05, 2.0, 48000);
    const auto base = play (pattern ({ 50, 50, 50, 50, 50, 50, 50, 50 }), x);
    for (size_t k = 0; k < 8; ++k)
    {
        auto p = pattern ({ 50, 50, 50, 50, 50, 50, 50, 50 });
        p.step[k] = 90;
        const auto y = play (p, x);
        double inside = 0, outside = 0;
        for (size_t i = 0; i < x.size(); ++i) // 12000 samples per step, half of the next one for the tail
            (i >= k * 12000 && i < k * 12000 + 18000 ? inside : outside) += std::pow (y[i] - base[i], 2.0);
        CHECK (10 * std::log10 (inside / 18000) > sig::rmsDb (base) - 10);
        CHECK (outside < 1e-9 * inside);
    }
}

TEST (tempo_and_interval_change_the_sound)
{
    const auto x = bassLine(), base = play ({}, x);
    Params p;
    p.interval = 2;
    CHECK (differenceDb (play (p, x), base) > -20);
    p.interval = 0;
    CHECK (differenceDb (play (p, x), base) > -20);
    p.interval = 1;
    p.bpm = 90;
    CHECK (differenceDb (play (p, x), base) > -20);
}

TEST (defaults_keep_the_loudness)
{
    for (double peak : { 0.03, kDesign, 0.15 })
    {
        const auto x = bassLine (peak);
        const double change = sig::rmsDb (play ({}, x)) - sig::rmsDb (x);
        INFO ("defaults, note peaks at " << gainToDb (peak) << " dBFS: " << change << " dB");
        CHECK (std::abs (change) < 2);
    }
    CHECK (sig::peak (play (flat (100), sig::sine (2500, 1.0, 0.3, 48000))) <= 1.0);
}

TEST (jumps_do_not_click)
{
    const auto x = sig::sine (98, kDesign, 3.0, 48000);
    const auto fast = pattern ({ 100, 0, 100, 0, 100, 0, 100, 0 }, 2, 240), slow = pattern ({ 0, 100, 0, 100, 0, 100, 0, 100 }, 0, 40);
    const double r = residueDb (jump ({ x, x }, { fast, slow, flat (0), flat (100) }, 0.23).l, 6000, 48000, 4800);
    INFO ("residue above 6 kHz " << r << " dB");
    CHECK (r < -55);
}

TEST (robust_everywhere)
{
    const auto x = bassLine(), y = play ({}, x);
    CHECK (playStereo ({}, { x, x }).r == y);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        CHECK_NEAR (sig::rmsDb (play ({}, bassLine (kDesign, sr), sr)), sig::rmsDb (y), 0.1);
    const double trace = traceOfBadSamplesDb ({}, 3);
    CHECK_MSG (trace < -100, trace);
    CHECK (allocationsWhilePlaying ({ {}, flat (100) }) == 0);
    CHECK (sig::peak (play ({}, sig::silence (1, 48000))) == 0.0);
}

TEST (cpu_load)
{
    const std::vector<Params> moving { {}, pattern ({ 100, 0, 100, 0, 100, 0, 100, 0 }, 2, 240) };
    const double at48 = load (moving);
    INFO ("stereo load at 48 kHz " << at48 << " %, at 192 kHz " << load (moving, 192000) << " %");
    CHECK (at48 < 3);
}
