// SOURCES: Delay.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Delay.h"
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
using Fx = Delay;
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

/** Everything off but the given time; full wet signal, bright. */
Params plain (double ms) { return { 100, (float) ms, 0, 100, 0, 0, false }; }

size_t loudest (const Buffer& b, size_t from, size_t to)
{
    size_t best = from;
    for (size_t i = from; i < std::min (to, b.size()); ++i)
        if (std::abs (b[i]) > std::abs (b[best])) best = i;
    return best;
}

Buffer impulse (size_t at, double seconds, double sr)
{
    auto b = sig::silence (seconds, sr);
    b[at] = 0.5f;
    return b;
}

double ceilingDb (double sat) { return 6.0 - 0.30 * sat; }

/** Delay in milliseconds over time, read from the phase of a steady tone; one value per millisecond. */
Buffer trajectory (const Buffer& y, double freq, double sr)
{
    std::array<OnePole, 3> re, im;
    for (auto* f : { &re, &im }) for (auto& s : *f) s.set (200.0, sr);
    Buffer out;
    double last = 0, turns = 0;
    const size_t hop = (size_t) (sr / 1000);
    for (size_t i = 0; i < y.size(); ++i)
    {
        auto z = (double) y[i] * std::polar (1.0, -kTwoPi * freq * (double) i / sr);
        for (size_t k = 0; k < 3; ++k) z = { re[k].lowPass (z.real()), im[k].lowPass (z.imag()) };
        if (i % hop == 0)
        {
            const double a = std::arg (z) / kTwoPi;
            turns -= std::round (a + turns - last);
            last = a + turns;
            out.push_back ((float) (-1000.0 * last / freq));
        }
    }
    return out;
}
}

TEST (first_repeat_comes_on_the_sample)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double ms : { 7.0, 123.4, 500.0, 6000.0 })
        {
            const size_t at = (size_t) (0.02 * sr);
            const auto y = play (plain (ms), impulse (at, 0.05 + ms / 1000, sr), sr);
            const double top = sig::peak (y);
            size_t first = 0; // the tone filter rounds the top of the impulse, so its beginning counts
            while (first < y.size() && std::abs (y[first]) < 0.2 * top) ++first;
            const double got = (double) first - (double) at, want = ms / 1000 * sr;
            CHECK_MSG (std::abs (got - want) <= 1.0, ms << " ms at " << sr << ": " << got << " samples, expected " << want);
            CHECK (top > 0.05);
        }
}

TEST (mix_law)
{
    const auto x = bassLine();
    auto p = plain (300);
    p.feedback = 60;
    p.mix = 0;
    CHECK (play (p, x) == x);
    const auto two = playStereo (p, { x, x });
    CHECK (two.l == x && two.r == x);
    p.mix = 100;
    CHECK (sig::peak (play (p, impulse (4800, 0.5, 48000)), 4700) > 0.1);
    CHECK (play (p, impulse (4800, 0.5, 48000))[4800] == 0.0f); // no direct sound left
    p.mix = 50;
    CHECK_NEAR (play (p, impulse (4800, 0.5, 48000))[4800], 0.5, 1e-6);     // still at full level half way
}

TEST (repeats_fall_by_the_feedback)
{
    auto p = plain (200);
    p.feedback = 50;
    const auto y = play (p, sig::sine (1000, 0.05, 0.1, 48000));
    CHECK (sig::peak (y) == 0.0); // shorter than the first repeat
    auto x = sig::silence (1.2, 48000);
    const auto burst = sig::sine (1000, 0.05, 0.1, 48000);
    std::copy (burst.begin(), burst.end(), x.begin() + 4800);
    const auto z = play (p, x);
    for (size_t k = 1; k < 4; ++k)
    {
        const double step = sig::rmsDb (z, 4800 + (k + 1) * 9600 + 1000, 4800 + (k + 1) * 9600 + 4000) - sig::rmsDb (z, 4800 + k * 9600 + 1000, 4800 + k * 9600 + 4000);
        CHECK_NEAR (step, -6.05, 0.15);
    }
    // the low notes thin out, so repeats never pile up under the next note
    const auto low = sig::sine (41.2, 0.05, 2.0, 48000);
    CHECK_NEAR (sig::toneDb (play (plain (100), low), 41.2, 48000, 48000) - sig::toneDb (low, 41.2, 48000, 48000), -4.9, 0.3);
}

