// SOURCES: Chorus.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Chorus.h"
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
using Fx = Chorus;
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

constexpr double kSplit = 180.0;

/** Highest and lowest level of one frequency over a whole LFO cycle, in dB against the input. */
struct Span { double low = 1e9, high = -1e9; };
Span levelSpan (const Params& p, double freq, double sr = 48000)
{
    const double seconds = 1.5 / p.rate + 1.0;
    const auto x = sig::sine (freq, 0.1, seconds, sr);
    const auto y = playStereo (p, { x, x }, sr);
    Span s;
    const size_t window = (size_t) (3 * sr / freq);
    for (const auto* b : { &y.l, &y.r })
        for (size_t i = (size_t) (0.5 * sr); i + window < x.size(); i += window)
        {
            const double g = gainToDb (sig::rms (*b, i, i + window) / sig::rms (x, i, i + window));
            s.low = std::min (s.low, g);
            s.high = std::max (s.high, g);
        }
    return s;
}

/** Fourth-order Butterworth pair at the given corner. */
Buffer band (Buffer b, bool high, double hz, double sr)
{
    BiquadState s1, s2;
    const auto a1 = high ? design::highPass (sr, hz, 0.5412) : design::lowPass (sr, hz, 0.5412), a2 = high ? design::highPass (sr, hz, 1.3066) : design::lowPass (sr, hz, 1.3066);
    for (auto& v : b) v = (float) s2.process (a2, s1.process (a1, v));
    return b;
}

double correlation (const Buffer& a, const Buffer& b, size_t from)
{
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = from; i < a.size(); ++i) { ab += (double) a[i] * b[i]; aa += (double) a[i] * a[i]; bb += (double) b[i] * b[i]; }
    return ab / std::sqrt (aa * bb);
}

/** Largest pitch deviation of a sine in cents, from the turning speed of its phase. */
double deviationCents (const Buffer& y, double freq, double sr, size_t from)
{
    std::array<OnePole, 3> re, im;
    for (auto* f : { &re, &im }) for (auto& s : *f) s.set (40.0, sr);
    std::complex<double> last = 1.0;
    double top = 0;
    const size_t hop = (size_t) (sr / 1000);
    for (size_t i = 0; i < y.size(); ++i)
    {
        auto z = (double) y[i] * std::polar (1.0, -kTwoPi * freq * (double) i / sr);
        for (size_t k = 0; k < 3; ++k) z = { re[k].lowPass (z.real()), im[k].lowPass (z.imag()) };
        if (i % hop == 0)
        {
            const double hz = std::arg (z / last) * sr / (kTwoPi * (double) hop);
            if (i > from) top = std::max (top, std::abs (1200 * std::log2 (1 + hz / freq)));
            last = z;
        }
    }
    return top;
}
}

TEST (mix_zero_returns_the_dry_signal)
{
    const auto x = bassLine(), noise = sig::noise (0.5, 2.4, 48000);
    const auto y = playStereo ({ 3, 100, 0, true }, { x, noise });
    CHECK (y.l == x && y.r == noise);
    CHECK (play ({ 3, 100, 0, false }, x) == x);
    // the smallest audible Mix is already flat
    for (double f : { 30.0, 100.0, 180.0, 300.0, 1000.0, 10000.0 })
    {
        const auto s = levelSpan ({ 0.8f, 45, 0.01f, true }, f);
        CHECK_MSG (s.low > -0.02 && s.high < 0.02, f << " Hz " << s.low << " " << s.high);
    }
}

