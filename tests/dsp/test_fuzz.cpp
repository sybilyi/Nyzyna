// SOURCES: Fuzz.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Fuzz.h"
#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>
using namespace nyz;

// Every allocation of this program is counted, so a test can show that process() makes none.
static std::atomic<long> allocations { 0 };
void* operator new (size_t n) { ++allocations; if (void* p = std::malloc (n)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, size_t) noexcept { std::free (p); }

namespace
{
using Fx = Fuzz;
using sig::Buffer;
constexpr double kVolt = 1.0 / 4.467; // one volt at the jack in digital full scale

/** One instance for all tests: prepare() must bring it back to a clean state. */
Fx& prepared (const Fx::Params& p, double sr = 48000)
{
    static Fx fx;
    fx.prepare ({ sr, 8192 });
    fx.setParams (p);
    return fx;
}

Buffer play (const Fx::Params& p, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    sig::run (prepared (p, sr), x, blocks);
    return x;
}

Fx::Params with (float Fx::Params::* knob, double value)
{
    Fx::Params p;
    p.*knob = (float) value;
    return p;
}

/** Four plucked notes on the open strings, with the given peak in volts. */
Buffer bassLine (double volts, double sr = 48000)
{
    Buffer all;
    for (double f : { 41.2, 55.0, 73.4, 98.0 })
    {
        const auto note = sig::pluck (f, 1.0, 0.6, sr);
        all.insert (all.end(), note.begin(), note.end());
    }
    const auto g = (float) (volts * kVolt / sig::peak (all));
    for (auto& v : all) v *= g;
    return all;
}

/** Steady tone with twelve partials falling as 1/h, a string that never decays. */
Buffer partials (double freq, double volts, double seconds, double sr)
{
    Buffer b = sig::silence (seconds, sr);
    for (int h = 1; h <= 12; ++h)
    {
        const auto s = sig::sine (freq * h, 1.0 / h, seconds, sr, 0.7 * h * h);
        for (size_t i = 0; i < b.size(); ++i) b[i] += s[i];
    }
    const auto g = (float) (volts * kVolt / sig::peak (b));
    for (auto& v : b) v *= g;
    return b;
}

/** Everything off the harmonic grid, 20 Hz to 20 kHz, and its loudest line below 10 kHz, both against the whole
    signal in dB. */
struct Alias { double total, line; };
Alias alias (const Buffer& b, double freq, double sr)
{
    const int size = sr > 100000 ? 1 << 17 : (sr > 50000 ? 1 << 16 : 1 << 15);
    const auto s = sig::spectrumDb (b, size);
    double all = 0, off = 0, line = -200;
    for (size_t k = 1; k < s.size(); ++k)
    {
        const double f = (double) k * sr / size, e = std::pow (10.0, s[k] / 10);
        if (f < 20 || f > 20000) continue;
        all += e;
        if (std::abs (f - std::round (f / freq) * freq) * size / sr > 8)
        {
            off += e;
            if (f < 10000) line = std::max (line, s[k]);
        }
    }
    // the window spreads the energy of one line over two bins' worth
    return { 10 * std::log10 (off / all), line - 10 * std::log10 (all / 2.0) };
}

/** Level of a - b against b in dB. */
double differenceDb (const Buffer& a, const Buffer& b, size_t from = 0)
{
    Buffer d (a.size());
    for (size_t i = 0; i < a.size(); ++i) d[i] = a[i] - b[i];
    return sig::rmsDb (d, from) - sig::rmsDb (b, from);
}

double harmonicDb (const Buffer& b, int h, double freq, double sr, size_t from)
{
    return gainToDb (sig::tone (b, h * freq, sr, from) / sig::tone (b, freq, sr, from));
}

/** Loudest sample above 2 kHz between two positions. */
double treblePeak (Buffer b, double sr, size_t from, size_t to)
{
    const auto hp = design::highPass (sr, 2000);
    BiquadState s1, s2;
    double top = 0;
    for (size_t i = 0; i < to; ++i)
    {
        const double y = s2.process (hp, s1.process (hp, b[i]));
        if (i >= from) top = std::max (top, std::abs (y));
    }
    return top;
}

struct Knob { const char* name; float Fx::Params::* p; double max; };
}

namespace
{
const std::vector<Knob> kKnobs { { "Gain", &Fx::Params::gain, 100 }, { "Level", &Fx::Params::level, 100 }, { "Tone", &Fx::Params::tone, 100 }, { "Mix", &Fx::Params::mix, 100 } };
const Fx::Params kHot { 100, 100, 100, 100 };

Buffer steady (const Fx::Params& p, double volts, double sr = 48000, double freq = 110)
{
    return play (p, sig::sine (freq, volts * kVolt, 1.0, sr), sr);
}
Fx::Params gainAt (double gain) { return with (&Fx::Params::gain, 10 * gain); }
}

TEST (distortion_matches_the_design)
{
    struct Row { double gain, volts, thd, rms; };
    const Row rows[] { { 0, 0.02, 20.8, 0.27 }, { 5, 0.02, 24.9, 0.30 }, { 10, 0.02, 26.5, 0.31 },
                       { 0, 0.3, 25.4, 0.31 }, { 5, 0.3, 27.1, 0.31 }, { 10, 0.3, 29.3, 0.32 } };
    const double unit = sig::rms (steady (gainAt (5), 0.3), 24000) / 0.31;
    double least = 1e9, most = 0;
    for (auto r : rows)
    {
        const auto y = steady (gainAt (r.gain), r.volts);
        const double thd = 100 * sig::thd (y, 110, 48000, 24000), rms = sig::rms (y, 24000) / unit;
        INFO ("Gain " << r.gain << ", " << r.volts << " V: THD " << thd << " % (" << r.thd << "), level " << rms << " (" << r.rms << ")");
        CHECK_NEAR (thd, r.thd, 2.0);
        CHECK_NEAR (rms, r.rms, 0.02);
        least = std::min (least, rms);
        most = std::max (most, rms);
    }
    CHECK_MSG (gainToDb (most / least) < 2.0, gainToDb (most / least));
}

TEST (sustain_hides_the_playing_level)
{
    for (double g : { 0.0, 5.0, 10.0 })
    {
        const double soft = sig::rmsDb (steady (gainAt (g), 0.02), 24000), hard = sig::rmsDb (steady (gainAt (g), 1.0), 24000);
        INFO ("Gain " << g << ": 34 dB at the input become " << hard - soft << " dB");
        CHECK (std::abs (hard - soft) < 1.6);
    }
}

TEST (tone_scoop_is_mild)
{
    // The tone network alone, seen through the difference between the ends and the middle of its knob.
    const auto at = [] (double tone, double f)
    {
        Fx::Params p = gainAt (0);
        p.tone = (float) tone;
        return gainToDb (sig::tone (steady (p, 0.3, 48000, f), f, 48000, 24000));
    };
    for (double f : { 82.0, 220.0, 600.0, 1500.0 })
    {
        const std::complex<double> s (0, f), low = 380.0 / (s + 380.0), high = s / (s + 950.0);
        CHECK_NEAR (at (50, f) - at (0, f), gainToDb (std::abs (0.5 * low + 0.5 * high) / std::abs (low)), 0.3);
        CHECK_NEAR (at (100, f) - at (0, f), gainToDb (std::abs (high) / std::abs (low)), 0.3);
    }
    CHECK (at (50, 80) - at (50, 600) > 2);
}

TEST (mix_and_level_laws)
{
    const auto in = bassLine (0.3);
    const double noon = sig::rmsDb (play ({}, in));
    CHECK_NEAR (sig::rmsDb (play (with (&Fx::Params::level, 100), in)) - noon, 12.0, 0.1);
    CHECK (gainToDb (sig::peak (play (with (&Fx::Params::level, 0), in))) < -120);

    // Mix at 0 is the untouched signal: flat, and only a few samples late.
    Fx::Params dry = with (&Fx::Params::mix, 0);
    for (double f : { 30.0, 100.0, 1000.0, 5000.0, 10000.0 })
        CHECK_NEAR (sig::gainAt (prepared (dry), f, 48000), 0.0, 0.2);

    // No hole between dry and wet: the fundamental never drops below the weaker of the two.
    double worst = 200;
    for (double f : { 41.2, 55.0, 100.0, 200.0 })
        for (double g : { 0.0, 6.0, 10.0 })
            for (double v : { 0.02, 0.1, 0.3, 1.0 })
            {
                const auto level = [&] (double mix) { Fx::Params p = gainAt (g); p.mix = (float) mix; return sig::toneDb (steady (p, v, 48000, f), f, 48000, 24000); };
                const double ends = std::min (level (0), level (100));
                for (double mix : { 25.0, 50.0, 75.0 })
                {
                    const double hole = level (mix) - ends;
                    worst = std::min (worst, hole);
                    CHECK_MSG (hole > -1.5, f << " Hz, Gain " << g << ", " << v << " V, Mix " << mix << ": " << hole);
                }
            }
    INFO ("deepest hole while mixing: " << worst << " dB");
}

TEST (loudness_is_sensible)
{
    const auto in = bassLine (0.3);
    const double ref = sig::rmsDb (in), change = sig::rmsDb (play ({}, in)) - ref;
    INFO ("default settings: " << change << " dB against the input; with 0.15 V " << sig::rmsDb (play ({}, bassLine (0.15))) - sig::rmsDb (bassLine (0.15))
          << " dB, with 1.2 V " << sig::rmsDb (play ({}, bassLine (1.2))) - sig::rmsDb (bassLine (1.2)) << " dB");
    CHECK_NEAR (change, 0.0, 3.0);
    double loudest = -200;
    for (float g : { 0.f, 50.f, 100.f })
        for (float t : { 0.f, 50.f, 100.f })
        {
            const auto y = play ({ g, 50, t, 100 }, in), hot = play ({ g, 100, t, 100 }, bassLine (1.3));
            loudest = std::max (loudest, sig::rmsDb (y) - ref);
            // Tone at 100 removes the lows, which is most of the energy of a bass but not of its loudness
            CHECK_MSG (sig::rmsDb (y) - ref < 6 && sig::rmsDb (y) - ref > (t > 50 ? -14 : -6), g << " " << t << ": " << sig::rmsDb (y) - ref);
            CHECK_MSG (sig::peak (hot) < 1.0, g << " " << t << ": peak " << sig::peak (hot));
        }
    INFO ("loudest corner with Level at noon: " << loudest << " dB");
}

TEST (low_e_keeps_its_fundamental)
{
    // Tone above noon thins the sound on purpose.
    double worst = 200;
    for (double g : { 0.0, 6.0, 10.0 })
        for (double t : { 0.0, 50.0 })
            for (double m : { 50.0, 100.0 })
                for (double v : { 0.05, 0.3, 1.0 })
                {
                    Fx::Params p = gainAt (g);
                    p.tone = (float) t;
                    p.mix = (float) m;
                    const auto level = [&] (double f) { return sig::toneDb (steady (p, v, 48000, f), f, 48000, 24000); };
                    worst = std::min (worst, level (41.2) - level (110));
                    CHECK_MSG (level (41.2) - level (110) > -3.0, g << " " << t << " " << m << " " << v << " V: " << level (41.2) - level (110));
                }
    INFO ("41 Hz against 110 Hz, worst setting: " << worst << " dB");
    const auto in = sig::pluck (41.2, 0.3 * kVolt, 2.0, 48000);
    CHECK (sig::toneDb (play ({}, in), 41.2, 48000) > sig::toneDb (in, 41.2, 48000) - 3);
}

TEST (aliasing_is_inaudible)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double f : { 98.3, 392.3 })
        {
            const auto a = alias (play (kHot, partials (f, 0.5, 1.5, sr), sr), f, sr);
            INFO (sr << " Hz, note " << f << ": total " << a.total << " dB, loudest line below 10 kHz " << a.line << " dB");
            CHECK (a.total < -60);
            CHECK (a.line < -75);
        }
}

