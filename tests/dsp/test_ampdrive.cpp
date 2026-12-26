// SOURCES: AmpDrive.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/AmpDrive.h"
#include "../../src/dsp/core/Filters.h"
#include <chrono>
#include <cstdlib>
#include <new>
using namespace nyz;
using P = AmpDrive::Params;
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

P with (const std::function<void (P&)>& f) { P p; f (p); return p; }

/** Only the driven path. */
P driven (bool vintage, float drive, int attack = 1, int grunt = 1)
{
    P p;
    p.vintage = vintage; p.drive = drive; p.attack = attack; p.grunt = grunt; p.blend = 100;
    return p;
}

/** One prepared amp per sample rate, shared by the tests to save time; reset() must make it as good as new. */
AmpDrive& ampFor (double sr)
{
    static std::vector<std::pair<double, std::unique_ptr<AmpDrive>>> amps;
    for (auto& a : amps)
        if (a.first == sr)
        {
            a.second->reset();
            return *a.second;
        }
    amps.emplace_back (sr, std::make_unique<AmpDrive>());
    amps.back().second->prepare ({ sr, 8192 });
    return *amps.back().second;
}

Buffer render (const P& p, Buffer x, double sr = 48000, std::vector<int> blocks = { 512 })
{
    auto& a = ampFor (sr);
    a.setParams (p);
    sig::run (a, x, blocks);
    return x;
}

using Spectrum = std::vector<std::complex<float>>;
constexpr int kFft = 1 << 15;

/** Small-signal frequency response: an impulse of 2 mV, so the curves work in their linear part. */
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

std::complex<double> at (const Spectrum& s, double freq, double sr = 48000)
{
    return std::complex<double> (s[(size_t) std::lround (freq * kFft / sr)]);
}
double dbAt (const Spectrum& s, double freq, double sr = 48000) { return gainToDb (std::abs (at (s, freq, sr))); }

/** A plucked note with a peak of 0.3 V, the design level. */
Buffer note (double freq, double seconds, double sr = 48000)
{
    auto x = sig::pluck (freq, 0.1, seconds, sr);
    const double g = 0.3 * kV / sig::peak (x);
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
    const double g = 0.5 * kV / sig::peak (x); // 0.5 V peak, the level the expected numbers belong to
    for (auto& v : x)
        v = (float) (v * g);
    x = render (p, x, sr);

    RealFft fft (kFft);
    Spectrum s ((size_t) fft.numBins());
    fft.forward (x.data() + kFft, s.data());
    double signal = 0, alias = 0, loudest = 0; // both results are relative to the whole signal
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

/** Every control with both ends of its range, in a context where it must be audible. */
std::vector<Change> allControls()
{
    auto off = [] (P& p) { p.eqLink = false; };
    return {
        { "vintage", [] (P&) {}, [] (P& p) { p.vintage = true; } },
        { "master", [] (P& p) { p.master = 1; }, [] (P& p) { p.master = 10; } },
        { "blend", [] (P& p) { p.blend = 0; }, [] (P& p) { p.blend = 100; } },
        { "level", [] (P& p) { p.level = 0; }, [] (P& p) { p.level = 10; } },
        { "drive", [] (P& p) { p.drive = 0; }, [] (P& p) { p.drive = 10; } },
        { "attack down", [] (P&) {}, [] (P& p) { p.attack = 0; } },
        { "attack up", [] (P&) {}, [] (P& p) { p.attack = 2; } },
        { "grunt down", [] (P&) {}, [] (P& p) { p.grunt = 0; } },
        { "grunt up", [] (P&) {}, [] (P& p) { p.grunt = 2; } },
        { "distortion", [] (P&) {}, [] (P& p) { p.distortion = false; } },
        { "eq link", [] (P& p) { p.distEq.bass = 12; p.eq.bass = -12; }, [=] (P& p) { p.distEq.bass = 12; p.eq.bass = -12; off (p); } },
        { "bass", [] (P& p) { p.eq.bass = -12; }, [] (P& p) { p.eq.bass = 12; } },
        { "lo mid", [] (P& p) { p.eq.loMid = -12; }, [] (P& p) { p.eq.loMid = 12; } },
        { "hi mid", [] (P& p) { p.eq.hiMid = -12; }, [] (P& p) { p.eq.hiMid = 12; } },
        { "treble", [] (P& p) { p.eq.treble = -12; }, [] (P& p) { p.eq.treble = 12; } },
        { "lo mid freq", [] (P& p) { p.eq.loMid = 12; p.eq.loMidFreq = 0; }, [] (P& p) { p.eq.loMid = 12; p.eq.loMidFreq = 2; } },
        { "hi mid freq", [] (P& p) { p.eq.hiMid = 12; p.eq.hiMidFreq = 0; }, [] (P& p) { p.eq.hiMid = 12; p.eq.hiMidFreq = 2; } },
        { "dist bass", [=] (P& p) { off (p); p.distEq.bass = -12; }, [=] (P& p) { off (p); p.distEq.bass = 12; } },
        { "dist lo mid", [=] (P& p) { off (p); p.distEq.loMid = -12; }, [=] (P& p) { off (p); p.distEq.loMid = 12; } },
        { "dist hi mid", [=] (P& p) { off (p); p.distEq.hiMid = -12; }, [=] (P& p) { off (p); p.distEq.hiMid = 12; } },
        { "dist treble", [=] (P& p) { off (p); p.distEq.treble = -12; }, [=] (P& p) { off (p); p.distEq.treble = 12; } },
        { "dist lo mid freq", [=] (P& p) { off (p); p.distEq.loMid = 12; p.distEq.loMidFreq = 0; }, [=] (P& p) { off (p); p.distEq.loMid = 12; p.distEq.loMidFreq = 2; } },
        { "dist hi mid freq", [=] (P& p) { off (p); p.distEq.hiMid = 12; p.distEq.hiMidFreq = 0; }, [=] (P& p) { off (p); p.distEq.hiMid = 12; p.distEq.hiMidFreq = 2; } },
    };
}
} // namespace

