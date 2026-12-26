// SOURCES: Amp300.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Amp300.h"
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
using Fx = Amp300;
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
using namespace nyz::amp300;
const std::vector<Knob> kKnobs { { "Gain", &Fx::Params::gain, 10 }, { "Bass", &Fx::Params::bass, 10 }, { "Mid", &Fx::Params::mid, 10 },
                                 { "Treble", &Fx::Params::treble, 10 }, { "Master", &Fx::Params::master, 10 } };
const Fx::Params kHot { 10, 10, 10, 10, 10 };
constexpr double kInternal = 192000.0;

// The three stages of the head: cathode, grid stopper and load in ohm, coupling in farad, grid leak in ohm.
const Triode::Circuit kV1 { 1.5e3, 10e3, 1e6, 0.0, 1e6 }, kV2 { 3.3e3, 100e3, 220e3, 22e-9, 470e3 }, kV3 { 2.2e3, 100e3, 470e3, 22e-9, 470e3 };

/** Amplitudes of the first harmonics of one period. */
template <typename Curve>
std::array<double, 12> harmonics (Curve&& curve, double volts)
{
    std::array<double, 12> a {};
    const int n = 4096;
    std::vector<double> y ((size_t) n);
    for (int i = 0; i < n; ++i) y[(size_t) i] = curve (volts * std::sin (kTwoPi * i / n));
    for (int h = 0; h < 12; ++h)
    {
        std::complex<double> s = 0;
        for (int i = 0; i < n; ++i) s += y[(size_t) i] * std::polar (1.0, -kTwoPi * h * i / n);
        a[(size_t) h] = std::abs (s) * 2 / n;
    }
    return a;
}
double thdOf (const std::array<double, 12>& a)
{
    double s = 0;
    for (size_t h = 2; h < a.size(); ++h) s += a[h] * a[h];
    return std::sqrt (s) / a[1];
}

/** The fixed lift of the speaker load, in dB; the design's numbers for the head are given without it. */
double speakerDb (double f)
{
    const double g = std::sqrt (dbToGain (3.0));
    return design::peak (kInternal, 65, 1.0, 4.0).magnitudeDb (f, kInternal)
         + 10 * std::log10 ((1 + std::pow (f * g / 2500, 2)) / (1 + std::pow (f / (2500 * g), 2)));
}

Fx::Params head (double gain, double master = 5) { return { (float) gain, 5, 5, 5, (float) master }; }
Buffer steady (const Fx::Params& p, double volts, double freq = 100, double sr = 48000)
{
    return play (p, sig::sine (freq, volts * kVolt, 1.5, sr), sr);
}
double headThd (const Buffer& y, double f, double sr = 48000)
{
    double s = 0;
    for (int h = 2; h <= 30; ++h) s += std::pow (sig::tone (y, h * f, sr, y.size() * 2 / 3) / dbToGain (speakerDb (h * f)), 2);
    return std::sqrt (s) / (sig::tone (y, f, sr, y.size() * 2 / 3) / dbToGain (speakerDb (f)));
}
}