TEST (low_notes_stay_solid)
{
    for (float mix : { 50.0f, 100.0f })
    {
        Span all;
        for (double f : { 41.2, 55.0, 73.4, 82.4 })
            for (float rate : { 0.3f, 3.0f })
            {
                const auto s = levelSpan ({ rate, 100, mix, true }, f);
                all.low = std::min (all.low, s.low);
                all.high = std::max (all.high, s.high);
            }
        INFO ("Mix " << mix << ", 41 to 82 Hz: " << all.low << " .. " << all.high << " dB");
        CHECK (all.low >= (mix < 60 ? -0.5 : -1.0) && all.high <= (mix < 60 ? 0.3 : 0.1));
    }
    // on a played line
    const auto x = bassLine();
    const auto y = playStereo ({ 0.8f, 100, 50, true }, { x, x });
    const auto low = band (y.l, false, 80, 48000), was = band (x, false, 80, 48000);
    CHECK_NEAR (sig::rmsDb (low) - sig::rmsDb (was), 0, 0.5);
}

TEST (low_end_stays_in_the_middle)
{
    const auto x = bassLine();
    const auto y = playStereo ({ 0.8f, 100, 50, true }, { x, x });
    Buffer mid (x.size()), side (x.size());
    for (size_t i = 0; i < x.size(); ++i) { mid[i] = 0.5f * (y.l[i] + y.r[i]); side[i] = 0.5f * (y.l[i] - y.r[i]); }
    const double d = sig::rmsDb (band (side, false, 80, 48000)) - sig::rmsDb (band (mid, false, 80, 48000));
    INFO ("side below 80 Hz " << d << " dB under mid");
    CHECK (d < -30);
}

TEST (pitch_deviation_follows_depth_and_rate)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (auto [rate, depth] : { std::pair { 0.5, 100.0 }, { 0.8, 45.0 }, { 2.0, 100.0 }, { 5.0, 60.0 } })
        {
            if (sr != 48000 && rate != 0.8) continue;
            const auto x = sig::sine (880, 0.1, 1.5 / rate + 1.0, sr);
            const auto y = playStereo ({ (float) rate, (float) depth, 100, true }, { x, x }, sr);
            const double sweep = depth / 100 * std::min (0.006, 0.00874 / rate), want = 1200 * std::log2 (1 + 2 * sweep * rate);
            const double got = deviationCents (y.l, 880, sr, (size_t) (0.5 * sr));
            INFO (sr << " Hz, rate " << rate << ", depth " << depth << ": " << got << " cents, formula " << want);
            CHECK (std::abs (got / want - 1) < 0.08);
        }
}

TEST (stereo_switch_widens)
{
    const auto x = sig::noise (0.1, 6, 48000);
    const auto wide = playStereo ({ 0.8f, 100, 50, true }, { x, x }), narrow = playStereo ({ 0.8f, 100, 50, false }, { x, x });
    const double w = correlation (band (wide.l, true, 300, 48000), band (wide.r, true, 300, 48000), 4800), n = correlation (band (narrow.l, true, 300, 48000), band (narrow.r, true, 300, 48000), 4800);
    INFO ("left/right correlation above 300 Hz: stereo " << w << ", mono " << n);
    CHECK (w < 0.7);
    CHECK (n > 0.999);
    CHECK (std::abs (sig::rmsDb (wide.l) - sig::rmsDb (narrow.l)) < 1.0);
    CHECK (std::abs (sig::rmsDb (wide.l) - sig::rmsDb (wide.r)) < 0.5);
}

TEST (treble_stays_bright)
{
    // the moving taps may not dull the sound
    const auto s = levelSpan ({ 0.3f, 100, 100, true }, 8000);
    INFO ("8 kHz through a moving tap: " << s.low << " .. " << s.high << " dB");
    CHECK (s.low > -0.6 && s.high < 0.1);
}

