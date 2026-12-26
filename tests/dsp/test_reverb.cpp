// SOURCES: Reverb.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Reverb.h"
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
using Fx = Reverb;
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

constexpr double kBase = 0.4;
double longest (double size) { return kBase * std::pow (12.5, size / 100); } // T60 of the low end in seconds

/** Decay time of the network at one frequency, from the loss filters.

    The filters are exact at DC and at the top only; in between the short lines keep more treble per second than the long
    ones, so a mean over the lines would be wrong. The energy balance is right: the matrix leaves 9/16 of the energy in
    its line and gives 1/16 to each other one, and with w_i = |G_i|^2 * 10^(6 d_i / T60) the energy neither grows nor
    falls when sum (w_i / 16 / (1 - w_i / 2)) = 1. */
double networkT60 (double size, double tone, double freq)
{
    constexpr double trim[] { 1, 1.013, .988, 1.007, .991, 1.011, .994, 1 };
    const double low = longest (size), high = low * 0.08 * std::pow (7.5, tone / 100);
    std::array<double, 8> d {}, power {};
    for (size_t i = 0; i < 8; ++i)
    {
        d[i] = 0.062 * std::exp2 ((double) i / 7.0) * trim[i] * (0.25 + 0.75 * size / 100);
        const double g = std::pow (10.0, -3 * d[i] / low), ratio = std::pow (10.0, -3 * d[i] / high) / g, p = (1 - ratio) / (1 + ratio);
        power[i] = std::pow (g * (1 - p) / std::abs (1.0 - p * std::polar (1.0, -kTwoPi * freq / 48000)), 2.0);
    }
    double slow = 0, fast = 20000; // dB per second
    for (int k = 0; k < 40; ++k)
    {
        const double rate = 0.5 * (slow + fast);
        double sum = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            const double w = power[i] * std::pow (10.0, rate * d[i] / 10);
            sum += w < 2 ? w / 16 / (1 - w / 2) : 1e9;
        }
        (sum < 1 ? slow : fast) = rate;
    }
    return 60 / slow;
}

/** Reaction to one click on both sides, effect only. */
Stereo response (double size, double tone, double seconds, double sr = 48000)
{
    auto x = sig::silence (seconds, sr);
    x[(size_t) (0.02 * sr)] = 1.0f;
    return playStereo ({ (float) size, (float) tone, 100 }, { x, x }, sr);
}

size_t arrival (const Buffer& h)
{
    const double top = sig::peak (h);
    size_t i = 0;
    while (std::abs (h[i]) < 0.02 * top) ++i;
    return i;
}

/** Straight line through the decay curve between -5 and -35 dB. */
struct Slope
{
    double n = 0, st = 0, sy = 0, stt = 0, sty = 0;
    void add (double t, double db)
    {
        if (db > -5 || db < -35) return;
        n += 1; st += t; sy += db; stt += t * t; sty += t * db;
    }
    double t60() const { const double d = n * stt - st * st, s = n * sty - st * sy; return s < 0 && d > 0 ? -60 * d / s : 0.0; }
};

BiquadCoefs octave (double freq, double sr) { return design::bandPass (sr, freq, std::numbers::sqrt2); }

/** What the measurement below must read. Inside an octave the lower notes ring longer and win in the end, so the
    decay at the centre frequency alone would be the wrong yardstick, above all with a dark Tone. */
double wantedT60 (double size, double tone, double freq)
{
    const auto bp = octave (freq, 48000), cut = design::highPass (48000, 200), colour = design::onePoleLowPass (48000, 1500 * std::pow (8.0, tone / 100));
    std::vector<std::pair<double, double>> parts; // energy and decay time
    for (double f = freq / 16; f < std::min (freq * 16, 23000.0); f *= 1.03)
        parts.push_back ({ f * std::pow (std::abs (std::pow (bp.response (f, 48000), 2) * cut.response (f, 48000) * colour.response (f, 48000)), 2.0), networkT60 (size, tone, f) });
    Slope line;
    double start = 0;
    for (double t = 0; t < 1.5 * longest (size); t += 0.002)
    {
        double left = 0;
        for (auto [e, t60] : parts) left += e * t60 * std::pow (10.0, -6 * t / t60);
        if (t == 0) start = left;
        line.add (t, 10 * std::log10 (left / start));
    }
    return line.t60();
}

