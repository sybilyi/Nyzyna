// The whole signal path seen from outside, input against output.
#include "../../src/engine/Chain.h"
#include "../harness/Capture.h"
#include "../harness/Signal.h"
#include <chrono>
#include <limits>
#include <string>
#include <thread>

using namespace nyz;
using sig::Buffer;

namespace
{
    struct Out
    {
        Buffer l, r;
        double latency = 0.0;
    };

    using Change = std::function<void (Values&, Chain::Transport&, double seconds)>;

    void select (Values& v, int amp)
    {
        v[Pid::capOn] = amp == Chain::kCapture ? 1.0f : 0.0f;
        if (amp != Chain::kCapture)
            v[Pid::ampSelect] = (float) amp;
    }

    /** Runs a signal through a fresh chain. `change` is called before every block. */
    struct Rig
    {
        Values v;
        Chain::Transport t;
        double sr = 48000.0;
        int maxBlock = 512, block = 64;
        std::unique_ptr<Chain> chain = std::make_unique<Chain>();
        std::function<int()> nextBlock;

        Rig() { t.offline = true; }

        Out run (const Buffer& left, const Buffer& right, const Change& change = {})
        {
            chain->prepare ({ sr, maxBlock }, v);
            Out o { left, right, 0.0 };
            for (int at = 0, n = (int) left.size(); at < n;)
            {
                const int len = std::min (n - at, nextBlock ? nextBlock() : block);
                if (change)
                    change (v, t, at / sr);
                chain->process ({ { o.l.data() + at, o.r.data() + at }, 2, len }, v, t);
                at += len;
            }
            o.latency = chain->latencySamples();
            return o;
        }
        Out run (const Buffer& mono, const Change& change = {}) { return run (mono, mono, change); }

        /** Nyzyna Capture gets a model of the family A2, made at 48 kHz. */
        void amp (int index)
        {
            select (v, index);
            if (index == Chain::kCapture)
                chain->capture.setModel (examples::model ("A2"));
        }
    };

    /** The amp a parameter belongs to, -1 for all others. */
    int ampOf (int p)
    {
        const std::string id = kParams[(size_t) p].id;
        return id.starts_with ("amp300.") ? 0 : id.starts_with ("drive.") ? 1 : id.starts_with ("split.") ? 2 : id.starts_with ("capture.") ? 3 : -1;
    }

    void allPedals (Values& v, bool on)
    {
        for (const int p : { Pid::compOn, Pid::awahOn, Pid::dwahOn, Pid::octOn, Pid::odOn, Pid::fuzzOn, Pid::chorusOn, Pid::delayOn, Pid::reverbOn })
            v[p] = on ? 1.0f : 0.0f;
    }

    /** Everything that colours or moves the sound switched off: input to output is a wire. */
    Values wire()
    {
        Values v;
        v[Pid::a300Power] = v[Pid::drvPower] = v[Pid::splPower] = v[Pid::capPower] = 0.0f;
        v[Pid::cabOn] = v[Pid::eqOn] = 0.0f;
        return v;
    }

    double diffDb (const Buffer& a, const Buffer& b, size_t from, size_t delayB = 0)
    {
        double s = 0.0, ref = 0.0;
        for (size_t i = from; i < a.size(); ++i)
        {
            const double d = (double) a[i] - b[i - delayB];
            s += d * d;
            ref += (double) b[i - delayB] * b[i - delayB];
        }
        return 10.0 * std::log10 ((s + 1e-30) / (ref + 1e-30));
    }

    /** Loudest 1 ms of what a steep high-pass leaves, in dB: a click is broadband, a low sine is not. */
    double click (const Buffer& b, double sr, double from, double to)
    {
        double x1 = 0, x2 = 0, x3 = 0, x4 = 0, worst = 0.0, acc = 0.0;
        const int win = (int) (0.001 * sr);
        int n = 0;
        for (size_t i = (size_t) (from * sr) - 8; i < (size_t) (to * sr) && i < b.size(); ++i)
        {
            const double x = b[i], y = (x - 4 * x1 + 6 * x2 - 4 * x3 + x4) / 16.0;
            x4 = x3; x3 = x2; x2 = x1; x1 = x;
            if (i < (size_t) (from * sr))
                continue;
            acc += y * y;
            if (++n == win)
            {
                worst = std::max (worst, acc / win);
                acc = 0.0;
                n = 0;
            }
        }
        return 10.0 * std::log10 (worst + 1e-30);
    }
}

