// SOURCES: AmpSplit.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/AmpSplit.h"
#include <chrono>
#include <cstdlib>
#include <new>
using namespace nyz;
using P = AmpSplit::Params;
using sig::Buffer;

static std::atomic<long long> allocations { 0 };
void* operator new (std::size_t n)
{
    ++allocations;
    if (void* p = std::malloc (n > 0 ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
constexpr double kV = 1.0 / 4.467; // one volt at the jack as a sample value
enum Band { low, mid, high };

P with (const std::function<void (P&)>& f) { P p; f (p); return p; }

/** One band alone at 0 dB. */
P only (Band b, P p = {})
{
    p.lowOn = b == low; p.midOn = b == mid; p.highOn = b == high;
    p.lowLevel = p.midLevel = p.highLevel = 0;
    return p;
}

/** One prepared amp per sample rate, shared by the tests to save time; reset() must make it as good as new. */
AmpSplit& ampFor (double sr)
{
    static std::vector<std::pair<double, std::unique_ptr<AmpSplit>>> amps;
    for (auto& a : amps)
        if (a.first == sr)
        {
            a.second->reset();
            return *a.second;
        }
    amps.emplace_back (sr, std::make_unique<AmpSplit>());
    amps.back().second->prepare ({ sr, 8192 });
    return *amps.back().second;
}

double lastReduction = 0; // meter of the compressor at the end of the last render

Buffer render (const P& p, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    auto& a = ampFor (sr);
    a.setParams (p);
    sig::run (a, x, blocks);
    lastReduction = a.gainReductionDb();
    return x;
}

/** Filters around the crossover. The design gives the numbers of the bands without them. */
std::complex<double> highTop (double freq) { return 1.0 / std::complex<double> (1.0, freq / 9000.0); }
std::complex<double> dcFilter (double freq, double corner) { return 1.0 - 1.0 / std::complex<double> (1.0, freq / corner); }

using Spectrum = std::vector<std::complex<float>>;
constexpr int kFft = 1 << 15;

/** Small-signal frequency response: an impulse of 2 mV stays in the linear part of the curves, below the threshold. */
Spectrum response (const P& p, double sr = 48000)
{
    Buffer x ((size_t) kFft, 0.0f);
    x[0] = (float) (0.002 * kV);
    x = render (p, x, sr);
    for (auto& v : x)
        v = (float) (v / (0.002 * kV));
    RealFft fft (kFft);
    Spectrum s ((size_t) fft.numBins());
    fft.forward (x.data(), s.data());
    return s;
}
std::complex<double> at (const Spectrum& s, double freq, double sr = 48000) { return std::complex<double> (s[(size_t) std::lround (freq * kFft / sr)]); }
double dbAt (const Spectrum& s, double freq, double sr = 48000) { return gainToDb (std::abs (at (s, freq, sr))); }
double binFreq (double freq, double sr = 48000) { return std::round (freq * kFft / sr) * sr / kFft; }

Buffer note (double freq, double seconds, double sr = 48000)
{
    auto x = sig::pluck (freq, 0.1, seconds, sr);
    const double g = 0.3 * kV / sig::peak (x); // 0.3 V peak, the design level
    for (auto& v : x)
        v = (float) (v * g);
    return x;
}

struct Alias { double total, loudest; };

/** 12 partials, periodic in the FFT, everything off the harmonic grid is alias. */
Alias aliasOf (const P& p, double freq, double sr = 48000)
{
    const int k = (int) (freq * kFft / sr) | 1;
    Buffer x ((size_t) (2 * kFft), 0.0f);
    for (int h = 1; h <= 12; ++h)
        for (size_t i = 0; i < x.size(); ++i)
            x[i] += (float) (1.0 / h * std::sin (kTwoPi * ((double) k * h * (double) (i % kFft) / kFft) + h * h));
    const double g = 0.5 * kV / sig::peak (x);
    for (auto& v : x)
        v = (float) (v * g);
    x = render (p, x, sr);

    RealFft fft (kFft);
    Spectrum s ((size_t) fft.numBins());
    fft.forward (x.data() + kFft, s.data());
    double signal = 0, alias = 0, loudest = 0;
    for (int b = 1; b < (int) s.size(); ++b)
    {
        const double f = b * sr / kFft, e = std::norm (std::complex<double> (s[(size_t) b]));
        if (f < 20 || f > 20000)
            continue;
        if (b % k == 0) signal += e;
        else { alias += e; if (f < 10000) loudest = std::max (loudest, e); }
    }
    return { 10 * std::log10 (alias / signal), 10 * std::log10 (loudest / signal) };
}

double differenceDb (const Buffer& a, const Buffer& b, size_t from = 0)
{
    Buffer d (a.size());
    for (size_t i = 0; i < a.size(); ++i)
        d[i] = a[i] - b[i];
    return gainToDb (sig::rms (d, from) / std::max (sig::rms (a, from), sig::rms (b, from)));
}

struct Change { const char* name; std::function<void (P&)> from, to; };
std::vector<Change> allControls()
{
    return {
        { "low on", [] (P&) {}, [] (P& p) { p.lowOn = false; } },
        { "comp", [] (P& p) { p.comp = 0; }, [] (P& p) { p.comp = 100; } },
        { "low pass", [] (P& p) { p.lowPass = 70; }, [] (P& p) { p.lowPass = 400; } },
        { "low level", [] (P& p) { p.lowLevel = -24; }, [] (P& p) { p.lowLevel = 12; } },
        { "mid on", [] (P&) {}, [] (P& p) { p.midOn = false; } },
        { "mid drive", [] (P& p) { p.midDrive = 0; }, [] (P& p) { p.midDrive = 100; } },
        { "mid level", [] (P& p) { p.midLevel = -24; }, [] (P& p) { p.midLevel = 12; } },
        { "high on", [] (P&) {}, [] (P& p) { p.highOn = false; } },
        { "high drive", [] (P& p) { p.highDrive = 0; }, [] (P& p) { p.highDrive = 100; } },
        { "high pass", [] (P& p) { p.highPass = 100; }, [] (P& p) { p.highPass = 2000; } },
        { "high level", [] (P& p) { p.highLevel = -24; }, [] (P& p) { p.highLevel = 12; } },
    };
}
} // namespace

// ----------------------------------------------------------------------------------------------------- band filters

TEST (bands_never_cancel)
{
    // 63 handle positions x 27 level combinations, dip of the sum below the loudest band, 60 Hz..4 kHz.
    double worst = 0;
    P at0; at0.comp = 0; at0.midDrive = at0.highDrive = 0;
    for (float lp : { 70.0f, 100.0f, 140.0f, 200.0f, 260.0f, 330.0f, 400.0f })
        for (float hp : { 100.0f, 150.0f, 250.0f, 400.0f, 600.0f, 800.0f, 1100.0f, 1500.0f, 2000.0f })
        {
            P p = at0; p.lowPass = lp; p.highPass = hp;
            std::array<Spectrum, 3> s;
            std::array<double, 3> peak {};
            for (int b = 0; b < 3; ++b)
            {
                s[(size_t) b] = response (only ((Band) b, p));
                for (double f = 30; f < 8000; f *= 1.05)
                    peak[(size_t) b] = std::max (peak[(size_t) b], std::abs (at (s[(size_t) b], f)));
            }
            for (double f = 60; f <= 4000; f *= 1.06)
                for (int combo = 0; combo < 27; ++combo)
                {
                    std::complex<double> sum = 0;
                    double loudest = 0;
                    for (int b = 0, c = combo; b < 3; ++b, c /= 3)
                    {
                        const auto v = at (s[(size_t) b], f) / peak[(size_t) b] * dbToGain (6.0 * (c % 3 - 1));
                        sum += v;
                        loudest = std::max (loudest, std::abs (v));
                    }
                    worst = std::min (worst, gainToDb (std::abs (sum) / loudest));
                }
        }
    INFO ("deepest dip " << worst << " dB (design: 0.2 dB)");
    CHECK (worst >= -0.2);
}

TEST (sum_at_default_handles_is_flat)
{
    // Design: +0.4..+1.8 dB from 40 Hz to 4 kHz with equal band levels. That is the crossover alone, so the
    // filters around it are taken out: DC filters (0.17 dB at 40 Hz) and the 9 kHz low-pass of the high band (0.8 dB at 4 kHz).
    P p; p.lowLevel = p.midLevel = p.highLevel = 0; p.comp = 0; p.midDrive = p.highDrive = 0;
    std::array<Spectrum, 3> s;
    std::array<double, 3> gain {};
    for (int b = 0; b < 3; ++b)
    {
        const double f[] { 40, 400, 4000 };
        const auto r = AmpSplit::response (binFreq (f[b]), p);
        const float linear[] { r.low, r.mid, r.high };
        s[(size_t) b] = response (only ((Band) b, p));
        gain[(size_t) b] = dbToGain (linear[b]) / std::abs (at (s[(size_t) b], f[b])); // takes out the small-signal gain of the drive
    }
    double lo = 99, hi = -99;
    for (double f = 40; f <= 4000; f *= 1.03)
    {
        const auto lows = gain[0] * at (s[0], f), mids = gain[1] * at (s[1], f), highs = gain[2] * at (s[2], f);
        CHECK_NEAR (gainToDb (std::abs (lows + mids + highs)), AmpSplit::response (binFreq (f), p).sum, 0.1);
        const double g = binFreq (f);
        const double d = gainToDb (std::abs ((lows + (mids + highs / highTop (g)) / dcFilter (g, 20)) / dcFilter (g, 5)));
        lo = std::min (lo, d); hi = std::max (hi, d);
    }
    INFO ("sum of the crossover " << lo << " .. " << hi << " dB, at 4 kHz with the low-pass " << AmpSplit::response (4000, p).sum << " dB");
    CHECK (lo > 0.3); CHECK (hi < 1.9);
}

TEST (graph_matches_the_sound)
{
    for (auto [lp, hp] : { std::pair { 200.0f, 800.0f }, { 70.0f, 100.0f }, { 400.0f, 2000.0f } })
        for (double sr : { 44100.0, 48000.0, 192000.0 })
        {
            P p; p.lowPass = lp; p.highPass = hp; p.comp = 0; p.midDrive = p.highDrive = 0;
            for (int b = 0; b < 3; ++b)
            {
                const auto q = only ((Band) b, p);
                const auto s = response (q, sr);
                auto graph = [&] (double f) { const auto r = AmpSplit::response (binFreq (f, sr), q); const float v[] { r.low, r.mid, r.high }; return (double) v[b]; };
                const double ref = b == low ? 40 : b == mid ? 400 : 4000, offset = b == low ? 0 : dbAt (s, ref, sr) - graph (ref);
                for (double f : { 40.0, 80.0, 150.0, 300.0, 500.0, 900.0, 1700.0, 3000.0, 6000.0, 12000.0 })
                    if (graph (f) > -40)
                        CHECK_MSG (std::abs (dbAt (s, f, sr) - offset - graph (f)) < 0.35, "band " << b << " at " << f << " Hz, rate " << sr << ": " << dbAt (s, f, sr) - offset << " graph " << graph (f));
            }
        }
    // levels and switches move the curves
    P p; const auto a = AmpSplit::response (400, p);
    p.midLevel += 5; CHECK_NEAR (AmpSplit::response (400, p).mid - a.mid, 5, 0.01);
    p.midOn = false; const auto off = AmpSplit::response (400, p);
    CHECK_NEAR (off.mid, -120, 0.01); CHECK (off.sum < a.sum);
    p.lowOn = p.highOn = false; CHECK_NEAR (AmpSplit::response (400, p).sum, -120, 0.01);
    CHECK_NEAR (AmpSplit::response (400, only (mid)).mid, 0, 0.05); // design: unity at 400 Hz
}

TEST (mid_band_edges_follow_design)
{
    // -3 dB at 209 and 765 Hz
    const P p = only (mid);
    const auto s = response (p);
    double top = -200;
    for (double f = 200; f < 800; f += 5) top = std::max (top, dbAt (s, f));
    CHECK_NEAR (dbAt (s, 209) - top, -3, 0.3);
    CHECK_NEAR (dbAt (s, 765) - top, -3, 0.3);
}

// ------------------------------------------------------------------------------------------------------- compressor

TEST (compressor_static_curve)
{
    // Threshold -20 dBFS at Compression 0, no make-up there. Design: -30 / -20 / -10 / 0 dB in, -30 / -20.56 / -17.5 / -15 out.
    // That holds for a constant level. On a sine the 3 ms attack does not quite reach the crest: the balance of
    // attack and release leaves the reduction 0.15 to 0.2 dB short, at every frequency. The offset below is that.
    P p = only (low); p.comp = 0; p.lowPass = 400;
    const double in[] { -30, -20, -10, 0 }, want[] { -30, -20.56, -17.5, -15 };
    for (int i = 0; i < 4; ++i)
    {
        const auto x = sig::sine (55, dbToGain (in[i]), 2.0, 48000);
        const auto y = render (p, x);
        const double out = sig::toneDb (y, 55, 48000, y.size() / 2);
        INFO (in[i] << " dB in, " << out << " dB out, design " << want[i] << ", meter " << lastReduction);
        CHECK_NEAR (out, want[i] + (in[i] > -15 ? 0.17 : 0.0), 0.1);
    }
}

TEST (compressor_ratio_threshold_and_meter)
{
    P p = only (low); p.comp = 100; p.lowPass = 400;
    auto reduction = [&] (double db) { auto x = sig::sine (55, dbToGain (db), 1.5, 48000); auto& a = ampFor (48000); a.setParams (p); sig::run (a, x); return (double) a.gainReductionDb(); };
    CHECK_NEAR (reduction (-23.5), 19.9, 0.5);                       // design: about 20 dB at the design level
    CHECK_NEAR (reduction (-20) - reduction (-30), 7.5, 0.1);        // 4:1
    CHECK_NEAR (reduction (-70), 0, 1e-6);
    p.lowOn = false; CHECK_NEAR (reduction (-10), 0, 1e-6);          // nothing to show when the band is off
}

TEST (compressor_attack_and_release)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
    {
        P p = only (low); p.comp = 50; p.lowPass = 400;
        AmpSplit a; a.prepare ({ sr, 512 }); a.setParams (p);
        const int step = (int) std::lround (sr * 0.0005);
        auto x = sig::sine (82, dbToGain (-15), 1.0, sr);
        x.resize (x.size() + (size_t) (2 * sr), 0.0f);
        std::vector<double> g;
        for (size_t i = 0; i + (size_t) step <= x.size(); i += (size_t) step)
        {
            a.process ({ { x.data() + i, nullptr }, 1, step });
            g.push_back (a.gainReductionDb());
        }
        const size_t stop = (size_t) std::lround (1.0 * sr / step);
        const double full = g[stop - 1];
        double attack = 0, release = 0;
        size_t begin = 0;
        while (begin < stop && g[begin] < 0.01) ++begin; // the band filters delay the note by some ms
        for (size_t i = begin; i < stop && attack == 0; ++i) if (g[i] >= 0.9 * full) attack = 0.5 * (double) (i - begin);
        for (size_t i = stop; i < g.size() && release == 0; ++i) if (g[i] <= full / std::exp (1.0)) release = 0.5 * (double) (i - stop);
        INFO (sr << " Hz: reduction " << full << " dB, 90 % after " << attack << " ms (design 9..17), release to 37 % " << release << " ms (design 597)");
        CHECK (attack >= 9 && attack <= 17);
        CHECK_NEAR (release, 600, 15);
    }
}

TEST (compressor_is_clean)
{
    // Design: 0.42 / 0.32 / 0.16 % at 31 / 41 / 82 Hz with 15 dB of reduction.
    P p = only (low); p.comp = 50; p.lowPass = 400;
    const double f[] { 31, 41, 82 }, want[] { 0.42, 0.32, 0.16 };
    for (int i = 0; i < 3; ++i)
    {
        const auto y = render (p, sig::sine (f[i], dbToGain (-15), 3.0, 48000)); // 20 dB above the threshold of -35
        const double t = 100 * sig::thd (y, f[i], 48000, y.size() / 2);
        INFO (f[i] << " Hz: " << t << " %, reduction " << lastReduction << " dB");
        CHECK (t < want[i] * 1.2);
        CHECK_NEAR (lastReduction, 15, 0.6);
    }
}

// ---------------------------------------------------------------------------------------------------------- drives

TEST (drives_follow_design)
{
    // 0.3 V, Drive 0 / 25 / 50 / 75 / 100 %
    const double want[2][5] { { 7.5, 16, 30, 41, 44 }, { 2.0, 19, 38, 44, 45 } };
    for (int b = 0; b < 2; ++b)
    {
        std::ostringstream line;
        for (int i = 0; i < 5; ++i)
        {
            P p = only (b == 0 ? mid : high); p.midDrive = p.highDrive = 25.0f * (float) i; p.highPass = 100;
            const double f = b == 0 ? 400 : 1000;
            const auto y = render (p, sig::sine (f, 0.3 * kV, 0.6, 48000));
            double harmonics = 0, all = 0; // as the curve makes them, the 9 kHz low-pass of the high band taken out
            for (int h = 1; h * f < 20000; ++h)
            {
                const double a2 = std::pow (sig::tone (y, h * f, 48000, y.size() / 2) / (b == 0 ? 1.0 : std::abs (highTop (h * f))), 2.0);
                all += a2;
                if (h > 1) harmonics += a2;
            }
            const double t = 100 * std::sqrt (harmonics / (all - harmonics)), level = 10 * std::log10 (all) - gainToDb (0.3 * kV);
            line << " " << t << " (" << want[b][i] << ") " << level << " dB,";
            CHECK_MSG (std::abs (t - want[b][i]) <= std::max (0.5, 0.1 * want[b][i]), t << " %, design " << want[b][i]);
            CHECK_NEAR (level, 0, 0.1); // Drive changes character, not volume
        }
        INFO ((b == 0 ? "mid 400 Hz" : "high 1 kHz") << ", THD % (design) and level:" << line.str());
    }
}

TEST (aliasing_stays_below_the_limits)
{
    P p; p.midDrive = p.highDrive = 100; p.lowOn = false; p.midLevel = p.highLevel = 0; p.highPass = 100;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double f : { 98.0, 392.0 })
        {
            const auto a = aliasOf (p, f, sr);
            INFO (sr << " Hz, tone " << f << " Hz: total " << a.total << " dB, loudest below 10 kHz " << a.loudest << " dB");
            CHECK (a.total <= -65);
            CHECK (a.loudest <= -75);
        }
}