TEST (tone_darkens_every_repeat)
{
    double last = -1e9;
    for (float tone : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
    {
        auto p = plain (100);
        p.tone = tone;
        const double g = sig::rmsDb (play (p, sig::sine (4000, 0.05, 0.5, 48000)), 12000) - sig::rmsDb (sig::sine (4000, 0.05, 0.5, 48000));
        INFO ("tone " << tone << ": 4 kHz at " << g << " dB");
        CHECK (g > last + 1);
        last = g;
    }
}

TEST (time_changes_without_a_click)
{
    for (double f : { 41.2, 98.0 })
        for (float mod : { 0.0f, 15.0f, 100.0f })
        {
            const auto x = sig::sine (f, kDesign, 6.0, 48000);
            auto a = plain (500), b = plain (350), low = plain (7), high = plain (6000), near1 = plain (380), near2 = plain (120);
            for (auto* p : { &a, &b, &low, &high, &near1, &near2 }) p->mod = mod;
            const double r = residueDb (jump ({ x, x }, { a, b }, 0.53).l, 1000, 48000, 38400);
            const double wild = residueDb (jump ({ x, x }, { near1, low, near2, high, b }, 0.13).l, 1000, 48000, 38400);
            std::vector<Params> drag;
            for (int k = 0; k < 1500; ++k) { drag.push_back (plain (100 + 800 * (0.5 - 0.5 * std::cos (k * 0.004)))); drag.back().mod = mod; }
            const double d = residueDb (jump ({ x, x }, drag, 64.5 / 48000).l, 1000, 48000, 48000);
            INFO (f << " Hz, Tape Mod " << mod << ": jump 500/350 ms " << r << " dB, wild jumps " << wild << " dB, dragged " << d << " dB");
            CHECK (r <= -70);
            CHECK (wild <= -65);
            CHECK (d <= -65);
        }
}

TEST (new_time_arrives)
{
    for (float mod : { 0.0f, 15.0f })
        for (double to : { 280.0, 1500.0 })
        {
            Fx fx;
            fx.prepare ({ 48000, 512 });
            auto p = plain (380);
            p.mod = mod;
            fx.setParams (p);
            auto warm = sig::silence (1, 48000);
            sig::run (fx, warm);
            p.timeMs = (float) to;
            fx.setParams (p);
            auto wait = sig::silence (1.5, 48000);
            sig::run (fx, wait);
            auto x = impulse (1000, to / 1000 + 0.1, 48000);
            sig::run (fx, x);
            CHECK_NEAR (((double) loudest (x, 0, x.size()) - 1000) / 48, to, mod > 0 ? 1.0 : 0.03);
        }
}

TEST (tape_glide_bends_the_pitch)
{
    // Tape Mod up: a small change plays the old echo at half speed or faster, nothing is skipped
    auto a = plain (300), b = plain (200);
    a.mod = b.mod = 5;
    const auto t = trajectory (jump ({ sig::sine (500, 0.05, 1.6, 48000), sig::silence (1.6, 48000) }, { a, b }, 0.8).l, 500, 48000);
    double fastest = 0;
    for (size_t i = 420; i < t.size(); ++i) fastest = std::max (fastest, (double) std::abs (t[i] - t[i - 10]) / 10);
    INFO ("largest speed error while gliding " << fastest << ", way " << t[1500] - t[700] << " ms");
    CHECK (fastest > 0.3 && fastest < 0.53);
    CHECK_NEAR (t[1500] - t[700], -100, 1.0);
}

TEST (feedback_cannot_run_away)
{
    Buffer bass;
    while (bass.size() < 24 * 48000) { const auto l = bassLine (0.5); bass.insert (bass.end(), l.begin(), l.end()); }
    bass.resize (84 * 48000, 0.0f);
    for (float sat : { 0.0f, 50.0f, 100.0f })
        for (auto [ms, pp] : { std::pair { 500.0f, false }, { 380.0f, true }, { 7.0f, false } })
        {
            const auto y = playStereo ({ 100, ms, 100, 100, sat, 100, pp }, { bass, bass });
            double last = 1e9, sum = 0;
            bool falling = true;
            for (size_t s = 25; s + 10 <= 84; s += 10)
            {
                const double now = sig::rmsDb (y.l, s * 48000, (s + 10) * 48000);
                falling = falling && now < last + 0.01;
                last = now;
            }
            for (size_t i = 60 * 48000; i < y.l.size(); ++i) sum += y.l[i];
            const double top = gainToDb (std::max (sig::peak (y.l), sig::peak (y.r)));
            // The tape itself holds the ceiling. The 60 Hz low cut behind it can lift a squared wave by up to 6 dB.
            CHECK_MSG (sig::allFinite (y.l) && sig::allFinite (y.r) && top < ceilingDb (sat) + 6.02, "sat " << sat << ", " << ms << " ms: peak " << top << " dBFS, ceiling " << ceilingDb (sat));
            CHECK_MSG (falling, "sat " << sat << ", " << ms << " ms grows");
            CHECK (std::abs (sum) / (24 * 48000) < 1e-3);
            if (sat == 50) INFO (ms << " ms, feedback 100 %, sat 50: peak " << top << " dBFS, " << last << " dBFS after 50 s of silence");
        }
}

TEST (saturation_follows_tanh)
{
    for (float sat : { 0.0f, 20.0f, 50.0f, 100.0f })
    {
        const double c = dbToGain (ceilingDb (sat));
        for (double a : { 0.25, kDesign })
        {
            const auto x = sig::sine (300, a, 1.0, 48000);
            auto shaped = x;
            for (auto& v : shaped) v = (float) (c * std::tanh (v / c));
            auto p = plain (100);
            p.sat = sat;
            const double got = 100 * sig::thd (play (p, x), 300, 48000, 24000, 9), want = 100 * sig::thd (shaped, 300, 48000, 24000, 9);
            INFO ("sat " << sat << " at " << gainToDb (a) << " dBFS: THD " << got << " %, tanh " << want << " %");
            CHECK (std::abs (got / want - 1) < 0.2);
        }
    }
}

TEST (tape_mod_has_the_lines_of_a_tape_machine)
{
    auto p = plain (110);
    p.mod = 100;
    const auto t = trajectory (play (p, sig::sine (1000, 0.05, 44.0, 48000)), 1000, 48000);
    const Buffer moving (t.begin() + 2000, t.end());
    for (auto [f, w] : { std::pair { 0.8, 2.2e-3 }, { 3.5, 1.0e-3 }, { 24.0, 0.6e-3 } })
    {
        double best = 0, at = 0;
        for (double g = f * 0.9; g < f * 1.1; g += f * 0.002)
            if (const double a = sig::tone (moving, g, 1000); a > best) { best = a; at = g; }
        const double want = 1000 * w * std::abs (std::sin (kPi * f * 0.110)) / (kPi * f);
        INFO ("line at " << at << " Hz, " << best << " ms, expected " << f << " Hz, " << want << " ms");
        CHECK (std::abs (at / f - 1) < 0.05 && std::abs (best / want - 1) < 0.25);
    }
    // longer delays wobble more, and it stays musical
    double last = 0;
    for (double ms : { 20.0, 250.0 })
    {
        p.timeMs = (float) ms;
        const auto d = trajectory (play (p, sig::sine (1000, 0.05, 20.0, 48000)), 1000, 48000);
        double sum = 0, top = 0;
        size_t n = 0;
        for (size_t i = 1500; i < d.size(); ++i, ++n) { const double c = 1200 * std::log2 (1 - (d[i] - d[i - 1])); sum += c * c; top = std::max (top, std::abs (c)); }
        INFO (ms << " ms: pitch deviation " << std::sqrt (sum / (double) n) << " cents RMS, " << top << " peak");
        CHECK (std::sqrt (sum / (double) n) > last && top < 20);
        last = std::sqrt (sum / (double) n);
    }
}

TEST (ping_pong_alternates)
{
    auto p = plain (200);
    p.pingPong = true;
    p.feedback = 70;
    const auto one = impulse (4800, 1.0, 48000), none = sig::silence (1.0, 48000);
    for (auto [l, r, level] : { std::tuple { &one, &one, 1.0 }, { &one, &none, 0.5 }, { &none, &one, 0.5 } })
    {
        const auto y = playStereo (p, { *l, *r });
        const auto at = [] (const Buffer& b, int k) { const size_t i = 4800 + (size_t) k * 9600; double m = 0; for (size_t j = i - 20; j < i + 200; ++j) m = std::max (m, (double) std::abs (b[j])); return m; };
        CHECK (at (y.l, 1) > 0.1 * level && at (y.r, 1) < 1e-6);
        CHECK (at (y.r, 2) > 0.05 * level && at (y.l, 2) < 1e-6);
        CHECK (at (y.l, 3) > 0.02 * level && at (y.r, 3) < 1e-6);
    }
    CHECK (sig::allFinite (play (p, one)) && sig::peak (play (p, one), 9600) > 0.1); // one channel still echoes
}

TEST (knobs_do_not_click)
{
    const auto x = sig::sine (98, kDesign, 5.0, 48000);
    Params base, p;
    std::vector<std::pair<const char*, Params>> cases;
    p = base; p.mix = 100; cases.push_back ({ "Mix", p });
    p = base; p.feedback = 100; cases.push_back ({ "Feedback", p });
    p = base; p.tone = 0; cases.push_back ({ "Tone", p });
    p = base; p.sat = 100; cases.push_back ({ "Tape Sat", p });
    p = base; p.mod = 100; cases.push_back ({ "Tape Mod", p });
    p = base; p.pingPong = true; cases.push_back ({ "Ping Pong", p });
    for (auto& [name, other] : cases)
    {
        const double still = std::max (residueDb (jump ({ x, x }, { base }, 1).l, 1000, 48000, 30000), residueDb (jump ({ x, x }, { other }, 1).l, 1000, 48000, 30000));
        const double r = residueDb (jump ({ x, x }, { base, other }, 0.23).l, 1000, 48000, 30000);
        INFO (name << ": residue above 1 kHz " << r << " dB, untouched " << still << " dB");
        CHECK (r < -70 || r < still + 3); // saturation has honest overtones up there
    }
}

TEST (starting_in_the_middle_of_a_note)
{
    // switched on while a string rings: the echo may not begin with a step
    const auto y = play (plain (100), sig::sine (98, kDesign, 0.4, 48000, 1.5));
    const double r = residueDb (y, 1000, 48000, 0);
    INFO ("residue above 1 kHz " << r << " dB");
    CHECK (r < -60);
}

TEST (reset_forgets_everything_quickly)
{
    Fx fx;
    fx.prepare ({ 192000, 512 });
    auto p = plain (5000);
    p.feedback = 100;
    fx.setParams (p);
    auto x = sig::noise (0.5, 6, 192000);
    sig::run (fx, x);
    double best = 1e9;
    for (int k = 0; k < 20; ++k)
    {
        const auto start = std::chrono::steady_clock::now();
        fx.reset();
        best = std::min (best, std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - start).count());
    }
    auto quiet = sig::silence (7, 192000);
    sig::run (fx, quiet);
    CHECK (sig::peak (quiet) == 0.0);
    INFO ("reset at 192 kHz takes " << best << " us");
    CHECK (best < 50); // the pedal switch calls it on the audio thread
}