TEST (wire_is_transparent)
{
    Rig r;
    r.v = wire();
    const auto in = sig::pluck (55.0, 0.5, 1.0, 48000.0);
    const auto o = r.run (in);
    CHECK_MSG (diffDb (o.l, in, 0) < -100.0, diffDb (o.l, in, 0));
    CHECK_MSG (diffDb (o.r, in, 0) < -100.0, diffDb (o.r, in, 0));
}

TEST (bypass_is_the_delayed_input)
{
    const auto in = sig::pluck (55.0, 0.5, 1.0, 48000.0);
    for (const float semitones : { 0.0f, -5.0f, 12.0f })
    {
        Rig r;
        allPedals (r.v, true);
        r.v[Pid::transpose] = semitones;
        r.v[Pid::bypass] = 1.0f;
        const auto o = r.run (in);
        const auto late = (size_t) o.latency;
        CHECK ((semitones == 0.0f) == (late == 0));
        CHECK_MSG (diffDb (o.l, in, late, late) < -100.0, semitones << " st: " << diffDb (o.l, in, late, late));
    }
}

TEST (silence_stays_silent)
{
    for (int amp = 0; amp < Chain::kAmps; ++amp)
    {
        Rig r;
        allPedals (r.v, true);
        r.amp (amp);
        const auto o = r.run (sig::silence (1.0, 48000.0));
        CHECK_MSG (sig::rmsDb (o.l, 24000) < -100.0, amp << ": " << sig::rmsDb (o.l, 24000));
    }
}

TEST (sound_dies_away)
{
    // Everything on, then the player stops: after the announced tail nothing is left.
    Rig r;
    allPedals (r.v, true);
    r.v[Pid::delayFeedback] = 40.0f;
    auto in = sig::pluck (41.2, 0.7, 1.0, 48000.0);
    const double tail = Chain::tailSeconds (r.v);
    in.resize ((size_t) ((1.0 + tail) * 48000.0), 0.0f);
    r.block = 512;
    const auto o = r.run (in);
    CHECK_MSG (tail < 20.0, tail);
    CHECK_MSG (sig::rmsDb (o.l, in.size() - 4800) < -70.0, sig::rmsDb (o.l, in.size() - 4800));
}

TEST (any_block_length_gives_the_same_sound)
{
    const auto in = sig::pluck (55.0, 0.5, 1.5, 48000.0);
    for (int amp = 0; amp < Chain::kAmps; ++amp)
    {
        Rig a, b;
        a.amp (amp);
        b.amp (amp);
        for (auto* v : { &a.v, &b.v })
            for (const int p : { Pid::compOn, Pid::odOn, Pid::chorusOn, Pid::delayOn, Pid::reverbOn, Pid::gateOn })
                (*v)[p] = 1.0f;
        a.block = 64;
        std::uint32_t seed = 7;
        b.nextBlock = [&seed] { seed = seed * 1664525u + 1013904223u; return 1 + (int) ((seed >> 16) % 700); }; // also more than maxBlock
        const auto x = a.run (in), y = b.run (in);
        CHECK_MSG (diffDb (y.l, x.l, 0) < -50.0, amp << ": " << diffDb (y.l, x.l, 0));
    }
}

TEST (input_gain_comes_before_the_gate)
{
    // -50 dB sine, threshold -40 dB: closed. With +20 dB input gain the gate must open.
    const auto in = sig::sine (110.0, dbToGain (-50.0), 1.0, 48000.0);
    double level[2];
    for (int i = 0; i < 2; ++i)
    {
        Rig r;
        r.v = wire();
        r.v[Pid::gateOn] = 1.0f;
        r.v[Pid::gateThreshold] = -40.0f;
        r.v[Pid::inGain] = i == 0 ? 0.0f : 20.0f;
        level[i] = sig::rmsDb (r.run (in).l, 24000);
    }
    CHECK_MSG (level[0] < -80.0, level[0]);
    CHECK_NEAR (level[1], -30.0 - 3.01, 0.5);
}