// ---------------------------------------------------------------------------------------------- the sound

TEST (thd_follows_design)
{
    struct Row { bool vintage; double volts; double percent[5]; };
    // Drive 0 / 2.5 / 5 / 7.5 / 10, 110 Hz, Grunt and Attack in the middle
    const Row rows[] { { false, 0.3, { 2.0, 10, 21, 27, 30 } }, { false, 0.05, { 0, 0, 7.3, 16, 24 } },
                       { true, 0.3, { 0.3, 1.5, 8.6, 28, 43 } }, { true, 1.0, { 2.1, 11, 32, 44, 47 } } };
    for (auto& r : rows)
    {
        std::ostringstream line;
        for (int i = 0; i < 5; ++i)
        {
            const auto y = render (driven (r.vintage, 2.5f * (float) i), sig::sine (110, r.volts * kV, 0.8, 48000));
            const double t = 100 * sig::thd (y, 110, 48000, y.size() / 2), want = r.percent[i];
            line << " " << t << " (" << want << ")";
            CHECK_MSG (std::abs (t - want) <= std::max (1.0, 0.15 * want), "drive " << 2.5 * i << ", " << r.volts << " V: " << t << " %, design " << want);
        }
        INFO ((r.vintage ? "vintage " : "modern ") << r.volts << " V, THD % (design):" << line.str());
    }
}

TEST (even_and_odd_harmonics_follow_design)
{
    // H2 and H3 against the fundamental: the asymmetry of the curves
    struct Row { bool vintage; double volts, h2, h3; };
    for (auto r : { Row { false, 0.05, -24, -31 }, Row { true, 0.3, -25, -24 } })
    {
        const auto y = render (driven (r.vintage, 5), sig::sine (110, r.volts * kV, 0.8, 48000));
        const size_t half = y.size() / 2;
        const double f = sig::toneDb (y, 110, 48000, half);
        CHECK_NEAR (sig::toneDb (y, 220, 48000, half) - f, r.h2, 2);
        CHECK_NEAR (sig::toneDb (y, 330, 48000, half) - f, r.h3, 2.5);
    }
}