TEST (triode_stages_match_the_design)
{
    struct Row { double volts, thd, h2, h3; };
    struct Tube { const char* name; Triode::Circuit c; double gain, up, down; std::array<Row, 4> rows; };
    const Tube tubes[] {
        { "V1", kV1, 31.3, 89, 195, { { { 0.5, 0.38, -48, -74 }, { 1, 0.80, -42, -62 }, { 2, 1.92, -35, -48 }, { 4, 9.2, -26, -22 } } } },
        { "V2", kV2, 14.8, 42, 221, { { { 0.5, 0.38, -48, -74 }, { 1, 0.80, -42, -62 }, { 2, 1.91, -35, -48 }, { 4, 9.9, -21, -28 } } } },
        { "V3", kV3, 23.0, 66, 210, { { { 0.5, 0.39, -48, -74 }, { 1, 0.80, -42, -62 }, { 2, 1.93, -35, -48 }, { 4, 9.8, -21, -27 } } } } };
    for (auto& t : tubes)
    {
        Triode v;
        v.build (t.c);
        const auto curve = [&] (double x) { return v.curve (x); };
        const double gain = harmonics (curve, 0.1)[1] / 0.1;
        INFO (t.name << ": gain " << gain << ", swing +" << v.curve (-20) << " / " << v.curve (60) << " V");
        CHECK (v.curve (0.1) < 0 && std::abs (v.curve (0)) < 1e-9);
        CHECK_NEAR (gain, t.gain, 0.05 * t.gain);
        CHECK_NEAR (v.curve (-20), t.up, 0.05 * t.up);
        // V2 and V3 reach the end of their swing only beyond 150 V of drive; the stage before them delivers 89 V at most
        CHECK (v.curve (60) < -150 && v.curve (60) > -1.05 * t.down);
        if (t.c.coupling == 0.0) CHECK_NEAR (v.curve (60), -t.down, 0.05 * t.down);
        for (auto r : t.rows)
        {
            const auto a = harmonics (curve, r.volts);
            const double thd = 100 * thdOf (a), h2 = gainToDb (a[2] / a[1]), h3 = gainToDb (a[3] / a[1]);
            INFO ("  " << r.volts << " V: THD " << thd << " % (" << r.thd << "), H2 " << h2 << " (" << r.h2 << "), H3 " << h3 << " (" << r.h3 << ")");
            CHECK_NEAR (thd, r.thd, 0.15 * r.thd);
            CHECK_NEAR (h2, r.h2, 2.0);
            CHECK_NEAR (h3, r.h3, 2.0);
        }
        // far outside the table the curve stays where it ended
        CHECK (v.curve (-500) == v.curve (-20) && v.curve (500) == v.curve (400));
    }
}

TEST (bias_shift_recovers_quickly)
{
    // 8 V for 0.3 s, then 0.25 V: the gain must be back within 1 dB after 15 ms. 40 V, the most a stage can get from
    // the one before it, is printed for information.
    for (auto c : { kV2, kV3 })
        for (double volts : { 8.0, 40.0 })
        {
            Triode v;
            v.build (c);
            v.prepare (kInternal);
            Triode::State s;
            v.reset (s);
            const double f = 500;
            const int period = (int) (kInternal / f), burst = (int) (0.3 * kInternal);
            std::vector<double> gains;
            double shift = 0;
            std::complex<double> acc = 0;
            for (int i = 0; i < burst + period * 100; ++i)
            {
                const double x = (i < burst ? volts : 0.25) * std::sin (kTwoPi * f * i / kInternal);
                const double y = v.process (s, x);
                if (i < burst) { shift = s.shift; continue; }
                acc += y * std::polar (1.0, -kTwoPi * f * i / kInternal);
                if ((i - burst) % period == period - 1) { gains.push_back (gainToDb (std::abs (acc))); acc = 0; }
            }
            const auto at = [&] (double ms) { return gains[(size_t) (ms / 2)] - gains.back(); };
            INFO ((c.cathode == kV2.cathode ? "V2, " : "V3, ") << volts << " V: shift " << shift << " V; gain after 0 / 14 / 40 / 80 ms: " << at (0) << " / " << at (14) << " / " << at (40) << " / " << at (80) << " dB");
            if (volts < 10) CHECK (std::abs (at (14)) < 1);
            CHECK (std::abs (at (80)) < 1);
        }
}

TEST (tone_stack_matches_the_network)
{
    const double hz[] { 41, 82, 200, 500, 1200, 3000, 5000, 8000 };
    const auto response = [] (double bass, double treble, double f)
    {
        const auto m = ToneStack::solve (kInternal, bass, treble);
        ToneStack::State s;
        std::complex<double> acc = 0;
        const int period = (int) std::lround (kInternal / f), warm = period * std::max (3, (int) (0.1 * f)), n = period * 4;
        const double w = kTwoPi / period;
        for (int i = 0; i < warm + n; ++i)
        {
            const double y = ToneStack::process (m, s, std::sin (w * i));
            if (i >= warm) acc += y * std::polar (1.0, -w * i);
        }
        return gainToDb (std::abs (acc) * 2 / n);
    };
    struct Row { const char* name; double bass, treble; bool relative; std::array<double, 8> db; };
    const Row rows[] { { "noon", 0.5, 0.5, false, { -19.6, -19.5, -19.2, -19.2, -19.6, -19.6, -19.6, -19.6 } },
                       { "Bass 10", 1, 0.5, true, { 13.3, 11.4, 6.3, 0.6, -0.6, -0.2, -0.1, 0 } },
                       { "Bass 0", 0, 0.5, true, { -12.9, -11.0, -7.2, -3.5, -1.0, -0.2, -0.1, 0 } },
                       { "Treble 10", 0.5, 1, true, { -0.4, -0.3, 1.3, 2.5, 4.0, 10.4, 13.9, 16.4 } },
                       { "Treble 0", 0.5, 0, true, { 0.1, 0.4, 0.8, -0.3, -3.9, -10.4, -14.6, -18.6 } } };
    for (auto& r : rows)
        for (size_t i = 0; i < 8; ++i)
        {
            const double y = response (r.bass, r.treble, hz[i]) - (r.relative ? response (0.5, 0.5, hz[i]) : 0.0);
            CHECK_MSG (std::abs (y - r.db[i]) <= 0.5, r.name << " at " << hz[i] << " Hz: " << y << ", expected " << r.db[i]);
        }
}