/** Decay time of one octave from the backward-integrated energy. */
double measuredT60 (const Buffer& h, double freq, double sr)
{
    const auto bp = octave (freq, sr);
    BiquadState a, b;
    std::vector<double> left (h.size());
    for (size_t i = 0; i < h.size(); ++i) { const double y = b.process (bp, a.process (bp, h[i])); left[i] = y * y; }
    for (size_t i = h.size() - 1; i > 0; --i) left[i - 1] += left[i];
    Slope line;
    for (size_t i = 0; i < left.size(); i += 16) line.add ((double) i / sr, 10 * std::log10 (left[i] / (left[0] + 1e-30) + 1e-30));
    return line.t60();
}

/** Echo density after Abel and Huang: share of samples outside one standard deviation, 1 for noise. */
double density (const Buffer& h, size_t centre, double sr)
{
    const size_t half = (size_t) (0.010 * sr);
    double sum = 0, power = 0, out = 0;
    const auto w = [&] (size_t k) { return 0.5 - 0.5 * std::cos (kPi * ((double) k + 0.5) / (double) half); };
    for (size_t k = 0; k < 2 * half; ++k) { const double v = h[centre - half + k]; sum += w (k); power += w (k) * v * v; }
    const double sigma = std::sqrt (power / sum);
    for (size_t k = 0; k < 2 * half; ++k) out += std::abs (h[centre - half + k]) > sigma ? w (k) : 0.0;
    return out / sum / 0.3173;
}
}

TEST (mix_law)
{
    const auto x = bassLine(), other = sig::noise (0.3, 2.4, 48000);
    const auto y = playStereo ({ 80, 80, 0 }, { x, other });
    CHECK (y.l == x && y.r == other);
    CHECK (play ({ 80, 80, 0 }, x) == x);
    auto click = sig::silence (0.5, 48000);
    click[2400] = 0.5f;
    CHECK_NEAR (play ({ 45, 50, 50 }, click)[2400], 0.5, 1e-6); // direct sound at full level up to half way
    CHECK (play ({ 45, 50, 100 }, click)[2400] == 0.0f);
}

TEST (decay_times)
{
    // The goal of 10 % holds at Tone 50. With a dark Tone the lines lose treble at very different speeds, so
    // the tail is no single exponential: its slowest resonances win and it rings longer than the energy balance says.
    double worst = 0, dark = 0;
    for (double size : { 0.0, 50.0, 100.0 })
        for (double tone : { 0.0, 50.0, 100.0 })
        {
            const auto h = response (size, tone, 1.6 * longest (size) + 0.4);
            for (double f : { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 })
            {
                const double got = 0.5 * (measuredT60 (h.l, f, 48000) + measuredT60 (h.r, f, 48000)), want = wantedT60 (size, tone, f), off = got / want - 1;
                (tone > 0 ? worst : dark) = std::max (tone > 0 ? worst : dark, std::abs (off));
                CHECK_MSG (std::abs (off) <= (tone > 0 ? 0.10 : 0.30), "size " << size << ", tone " << tone << ", " << f << " Hz: " << got << " s, expected " << want);
                if (tone == 50.0 && (f == 125.0 || f == 1000.0 || f == 4000.0)) INFO ("size " << size << ", " << f << " Hz: " << got << " s, expected " << want);
            }
        }
    INFO ("largest deviation at Tone 50 and 100: " << 100 * worst << " %, at Tone 0: " << 100 * dark << " %");
}

TEST (tail_is_dense_at_once)
{
    for (double size : { 0.0, 45.0, 100.0 })
    {
        const auto h = response (size, 100, 0.5);
        for (const auto* b : { &h.l, &h.r })
        {
            const size_t first = arrival (*b);
            double mean = 0;
            int reached = 1000;
            for (int ms = 0; ms <= 80; ++ms)
            {
                const double e = density (*b, first + (size_t) ms * 48, 48000);
                if (e >= 0.9) reached = std::min (reached, ms);
                if (ms > 20) mean += e / 60;
            }
            INFO ("size " << size << ": first sound after " << (double) first / 48 - 20 << " ms, density 0.9 after " << reached << " ms, mean " << mean);
            CHECK (reached <= 20);
            CHECK (mean >= 0.85);
        }
    }
}

TEST (sides_are_independent)
{
    for (double size : { 0.0, 45.0, 100.0 })
    {
        const auto h = response (size, 60, 2.0);
        double ab = 0, aa = 0, bb = 0;
        for (size_t i = 0; i < h.l.size(); ++i) { ab += (double) h.l[i] * h.r[i]; aa += (double) h.l[i] * h.l[i]; bb += (double) h.r[i] * h.r[i]; }
        INFO ("size " << size << ": correlation " << ab / std::sqrt (aa * bb) << ", right against left " << 10 * std::log10 (bb / aa) << " dB");
        CHECK (std::abs (ab / std::sqrt (aa * bb)) < 0.1);
        CHECK (std::abs (10 * std::log10 (bb / aa)) < 1.0);
    }
}