TEST (small_signal_response_follows_design)
{
    const double freq[] { 41, 100, 200, 800, 1500, 2500, 4000, 6000, 9000 };
    const double want[2][9] { { -10.3, -2.4, 0.4, 1.5, 5.3, 6.4, 5.2, 2.1, -3.0 },
                              { -19.1, -9.9, -3.4, -2.5, -6.1, -9.6, -14.4, -20.0, -26.9 } };
    for (int v = 0; v < 2; ++v)
    {
        const auto s = response (driven (v == 1, 5));
        for (int i = 0; i < 9; ++i)
            CHECK_MSG (std::abs (dbAt (s, freq[i]) - dbAt (s, 500) - want[v][i]) <= 1.0, (v ? "vintage " : "modern ") << freq[i] << " Hz: "
                       << dbAt (s, freq[i]) - dbAt (s, 500) << " dB, design " << want[v][i]);
    }
}

TEST (grunt_and_attack_shape_the_driven_path)
{
    // mean level of 50..300 Hz (even steps in octaves) against the path without the bass filter; design: -12.5 / -5.1 / -0.8 dB
    const Spectrum g[] { response (driven (false, 4, 1, 0)), response (driven (false, 4, 1, 1)), response (driven (false, 4, 1, 2)) };
    auto lows = [] (const Spectrum& s) { double e = 0; int n = 0; for (double f = 50; f <= 300; f *= 1.05) { e += dbAt (s, f); ++n; } return e / n - dbAt (s, 5000); };
    CHECK_NEAR (lows (g[1]) - lows (g[0]), 7.4, 1.0);
    CHECK_NEAR (lows (g[2]) - lows (g[1]), 4.3, 1.0);
    // a first-order shelf, -10 / 0 / +9 dB around 2.2 kHz: half of the gain at the centre
    const Spectrum a[] { response (driven (false, 4, 0)), response (driven (false, 4, 1)), response (driven (false, 4, 2)) };
    CHECK_NEAR (dbAt (a[0], 2200) - dbAt (a[1], 2200), -5, 0.3);
    CHECK_NEAR (dbAt (a[2], 2200) - dbAt (a[1], 2200), 4.5, 0.3);
    CHECK_NEAR (dbAt (a[0], 16000) - dbAt (a[1], 16000), -10, 0.6);
    CHECK_NEAR (dbAt (a[2], 16000) - dbAt (a[1], 16000), 9, 0.6);
    CHECK_NEAR (dbAt (a[2], 100) - dbAt (a[1], 100), 0, 0.1);
}

// ------------------------------------------------------------------------------------------------ blend and levels

TEST (blend_never_makes_a_notch)
{
    // The mix may not fall below the louder of its two parts. Design: at most 0.7 dB (modern), 1.5 dB (vintage).
    for (int v = 0; v < 2; ++v)
    {
        double worst = 0, worstFreq = 0, linearity = 0;
        for (int attack = 0; attack < 3; ++attack)
            for (int grunt = 0; grunt < 3; ++grunt)
            {
                auto p = driven (v == 1, 4, attack, grunt);
                const auto wet = response (p);
                p.blend = 0;
                const auto dry = response (p);
                p.blend = 30;
                const auto both = response (p);
                for (double f = 40; f <= 8000; f *= 1.03)
                {
                    const auto w = at (wet, f), d = at (dry, f);
                    linearity = std::max (linearity, std::abs (at (both, f) - 1.189 * (0.7 * d + 0.3 * w)) / std::abs (d));
                    for (double b = 0.1; b < 0.95; b += 0.1)
                        for (double level : { 0.1, 0.3, 1.0, 4.0 }) // the Level knob moves the point of equal levels
                        {
                            const auto a1 = (1 - b) * d, a2 = b * level * w;
                            const double dip = gainToDb (std::abs (a1 + a2) / std::max (std::abs (a1), std::abs (a2)));
                            if (dip < worst) { worst = dip; worstFreq = f; }
                        }
                }
            }
        INFO ((v ? "vintage" : "modern") << ": deepest dip " << worst << " dB at " << worstFreq << " Hz, mix law error " << gainToDb (linearity) << " dB");
        CHECK (worst > (v ? -1.7 : -0.9));
        CHECK (linearity < 0.003);
    }
}