// ------------------------------------------------------------------------------------------------------- behaviour

TEST (default_level_is_close_to_the_input)
{
    Buffer in, out;
    for (double f : { 41.2, 55.0, 73.4, 98.0, 196.0 })
    {
        const auto x = note (f, 1.0), y = render ({}, x);
        const double d = sig::rmsDb (y) - sig::rmsDb (x);
        INFO (f << " Hz: " << d << " dB");
        if (f < 100) // the open strings; the octave above the G string alone is up to 4 dB louder
            CHECK (std::abs (d) < 3);
        in.insert (in.end(), x.begin(), x.end());
        out.insert (out.end(), y.begin(), y.end());
    }
    CHECK_NEAR (sig::rmsDb (out) - sig::rmsDb (in), 0, 3);
}

TEST (low_band_leaves_on_its_own_bus)
{
    P p; p.lowLevel = 3;
    const auto x = note (41.2, 0.5);
    auto upper = x, lows = sig::silence (0.5, 48000);
    auto& a = ampFor (48000); a.setParams (p);
    for (size_t i = 0; i < x.size(); i += 240)
        a.processSplit ({ { upper.data() + i, nullptr }, 1, 240 }, { { lows.data() + i, nullptr }, 1, 240 });
    auto sum = upper;
    for (size_t i = 0; i < x.size(); ++i) sum[i] += lows[i];
    CHECK_MSG (differenceDb (sum, render (p, x)) < -120, differenceDb (sum, render (p, x)));
    p.midOn = p.highOn = false; CHECK (differenceDb (lows, render (p, x)) < -120);
    P q; q.lowOn = false;       CHECK_MSG (differenceDb (upper, render (q, x)) < -120, differenceDb (upper, render (q, x)));
}