TEST (low_notes_stay_dry)
{
    const auto h = response (45, 50, 3.0);
    const int size = 1 << 17;
    RealFft fft (size);
    Buffer x ((size_t) size);
    std::copy_n (h.l.begin() + 960, std::min (h.l.size() - 960, x.size()), x.begin());
    std::vector<std::complex<float>> bins ((size_t) fft.numBins());
    fft.forward (x.data(), bins.data());
    const auto level = [&] (double lo, double hi)
    {
        double s = 0;
        size_t n = 0;
        for (size_t k = (size_t) (lo * size / 48000); k <= (size_t) (hi * size / 48000); ++k, ++n) s += std::norm (bins[k]);
        return 10 * std::log10 (s / (double) n);
    };
    const double d = level (33, 50) - level (700, 1400);
    INFO ("effect around 41 Hz against 1 kHz " << d << " dB");
    CHECK (d <= -25);
    // on a played line at the default Mix nothing happens to the bottom
    const auto line = bassLine();
    const auto y = play ({}, line);
    BiquadState a, b, c, e;
    const auto lp = design::lowPass (48000, 80);
    double was = 0, now = 0;
    for (size_t i = 0; i < line.size(); ++i) { was += std::pow (b.process (lp, a.process (lp, line[i])), 2.0); now += std::pow (e.process (lp, c.process (lp, y[i])), 2.0); }
    CHECK_NEAR (10 * std::log10 (now / was), 0, 0.5);
}

TEST (size_changes_without_a_click)
{
    const auto x = sig::sine (110, kDesign, 3.0, 48000);
    std::vector<Params> sweep;
    for (int k = 0; k < 2250; ++k) sweep.push_back ({ (float) (10 + 80 * clamp ((k - 1000) / 750.0, 0.0, 1.0)), 50, 100 });
    const double s = residueDb (jump ({ x, x }, sweep, 64.5 / 48000).l, 1200, 48000, 24000);
    const double still = residueDb (jump ({ x, x }, { { 50, 50, 100 } }, 1).l, 1200, 48000, 24000);
    const double wild = residueDb (jump ({ x, x }, { { 0, 50, 100 }, { 100, 50, 100 }, { 30, 50, 100 } }, 0.17).l, 1200, 48000, 24000);
    INFO ("residue above 1.2 kHz: sweep " << s << " dB, jumps " << wild << " dB, untouched " << still << " dB");
    CHECK (s <= -90);
    CHECK (wild <= -80);
}

TEST (tone_and_mix_do_not_click)
{
    const auto x = sig::sine (110, kDesign, 3.0, 48000);
    for (auto& [name, settings] : { std::pair<const char*, std::vector<Params>> { "Tone", { { 45, 0, 100 }, { 45, 100, 100 } } }, { "Mix", { { 45, 50, 0 }, { 45, 50, 100 } } } })
    {
        const double r = residueDb (jump ({ x, x }, settings, 0.23).l, 1000, 48000, 24000);
        INFO (name << ": residue above 1 kHz " << r << " dB");
        CHECK (r < -70);
    }
}