TEST (paths_are_aligned_to_a_fraction_of_a_sample)
{
    // The phase between the paths must be that of the known tone filters and nothing else. One sample at 192 kHz too
    // much or too little would already show as 15 degrees at 8 kHz.
    const double hi = 192000;
    for (bool vintage : { false, true })
    {
        const auto wet = response (driven (vintage, 4)), dry = response (with ([&] (P& p) { p.blend = 0; p.vintage = vintage; }));
        double worst = 0;
        for (double f = 60; f <= 10000; f *= 1.1)
        {
            const double g = std::round (f * kFft / 48000) * 48000 / kFft;
            auto expected = design::onePoleHighPass (hi, 160).response (g, hi) * std::pow (design::onePoleHighPass (hi, 20).response (g, hi), 2)
                          / design::onePoleHighPass (hi, 18).response (g, hi) * design::onePoleLowPass (hi, 14000).response (g, hi);
            if (vintage)
                expected *= design::peak (hi, 450, 0.6, 4).response (g, hi) * design::peak (hi, 300, 0.6, 3).response (g, hi);
            else // first-order shelf, +6 dB around 900 Hz
            {
                const double A = dbToGain (6);
                const auto lp = design::onePoleLowPass (hi, 900 * std::sqrt (A)).response (g, hi);
                expected *= (lp + A * (1.0 - lp)) * design::peak (hi, 620, 0.6, -5).response (g, hi);
            }
            worst = std::max (worst, std::abs (std::arg (at (wet, f) / at (dry, f) / expected)) * 180 / kPi);
        }
        INFO ((vintage ? "vintage" : "modern") << ": largest phase error " << worst << " degrees");
        CHECK (worst < 1.0);
    }
}

TEST (clean_path_is_flat)
{
    for (bool vintage : { false, true })
    {
        const auto s = response (with ([&] (P& p) { p.blend = 0; p.vintage = vintage; }));
        for (double f : { 80.0, 200.0, 1000.0, 3000.0, 6000.0, 10000.0 })
            CHECK_MSG (std::abs (dbAt (s, f)) < (f < 100 ? 0.3 : 0.2), f << " Hz: " << dbAt (s, f));
        CHECK (dbAt (s, 40) > -1.0);
        CHECK (dbAt (s, 18000) > -0.2);
    }
}

TEST (knob_laws)
{
    auto level = [] (const P& p) { const auto y = render (p, sig::sine (200, 0.02 * kV, 0.5, 48000)); return sig::rmsDb (y, y.size() / 2); };
    auto clean = [] (float master) { P p; p.blend = 0; p.master = master; return p; };
    const double ref = sig::rmsDb (sig::sine (200, 0.02 * kV, 0.5, 48000));
    CHECK_NEAR (level (clean (5)), ref, 0.2);
    CHECK_NEAR (level (clean (10)), ref + 6, 0.2);
    CHECK (level (clean (0)) < -150);
    auto wet = [] (float l) { P p; p.blend = 100; p.level = l; return p; };
    CHECK_NEAR (level (wet (10)) - level (wet (5)), 12, 0.2);
    CHECK (level (wet (0)) < -150);
}

TEST (default_level_is_close_to_the_input)
{
    // The four open strings one by one, then a phrase that also visits the octave above the G string. That note alone
    // comes out 4 to 6 dB louder: the driven path favours the low mids, as its response in the design says.
    for (bool vintage : { false, true })
    {
        Buffer in, out;
        for (double f : { 41.2, 55.0, 73.4, 98.0, 196.0 })
        {
            const auto x = note (f, 1.0);
            const auto y = render (with ([&] (P& p) { p.vintage = vintage; }), x);
            const double d = sig::rmsDb (y) - sig::rmsDb (x);
            INFO ((vintage ? "vintage " : "modern ") << f << " Hz: " << d << " dB");
            if (f < 100)
                CHECK (std::abs (d) < 3);
            in.insert (in.end(), x.begin(), x.end());
            out.insert (out.end(), y.begin(), y.end());
        }
        CHECK_NEAR (sig::rmsDb (out) - sig::rmsDb (in), 0, 3);
    }
}