TEST (every_control_is_audible)
{
    const auto x = note (55, 0.7);
    for (auto& c : allControls())
    {
        const double d = differenceDb (render (with (c.from), x), render (with (c.to), x));
        CHECK_MSG (d > -30, c.name << ": " << d << " dB");
    }
}

TEST (changes_do_not_click)
{
    const auto x = sig::sine (70, 0.3 * kV, 0.8, 48000);
    double worst = -200;
    for (auto& c : allControls())
        for (bool back : { false, true })
        {
            // drives low, so that the steady sound is smooth and hides nothing
            auto quiet = [] (P& p) { p.midDrive = p.highDrive = 0; };
            P a, b; quiet (a); quiet (b); (back ? c.to : c.from) (a); (back ? c.from : c.to) (b);
            const auto ya = render (a, x), yb = render (b, x);
            auto y = x;
            auto& fx = ampFor (48000); fx.setParams (a);
            for (size_t i = 0; i < y.size(); i += 64)
            {
                if (i == 64 * 300) fx.setParams (b);
                fx.process ({ { y.data() + i, nullptr }, 1, (int) std::min<size_t> (64, y.size() - i) });
            }
            const size_t from = 14400;
            const double steady = std::max (sig::clickDb (ya, 48000, from), sig::clickDb (yb, 48000, from));
            const double loud = std::max (sig::rmsDb (ya, from), sig::rmsDb (yb, from));
            const double jump = sig::clickDb (y, 48000, from);
            worst = std::max (worst, std::min (jump - steady, jump - loud + 70));
            CHECK_MSG (jump < steady + 3 || jump < loud - 70, c.name << (back ? " back" : "") << ": jump " << jump << " steady " << steady << " signal " << loud);
        }
    INFO ("worst margin used " << worst << " dB");
}