TEST (tone_stack_stays_stable_under_fast_knobs)
{
    ToneStack::State s;
    const auto x = sig::noise (1.0, 5.0, 48000);
    auto from = ToneStack::solve (kInternal, 0, 0), now = from, inc = now;
    double top = 0;
    std::uint32_t seed = 7;
    const auto next = [&] { seed = seed * 1664525u + 1013904223u; return (double) (seed >> 31); };
    for (size_t i = 0; i < x.size(); ++i)
    {
        if (i % 128 == 0)
        {
            const auto goal = ToneStack::solve (kInternal, next(), next());
            for (size_t r = 0; r < 5; ++r) for (size_t c = 0; c < 5; ++c) inc[r][c] = (goal[r][c] - now[r][c]) / 128;
        }
        for (size_t r = 0; r < 5; ++r) for (size_t c = 0; c < 5; ++c) now[r][c] += inc[r][c];
        top = std::max (top, std::abs (ToneStack::process (now, s, x[i])));
    }
    CHECK_MSG (top < 1.5, top);
}

TEST (power_stage_matches_the_design)
{
    PowerStage p;
    p.build();
    struct Row { double x, watts, thd; };
    for (auto r : { Row { 20, 90, 1.4 }, { 30, 214, 1.6 }, { 40, 373, 1.7 }, { 50, 473, 9.1 } })
    {
        const auto curve = [&] (double x) { return p.voltage (x, 0); };
        const auto a = harmonics (curve, r.x);
        double square = 0;
        for (int i = 0; i < 1024; ++i) square += std::pow (curve (r.x * std::sin (kTwoPi * i / 1024)), 2) / 1024;
        const double watts = square / PowerStage::kHalfLoad, thd = 100 * thdOf (a);
        INFO (r.x << " V: " << watts << " W (" << r.watts << "), THD " << thd << " % (" << r.thd << "), H2 " << gainToDb (a[2] / a[1]) << " dB");
        CHECK_NEAR (watts, r.watts, 0.1 * r.watts);
        CHECK_NEAR (thd, r.thd, 0.1 * r.thd + 0.15);
        CHECK (gainToDb (a[2] / a[1]) < -60);
    }
    INFO ("idle current " << 1000 * p.idleCurrent() << " mA");
    CHECK_NEAR (p.idleCurrent(), 0.18, 0.018);
    CHECK_NEAR (p.voltage (0.01, 0) / 0.01, 14.24 * (1 - 0.0), 0.05 * 14.24);
    for (int k = 0; k < 4; ++k)
        CHECK (p.voltage (300, k) == p.voltage (120, k) && std::abs (p.voltage (-300, k) + p.voltage (300, k)) < 1e-9 && p.voltage (0, k) == 0);
}

