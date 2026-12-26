// SOURCES: Compressor.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Compressor.h"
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
using Fx = Compressor;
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

/** The first draft of the law with two changes: the reference moved from -12 dBFS to the design level of -23.5 dBFS,
    and 90 % of the reduction there comes back as make-up instead of 80 %, which keeps the loudness of a riff. */
constexpr double kReference = -23.5;
double reductionDb (double comp, double in)
{
    const double c = comp / 100, T = kReference + 2.0 - 20.0 * c, slope = 1.0 - 1.0 / (1.0 + 5.0 * std::pow (c, 1.5)), u = in - T;
    return 2 * u < -10 ? 0.0 : (2 * u <= 10 ? slope * (u + 5) * (u + 5) / 20.0 : slope * u);
}
double makeupDb (double comp) { return 0.9 * reductionDb (comp, kReference); }
}

TEST (comp_zero_is_transparent)
{
    const auto x = bassLine (0.5);
    for (float blend : { 0.0f, 37.0f, 100.0f }) CHECK (play ({ 0, 0, blend }, x) == x);
}

TEST (blend_zero_returns_the_dry_signal)
{
    const auto x = bassLine (0.5);
    CHECK (play ({ 100, 12, 0 }, x) == x);
    // half way is the mean of both paths, so nothing is delayed or cancelled
    const auto wet = play ({ 100, 0, 100 }, x), half = play ({ 100, 0, 50 }, x);
    Buffer mean (x.size());
    for (size_t i = 0; i < x.size(); ++i) mean[i] = 0.5f * (x[i] + wet[i]);
    CHECK (differenceDb (half, mean) < -110);
}

TEST (static_curve)
{
    double worst = 0;
    for (double sr : { 44100.0, 48000.0, 192000.0 })
        for (double comp : { 25.0, 50.0, 75.0, 100.0 })
            for (double in = -60; in <= 0; in += 5)
            {
                const auto y = play ({ (float) comp, 0, 100 }, sig::sine (497, dbToGain (in), 0.5, sr), sr);
                const double got = sig::toneDb (y, 497, sr, y.size() / 2) - in, want = makeupDb (comp) - reductionDb (comp, in);
                worst = std::max (worst, std::abs (got - want));
                CHECK_MSG (std::abs (got - want) < 0.5, "comp " << comp << " at " << in << " dBFS: " << got << " dB, expected " << want);
            }
    INFO ("largest deviation from the formula " << worst << " dB; make-up at 25/50/75/100: " << makeupDb (25) << " " << makeupDb (50) << " " << makeupDb (75) << " " << makeupDb (100));
}

TEST (low_notes_stay_clean)
{
    double in = kReference;
    while (reductionDb (100, in) < 12) in += 0.05;
    for (double f : { 30.9, 41.2, 82.4 })
    {
        const auto y = play ({ 100, 0, 100 }, sig::sine (f, dbToGain (in), 3.0, 48000));
        const double t = 100 * sig::thd (y, f, 48000, 48000);
        INFO (f << " Hz, 12 dB reduction: THD " << t << " %");
        CHECK (t <= 0.2);
    }
    // uneven half waves must not make the gain breathe either
    auto x = sig::sine (30.9, 0.05, 3.0, 48000);
    const auto second = sig::sine (61.8, 0.02, 3.0, 48000, 1.0);
    for (size_t i = 0; i < x.size(); ++i) x[i] += second[i];
    const auto y = play ({ 100, 0, 100 }, x);
    double low = 1e9, high = 0;
    for (size_t i = 48000; i < x.size(); ++i)
        if (std::abs (x[i]) > 0.01) { const double g = y[i] / x[i]; low = std::min (low, g); high = std::max (high, g); }
    INFO ("gain ripple on a lopsided 30.9 Hz wave " << gainToDb (high / low) << " dB");
    CHECK (gainToDb (high / low) < 0.4);
}