TEST (sound_does_not_depend_on_block_size)
{
    const auto x = note (55, 0.5);
    const auto ref = render ({}, x);
    for (auto blocks : { std::vector<int> { 1 }, { 7, 64, 3, 300 }, { 8192 } })
        CHECK_MSG (differenceDb (render ({}, x, 48000, blocks), ref) < -120, blocks[0]);
}

TEST (same_character_at_every_rate)
{
    P open; open.highPass = 300; open.midDrive = open.highDrive = 60;
    const auto tone = [&] (double sr) { return render (open, sig::sine (330, 0.3 * kV, 0.8, sr), sr); };
    const auto level = [&] (double sr) { return sig::rmsDb (render ({}, note (55, 0.8, sr), sr)); };
    const auto ref = tone (48000);
    const double refLevel = level (48000);
    for (double sr : { 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        const auto y = tone (sr);
        for (int h : { 1, 2, 3, 5, 9 })
            CHECK_NEAR (sig::toneDb (y, 330.0 * h, sr, y.size() / 2), sig::toneDb (ref, 330.0 * h, 48000, ref.size() / 2), 0.15);
        CHECK_NEAR (level (sr), refLevel, 0.1);
    }
}

TEST (stereo_channels_are_independent)
{
    const auto x = note (55, 0.4);
    auto l = x, r = sig::silence (0.4, 48000);
    auto& a = ampFor (48000); a.setParams ({});
    sig::runStereo (a, l, r, { 100, 333 });
    CHECK (sig::peak (r) < 1e-12);
    CHECK (differenceDb (l, render ({}, x)) < -120);
}

TEST (survives_broken_input)
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    struct Case { const char* name; std::function<float (size_t, float)> f; };
    const Case cases[] { { "silence", [] (size_t, float) { return 0.0f; } }, { "noise", [] (size_t, float v) { return v; } },
        { "square +24 dBFS", [] (size_t i, float) { return (i / 300) % 2 ? 15.8f : -15.8f; } }, { "dc", [] (size_t, float) { return 1.0f; } },
        { "one nan", [=] (size_t i, float v) { return i == 500 ? nan : v; } }, { "one inf", [=] (size_t i, float v) { return i == 500 ? -inf : v; } },
        { "all nan", [=] (size_t, float) { return nan; } }, { "denormals", [] (size_t, float) { return 1e-40f; } } };
    P hot; hot.midDrive = hot.highDrive = 100; hot.lowLevel = hot.midLevel = hot.highLevel = 12; hot.lowPass = 400; hot.highPass = 100;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (auto& c : cases)
        {
            auto& a = ampFor (sr);
            a.setParams (hot);
            auto x = sig::noise (1.0, 0.3, sr);
            for (size_t i = 0; i < x.size(); ++i) x[i] = c.f (i, x[i]);
            x.resize (x.size() + (size_t) (2.5 * sr), 0.0f);
            sig::run (a, x, { 1, 7, 64, 8192 });
            CHECK_MSG (sig::allFinite (x), c.name << " " << sr);
            CHECK_MSG (sig::peak (x, x.size() - (size_t) (0.2 * sr)) < 1e-6, c.name << " " << sr << " tail " << gainToDb (sig::peak (x, x.size() - (size_t) (0.2 * sr))));
            CHECK_MSG (gainToDb (sig::peak (x)) <= 20.01, c.name << " " << sr << " peak " << gainToDb (sig::peak (x)));
        }
    AmpSplit a; a.prepare ({ 48000, 512 });
    P bad; bad.comp = nan; bad.lowPass = -inf; bad.highPass = nan; bad.midDrive = inf; bad.highLevel = nan;
    a.setParams (bad);
    auto x = note (55, 0.2); sig::run (a, x); CHECK (sig::allFinite (x));
    a.setParams ({}); x = note (55, 0.5); sig::run (a, x); CHECK (sig::allFinite (x)); CHECK (sig::rmsDb (x) > -50);
    const auto r = AmpSplit::response (1000, bad); CHECK (isFinite (r.low) && isFinite (r.mid) && isFinite (r.high) && isFinite (r.sum));
}