TEST (supply_sags_and_recovers)
{
    PowerStage p;
    p.build();
    p.prepare (kInternal);
    PowerStage::State s;
    p.reset (s);
    const auto run = [&] (double volts, double hz, double ms, double& watts)
    {
        const int n = (int) (ms * kInternal / 1000);
        watts = 0;
        for (int i = 0; i < n; ++i) watts += std::pow (p.process (s, volts * std::sin (kTwoPi * hz * i / kInternal)), 2) / PowerStage::kHalfLoad / n;
        return 100 * s.supply / PowerStage::kSupply;
    };
    double w;
    CHECK_NEAR (run (0, 60, 200, w), 100, 0.1);
    // a hard step at 60 Hz
    const double a = run (70, 60, 10, w), b = run (70, 60, 10, w), c = run (70, 60, 20, w), d = run (70, 60, 40, w);
    INFO ("supply 10 / 20 / 40 / 80 ms after the step: " << a << " / " << b << " / " << c << " / " << d << " %");
    CHECK_NEAR (a, 93, 3); CHECK_NEAR (b, 88, 3); CHECK_NEAR (c, 84, 3); CHECK_NEAR (d, 81, 3);
    const double e = run (0.5, 60, 20, w), f = run (0.5, 60, 20, w), g = run (0.5, 60, 40, w);
    INFO ("supply 20 / 40 / 80 ms after the end: " << e << " / " << f << " / " << g << " %");
    CHECK_NEAR (e, 89, 3); CHECK_NEAR (f, 95, 3); CHECK_NEAR (g, 98, 3);
    run (60, 100, 500, w);
    const double k = run (60, 100, 500, w);
    INFO ("continuous overdrive: " << w << " W, supply " << k << " %");
    CHECK_NEAR (w, 347, 35);
    CHECK_NEAR (k, 80, 2);
}

TEST (transformer_saturates_only_low_and_loud)
{
    struct Row { double level, hz, loss, thd; };
    for (auto r : { Row { 0.5, 20, -0.9, 2.5 }, { 0.5, 31, -0.4, 0.18 }, { 0.5, 41, -0.2, 0.03 }, { 0.5, 55, -0.1, 0 },
                    { 1.0, 20, -3.1, 26 }, { 1.0, 31, -0.8, 8.2 }, { 1.0, 41, -0.25, 1.7 }, { 1.0, 55, -0.1, 0.24 }, { 1.0, 82, 0, 0.02 } })
    {
        Transformer t;
        t.prepare (kInternal);
        Transformer::State s;
        Buffer y ((size_t) (2 * kInternal));
        for (size_t i = 0; i < y.size(); ++i) y[i] = (float) t.process (s, r.level * std::sin (kTwoPi * r.hz * (double) i / kInternal));
        const double loss = gainToDb (sig::tone (y, r.hz, kInternal, y.size() / 2) / r.level), thd = 100 * sig::thd (y, r.hz, kInternal, y.size() / 2, 9);
        INFO (r.level << " of clip at " << r.hz << " Hz: " << loss << " dB (" << r.loss << "), THD " << thd << " % (" << r.thd << ")");
        CHECK_NEAR (loss, r.loss, 0.15 + 0.05 * std::abs (r.loss));
        CHECK_NEAR (thd, r.thd, 0.2 * r.thd + 0.02);
    }
    // a constant input must die out, not build up
    Transformer t;
    t.prepare (kInternal);
    Transformer::State s;
    double y = 0;
    for (int i = 0; i < (int) kInternal; ++i) y = t.process (s, 1.0);
    CHECK_NEAR (y, 0, 1e-6);
}

TEST (head_distortion_matches_the_design)
{
    struct Row { double volts; std::array<double, 4> thd; };
    for (auto& r : { Row { 0.1, { 0.09, 0.43, 2.1, 14 } }, Row { 0.25, { 0.30, 2.0, 14, 34 } }, Row { 0.5, { 1.0, 5.9, 31, 44 } }, Row { 1.0, { 2.7, 25, 41, 50 } } })
        for (size_t i = 0; i < 4; ++i)
        {
            const double gain = 2.5 * (double) (i + 1), thd = 100 * headThd (steady (head (gain), r.volts), 100);
            INFO (r.volts << " V, Gain " << gain << ": THD " << thd << " % (" << r.thd[i] << ")");
            CHECK_NEAR (thd, r.thd[i], 0.25 * r.thd[i] + 0.1);
        }
    // distortion made in the preamp does not depend on Master
    const double quiet = headThd (steady (head (7.5, 1), 0.25), 100), quieter = headThd (steady (head (7.5, 0.5), 0.25), 100);
    INFO ("Gain 7.5, 0.25 V, Master 1 and 0.5: THD " << 100 * quiet << " and " << 100 * quieter << " %");
    CHECK_NEAR (quiet, quieter, 0.1 * quiet);
}

