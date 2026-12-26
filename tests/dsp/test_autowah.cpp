// SOURCES: AutoWah.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/AutoWah.h"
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
using Fx = AutoWah;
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

constexpr double kProbeHz = 8000.0;

/** A quiet 8 kHz tone rides on the signal. A low-pass far below it lets a share through that tells its cutoff. */
Buffer withProbe (Buffer x, double level, double sr)
{
    const auto p = sig::sine (kProbeHz, level, (double) x.size() / sr, sr);
    for (size_t i = 0; i < x.size(); ++i) x[i] += p[i];
    return x;
}

/** Only the probe: the note itself is taken away, or its spill into short windows would be read as cutoff. */
Buffer probeOnly (Buffer y, double sr)
{
    std::array<BiquadState, 4> s;
    std::array<BiquadCoefs, 4> c;
    for (size_t k = 0; k < 4; ++k) c[k] = design::highPass (sr, kProbeHz / 2.5, 0.5 / std::cos (kPi * (2.0 * (double) k + 1) / 16));
    for (auto& v : y)
    {
        double x = v;
        for (size_t k = 0; k < 4; ++k) x = s[k].process (c[k], x);
        v = (float) x;
    }
    return y;
}

/** y comes from probeOnly(). */
double cutoffAt (const Buffer& y, size_t at, double level, double sr, double windowMs = 10.0)
{
    const size_t n = (size_t) (windowMs * 0.001 * sr);
    const double h = sig::tone (Buffer (y.begin() + (long) at, y.begin() + (long) (at + n)), kProbeHz, sr) / level;
    const double s = 0.95 + std::sqrt (0.95 * 0.95 - 1.0 + 1.0 / (h * h)); // (f / fc)^2 of a second-order low-pass
    return sr / kPi * std::atan (std::tan (kPi * kProbeHz / sr) / std::sqrt (s));
}

struct Track { double low = 1e9, high = 0; double semitones() const { return 12 * std::log2 (high / low); } };
Track track (const Params& p, const Buffer& x, double probe, double from, double sr = 48000)
{
    const auto y = probeOnly (play (p, withProbe (x, probe, sr), sr), sr);
    Track t;
    for (size_t i = (size_t) (from * sr); i + (size_t) (sr / 90) < x.size(); i += (size_t) (sr / 500))
    {
        const double f = cutoffAt (y, i, probe, sr);
        t.low = std::min (t.low, f);
        t.high = std::max (t.high, f);
    }
    return t;
}
}

TEST (steady_low_notes_do_not_purr)
{
    double worst = 0;
    for (double f : { 30.9, 41.2 })
        for (float s : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
            for (float r : { 0.0f, 60.0f, 100.0f })
            {
                const double w = track ({ s, r, 1, 30 }, sig::sine (f, kDesign, 1.0, 48000), 0.002, 0.3).semitones();
                worst = std::max (worst, w);
                CHECK_MSG (w <= 1.0, f << " Hz, sensitivity " << s << ", range " << r << ": " << w << " semitones");
            }
    // a wave with one high peak per period is the hard case
    auto x = sig::sine (30.9, 0.05, 1.0, 48000, 1.57);
    const auto second = sig::sine (61.8, 0.03, 1.0, 48000, 1.57);
    for (size_t i = 0; i < x.size(); ++i) x[i] += second[i];
    const double lopsided = track ({ 50, 100, 1, 30 }, x, 0.002, 0.3).semitones();
    INFO ("largest wobble at the fastest settings " << worst << " semitones, lopsided low B " << lopsided);
    CHECK (lopsided <= 1.0);
}

TEST (cutoff_follows_the_playing)
{
    double last = 0;
    for (double level : { -30.0, -20.0, -10.0 })
    {
        auto x = sig::pluck (41.2, 1.0, 1.5, 48000);
        scale (x, dbToGain (level));
        const auto t = track ({ 30, 60, 10, 200 }, x, 0.001, 0.01);
        INFO ("note at " << level << " dBFS: cutoff " << t.low << " .. " << t.high << " Hz");
        CHECK (t.high > 1.3 * last);
        CHECK (t.low > 85 && t.high < 300 * std::pow (3200.0 / 300, 0.6) * 1.05);
        last = t.high;
    }
}

TEST (range_sets_the_highest_cutoff)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
        for (float r : { 0.0f, 50.0f, 100.0f })
        {
            const double top = track ({ 100, r, 1, 1000 }, sig::sine (55, 0.2, 0.6, sr), 0.002, 0.3, sr).high, want = 300 * std::pow (3200.0 / 300, r / 100.0);
            CHECK_MSG (std::abs (top / want - 1) < 0.03, "range " << r << " at " << sr << ": " << top << " Hz, expected " << want);
        }
    // at rest the filter is closed
    CHECK_NEAR (track ({}, sig::silence (0.5, 48000), 0.0002, 0.2).high, 90, 4);
}

