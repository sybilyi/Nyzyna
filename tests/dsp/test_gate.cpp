// SOURCES: Gate.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Gate.h"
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
using Fx = Gate;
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

/** A new opening is a sound after at least 5 ms of exact silence at a sounding input. */
int openings (const Buffer& x, const Buffer& y, double sr)
{
    int count = 0;
    size_t quiet = 0;
    bool closed = true;
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i] != 0.0f)
        {
            if (y[i] == 0.0f)
                closed = closed || (double) ++quiet > 0.005 * sr;
            else
            {
                count += closed ? 1 : 0;
                closed = false;
                quiet = 0;
            }
        }
    return count;
}

double lastSound (const Buffer& y, double sr)
{
    size_t i = y.size();
    while (i > 0 && y[i - 1] == 0.0f) --i;
    return (double) i / sr;
}
}

TEST (a_dying_note_opens_the_gate_once)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
        for (double f : { 30.9, 41.2, 55.0, 98.0 })
        {
            auto x = sig::pluck (f, 1.0, sr > 100000 ? 5.0 : 8.0, sr);
            scale (x, 0.1);
            const auto y = play ({ -50 }, x, sr);
            CHECK_MSG (openings (x, y, sr) == 1, f << " Hz at " << sr << ": " << openings (x, y, sr));
            CHECK_MSG (lastSound (y, sr) < (double) x.size() / sr - 0.2, f << " Hz never closes");
        }
    // a pure low B, 20 dB per second
    auto x = sig::sine (30.9, 1.0, 5.0, 48000);
    for (size_t i = 0; i < x.size(); ++i) x[i] *= (float) dbToGain (-20.0 - 20.0 * (double) i / 48000);
    const auto y = play ({ -50 }, x);
    CHECK (openings (x, y, 48000) == 1);
    INFO ("30.9 Hz falling by 20 dB/s is 6 dB under the threshold at 1.8 s, last sound at " << lastSound (y, 48000) << " s");
    CHECK (lastSound (y, 48000) > 1.7 && lastSound (y, 48000) < 2.4);
}

TEST (the_attack_survives)
{
    for (double f : { 30.9, 41.2, 55.0, 98.0 })
        for (double peak : { kDesign, 0.02 })
        {
            auto x = sig::silence (0.5, 48000), note = sig::pluck (f, 1.0, 0.5, 48000);
            scale (note, peak);
            x.insert (x.end(), note.begin(), note.end());
            const auto y = play ({}, x);
            const double loss = sig::rmsDb (x, 24000, 24240) - sig::rmsDb (y, 24000, 24240);
            CHECK_MSG (loss <= 0.5, f << " Hz, peak " << peak << ": first 5 ms lose " << loss << " dB");
        }
}

TEST (noise_and_hum_stay_out)
{
    for (float thr : { -70.0f, -60.0f, -40.0f, -20.0f })
        CHECK (sig::peak (play ({ thr }, sig::noise (dbToGain (thr - 6.0), 3.0, 48000))) == 0.0);
    // noise floor of the test bass, -78 dBFS RMS, and mains hum at -70 dBFS
    CHECK (sig::peak (play ({}, sig::noise (dbToGain (-78.0) * std::sqrt (3.0), 3.0, 48000))) == 0.0);
    CHECK (sig::peak (play ({}, sig::sine (50.0, dbToGain (-70.0), 3.0, 48000))) == 0.0);
}

TEST (threshold_is_in_decibels)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (float thr : { -80.0f, -60.0f, -40.0f, -20.0f })
        {
            CHECK_MSG (sig::peak (play ({ thr }, sig::sine (200, dbToGain (thr + 1.0), 0.3, sr), sr)) > 0.0, thr << " dB at " << sr);
            CHECK_MSG (sig::peak (play ({ thr }, sig::sine (200, dbToGain (thr - 1.0), 0.3, sr), sr)) == 0.0, thr << " dB at " << sr);
        }
}

TEST (an_open_gate_changes_no_bit)
{
    const auto x = bassLine(), y = play ({}, x);
    bool same = true;
    for (size_t i = 960; i < x.size(); ++i) same = same && x[i] == y[i];
    CHECK (same);
}

TEST (closing_waits_then_fades)
{
    auto x = sig::sine (200, 1.0, 1.5, 48000, 0.4);
    for (size_t i = 0; i < x.size(); ++i) x[i] *= (float) dbToGain (i < 24000 ? -30.0 : -70.0);
    const auto y = play ({ -60 }, x);
    const auto gain = [&] (double ms) { const size_t i = 24000 + (size_t) (ms * 48); return gainToDb (sig::rms (y, i, i + 240) / sig::rms (x, i, i + 240)); };
    CHECK_NEAR (gain (75), 0.0, 1e-3);
    const double slope = (gain (300) - gain (150)) / 0.150;
    INFO ("fade " << slope << " dB/s, silent " << (lastSound (y, 48000) - 0.5) * 1000 << " ms after the drop");
    CHECK_NEAR (slope, -240.0, 12.0);
    CHECK (sig::peak (y, 24000 + 28800) == 0.0);
}

TEST (both_channels_share_one_detector)
{
    const auto loud = bassLine(), soft = sig::noise (1e-5, 2.4, 48000);
    const auto y = playStereo ({}, { soft, loud });
    bool same = true;
    for (size_t i = 960; i < soft.size(); ++i) same = same && y.l[i] == soft[i] && y.r[i] == loud[i];
    CHECK (same);
}

TEST (threshold_jumps_do_not_click)
{
    const auto x = sig::sine (98, dbToGain (-30.0), 6.0, 48000);
    const auto y = jump ({ x, x }, { { -80 }, { -20 } }, 0.7);
    for (size_t k = 0; k < 6; ++k) // it does close and open every time
        CHECK ((sig::rms (y.l, k * 33600 + 32000, k * 33600 + 33000) > 0.01) == (k % 2 == 0));
    const double r = residueDb (y.l, 2000, 48000, 4800);
    INFO ("residue above 2 kHz " << r << " dB");
    CHECK (r < -60);
}

TEST (threshold_makes_an_audible_difference)
{
    const auto x = bassLine();
    CHECK (differenceDb (play ({ -20 }, x), play ({ -80 }, x)) > -20);
    CHECK (differenceDb (play ({ -40 }, x), play ({ -50 }, x)) < -20); // but it does not chew on loud notes
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const auto y = play ({ -45 }, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play ({ -45 }, x, 48000, blocks) == y);
    CHECK (playStereo ({ -45 }, { x, x }).r == y);
    CHECK (traceOfBadSamplesDb ({}, 3) < -120);
    CHECK (allocationsWhilePlaying ({ { -80 }, { -20 } }) == 0);
    CHECK (sig::peak (play ({}, sig::silence (1, 48000))) == 0.0);
    CHECK (std::abs (sig::rmsDb (play ({}, x)) - sig::rmsDb (x)) < 0.1);
}

TEST (cpu_load)
{
    const double at48 = load ({ {}, { -20 } });
    INFO ("stereo load at 48 kHz " << at48 << " %, at 192 kHz " << load ({ {}, { -20 } }, 192000) << " %");
    CHECK (at48 < 3);
}