TEST (evens_out_a_riff)
{
    // loud and soft notes, 13.3 dB apart, around the design level
    Buffer x;
    const std::array<double, 8> notes { 41.2, 55.0, 49.0, 61.7, 41.2, 73.4, 55.0, 82.4 };
    for (int k = 0; k < 16; ++k)
    {
        auto n = sig::pluck (notes[(size_t) k % 8], 1.0, 0.25, 48000);
        scale (n, dbToGain (k % 2 == 0 ? -20.0 : -33.3));
        x.insert (x.end(), n.begin(), n.end());
    }
    const auto range = [] (const Buffer& b)
    {
        double loud = 0, soft = 0;
        for (size_t k = 2; k < 16; ++k) (k % 2 == 0 ? loud : soft) += sig::rmsDb (b, k * 12000 + 480, k * 12000 + 9600) / 7;
        return loud - soft;
    };
    double last = 0;
    for (float c : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
    {
        const auto y = play ({ c, 0, 100 }, x);
        INFO ("comp " << c << ": range " << range (y) << " dB, loudness " << sig::rmsDb (y) - sig::rmsDb (x) << " dB, peak " << gainToDb (sig::peak (y) / sig::peak (x)) << " dB");
        if (c > 0) CHECK (range (y) < last + 1.0);
        if (c == 50.0f) CHECK (range (y) < range (x) - 2.5);
        CHECK_MSG (std::abs (sig::rmsDb (y) - sig::rmsDb (x)) <= 2.0, "loudness at " << c);
        last = range (y);
    }
}

TEST (notes_sustain_longer)
{
    auto x = sig::pluck (55, 1.0, 3.0, 48000);
    scale (x, 0.1);
    const auto y = play ({ 80, 0, 100 }, x);
    const auto fall = [] (const Buffer& b) { return sig::rmsDb (b, 4800, 9600) - sig::rmsDb (b, 72000, 76800); };
    INFO ("level lost between 0.15 s and 1.55 s: " << fall (x) << " dB dry, " << fall (y) << " dB compressed");
    CHECK (fall (y) < fall (x) - 6);
}

TEST (attack_and_release_times)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
    {
        auto x = sig::sine (1000, 1.0, 1.5, sr);
        const size_t up = (size_t) (0.5 * sr), down = (size_t) sr;
        for (size_t i = 0; i < x.size(); ++i) x[i] *= (float) dbToGain (i >= up && i < down ? -15.0 : -60.0);
        const auto y = play ({ 60, 0, 100 }, x, sr);
        const auto gain = [&] (size_t i) { const size_t w = (size_t) (sr / 1000); return gainToDb (sig::rms (y, i, i + w) / sig::rms (x, i, i + w)); };
        const double rest = gain (up - 1000), full = gain (down - 1000);
        const auto when = [&] (size_t from, double level, bool falling)
        {
            size_t i = from;
            while (i < x.size() - 1000 && (falling ? gain (i) > level : gain (i) < level)) i += (size_t) (sr / 8000);
            return 1000.0 * (double) (i - from) / sr;
        };
        const double attack = when (up, lerp (rest, full, 0.632), true), release = when (down, lerp (full, rest, 0.632), false);
        INFO (sr << " Hz: attack " << attack << " ms, release with hold " << release << " ms, reduction " << rest - full << " dB");
        CHECK (attack > 3.0 && attack < 7.0);
        CHECK (release > 85 && release < 112);
    }
}

TEST (level_and_defaults)
{
    const auto x = bassLine();
    CHECK_NEAR (sig::rmsDb (play ({ 40, 12, 100 }, x)) - sig::rmsDb (play ({ 40, 0, 100 }, x)), 12, 0.01);
    CHECK_NEAR (sig::rmsDb (play ({ 40, -12, 100 }, x)) - sig::rmsDb (play ({ 40, 0, 100 }, x)), -12, 0.01);
    for (double peak : { 0.03, kDesign, 0.15 })
    {
        const auto in = bassLine (peak);
        const double change = sig::rmsDb (play ({}, in)) - sig::rmsDb (in);
        INFO ("defaults, note peaks at " << gainToDb (peak) << " dBFS: " << change << " dB");
        if (peak == kDesign) CHECK (std::abs (change) < 2);
    }
}

TEST (every_knob_is_audible)
{
    const auto x = bassLine();
    const auto base = play ({}, x);
    CHECK (differenceDb (play ({ 100, 0, 100 }, x), base) > -20);
    CHECK (differenceDb (play ({ 50, 0, 100 }, x), base) > -35);
    CHECK (differenceDb (play ({ 40, 3, 100 }, x), base) > -20);
    CHECK (differenceDb (play ({ 100, 0, 50 }, x), play ({ 100, 0, 100 }, x)) > -20);
}

TEST (stereo_image_stands_still)
{
    const auto x = bassLine (0.2);
    auto quiet = x;
    for (auto& v : quiet) v *= -0.25f;
    const auto y = playStereo ({ 100, 0, 100 }, { x, quiet });
    double worst = 0;
    for (size_t i = 0; i < x.size(); ++i) worst = std::max (worst, std::abs ((double) y.r[i] + 0.25 * y.l[i]));
    CHECK (worst < 1e-7);
}

TEST (jumps_do_not_click)
{
    const auto x = sig::sine (98, kDesign, 3.0, 48000);
    const std::vector<std::pair<const char*, std::vector<Params>>> cases {
        { "Comp", { { 0, 0, 100 }, { 100, 0, 100 } } }, { "Level", { { 40, -12, 100 }, { 40, 12, 100 } } }, { "Blend", { { 100, 0, 0 }, { 100, 0, 100 } } } };
    for (auto& [name, settings] : cases)
    {
        const double r = residueDb (jump ({ x, x }, settings, 0.23).l, 1000, 48000, 4800);
        INFO (name << ": residue above 1 kHz " << r << " dB");
        CHECK (r < -70);
    }
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const Params p { 70, 3, 80 };
    const auto y = play (p, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play (p, x, 48000, blocks) == y);
    CHECK (playStereo (p, { x, x }).r == y);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        CHECK_NEAR (sig::rmsDb (play (p, bassLine (kDesign, sr), sr)), sig::rmsDb (y), 0.05);
    const double trace = traceOfBadSamplesDb (p, 4);
    CHECK_MSG (trace < -100, trace);
    CHECK (allocationsWhilePlaying ({ {}, { 100, 12, 0 }, { 0, -12, 100 } }) == 0);
    CHECK (sig::peak (play (p, sig::silence (1, 48000))) == 0.0);
}

TEST (cpu_load)
{
    const std::vector<Params> moving { {}, { 100, 12, 50 }, { 0, -12, 100 } };
    const double at48 = load (moving);
    INFO ("stereo load at 48 kHz " << at48 << " %, at 192 kHz " << load (moving, 192000) << " %");
    CHECK (at48 < 3);
}