TEST (sensitivity_sets_where_it_opens)
{
    double last = 0;
    for (float s : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
    {
        const double f = track ({ s, 100, 10, 200 }, sig::sine (55, kDesign, 0.6, 48000), 0.002, 0.3).high;
        INFO ("sensitivity " << s << ": an ordinary note opens to " << f << " Hz");
        CHECK (f > last);
        last = f;
    }
    CHECK_NEAR (last, 3200, 100);
}

TEST (fundamental_keeps_its_level)
{
    for (double level = -45; level <= -8; level += 3)
    {
        const double a = dbToGain (level), probe = a * 0.02;
        const auto y = play ({ 50, 100, 10, 200 }, withProbe (sig::sine (41.2, a, 1.0, 48000), probe, 48000));
        const double fc = cutoffAt (probeOnly (y, 48000), 40000, probe, 48000), gain = gainToDb (sig::tone (y, 41.2, 48000, 24000) / a);
        if (fc > 150) CHECK_MSG (std::abs (gain) <= 1.5, "cutoff " << fc << " Hz: " << gain << " dB");
    }
}

TEST (attack_and_decay_times)
{
    for (double sr : { 48000.0, 192000.0 })
        for (auto [attack, decay] : { std::pair { 1.0, 30.0 }, { 10.0, 200.0 }, { 100.0, 1000.0 } })
        {
            auto x = sig::sine (400, 1.0, 4.0, sr);
            const size_t up = (size_t) (0.5 * sr), down = (size_t) (1.5 * sr);
            for (size_t i = 0; i < x.size(); ++i) x[i] *= (float) dbToGain (i >= up && i < down ? -25.0 : -90.0);
            const auto y = probeOnly (play ({ 50, 60, (float) attack, (float) decay }, withProbe (x, 0.0005, sr), sr), sr);
            const auto place = [&] (size_t i) { return std::log (cutoffAt (y, i, 0.0005, sr, 2.0) / 90.0); };
            const double rest = place (up / 2), full = place (down - 2000);
            size_t i = up, j = down;
            while (i < down && place (i) < lerp (rest, full, 0.632)) i += (size_t) (sr / 8000);
            while (j + 4000 < x.size() && place (j) > lerp (full, rest, 0.632)) j += (size_t) (sr / 4000);
            const double a = 1000.0 * (double) (i - up) / sr, d = 1000.0 * (double) (j - down) / sr;
            INFO (sr << " Hz, attack " << attack << " ms: " << a << ", decay " << decay << " ms: " << d);
            CHECK (std::abs (a - attack) < 0.1 * attack + 1.5);
            CHECK (d > decay * 0.9 + 20 && d < decay * 1.1 + 35); // the detector holds the last peak for one low period
        }
}

TEST (output_stays_below_full_scale)
{
    for (double f : { 98.0, 300.0, 1000.0 })
        CHECK (sig::peak (play ({ 100, 100, 1, 30 }, sig::sine (f, 1.0, 0.5, 48000))) <= 1.0);
}

TEST (defaults_keep_the_loudness)
{
    for (double peak : { 0.03, kDesign, 0.15 })
    {
        const auto x = bassLine (peak);
        const double change = sig::rmsDb (play ({}, x)) - sig::rmsDb (x);
        INFO ("defaults, note peaks at " << gainToDb (peak) << " dBFS: " << change << " dB");
        if (peak == kDesign) CHECK (std::abs (change) < 2);
    }
}

TEST (every_knob_is_audible)
{
    const auto x = bassLine(), base = play ({}, x);
    for (const Params& p : { Params { 80, 60, 10, 200 }, { 50, 100, 10, 200 }, { 50, 60, 100, 200 }, { 50, 60, 10, 1000 } })
    {
        const double d = differenceDb (play (p, x), base);
        INFO ("change " << d << " dB");
        CHECK (d > -20);
    }
}

TEST (stereo_moves_together)
{
    const auto x = bassLine();
    auto quiet = x;
    for (auto& v : quiet) v *= -0.25f;
    const auto y = playStereo ({}, { x, quiet });
    double worst = 0;
    for (size_t i = 0; i < x.size(); ++i) worst = std::max (worst, std::abs ((double) y.r[i] + 0.25 * y.l[i]));
    CHECK (worst < 1e-7);
}

TEST (jumps_do_not_click)
{
    const auto x = sig::sine (98, kDesign, 3.0, 48000);
    const std::vector<std::pair<const char*, std::vector<Params>>> cases {
        { "Sensitivity", { { 0, 100, 1, 30 }, { 100, 100, 1, 30 } } }, { "Range", { { 60, 0, 1, 30 }, { 60, 100, 1, 30 } } },
        { "Attack", { { 50, 60, 1, 30 }, { 50, 60, 100, 30 } } }, { "Decay", { { 50, 60, 1, 30 }, { 50, 60, 1, 1000 } } } };
    for (auto& [name, settings] : cases)
    {
        const double r = residueDb (jump ({ x, x }, settings, 0.23).l, 2000, 48000, 4800);
        INFO (name << ": residue above 2 kHz " << r << " dB");
        CHECK (r < -55);
    }
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const Params p { 70, 80, 5, 150 };
    const auto y = play (p, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play (p, x, 48000, blocks) == y);
    CHECK (playStereo (p, { x, x }).r == y);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        CHECK_NEAR (sig::rmsDb (play (p, bassLine (kDesign, sr), sr)), sig::rmsDb (y), 0.1);
    const double trace = traceOfBadSamplesDb (p, 5);
    CHECK_MSG (trace < -100, trace);
    CHECK (allocationsWhilePlaying ({ {}, { 100, 0, 1, 1000 } }) == 0);
    CHECK (sig::peak (play (p, sig::silence (1, 48000))) == 0.0);
}

TEST (cpu_load)
{
    const std::vector<Params> moving { {}, { 100, 100, 1, 30 } };
    const double at48 = load (moving);
    INFO ("stereo load at 48 kHz " << at48 << " %, at 192 kHz " << load (moving, 192000) << " %");
    CHECK (at48 < 3);
}