TEST (head_response_matches_the_design)
{
    const auto at = [] (const Fx::Params& p, double f) { return sig::gainAt (prepared (p), f, 48000, 0.02 * kVolt) - speakerDb (f); };
    const double mid = at (head (5), 500);
    for (auto [f, db] : std::vector<std::pair<double, double>> { { 41, -1.4 }, { 82, -0.5 }, { 5000, -0.8 }, { 8000, -1.4 }, { 12000, -2.6 } })
        CHECK_NEAR (at (head (5), f) - mid, db, 1.0);
    auto p = head (5);
    p.mid = 10;
    CHECK_NEAR (at (p, 500) - mid, 9.3, 1.0);
    p.mid = 0;
    CHECK_NEAR (at (p, 500) - mid, -12.8, 1.0);
}

TEST (polarity_is_kept)
{
    const auto x = sig::sine (500, 0.05 * kVolt, 0.5, 48000), y = play ({}, x);
    std::complex<double> a = 0, b = 0;
    for (size_t i = 12000; i < x.size(); ++i)
    {
        const auto e = std::polar (1.0, -kTwoPi * 500 * (double) i / 48000);
        a += e * (double) x[i];
        b += e * (double) y[i];
    }
    INFO ("phase at 500 Hz " << std::arg (b / a) * 180 / kPi << " degrees");
    CHECK (std::abs (std::arg (b / a)) < kPi / 3);
}

TEST (slap_does_not_choke_the_note)
{
    // 4 V peak for 0.2 s, then a normal 0.1 V tone; its level is read above 300 Hz, without the settling lows.
    for (double gain : { 4.0, 8.0 })
    {
        auto x = sig::sine (1000, 0.1 * kVolt, 1.2, 48000);
        for (size_t i = 0; i < 9600; ++i) x[i] *= 40;
        auto y = play (head (gain), x);
        const auto hp = design::highPass (48000, 300);
        BiquadState s1, s2;
        for (auto& v : y) v = (float) s2.process (hp, s1.process (hp, v));
        const auto level = [&] (double ms) { const size_t i = 9600 + (size_t) (ms * 48); return sig::rmsDb (y, i, i + 192) - sig::rmsDb (y, 52800); };
        INFO ("Gain " << gain << ": level 5 / 20 / 50 / 100 ms after the slap against settled: " << level (5) << " / " << level (20) << " / " << level (50) << " / " << level (100) << " dB");
        CHECK (level (gain < 5 ? 20 : 50) > -3); // at high gain the grids stay charged a little longer, like in a real one
        CHECK (std::abs (level (100)) < 1);
    }
}

TEST (loudness_is_sensible)
{
    const auto in = bassLine (0.3);
    const double ref = sig::rmsDb (in), change = sig::rmsDb (play ({}, in)) - ref;
    INFO ("default settings: " << change << " dB against the input; with 0.15 V " << sig::rmsDb (play ({}, bassLine (0.15))) - sig::rmsDb (bassLine (0.15))
          << " dB, with 1.2 V " << sig::rmsDb (play ({}, bassLine (1.2))) - sig::rmsDb (bassLine (1.2)) << " dB");
    CHECK_NEAR (change, 0.0, 3.0);
    double loudest = -200;
    for (float g : { 2.f, 5.f, 10.f })
        for (float b : { 0.f, 5.f, 10.f })
            for (float t : { 0.f, 5.f, 10.f })
                for (float m : { 5.f, 10.f })
                {
                    const double up = sig::rmsDb (play ({ g, b, 5, t, m }, in)) - ref, top = sig::peak (play ({ g, b, 10, t, m }, bassLine (1.3)));
                    loudest = std::max (loudest, up);
                    CHECK_MSG (up < 15, g << " " << b << " " << t << " " << m << ": " << up);
                    CHECK_MSG (top < 1.0, g << " " << b << " " << t << " " << m << ": peak " << top);
                }
    INFO ("loudest setting: " << loudest << " dB against the input");
    CHECK (sig::peak (play (head (0), in)) < 1e-6);
    CHECK (sig::peak (play (head (5, 0), in)) < 1e-6);
}