TEST (drive_changes_character_not_volume)
{
    for (bool vintage : { false, true })
        for (float drive : { 0.0f, 2.5f, 5.0f, 7.5f, 10.0f })
        {
            const auto y = render (driven (vintage, drive), sig::sine (82.4, 0.3 * kV, 0.5, 48000));
            CHECK_NEAR (sig::rmsDb (y, y.size() / 2), sig::rmsDb (sig::sine (82.4, 0.3 * kV, 0.5, 48000)), 0.5);
        }
}

// ------------------------------------------------------------------------------------------------------- equaliser

TEST (eq_bands_reach_12_db)
{
    using Eq = P::Eq;
    struct Band { float Eq::* gain; int Eq::* freqSwitch; int position; double freq, tolerance; };
    const Band bands[] { { &Eq::bass, nullptr, 0, 30, 0.5 }, { &Eq::treble, nullptr, 0, 15000, 0.5 },
        { &Eq::loMid, &Eq::loMidFreq, 0, 200, 0.3 }, { &Eq::loMid, &Eq::loMidFreq, 1, 400, 0.3 }, { &Eq::loMid, &Eq::loMidFreq, 2, 800, 0.3 },
        { &Eq::hiMid, &Eq::hiMidFreq, 0, 1000, 0.3 }, { &Eq::hiMid, &Eq::hiMidFreq, 1, 2000, 0.3 }, { &Eq::hiMid, &Eq::hiMidFreq, 2, 4000, 0.3 } };
    for (float blend : { 0.0f, 100.0f })
        for (bool link : { true, false })
        {
            P base; base.blend = blend; base.eqLink = link;
            const auto flat = response (base);
            for (auto& b : bands)
                for (float db : { -12.0f, 12.0f })
                {
                    auto p = base;
                    auto& eq = blend > 0 && ! link ? p.distEq : p.eq;
                    eq.*b.gain = db;
                    if (b.freqSwitch != nullptr)
                        eq.*b.freqSwitch = b.position;
                    CHECK_NEAR (dbAt (response (p), b.freq) - dbAt (flat, b.freq), db, b.tolerance);
                }
        }
}

TEST (eq_link_separates_the_paths)
{
    P p; p.eqLink = false; p.distEq.treble = 12;
    p.blend = 0;   CHECK_NEAR (dbAt (response (p), 15000) - dbAt (response (with ([] (P& q) { q.blend = 0; })), 15000), 0, 0.01);
    p.blend = 100; CHECK (dbAt (response (p), 15000) - dbAt (response (with ([] (P& q) { q.blend = 100; })), 15000) > 11);
    p.eqLink = true; CHECK_NEAR (dbAt (response (p), 15000) - dbAt (response (with ([] (P& q) { q.blend = 100; })), 15000), 0, 0.01);
}

TEST (eq_link_toggle_is_silent_with_equal_sets)
{
    P p; p.eq = { 6, -5, 4, 7, 0, 2 }; p.distEq = p.eq;
    const auto x = note (55, 1.0), ref = render (p, x);
    AmpDrive a; a.prepare ({ 48000, 64 });
    auto y = x;
    int k = 0;
    for (size_t i = 0; i + 64 <= y.size(); i += 64)
    {
        p.eqLink = (k++ / 20) % 2 == 0;
        a.setParams (p);
        a.process ({ { y.data() + i, nullptr }, 1, 64 });
    }
    y.resize (y.size() / 64 * 64);
    auto r = ref; r.resize (y.size());
    CHECK_MSG (differenceDb (y, r) < -100, differenceDb (y, r));
}

TEST (distortion_off_is_the_clean_path)
{
    const auto x = note (55, 0.7);
    const auto off = render (with ([] (P& p) { p.distortion = false; p.blend = 100; p.drive = 10; }), x);
    const auto clean = render (with ([] (P& p) { p.blend = 0; }), x);
    CHECK_MSG (differenceDb (off, clean) < -120, differenceDb (off, clean));
}

// ------------------------------------------------------------------------------------------------------- behaviour

TEST (every_control_is_audible)
{
    auto x = note (55, 0.7);
    const auto hiss = sig::noise (0.004 * kV, 0.7, 48000); // string noise, gives the treble controls something to do
    for (size_t i = 0; i < x.size(); ++i)
        x[i] += hiss[i];
    for (auto& c : allControls())
    {
        const double d = differenceDb (render (with (c.from), x), render (with (c.to), x));
        CHECK_MSG (d > -30, c.name << ": " << d << " dB");
    }
}