TEST (output_gain_is_exact)
{
    const auto in = sig::sine (110.0, 0.1, 0.5, 48000.0);
    for (const float db : { -24.0f, -6.0f, 24.0f })
    {
        Rig r;
        r.v = wire();
        r.v[Pid::outGain] = db;
        CHECK_NEAR (sig::rmsDb (r.run (in).l, 4800) - sig::rmsDb (in, 4800), db, 0.02);
    }
}

TEST (mono_uses_both_inputs_and_stereo_keeps_them_apart)
{
    const auto a = sig::sine (110.0, 0.2, 1.0, 48000.0), none = sig::silence (1.0, 48000.0);
    for (int amp = 0; amp < Chain::kAmps; ++amp)
    {
        Rig m, s;
        m.amp (amp);
        s.amp (amp);
        s.v[Pid::inputStereo] = 1.0f;
        const auto x = m.run (a, none), y = s.run (a, none);
        CHECK_MSG (std::abs (sig::rmsDb (x.l, 24000) - sig::rmsDb (x.r, 24000)) < 0.01, amp);
        CHECK_MSG (sig::rmsDb (x.l, 24000) > -60.0, amp);
        CHECK_MSG (sig::rmsDb (y.l, 24000) > -60.0, amp);
        CHECK_MSG (sig::rmsDb (y.r, 24000) < sig::rmsDb (y.l, 24000) - 80.0, amp << ": " << sig::rmsDb (y.r, 24000));
    }
}

TEST (doubler_works_only_in_mono)
{
    const auto in = sig::pluck (110.0, 0.5, 1.0, 48000.0);
    Rig m, s;
    for (auto* r : { &m, &s })
    {
        r->v[Pid::doublerOn] = 1.0f;
        r->v[Pid::doublerSpread] = 100.0f;
    }
    s.v[Pid::inputStereo] = 1.0f;
    const auto x = m.run (in), y = s.run (in);
    CHECK_MSG (diffDb (x.l, x.r, 4800) > -30.0, diffDb (x.l, x.r, 4800));
    CHECK_MSG (diffDb (y.l, y.r, 4800) < -100.0, diffDb (y.l, y.r, 4800));
}

TEST (every_pedal_is_heard_when_switched_on)
{
    const auto in = sig::pluck (55.0, 0.5, 0.6, 48000.0);
    Rig plain;
    const auto want = plain.run (in);
    for (const int foot : { Pid::compOn, Pid::awahOn, Pid::dwahOn, Pid::octOn, Pid::odOn, Pid::fuzzOn, Pid::chorusOn, Pid::delayOn, Pid::reverbOn })
    {
        Rig lit;
        lit.v[foot] = 1.0f;
        CHECK_MSG (diffDb (lit.run (in).l, want.l, 0) > -60.0, kParams[(size_t) foot].id);
    }
}

TEST (switching_makes_no_clicks)
{
    // A low sine through the clean chain. Every switch is thrown in the middle and thrown back later.
    const auto in = sig::sine (55.0, 0.15, 1.2, 48000.0);
    for (int p = 0; p < Pid::count; ++p)
    {
        const auto& info = kParams[(size_t) p];
        if (! info.isStepped() || p == Pid::transpose || p == Pid::micASource || p == Pid::micBSource || p == Pid::ampSelect || p == Pid::capOn)
            continue;
        Rig r;
        r.amp (std::max (0, ampOf (p)));
        r.v[Pid::drvDrive] = r.v[Pid::splMidDrive] = r.v[Pid::splHighDrive] = 0.0f;
        const float from = r.v[p], to = from == info.max ? info.min : info.max;
        const auto o = r.run (in, [&] (Values& v, Chain::Transport&, double s) { v[p] = s < 0.5 || s >= 0.8 ? from : to; });
        const double worst = std::max (click (o.l, 48000.0, 0.5, 0.6), click (o.l, 48000.0, 0.8, 0.9));
        const double steady = std::max ({ click (o.l, 48000.0, 0.4, 0.5), click (o.l, 48000.0, 0.7, 0.8), click (o.l, 48000.0, 1.0, 1.1) });
        CHECK_MSG (worst < std::max (steady + 12.0, -78.0), info.id << ": " << worst << " dB against " << steady);
    }
}