TEST (knobs_do_not_click)
{
    const auto x = sig::sine (98, kDesign, 4.0, 48000);
    const std::vector<std::pair<const char*, std::vector<Params>>> cases {
        { "Rate", { { 0.05f, 100, 50, true }, { 8, 100, 50, true } } }, { "Depth", { { 0.8f, 0, 50, true }, { 0.8f, 100, 50, true } } },
        { "Mix", { { 0.8f, 45, 0, true }, { 0.8f, 45, 100, true } } }, { "Stereo", { { 0.8f, 45, 50, true }, { 0.8f, 45, 50, false } } } };
    for (auto& [name, settings] : cases)
    {
        const double steady = residueDb (jump ({ x, x }, { settings[1] }, 1).l, 1000, 48000, 9600), r = residueDb (jump ({ x, x }, settings, 0.23).l, 1000, 48000, 9600);
        std::vector<Params> sweep; // 0 to 100 % in one second
        for (int k = 0; k <= 750; ++k)
        {
            const float t = (float) k / 750;
            sweep.push_back ({ lerp (settings[0].rate, settings[1].rate, t), lerp (settings[0].depth, settings[1].depth, t), lerp (settings[0].mix, settings[1].mix, t), t > 0.5f });
        }
        const double s = residueDb (jump ({ x, x }, sweep, 64.5 / 48000).l, 1000, 48000, 9600);
        INFO (name << ": residue above 1 kHz " << r << " dB in jumps, " << s << " dB in a sweep, " << steady << " dB untouched");
        CHECK (r < -70);
        CHECK (s < -70);
    }
}

TEST (starting_in_the_middle_of_a_note)
{
    // the pedal is switched on while a string rings: the delayed copy may not start with a step
    Fx fx;
    fx.prepare ({ 48000, 512 });
    fx.setParams ({ 0.8f, 45, 100, true });
    auto x = sig::sine (98, kDesign, 1.0, 48000, 1.5);
    x.insert (x.begin(), 4800, 0.0f);
    for (size_t i = 0; i < 4800; ++i) x[i] = (float) (kDesign * std::sin (1.5 + kTwoPi * 98 * ((double) i - 4800) / 48000));
    const auto was = x;
    auto r = x;
    fx.reset();
    sig::runStereo (fx, x, r);
    // the direct part starts abruptly, that belongs to the switch around the pedal; the taps arrive after 4 ms
    CHECK (residueDb (x, 1000, 48000, 4800) < -70);
    double step = 0;
    for (size_t i = 150; i < 1000; ++i) step = std::max (step, (double) std::abs (x[i] - 2 * x[i - 1] + x[i - 2]));
    INFO ("largest kink when the taps come in " << gainToDb (step / kDesign) << " dB");
    CHECK (gainToDb (step / kDesign) < -40);
}

TEST (loudness_and_audibility)
{
    const auto x = bassLine();
    const auto y = playStereo ({}, { x, x });
    const double change = sig::rmsDb (y.l) - sig::rmsDb (x);
    INFO ("defaults change the level by " << change << " dB");
    CHECK (std::abs (change) < 2);
    for (const Params& p : { Params { 1.6f, 45, 40, true }, { 0.8f, 90, 40, true }, { 0.8f, 45, 80, true }, { 0.8f, 45, 40, false } })
    {
        const double d = differenceDb (playStereo (p, { x, x }).l, y.l);
        INFO ("change " << d << " dB");
        CHECK (d > -25);
    }
    CHECK (differenceDb (y.l, x) > -15);
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const Params p { 2, 80, 60, true };
    const auto y = play (p, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play (p, x, 48000, blocks) == y);
    CHECK (playStereo (p, { x, x }).l == y);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        CHECK_NEAR (sig::rmsDb (play (p, bassLine (kDesign, sr), sr)), sig::rmsDb (y), 0.1);
    const double trace = traceOfBadSamplesDb (p, 3);
    CHECK_MSG (trace < -100, trace);
    CHECK (allocationsWhilePlaying ({ {}, { 8, 100, 0, false }, { 0.05f, 0, 100, true } }) == 0);
    CHECK (sig::peak (play (p, sig::silence (1, 48000))) == 0.0);
}

TEST (cpu_load)
{
    const std::vector<Params> moving { {}, { 8, 100, 100, false }, { 0.05f, 0, 0, true } };
    const double at48 = load (moving);
    INFO ("stereo load at 48 kHz " << at48 << " %, at 192 kHz " << load (moving, 192000) << " %");
    CHECK (at48 < 3);
}