TEST (loudness_over_size)
{
    Buffer x; // two octaves of semitones, so that no single room resonance decides
    for (int k = 0; k < 24; ++k) { const auto n = sig::pluck (41.2 * std::exp2 (k / 12.0), 0.1, 0.25, 48000); x.insert (x.end(), n.begin(), n.end()); }
    x.resize (x.size() + 96000, 0.0f);
    double low = 1e9, high = -1e9;
    for (float size : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
    {
        const double g = sig::rmsDb (play ({ size, 50, 100 }, x)) - sig::rmsDb (x);
        INFO ("size " << size << ": effect " << g << " dB against the dry line");
        low = std::min (low, g);
        high = std::max (high, g);
    }
    CHECK (high - low <= 3);
    const auto line = bassLine();
    const double change = sig::rmsDb (play ({}, line)) - sig::rmsDb (line);
    INFO ("defaults change the level by " << change << " dB");
    CHECK (std::abs (change) < 2);
}

TEST (every_knob_is_audible)
{
    const auto x = bassLine(), base = play ({}, x);
    const Params louder { 45, 50, 40 };
    for (const Params& p : { Params { 80, 50, 20 }, { 45, 100, 20 }, { 45, 0, 20 }, louder })
    {
        const double d = differenceDb (play (p, x), base);
        INFO ("size " << p.size << ", tone " << p.tone << ", mix " << p.mix << ": change " << d << " dB");
        CHECK (d > -35);
    }
    double last = 0;
    for (double tone : { 0.0, 50.0, 100.0 }) // brighter rooms ring longer up there
    {
        const double t = measuredT60 (response (50, tone, 2.5).l, 4000, 48000);
        CHECK (t > 1.15 * last);
        last = t;
    }
}

TEST (tail_ends_in_silence)
{
    for (float size : { 0.0f, 50.0f, 100.0f })
    {
        const double t = longest (size);
        auto x = sig::silence (3 * t + 0.7, 48000);
        const auto n = sig::noise (0.5, 0.2, 48000);
        std::copy (n.begin(), n.end(), x.begin());
        const double end = sig::rmsDb (play ({ size, 100, 100 }, x), x.size() - 4800);
        CHECK_MSG (end < -120, "size " << size << ": " << end << " dBFS");
    }
}

TEST (restless_size_knob_cannot_pump_it_up)
{
    auto x = sig::noise (0.5, 40, 48000);
    std::fill (x.begin() + 25 * 48000, x.end(), 0.0f);
    std::vector<Params> settings;
    std::uint32_t seed = 7;
    for (int k = 0; k < 400; ++k) { seed = seed * 1664525u + 1013904223u; settings.push_back ({ (float) (seed >> 16) / 655.36f, 100, 100 }); }
    const auto wild = jump ({ x, x }, settings, 0.11), still = jump ({ x, x }, { { 100, 100, 100 } }, 1);
    INFO ("noise at -10.8 dBFS: restless " << sig::rmsDb (wild.l, 480000, 1200000) << " dBFS, still " << sig::rmsDb (still.l, 480000, 1200000) << " dBFS, 15 s later " << sig::rmsDb (wild.l, 1872000) << " dBFS");
    CHECK (sig::allFinite (wild.l));
    CHECK (sig::rmsDb (wild.l, 480000, 1200000) < sig::rmsDb (still.l, 480000, 1200000) + 6);
    CHECK (sig::rmsDb (wild.l, 1872000) < -80);
}

TEST (same_room_at_every_sample_rate)
{
    const auto line = bassLine();
    const double level = sig::rmsDb (play ({ 45, 50, 100 }, line));
    const auto usual = response (45, 50, 2.2);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
    {
        const auto h = response (45, 50, 2.2, sr);
        for (double f : { 250.0, 1000.0, 4000.0, 8000.0 })
        {
            const double got = measuredT60 (h.l, f, sr), want = measuredT60 (usual.l, f, 48000);
            CHECK_MSG (std::abs (got / want - 1) < 0.08, sr << ": " << f << " Hz rings " << got << " s, expected " << want);
        }
        CHECK_NEAR (sig::rmsDb (play ({ 45, 50, 100 }, bassLine (kDesign, sr), sr)), level, 0.7);
    }
}

TEST (starting_in_the_middle_of_a_note)
{
    const auto y = play ({ 45, 50, 100 }, sig::sine (98, kDesign, 0.6, 48000, 1.5));
    const double r = residueDb (y, 1000, 48000, 0);
    INFO ("residue above 1 kHz " << r << " dB");
    CHECK (r < -55);
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const Params p { 70, 60, 50 };
    const auto y = play (p, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play (p, x, 48000, blocks) == y);
    CHECK (playStereo (p, { x, x }).l == y);
    const double trace = traceOfBadSamplesDb ({}, 8);
    CHECK_MSG (trace < -60, trace);
    CHECK (allocationsWhilePlaying ({ {}, { 100, 100, 100 }, { 0, 0, 0 } }) == 0);
    CHECK (sig::peak (play (p, sig::silence (1, 48000))) == 0.0);

    // reset() forgets the tail and is cheap enough for the audio thread
    Fx fx;
    fx.prepare ({ 192000, 512 });
    fx.setParams ({ 100, 100, 100 });
    auto n = sig::noise (0.5, 0.5, 192000), quiet = sig::silence (0.5, 192000);
    sig::run (fx, n);
    const auto start = std::chrono::steady_clock::now();
    fx.reset();
    const double us = std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - start).count();
    INFO ("reset at 192 kHz takes " << us << " us");
    sig::run (fx, quiet);
    CHECK (sig::peak (quiet) == 0.0);
}

TEST (cpu_load)
{
    const double still = load ({ {} }), moving = load ({ {}, { 100, 100, 100 }, { 0, 0, 0 } });
    INFO ("stereo load at 48 kHz " << still << " %, all knobs moving " << moving << " %, at 192 kHz " << load ({ {}, { 100, 100, 100 } }, 192000) << " %");
    CHECK (moving < 3);
}