TEST (aliasing_stays_below_the_limits)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (bool vintage : { false, true })
            for (double f : { 98.0, 392.0 })
            {
                const auto a = aliasOf (driven (vintage, 10, 2, 2), f, sr);
                INFO (sr << " Hz " << (vintage ? "vintage " : "modern ") << f << " Hz: total " << a.total << " dB, loudest below 10 kHz " << a.loudest << " dB");
                CHECK (a.total <= -65);
                CHECK (a.loudest <= -75);
            }
}

TEST (changes_do_not_click)
{
    // A pure low tone hides nothing. The run with the jump is compared with both steady runs.
    const auto x = sig::sine (70, 0.3 * kV, 0.8, 48000);
    double worst = -200;
    for (auto& c : allControls())
        for (bool back : { false, true })
        {
            const P a = with (back ? c.to : c.from), b = with (back ? c.from : c.to);
            const auto ya = render (a, x), yb = render (b, x);
            auto y = x;
            AmpDrive fx; fx.prepare ({ 48000, 512 }); fx.setParams (a);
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
            // passes if it is no rougher than the steady sound, or below a step of 0.1 % of the signal
            CHECK_MSG (jump < steady + 3 || jump < loud - 70, c.name << (back ? " back" : "") << ": jump " << jump << " steady " << steady << " signal " << loud);
        }
    INFO ("worst margin used " << worst << " dB");
}

TEST (sound_does_not_depend_on_block_size)
{
    const auto x = note (55, 0.5);
    P p; p.eq.bass = 5; p.vintage = true;
    const auto ref = render (p, x, 48000, { 512 });
    for (auto blocks : { std::vector<int> { 1 }, { 7, 64, 3, 300 }, { 8192 } })
        CHECK_MSG (differenceDb (render (p, x, 48000, blocks), ref) < -120, blocks[0]);
}