TEST (transposing_while_bypassed_makes_no_clicks)
{
    // The untouched input follows the delay of the transposer, which comes and goes with the interval.
    const auto in = sig::sine (55.0, 0.15, 1.2, 48000.0);
    for (const float semitones : { -5.0f, 12.0f })
        for (const double back : { 0.8, 0.505 }) // the second one returns before the first change is complete
        {
            Rig r;
            r.v[Pid::bypass] = 1.0f;
            const auto o = r.run (in, [&] (Values& v, Chain::Transport&, double s) { v[Pid::transpose] = s < 0.5 || s >= back ? 0.0f : semitones; });
            const double worst = std::max (click (o.l, 48000.0, 0.5, 0.6), click (o.l, 48000.0, 0.8, 0.9));
            INFO (semitones << " st, back at " << back << ": " << worst << " dB");
            CHECK_MSG (worst < -78.0, semitones << " st, back at " << back << ": " << worst << " dB");
            CHECK_MSG (diffDb (o.l, in, 48000) < -100.0, diffDb (o.l, in, 48000)); // again exactly the input
        }
}

TEST (changing_amps_makes_no_clicks_or_gaps)
{
    const auto in = sig::sine (55.0, 0.15, 1.2, 48000.0);
    for (int from = 0; from < Chain::kAmps; ++from)
        for (int to = 0; to < Chain::kAmps; ++to)
        {
            if (from == to)
                continue;
            Rig r;
            r.v[Pid::drvDrive] = r.v[Pid::splMidDrive] = r.v[Pid::splHighDrive] = 0.0f;
            r.amp (Chain::kCapture);
            select (r.v, from);
            const auto o = r.run (in, [&] (Values& v, Chain::Transport&, double s) { select (v, s < 0.5 ? from : to); });
            const double worst = click (o.l, 48000.0, 0.5, 0.7), steady = std::max (click (o.l, 48000.0, 0.3, 0.5), click (o.l, 48000.0, 0.9, 1.1));
            CHECK_MSG (worst < std::max (steady + 12.0, -78.0), from << " to " << to << ": " << worst << " dB against " << steady);
            double quietest = 0.0;
            for (int k = 0; k < 10; ++k) // no hole of 20 ms
                quietest = std::min (quietest, sig::rmsDb (o.l, (size_t) (24000 + 960 * k), (size_t) (24000 + 960 * (k + 1))));
            CHECK_MSG (quietest > -45.0, from << " to " << to << ": " << quietest);
        }
}

TEST (capture_in_the_chain)
{
    const auto in = sig::pluck (55.0, 0.5, 1.0, 44100.0);
    // Its delay is reported only while it plays, and the bypassed input comes just as late.
    for (const bool plays : { false, true })
    {
        Rig r;
        r.sr = 44100.0;
        r.amp (Chain::kCapture);
        select (r.v, plays ? Chain::kCapture : 0);
        r.v[Pid::bypass] = 1.0f;
        r.v[Pid::transpose] = -5.0f;
        const auto o = r.run (in);
        const auto late = (size_t) o.latency;
        CHECK_MSG (diffDb (o.l, in, late, late) < -100.0, plays);
        Rig t;
        t.sr = 44100.0;
        t.v[Pid::transpose] = -5.0f;
        CHECK_NEAR (o.latency - t.run (in).latency, plays ? r.chain->capture.latencySamples() : 0, 0.0);
        CHECK (r.chain->capture.latencySamples() > 0);
    }
    // It gets one of the two free cabinets, never the one of Split.
    Values v;
    v[Pid::ampSelect] = 2.0f;
    CHECK (Chain::cabParams (v).type == CabType::splitFourTen);
    v[Pid::capOn] = 1.0f;
    CHECK (Chain::cabParams (v).type == CabType::twoTen);
    // Without a model it is a wire.
    Rig none;
    none.v = wire();
    none.v[Pid::capOn] = none.v[Pid::capPower] = 1.0f;
    none.sr = 44100.0;
    const auto o = none.run (in);
    CHECK (o.latency == 0.0);
    CHECK_MSG (diffDb (o.l, in, 0) < -100.0, diffDb (o.l, in, 0));
}