TEST (same_sound_at_every_rate)
{
    for (double g : { 2.0, 8.0 })
    {
        const auto ref = steady (gainAt (g), 0.3);
        for (double sr : { 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        {
            const auto y = steady (gainAt (g), 0.3, sr);
            const auto half = (size_t) (sr / 2);
            CHECK_NEAR (sig::toneDb (y, 110, sr, half), sig::toneDb (ref, 110, 48000, 24000), 0.1);
            for (int h : { 2, 3, 5, 9 })
                CHECK_NEAR (harmonicDb (y, h, 110, sr, half), harmonicDb (ref, h, 110, 48000, 24000), 0.3);
        }
    }
}

TEST (every_knob_is_audible)
{
    const auto in = bassLine (0.3);
    for (auto k : kKnobs)
    {
        auto last = play (with (k.p, 0), in);
        double least = 200;
        for (int s = 1; s <= 4; ++s)
        {
            const auto now = play (with (k.p, k.max * s / 4), in);
            const double d = differenceDb (last, now);
            least = std::min (least, d);
            last = now;
        }
        INFO (k.name << ": least change for a quarter turn " << least << " dB");
        CHECK_MSG (least > -40, k.name << " " << least);
    }
}

TEST (knob_jumps_do_not_click)
{
    const double sr = 48000;
    const auto in = sig::sine (82.0, 0.1 * kVolt, 1.0, sr);
    const size_t jump = 24576;
    for (auto k : kKnobs)
        for (bool up : { true, false })
        {
            const auto a = with (k.p, up ? 0 : k.max), b = with (k.p, up ? k.max : 0);
            const auto ya = play (a, in), yb = play (b, in);
            auto y = in;
            auto& fx = prepared (a);
            for (size_t pos = 0; pos < y.size();)
            {
                if (pos == jump) fx.setParams (b);
                const int n = (int) std::min<size_t> (256, y.size() - pos);
                fx.process ({ { y.data() + pos, nullptr }, 1, n });
                pos += (size_t) n;
            }
            const double steady = std::max (treblePeak (ya, sr, jump, jump + 9600), treblePeak (yb, sr, jump, jump + 9600));
            const double level = std::max (sig::peak (ya, jump), sig::peak (yb, jump));
            const double extra = treblePeak (y, sr, jump, jump + 9600);
            CHECK_MSG (extra < 1.3 * steady + 0.001 * level, k.name << (up ? " up " : " down ") << gainToDb (extra / level) << " dB, steady " << gainToDb (steady / level));
        }

    // Moving knobs without a signal must stay silent.
    auto& fx = prepared ({});
    double top = 0;
    for (int i = 0; i < 200; ++i)
    {
        Buffer quiet (480, 0.0f);
        fx.setParams (with (kKnobs[(size_t) i % kKnobs.size()].p, i % 3 == 0 ? 0 : kKnobs[(size_t) i % kKnobs.size()].max));
        fx.process ({ { quiet.data(), nullptr }, 1, 480 });
        top = std::max (top, sig::peak (quiet));
    }
    CHECK_MSG (gainToDb (top) < -120, gainToDb (top));
}

TEST (block_size_does_not_matter)
{
    const auto in = bassLine (0.5);
    const auto ref = play ({}, in, 48000, { 512 });
    for (auto blocks : std::vector<std::vector<int>> { { 1 }, { 7, 64, 129, 3 }, { 8192 } })
        CHECK_MSG (differenceDb (play ({}, in, 48000, blocks), ref) < -120, blocks[0]);
}

TEST (channels_are_independent)
{
    const auto a = bassLine (0.3), b = sig::sine (150, 0.2 * kVolt, 2.4, 48000);
    auto l = a, r = b;
    sig::runStereo (prepared ({}), l, r, { 300, 64 });
    CHECK (differenceDb (l, play ({}, a)) < -120);
    CHECK (differenceDb (r, play ({}, b)) < -120);
}

TEST (reset_clears_the_past)
{
    const auto in = bassLine (0.3);
    auto& fx = prepared ({});
    auto x = in, y = in;
    sig::run (fx, x);
    fx.reset();
    sig::run (fx, y);
    CHECK (differenceDb (y, x) < -120);
}

TEST (bad_input_leaves_no_trace)
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const std::vector<std::pair<double, int>> setups { { 44100, 1 }, { 48000, 64 }, { 96000, 7 }, { 192000, 8192 } };
    for (auto [sr, block] : setups)
        for (int kind = 0; kind < 8; ++kind)
        {
            auto x = sig::noise (kind == 1 ? 1.0 : 0.05, 3.6, sr);
            const size_t loud = (size_t) (0.5 * sr);
            for (size_t i = 0; i < x.size(); ++i)
            {
                if (kind == 0 || i >= loud) x[i] = 0.0f;
                else if (kind == 2) x[i] = (i / 200) % 2 ? 16.0f : -16.0f;
                else if (kind == 3) x[i] = 1.0f;
                else if (kind == 4 && i == loud / 2) x[i] = nan;
                else if (kind == 5 && i == loud / 2) x[i] = -inf;
                else if (kind == 6) x[i] = 1e-40f;
                else if (kind == 7 && i > loud / 2) x[i] = i % 2 ? inf : nan;
            }
            const auto y = play (kHot, x, sr, { block });
            CHECK_MSG (sig::allFinite (y), "kind " << kind << " at " << sr);
            CHECK_MSG (sig::peak (y) < 10.0, "kind " << kind << " at " << sr << " peak " << sig::peak (y));
            const double rest = gainToDb (sig::peak (y, y.size() - (size_t) (0.1 * sr)));
            CHECK_MSG (rest < -120, "kind " << kind << " at " << sr << " rest " << rest);
        }

    // A single bad sample: soon after it, the output is what it would have been without it.
    const auto good = sig::sine (110, 0.3 * kVolt, 3.0, 48000);
    auto bad = good;
    bad[24000] = nan;
    bad[24001] = inf;
    CHECK (differenceDb (play ({}, bad), play ({}, good), 120000) < -80);
}

TEST (process_does_not_allocate)
{
    auto& fx = prepared ({});
    auto l = bassLine (0.3), r = l;
    const long before = allocations;
    for (size_t pos = 0, i = 0; pos + 512 <= l.size(); pos += 512, ++i)
    {
        fx.setParams (with (kKnobs[i % kKnobs.size()].p, (double) (i % 5) / 4 * kKnobs[i % kKnobs.size()].max));
        fx.process ({ { l.data() + pos, r.data() + pos }, 2, 512 });
        if (i == 50) fx.reset();
    }
    const long made = allocations - before; // CHECK itself allocates
    CHECK_MSG (made == 0, made);
}

TEST (cpu_load)
{
    // Stereo, 64-sample blocks, one second at a time. The best of several rounds counts, and the cases take turns, so
    // that other programs on the machine disturb the result as little as possible.
    struct Case { double sr; bool moving; double volts, best = 1e9; };
    std::vector<Case> cases { { 48000, false, 1.0 }, { 48000, true, 1.0 }, { 48000, false, 0.0 }, { 44100, false, 1.0 }, { 96000, false, 1.0 }, { 192000, false, 1.0 } };
    for (int round = 0; round < 10; ++round)
        for (auto& c : cases)
        {
            auto& fx = prepared (kHot, c.sr);
            auto l = sig::sine (98, c.volts * kVolt, 1.0, c.sr), r = sig::sine (110, c.volts * kVolt, 1.0, c.sr);
            const auto start = std::chrono::steady_clock::now();
            for (size_t pos = 0, i = 0; pos + 64 <= l.size(); pos += 64, ++i)
            {
                if (c.moving)
                {
                    auto p = kHot;
                    for (auto k : kKnobs) p.*k.p = (float) (k.max * (0.5 + 0.5 * std::sin ((double) i * 0.05)));
                    fx.setParams (p);
                }
                fx.process ({ { l.data() + pos, r.data() + pos }, 2, 64 });
            }
            c.best = std::min (c.best, 100 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
        }
    INFO ("stereo load at 48 kHz: " << cases[0].best << " %, all knobs moving " << cases[1].best << " %, silence " << cases[2].best << " %");
    INFO ("stereo load at 44.1 / 96 / 192 kHz: " << cases[3].best << " / " << cases[4].best << " / " << cases[5].best << " %");
    CHECK (cases[0].best < 6 && cases[1].best < 6);
    CHECK (cases[2].best < 1.2 * cases[0].best + 0.2); // no slow denormal numbers in the tail
}