TEST (loudness_and_audibility)
{
    const auto x = bassLine();
    const auto base = playStereo ({}, { x, x });
    const double change = sig::rmsDb (base.l) - sig::rmsDb (x);
    INFO ("defaults change the level by " << change << " dB");
    CHECK (std::abs (change) < 2);
    const auto heard = [&] (const char* name, auto set, double floor)
    {
        Params p;
        set (p);
        const auto y = playStereo (p, { x, x });
        const double d = std::max (differenceDb (y.l, base.l), differenceDb (y.r, base.r));
        INFO (name << " changes the sound by " << d << " dB");
        CHECK (d > floor);
    };
    heard ("Mix 25 to 50", [] (Params& p) { p.mix = 50; }, -20);
    heard ("Time 380 to 300", [] (Params& p) { p.timeMs = 300; }, -20);
    heard ("Feedback 30 to 60", [] (Params& p) { p.feedback = 60; }, -25);
    heard ("Tone 50 to 0", [] (Params& p) { p.tone = 0; }, -30);
    heard ("Tape Sat 20 to 100", [] (Params& p) { p.sat = 100; }, -35);
    heard ("Tape Mod 15 to 100", [] (Params& p) { p.mod = 100; }, -30);
    heard ("Ping Pong", [] (Params& p) { p.pingPong = true; }, -20);
}