TEST (low_e_keeps_its_fundamental)
{
    double worst = 200;
    for (float g : { 2.f, 5.f, 10.f })
        for (float t : { 0.f, 5.f, 10.f })
            for (float mid : { 0.f, 5.f, 10.f })
                for (float m : { 2.f, 5.f, 10.f })
                {
                    const Fx::Params p { g, 5, mid, t, m };
                    const double d = sig::toneDb (steady (p, 0.3, 41.2), 41.2, 48000, 48000) - sig::toneDb (steady (p, 0.3, 110), 110, 48000, 48000);
                    worst = std::min (worst, d);
                    CHECK_MSG (d > -3.0, g << " " << mid << " " << t << " " << m << ": " << d);
                }
    INFO ("41 Hz against 110 Hz, worst setting: " << worst << " dB");
    const auto in = sig::pluck (41.2, 0.3 * kVolt, 2.0, 48000);
    CHECK (sig::toneDb (play ({}, in), 41.2, 48000) > sig::toneDb (in, 41.2, 48000) - 3);
}

TEST (glow_follows_the_load)
{
    const auto level = [] (const Fx::Params& p, double volts)
    {
        auto x = sig::sine (82, volts * kVolt, 1.5, 48000);
        auto& fx = prepared (p);
        sig::run (fx, x);
        return (double) fx.glow();
    };
    const double none = level ({}, 0), normal = level ({}, 0.3), hard = level ({}, 1.2), moreGain = level (head (8), 0.3), full = level (kHot, 1.2);
    INFO ("glow: silence " << none << ", 0.3 V " << normal << ", 1.2 V " << hard << ", Gain 8 " << moreGain << ", flat out " << full);
    CHECK (none < 0.01);
    CHECK (normal > 0.1 && normal < 0.8);
    CHECK (hard > normal + 0.1 && moreGain > normal + 0.1);
    CHECK (full > 0.9 && full <= 1.0);

    // smooth: no visible jump between two pictures (60 per second), and dark again a while after the last note
    auto& fx = prepared (kHot);
    auto x = sig::sine (41.2, 0.5 * kVolt, 1.0, 48000);
    x.resize (48000 * 4, 0.0f);
    double last = 0, jump = 0;
    for (size_t pos = 0; pos + 800 <= x.size(); pos += 800)
    {
        fx.process ({ { x.data() + pos, nullptr }, 1, 800 });
        jump = std::max (jump, std::abs (fx.glow() - last));
        last = fx.glow();
    }
    INFO ("largest step between pictures " << jump << ", 3 s after the note " << last);
    CHECK (jump < 0.4 && last < 0.02);
}

TEST (aliasing_is_inaudible)
{
    // First the setting the design calls the worst: Gain 10, 1 V, tone controls at noon. Then the real worst, with Treble
    // and Master at 10 as well: the third stage and the power stage then clip a square wave again, which is a fuzz, and
    // the limits are close to those of the fuzz.
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double f : { 98.3, 392.3 })
        {
            const auto x = partials (f, 1.0, 1.7, sr);
            const auto a = alias (play (head (10), x, sr), f, sr), b = alias (play (kHot, x, sr), f, sr), c = alias (play ({ 10, 5, 5, 10, 10 }, x, sr), f, sr);
            INFO (sr << " Hz, note " << f << ", total / loudest line below 10 kHz: Gain 10 " << a.total << " / " << a.line << " dB, all at 10 "
                     << b.total << " / " << b.line << " dB, Gain Treble Master 10 " << c.total << " / " << c.line << " dB");
            CHECK (a.total < -65 && a.line < -75);
            CHECK (b.total < -57 && b.line < -72);
            CHECK (c.total < -57 && c.line < -72);
        }
}

TEST (same_sound_at_every_rate)
{
    for (double g : { 4.0, 8.0 })
    {
        const auto ref = steady (head (g), 0.3, 110);
        for (double sr : { 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        {
            const auto y = steady (head (g), 0.3, 110, sr);
            CHECK_NEAR (sig::toneDb (y, 110, sr, y.size() * 2 / 3), sig::toneDb (ref, 110, 48000, ref.size() * 2 / 3), 0.1);
            for (int h : { 2, 3, 5 })
                CHECK_NEAR (harmonicDb (y, h, 110, sr, y.size() * 2 / 3), harmonicDb (ref, h, 110, 48000, ref.size() * 2 / 3), 0.3);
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