TEST (reset_is_always_safe_and_forgets_the_sound)
{
    AmpSplit a;
    a.reset();
    a.setParams ({});
    float s[4] { 0.1f, 0.2f, 0, 0 }; a.process ({ { s, nullptr }, 1, 4 }); // not prepared: passes the signal
    CHECK (s[1] == 0.2f);
    a.prepare ({ 48000, 512 }); a.setParams ({});
    auto x = note (55, 0.3), y = x, z = x;
    sig::run (a, y); a.reset(); CHECK (a.gainReductionDb() == 0.0f); sig::run (a, z);
    CHECK (differenceDb (y, z) < -120);
}

TEST (cpu_load_and_no_allocation)
{
    using Clock = std::chrono::steady_clock;
    const auto l0 = note (55, 2.0), r0 = note (98, 2.0);
    // The same work in every pass, so the fastest pass of each block is the cost without disturbance by other programs.
    auto measure = [&] (bool moving)
    {
        std::vector<double> best (l0.size() / 64, 1e9);
        for (int pass = 0; pass < 6; ++pass)
        {
            auto l = l0, r = r0;
            AmpSplit a; a.prepare ({ 48000, 64 });
            P p; p.midDrive = p.highDrive = 100; p.comp = 100;
            a.setParams (p);
            const auto before = allocations.load();
            int k = 0;
            for (size_t i = 0; i + 64 <= l.size(); i += 64, ++k)
            {
                if (moving)
                {
                    p.lowPass = (float) (70 + k % 330); p.highPass = (float) (100 + (7 * k) % 1900);
                    p.midDrive = (float) (k % 100); p.highDrive = (float) (100 - k % 100);
                    p.comp = (float) (k % 100); p.lowOn = (k / 50) % 2 == 0;
                }
                const auto start = Clock::now();
                a.setParams (p);
                a.process ({ { l.data() + i, r.data() + i }, 2, 64 });
                best[(size_t) k] = std::min (best[(size_t) k], std::chrono::duration<double> (Clock::now() - start).count());
            }
            const auto allocated = allocations.load() - before; // read first: CHECK itself allocates
            CHECK (allocated == 0);
        }
        double sum = 0;
        for (double s : best) sum += s;
        return 100 * sum / 2.0; // of two seconds of sound
    };
    const double steady = measure (false), moving = measure (true);
    INFO ("stereo, 48 kHz, 64 samples: " << steady << " % of real time, all knobs moving: " << moving << " %");
    CHECK (steady < 6);
    CHECK (moving < 6);
}