TEST (turning_a_knob_makes_no_clicks)
{
    const auto in = sig::sine (55.0, 0.15, 1.0, 48000.0);
    for (int p = 0; p < Pid::count; ++p)
    {
        const auto& info = kParams[(size_t) p];
        if (info.isStepped())
            continue;
        Rig r;
        r.amp (std::max (0, ampOf (p)));
        allPedals (r.v, false);
        r.v[Pid::drvDrive] = r.v[Pid::splMidDrive] = r.v[Pid::splHighDrive] = 0.0f;
        for (int q = p; q >= 0; --q) // the pedal the knob belongs to
            if (std::string (kParams[(size_t) q].id).ends_with (".on") && std::string (info.id).starts_with (std::string (kParams[(size_t) q].id).substr (0, std::string (kParams[(size_t) q].id).size() - 2)))
                r.v[q] = 1.0f;
        const float a = info.fromKnob (0.35), b = info.fromKnob (0.65);
        r.v[p] = a;
        const auto o = r.run (in, [&] (Values& v, Chain::Transport&, double s) { v[p] = s < 0.5 ? a : b; });
        const double worst = click (o.l, 48000.0, 0.5, 0.6), steady = std::max (click (o.l, 48000.0, 0.3, 0.5), click (o.l, 48000.0, 0.8, 1.0));
        CHECK_MSG (worst < std::max (steady + 14.0, -74.0), info.id << ": " << worst << " dB against " << steady);
    }
}

namespace
{
    /** Every parameter at both ends with all pedals on. Four parts, so that they can run side by side. */
    void extremes (int part)
    {
        const auto in = sig::pluck (41.2, 1.0, 0.4, 48000.0);
        for (int p = part; p < Pid::count; p += 4)
            for (const bool top : { false, true })
            {
                Rig r;
                r.block = 256;
                allPedals (r.v, true);
                r.amp (std::max (0, ampOf (p)));
                r.v[p] = top ? kParams[(size_t) p].max : kParams[(size_t) p].min;
                const auto o = r.run (in);
                CHECK_MSG (sig::allFinite (o.l) && sig::allFinite (o.r), kParams[(size_t) p].id);
                CHECK_MSG (std::max (sig::peak (o.l), sig::peak (o.r)) < 32.0, kParams[(size_t) p].id << (top ? " max: " : " min: ") << sig::peak (o.l));
            }
    }
}

TEST (extremes_stay_bounded_1) { extremes (0); }
TEST (extremes_stay_bounded_2) { extremes (1); }
TEST (extremes_stay_bounded_3) { extremes (2); }
TEST (extremes_stay_bounded_4) { extremes (3); }

TEST (wild_automation_and_bad_input_do_no_harm)
{
    Rig r;
    auto in = sig::noise (0.7, 6.0, 48000.0);
    in[48000] = std::numeric_limits<float>::quiet_NaN();
    in[60000] = std::numeric_limits<float>::infinity();
    in[70000] = 1e30f;
    std::uint32_t seed = 3;
    const auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0; };
    r.t.offline = false;
    r.chain->capture.setModel (examples::model ("wavenet_a1_standard"));
    std::atomic<bool> stop { false };
    std::thread builder ([&] { while (! stop) { r.chain->cabinet.buildPending(); r.chain->capture.buildPending(); std::this_thread::sleep_for (std::chrono::milliseconds (1)); } });
    const auto o = r.run (in, [&] (Values& v, Chain::Transport& t, double)
    {
        for (int k = 0; k < 3; ++k)
        {
            const int p = std::min (Pid::count - 1, (int) (rnd() * (double) (int) Pid::count));
            v[p] = kParams[(size_t) p].fromKnob (rnd());
        }
        t.testBass = rnd() < 0.5;
        t.bpm = 40.0 + 200.0 * rnd();
    });
    stop = true;
    builder.join();
    CHECK (sig::allFinite (o.l) && sig::allFinite (o.r));
    CHECK_MSG (sig::peak (o.l) < 100.0, sig::peak (o.l));
    // Back to a wire: it must still work.
    r.v = wire();
    Buffer l = sig::sine (110.0, 0.1, 1.0, 48000.0), rr = l;
    r.t.testBass = false;
    for (int at = 0; at + 64 <= (int) l.size(); at += 64)
        r.chain->process ({ { l.data() + at, rr.data() + at }, 2, 64 }, r.v, r.t);
    CHECK_NEAR (sig::toneDb (l, 110.0, 48000.0, 36000), -20.0, 0.1);
}