TEST (same_character_at_every_rate)
{
    for (bool vintage : { false, true })
    {
        const auto ref = response (driven (vintage, 5)), refClean = response (with ([&] (P& p) { p.blend = 0; p.vintage = vintage; p.eq.treble = 9; }));
        auto refTone = render (driven (vintage, 6), sig::sine (110, 0.3 * kV, 0.8, 48000));
        for (double sr : { 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        {
            const auto s = response (driven (vintage, 5), sr), c = response (with ([&] (P& p) { p.blend = 0; p.vintage = vintage; p.eq.treble = 9; }), sr);
            for (double f : { 100.0, 500.0, 2000.0, 5000.0, 10000.0, 15000.0 })
            {
                CHECK_MSG (std::abs (dbAt (s, f, sr) - dbAt (ref, f)) < 0.3, sr << " driven " << f << ": " << dbAt (s, f, sr) - dbAt (ref, f));
                CHECK_MSG (std::abs (dbAt (c, f, sr) - dbAt (refClean, f)) < 0.3, sr << " clean " << f << ": " << dbAt (c, f, sr) - dbAt (refClean, f));
            }
            const auto y = render (driven (vintage, 6), sig::sine (110, 0.3 * kV, 0.8, sr), sr);
            for (int h : { 1, 2, 3, 5 })
                CHECK_NEAR (sig::toneDb (y, 110.0 * h, sr, y.size() / 2), sig::toneDb (refTone, 110.0 * h, 48000, refTone.size() / 2), 0.15);
        }
    }
}

TEST (stereo_channels_are_independent)
{
    const auto x = note (55, 0.4);
    auto l = x, r = sig::silence (0.4, 48000);
    AmpDrive a; a.prepare ({ 48000, 512 }); a.setParams ({});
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
    P hot; hot.drive = 10; hot.level = 10; hot.master = 10; hot.attack = hot.grunt = 2; hot.blend = 70; hot.eq = { 12, 12, 12, 12, 1, 1 };
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (bool vintage : { false, true })
            for (auto& c : cases)
            {
                AmpDrive a; a.prepare ({ sr, 8192 });
                hot.vintage = vintage;
                a.setParams (hot);
                auto x = sig::noise (1.0, 0.3, sr);
                for (size_t i = 0; i < x.size(); ++i) x[i] = c.f (i, x[i]);
                x.resize (x.size() + (size_t) (1.5 * sr), 0.0f);
                sig::run (a, x, { 1, 7, 64, 8192 });
                CHECK_MSG (sig::allFinite (x), c.name << " " << sr);
                CHECK_MSG (sig::peak (x, x.size() - (size_t) (0.2 * sr)) < 1e-6, c.name << " " << sr << " tail " << gainToDb (sig::peak (x, x.size() - (size_t) (0.2 * sr))));
                CHECK_MSG (gainToDb (sig::peak (x)) <= 20.01, c.name << " " << sr << " peak " << gainToDb (sig::peak (x)));
            }
    // broken parameters must not stay either
    AmpDrive a; a.prepare ({ 48000, 512 });
    P bad; bad.drive = nan; bad.master = inf; bad.eq.bass = -inf; bad.attack = 99; bad.grunt = -5; bad.eq.loMidFreq = 7;
    a.setParams (bad);
    auto x = note (55, 0.2); sig::run (a, x); CHECK (sig::allFinite (x));
    a.setParams ({}); x = note (55, 0.5); sig::run (a, x); CHECK (sig::allFinite (x)); CHECK (sig::rmsDb (x) > -50);
}

TEST (glow_follows_the_playing)
{
    auto glowOf = [] (const P& p, double volts) { AmpDrive a; a.prepare ({ 48000, 512 }); a.setParams (p); auto x = sig::sine (80, volts * kV, 0.6, 48000); sig::run (a, x); return a.glow(); };
    for (bool vintage : { false, true })
    {
        P p; p.vintage = vintage;
        const float quiet = glowOf (p, 0.05), normal = glowOf (p, 0.3);
        p.drive = 0; const float low = glowOf (p, 0.3);
        p.drive = 10; const float high = glowOf (p, 0.3), loud = glowOf (p, 4.0);
        INFO ((vintage ? "vintage" : "modern") << ": quiet " << quiet << ", normal " << normal << ", drive 0 " << low << ", drive 10 " << high << ", hot input " << loud);
        CHECK (quiet < normal); CHECK (low < normal); CHECK (normal < high); CHECK (high <= loud); CHECK (loud <= 1.0f);
        CHECK (normal > 0.25f); CHECK (normal < 0.8f); CHECK (high > 0.8f);
        p.distortion = false; CHECK (glowOf (p, 0.3) < 0.01f);
        CHECK (glowOf (P {}, 0) == 0.0f);
    }
}

TEST (reset_is_always_safe_and_forgets_the_sound)
{
    AmpDrive a;
    a.reset();
    a.setParams ({});
    float s[4] { 0.1f, 0.2f, 0, 0 }; a.process ({ { s, nullptr }, 1, 4 }); // not prepared: passes the signal
    CHECK (s[1] == 0.2f);
    a.prepare ({ 48000, 512 }); a.setParams ({});
    auto x = note (55, 0.3), y = x, z = x;
    sig::run (a, y); a.reset(); sig::run (a, z);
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
            AmpDrive a; a.prepare ({ 48000, 64 });
            P p; p.drive = 10; p.eqLink = false; p.eq = p.distEq = { 6, 6, 6, 6, 1, 1 };
            a.setParams (p);
            const auto before = allocations.load();
            int k = 0;
            for (size_t i = 0; i + 64 <= l.size(); i += 64, ++k)
            {
                if (moving)
                {
                    p.vintage = (k / 8) % 2 != 0; // both characters run all the time
                    p.eq.bass = p.eq.loMid = p.distEq.hiMid = p.distEq.treble = (float) (k % 25 - 12);
                    p.distEq.bass = p.distEq.loMid = p.eq.hiMid = p.eq.treble = (float) (12 - k % 25);
                    p.drive = (float) (k % 11);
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
    INFO ("stereo, 48 kHz, 64 samples: " << steady << " % of real time, all knobs moving and both characters running: " << moving << " %");
    CHECK (steady < 6);
    CHECK (moving < 6);
}