TEST (robust_everywhere)
{
    const auto x = bassLine();
    const Params p { 50, 380, 60, 60, 50, 50, true };
    const auto y = play (p, x);
    for (auto blocks : { std::vector<int> { 1 }, { 64 }, { 517, 3, 8192 } }) CHECK (play (p, x, 48000, blocks) == y);
    for (double sr : { 44100.0, 96000.0, 192000.0 })
        CHECK_NEAR (sig::rmsDb (play (p, bassLine (kDesign, sr), sr)), sig::rmsDb (y), 0.2);
    const double trace = traceOfBadSamplesDb ({}, 8);
    CHECK_MSG (trace < -60, trace);
    CHECK (allocationsWhilePlaying ({ {}, { 100, 6000, 100, 0, 100, 0, true }, { 0, 7, 0, 100, 0, 100, false } }) == 0);
    CHECK (sig::peak (play (p, sig::silence (1, 48000))) == 0.0);
}

TEST (cpu_load)
{
    const Params a { 100, 6000, 100, 0, 100, 0, true }, b { 0, 7, 0, 100, 0, 100, false }, c;
    const double still = load ({ c }), moving = load ({ c, a, b });
    INFO ("stereo load at 48 kHz " << still << " %, all knobs moving " << moving << " %, at 192 kHz " << load ({ c, a, b }, 192000) << " %");
    CHECK (moving < 3);
}