TEST (every_sample_rate)
{
    double want = 0.0;
    for (const double sr : { 48000.0, 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        Rig r;
        r.sr = sr;
        const auto o = r.run (sig::sine (110.0, 0.1, 0.6, sr));
        const double level = sig::toneDb (o.l, 110.0, sr, (size_t) (0.3 * sr));
        if (sr == 48000.0)
            want = level;
        CHECK_NEAR (level, want, 0.5);
    }
}

TEST (test_bass_replaces_the_input)
{
    Rig r;
    r.v = wire();
    auto bass = std::make_shared<TestBass>();
    bass->samples = sig::sine (440.0, 0.25, 1.0, 48000.0);
    r.chain->setTestBass (bass);
    const auto o = r.run (sig::sine (110.0, 0.25, 1.5, 48000.0), [] (Values&, Chain::Transport& t, double s) { t.testBass = s >= 0.5 && s < 1.0; });
    const Buffer during (o.l.begin() + 30000, o.l.begin() + 46000), after (o.l.begin() + 52000, o.l.end());
    CHECK_NEAR (sig::toneDb (during, 440.0, 48000.0), -12.04, 0.1);
    CHECK (sig::toneDb (during, 110.0, 48000.0) < -70.0);
    CHECK_NEAR (sig::toneDb (after, 110.0, 48000.0), -12.04, 0.1);
    CHECK (sig::toneDb (after, 440.0, 48000.0) < -70.0);
}

TEST (test_bass_sounds_the_same_at_every_rate)
{
    // Against the plain formula of the conversion, twice over the seam of the loop.
    auto bass = std::make_shared<TestBass>();
    bass->samples = sig::noise (0.3, 0.2, 48000.0);
    const auto size = (std::int64_t) bass->samples.size();
    for (const double sr : { 48000.0, 44100.0, 88200.0, 96000.0, 176400.0, 192000.0, 50123.4 })
    {
        const double step = 48000.0 / sr, cut = std::min (1.0, sr / 48000.0) * 0.95;
        const int reach = (int) std::ceil (24.0 / cut);
        Buffer want ((size_t) std::llround ((double) size / step));
        for (size_t k = 0; k < want.size(); ++k)
        {
            const double pos = (double) k * step;
            double sum = sr == 48000.0 ? bass->samples[k] : 0.0;
            for (auto j = (std::int64_t) pos - reach + 1; sr != 48000.0 && j <= (std::int64_t) pos + reach; ++j)
            {
                const double x = (double) j - pos;
                sum += bass->samples[(size_t) ((j + size) % size)] * (x == 0.0 ? cut : std::sin (kPi * cut * x) / (kPi * x)) * (0.5 + 0.5 * std::cos (kPi * x / reach));
            }
            want[k] = (float) sum;
        }
        Rig r;
        r.v = wire();
        r.sr = sr;
        r.t.testBass = true;
        r.chain->setTestBass (bass);
        const auto o = r.run (sig::silence (0.5, sr));
        Buffer loop (o.l.size());
        for (size_t i = 0; i < loop.size(); ++i)
            loop[i] = want[i % want.size()];
        CHECK_MSG (diffDb (o.l, loop, 0) < -90.0, sr << " Hz: " << diffDb (o.l, loop, 0));
        INFO (sr << " Hz: " << diffDb (o.l, loop, 0) << " dB");
    }
}

TEST (test_bass_is_ready_quickly_at_every_rate)
{
    // What the recording adds to prepare(): once for the first chain, nothing for the next ones.
    auto bass = std::make_shared<TestBass>();
    bass->samples = sig::noise (0.3, 25.0, 48000.0);
    const auto ms = [&] (Chain& c, double sr)
    {
        const auto begin = std::chrono::steady_clock::now();
        c.prepare ({ sr, 512 }, {});
        return 1000.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count();
    };
    for (const double sr : { 44100.0, 96000.0 })
    {
        double plain = 1.0e9, first = 1.0e9, next = 1.0e9;
        for (int k = 0; k < 5; ++k) // the best of several: other tests run at the same time
        {
            const auto none = std::make_unique<Chain>(), a = std::make_unique<Chain>(), b = std::make_unique<Chain>();
            a->setTestBass (bass);
            b->setTestBass (bass);
            plain = std::min (plain, ms (*none, sr));
            first = std::min (first, ms (*a, sr));
            next = std::min (next, ms (*b, sr));
        }
        INFO (sr << " Hz: without " << plain << " ms, first " << first << " ms, next " << next << " ms");
        CHECK_MSG (first - plain < 60.0, sr << " Hz: " << first - plain << " ms");
        CHECK_MSG (next - plain < 15.0, sr << " Hz: " << next - plain << " ms");
    }
}

TEST (tuner_hears_the_muted_bass)
{
    Rig r;
    r.t.tunerMute = true;
    Tuner::Result reading;
    const auto o = r.run (sig::sine (110.0, 0.3, 1.0, 48000.0), [&] (Values&, Chain::Transport&, double) { reading = r.chain->tuner.analyse(); });
    CHECK_MSG (sig::rmsDb (o.l, 24000) < -120.0, sig::rmsDb (o.l, 24000));
    CHECK (reading.valid);
    CHECK_NEAR (reading.frequency, 110.0, 0.05);
}

TEST (tuner_hears_a_bass_on_either_input)
{
    const auto bass = sig::sine (110.0, 0.3, 1.0, 48000.0), none = sig::silence (1.0, 48000.0);
    for (const bool stereo : { false, true })
        for (const bool right : { false, true })
        {
            Rig r;
            r.v[Pid::inputStereo] = stereo ? 1.0f : 0.0f;
            Tuner::Result reading;
            r.run (right ? none : bass, right ? bass : none, [&] (Values&, Chain::Transport&, double) { reading = r.chain->tuner.analyse(); });
            CHECK_MSG (reading.valid, (stereo ? "stereo" : "mono") << (right ? ", right" : ", left"));
            CHECK_NEAR (reading.frequency, 110.0, 0.05);
        }
}

TEST (metronome_clicks_over_the_muted_bass)
{
    Rig r;
    r.t.tunerMute = true;
    r.t.metronome.running = true;
    r.t.metronome.bpm = 120.0;
    const auto o = r.run (sig::silence (2.0, 48000.0));
    CHECK_MSG (sig::peak (o.l) > 0.02, sig::peak (o.l));
}

TEST (processor_load)
{
    // Everything on, 64 samples at 48 kHz. It has to play without dropouts next to other programs.
    for (int amp = 0; amp < Chain::kAmps; ++amp)
    {
        Rig r;
        allPedals (r.v, true);
        r.amp (amp);
        if (amp == Chain::kCapture)
            r.chain->capture.setModel (examples::model ("wavenet_a1_standard")); // the heavier family
        r.v[Pid::micBOn] = r.v[Pid::doublerOn] = r.v[Pid::gateOn] = 1.0f;
        r.v[Pid::transpose] = -5.0f;
        const auto in = sig::pluck (55.0, 0.5, 4.0, 48000.0);
        Buffer l = in, rr = in;
        r.chain->prepare ({ 48000.0, 64 }, r.v);
        double worst = 0.0;
        const auto begin = std::chrono::steady_clock::now();
        for (int at = 0; at + 64 <= (int) l.size(); at += 64)
        {
            const auto a = std::chrono::steady_clock::now();
            r.chain->process ({ { l.data() + at, rr.data() + at }, 2, 64 }, r.v, r.t);
            worst = std::max (worst, std::chrono::duration<double> (std::chrono::steady_clock::now() - a).count());
        }
        const double load = std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count() / 4.0;
        INFO ("amp " << amp << ": " << 100.0 * load << " % on average, worst block " << 100.0 * worst * 48000.0 / 64.0 << " %");
        CHECK_MSG (load < (amp == Chain::kCapture ? 0.35 : 0.15), load);
    }
}
