// SOURCES: Metronome.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Metronome.h"
#include <random>
using namespace nyz;

namespace
{
constexpr int kClicks[] = { 4, 3, 6, 2 };        // clicks per bar for each signature
constexpr double kPerQuarter[] = { 1, 1, 2, 1 }; // clicks per quarter note

struct Click { long long at; double level; int beat; };

/** Runs the metronome over silence and lists its clicks. Every click starts with a zero sample, so its position is
    one before the first non-zero one; two clicks are always separated by exact silence. */
std::vector<Click> listen (Metronome& m, double seconds, double sr, std::vector<int> blocks = { 512 },
                           const std::function<void (double)>& before = {})
{
    std::vector<Click> out;
    std::vector<float> buf (8192);
    const auto total = (long long) std::llround (seconds * sr);
    long long quiet = 1 << 20;
    size_t k = 0;
    for (long long pos = 0; pos < total;)
    {
        if (before) before ((double) pos / sr);
        const int n = (int) std::min<long long> (blocks[k++ % blocks.size()], total - pos);
        std::fill_n (buf.begin(), n, 0.0f);
        m.process ({ { buf.data(), nullptr }, 1, n });
        for (int i = 0; i < n; ++i)
        {
            if (buf[(size_t) i] == 0.0f) { ++quiet; continue; }
            if (quiet > (long long) (0.02 * sr)) out.push_back ({ pos + i - 1, 0.0, m.currentBeat() });
            quiet = 0;
            out.back().level = std::max (out.back().level, (double) std::abs (buf[(size_t) i]));
        }
        pos += n;
    }
    return out;
}

struct Made : Metronome
{
    Made (double sr, Params p) { prepare ({ sr, 8192 }); setParams (p); }
};
} // namespace

TEST (beats_do_not_drift_in_ten_minutes)
{
    for (double sr : { 44100.0, 48000.0 })
        for (int sg = 0; sg < 4; ++sg)
            for (double bpm : { 40.0, 97.0, 174.0, 240.0 })
            {
                Made m (sr, { true, bpm, sg, -12 });
                const auto c = listen (m, 600, sr);
                const double period = 60.0 * sr / (bpm * kPerQuarter[sg]);
                double worst = 0;
                for (size_t i = 0; i < c.size(); ++i) worst = std::max (worst, std::abs ((double) c[i].at - (double) i * period));
                CHECK_MSG (worst <= 0.501, "sr " << sr << " signature " << sg << " bpm " << bpm << " worst " << worst << " samples");
                CHECK_MSG (std::abs ((double) c.size() - 600 * sr / period) <= 1, c.size());
            }
    for (double sr : { 88200.0, 96000.0, 192000.0 })
    {
        Made m (sr, { true, 133.7, 2, -12 });
        const auto c = listen (m, 60, sr);
        double worst = 0;
        for (size_t i = 0; i < c.size(); ++i) worst = std::max (worst, std::abs ((double) c[i].at - (double) i * 30.0 * sr / 133.7));
        CHECK_MSG (c.size() > 260 && worst <= 0.501, "sr " << sr << " worst " << worst);
    }
}

TEST (accents_follow_the_signature)
{
    for (int sg = 0; sg < 4; ++sg)
    {
        CHECK (Metronome::beatsPerBar (sg) == kClicks[sg]);
        Made m (48000, { true, 120, sg, -12 });
        const auto c = listen (m, 12, 48000, { 64 });
        CHECK (c.size() >= 20);
        CHECK (! c.empty() && c[0].at == 0);
        for (size_t i = 0; i < c.size(); ++i)
        {
            const int beat = (int) i % kClicks[sg];
            const double wanted = beat == 0 ? -12 : sg != 2 || beat == 3 ? -17 : -25;
            CHECK (c[i].beat == beat);
            CHECK_MSG (std::abs (gainToDb (c[i].level) - wanted) < 0.1, "signature " << sg << " beat " << beat << " " << gainToDb (c[i].level) << " dB");
        }
    }
}

TEST (block_size_does_not_matter)
{
    std::vector<sig::Buffer> runs;
    for (std::vector<int> blocks : { std::vector<int> { 64 }, { 1 }, { 517 }, { 8192 }, { 1, 333, 7, 4096 } })
    {
        Made m (44100, { true, 173, 2, -6 });
        auto b = sig::silence (5, 44100);
        sig::run (m, b, blocks);
        runs.push_back (b);
    }
    for (auto& r : runs) CHECK (r == runs[0]);
}

TEST (click_is_added_to_every_channel)
{
    Made m (48000, { true, 120, 0, -6 }), alone (48000, { true, 120, 0, -6 });
    auto l = sig::sine (50, 0.3, 1, 48000), r = sig::sine (70, 0.2, 1, 48000), l0 = l, r0 = r, c = sig::silence (1, 48000);
    sig::runStereo (m, l, r, { 100 }); sig::run (alone, c, { 100 });
    double worst = 0;
    for (size_t i = 0; i < l.size(); ++i)
        worst = std::max ({ worst, (double) std::abs (l[i] - l0[i] - c[i]), (double) std::abs (r[i] - r0[i] - c[i]) });
    CHECK (worst < 1e-6); CHECK_NEAR (gainToDb (sig::peak (c)), -6, 0.05);

    Made off (48000, {});
    auto x = l0; sig::run (off, x);
    CHECK (x == l0); CHECK (off.currentBeat() == -1);
}

TEST (start_begins_on_beat_one_and_stop_rings_out)
{
    Metronome::Params p { true, 120, 0, -12 };
    Made m (48000, p);
    auto a = sig::silence (0.5 + 480.0 / 48000, 48000); sig::run (m, a, { 480 }); // 10 ms into the second beat
    CHECK (m.currentBeat() == 1);
    p.running = false; m.setParams (p);
    CHECK (m.currentBeat() == -1);
    auto tail = sig::silence (3, 48000); sig::run (m, tail, { 480 });

    Made ref (48000, { true, 120, 0, -12 });
    auto whole = sig::silence (0.6, 48000); sig::run (ref, whole, { 480 });
    bool same = true;
    for (size_t i = 0; i < 2880; ++i) same = same && tail[i] == whole[24480 + i];
    CHECK (same); CHECK (sig::peak (tail) > 0.01); CHECK (sig::peak (tail, 2880) == 0.0);

    p.running = true; m.setParams (p);
    const auto c = listen (m, 2, 48000);
    CHECK (c.size() == 4 && c[0].at == 0 && c[0].beat == 0);
    CHECK_NEAR (gainToDb (c[0].level), -12, 0.1);

    m.reset(); // still running: from the top
    const auto d = listen (m, 1, 48000);
    CHECK (d.size() == 2 && d[0].at == 0 && d[0].beat == 0);
}

TEST (quick_restart_does_not_cut_the_ringing_click)
{
    Metronome::Params p { true, 120, 0, -12 };
    Made m (48000, p);
    auto a = sig::silence (0.01, 48000); sig::run (m, a);
    p.running = false; m.setParams (p);
    p.running = true; m.setParams (p);
    auto b = sig::silence (0.1, 48000); sig::run (m, b);
    Made one (48000, p);
    auto c = sig::silence (0.11, 48000); sig::run (one, c);
    double worst = 0;
    for (size_t i = 0; i < b.size(); ++i) worst = std::max (worst, (double) std::abs (b[i] - c[i] - c[i + 480]));
    CHECK (worst < 1e-6);
}

TEST (tempo_change_keeps_the_beat_phase)
{
    // Half of a beat at 60, the rest at 120: the second click comes after 0.5 + 0.25 s.
    Metronome::Params p { true, 60, 0, -12 };
    Made m (48000, p);
    const auto c = listen (m, 3, 48000, { 480 }, [&] (double t) { p.bpm = t < 0.4999 ? 60 : 120; m.setParams (p); });
    CHECK (c.size() == 6);
    for (size_t i = 1; i < c.size(); ++i) CHECK_NEAR ((double) c[i].at, 36000 + 24000.0 * (double) (i - 1), 1.01);

    // 40 to 240 in 5 s and back, a new value every block: no click lost, doubled or out of order.
    for (int block : { 64, 517 })
    {
        double beats = 0; double last = 0, bpm = 40;
        Metronome n; n.prepare ({ 48000, 8192 });
        std::vector<double> due { 0 };
        const auto r = listen (n, 10, 48000, { block }, [&] (double t)
        {
            const double before2 = beats; beats += bpm / 60 * (t - last);
            if (std::floor (beats) > std::floor (before2)) due.push_back (last + (std::floor (beats) - before2) * 60 / bpm);
            last = t; bpm = t < 5 ? 40 + 40 * t : 440 - 40 * t;
            n.setParams ({ true, bpm, 0, -12 });
        });
        CHECK_MSG (std::abs ((double) r.size() - (double) due.size()) <= 1 && r.size() > 20, r.size() << " clicks, expected " << due.size());
        for (size_t i = 0; i < std::min (r.size(), due.size()); ++i)
        {
            CHECK (r[i].beat == (int) i % 4);
            CHECK_NEAR ((double) r[i].at, due[i] * 48000, 1.01);
        }
    }
}

TEST (signature_change_keeps_the_grid)
{
    Metronome::Params p { true, 120, 0, -12 };
    Made m (48000, p);
    const auto c = listen (m, 8, 48000, { 100 }, [&] (double t) { p.signature = t < 1.7 ? 0 : t < 3.2 ? 2 : t < 5.1 ? 3 : 1; m.setParams (p); });
    long long last = -1;
    for (auto& k : c)
    {
        CHECK_MSG (k.at % 12000 <= 1 || k.at % 12000 == 11999, k.at);
        CHECK (k.at - last > 11000 || last < 0);
        last = k.at;
    }
    CHECK (c.size() > 16 && c.back().beat < 3);
}

TEST (parameters_outside_the_range_are_clamped)
{
    for (auto [asked, real] : { std::pair { 10.0, 40.0 }, { 1000.0, 240.0 }, { std::nan (""), 120.0 } })
    {
        Made m (48000, { true, asked, 0, -12 });
        const auto c = listen (m, 4, 48000);
        CHECK (c.size() > 1); CHECK_NEAR ((double) c[1].at, 60 * 48000 / real, 0.6);
    }
    for (int wrong : { -1, 99 })
    {
        Made m (48000, { true, 120, wrong, -12, wrong });
        const auto c = listen (m, 4, 48000);
        CHECK (c.size() == 8 && c.back().beat == 3);
    }
}

TEST (volume_moves_without_a_step)
{
    Metronome::Params p { true, 240, 0, 0 };
    Made still (48000, p), moved (48000, p);
    auto a = sig::silence (1, 48000), b = a;
    sig::run (still, a, { 48 });
    int k = 0;
    struct W { Metronome& m; Metronome::Params& p; int& k; void process (Audio x) { p.volumeDb = k++ % 20 < 10 ? 0.0f : -20.0f; m.setParams (p); m.process (x); } } w { moved, p, k };
    sig::run (w, b, { 48 });
    CHECK (sig::allFinite (b)); CHECK (sig::clickDb (b, 48000) < sig::clickDb (a, 48000) + 1);
}

TEST (click_sound)
{
    for (double sr : { 44100.0, 48000.0, 192000.0 })
    {
        Made m (sr, { true, 60, 0, 0 });
        auto b = sig::silence (2, sr); sig::run (m, b);
        for (int beat : { 0, 1 })
        {
            sig::Buffer c (b.begin() + (long long) (beat * sr), b.begin() + (long long) ((beat + 0.1) * sr));
            c.resize (sr > 100000 ? 131072 : 32768);
            // plain DFT energy: the click is shorter than the frame, so no window is needed
            RealFft fft ((int) c.size());
            std::vector<std::complex<float>> bins ((size_t) fft.numBins());
            fft.forward (c.data(), bins.data());
            double low = 0, all = 0, top = 0, at = 0;
            for (size_t i = 0; i < bins.size(); ++i)
            {
                const double hz = (double) i * sr / (double) c.size(), e = std::norm (bins[i]);
                all += e; if (hz < 300) low += e; if (e > top) { top = e; at = hz; }
            }
            const double wanted = beat == 0 ? 1800 : 1200;
            CHECK_MSG (std::abs (at / wanted - 1) < 0.01, "peak at " << at);
            CHECK_MSG (10 * std::log10 (low / all) < -30, "energy below 300 Hz " << 10 * std::log10 (low / all) << " dB");
            CHECK (sig::peak (c, (size_t) (0.057 * sr)) < 0.001 * sig::peak (c));
        }
    }
}

TEST (every_time_signature)
{
    // name, clicks per bar, clicks per quarter note, clicks with the second accent
    struct Wanted { const char* name; int clicks, perQuarter; std::vector<int> groups; };
    const std::vector<Wanted> all {
        { "2/4", 2, 1, {} }, { "3/4", 3, 1, {} }, { "4/4", 4, 1, {} }, { "5/4", 5, 1, {} }, { "6/4", 6, 1, {} }, { "7/4", 7, 1, {} },
        { "8/4", 8, 1, {} }, { "9/4", 9, 1, {} }, { "10/4", 10, 1, {} }, { "11/4", 11, 1, {} }, { "12/4", 12, 1, {} }, { "13/4", 13, 1, {} },
        { "3/8", 3, 2, {} }, { "6/8", 6, 2, { 3 } }, { "9/8", 9, 2, { 3, 6 } }, { "12/8", 12, 2, { 3, 6, 9 } },
        { "5/8 (3+2)", 5, 2, { 3 } }, { "5/8 (2+3)", 5, 2, { 2 } },
        { "7/8 (3+2+2)", 7, 2, { 3, 5 } }, { "7/8 (2+3+2)", 7, 2, { 2, 5 } }, { "7/8 (2+2+3)", 7, 2, { 2, 4 } } };
    CHECK (Metronome::kSignatures.size() == all.size());
    for (auto& w : all)
    {
        int sg = -1;
        for (int i = 0; i < (int) Metronome::kSignatures.size(); ++i)
            if (std::string (Metronome::kSignatures[(size_t) i].name) == w.name) sg = i;
        CHECK_MSG (sg >= 0, w.name);
        if (sg < 0) continue;
        CHECK_MSG (Metronome::beatsPerBar (sg) == w.clicks, w.name);
        Made m (48000, { true, 240, sg, -12 });
        const auto c = listen (m, 20, 48000, { 512 });
        CHECK_MSG (c.size() == (size_t) (80 * w.perQuarter), w.name << " " << c.size());
        for (size_t i = 0; i < c.size(); ++i)
        {
            const int beat = (int) i % w.clicks;
            const bool group = std::find (w.groups.begin(), w.groups.end(), beat) != w.groups.end();
            const double wanted = beat == 0 ? -12 : group || w.perQuarter == 1 ? -17 : -25;
            CHECK_MSG (c[i].beat == beat && std::abs (c[i].at - (long long) i * 12000 / w.perQuarter) <= 1, w.name << " click " << i << " at " << c[i].at);
            CHECK_MSG (std::abs (gainToDb (c[i].level) - wanted) < 0.1, w.name << " beat " << beat << " " << gainToDb (c[i].level) << " dB");
        }
    }
}

TEST (every_sound)
{
    // Loudness as the ear weighs it: energy after a first-order low cut at 1 kHz, a click is far too short for more.
    const auto loud = [] (const sig::Buffer& b, double sr)
    {
        double y = 0, x1 = 0, e = 0; const double a = std::exp (-kTwoPi * 1000 / sr);
        for (float x : b) { y = a * (y + x - x1); x1 = x; e += y * y; }
        return 10 * std::log10 (e / sr);
    };
    CHECK (Metronome::kSounds.size() >= 3);
    for (double sr : { 44100.0, 48000.0, 192000.0 })
    {
        double click = 0; std::vector<sig::Buffer> heard;
        for (int k = 0; k < (int) Metronome::kSounds.size(); ++k)
        {
            Made m (sr, { true, 60, 0, 0, k });
            auto b = sig::silence (2, sr); sig::run (m, b);
            CHECK (sig::allFinite (b)); CHECK_MSG (b[0] == 0.0f && sig::peak (b) <= 1.0, Metronome::kSounds[(size_t) k] << " peak " << sig::peak (b));
            const sig::Buffer accent (b.begin(), b.begin() + (long long) sr), beat (b.begin() + (long long) sr, b.end());
            if (k == 0) click = loud (beat, sr);
            CHECK_MSG (std::abs (loud (beat, sr) - click) < 1.0, Metronome::kSounds[(size_t) k] << " is " << loud (beat, sr) - click << " dB louder than the click");
            CHECK_MSG (loud (accent, sr) - loud (beat, sr) > 3, Metronome::kSounds[(size_t) k] << " accent " << loud (accent, sr) - loud (beat, sr) << " dB");
            // Gone before the next click at the fastest tempo: eighths at 240 BPM are 125 ms apart.
            CHECK_MSG (sig::peak (accent, (size_t) (0.12 * sr)) == 0.0 && sig::peak (beat, (size_t) (0.12 * sr)) == 0.0, Metronome::kSounds[(size_t) k]);
            size_t end = beat.size(); while (end > 0 && beat[end - 1] == 0.0f) --end; // fades out, is not cut off
            CHECK_MSG (sig::peak (beat, end - (size_t) (0.001 * sr)) < 0.02 * sig::peak (beat), Metronome::kSounds[(size_t) k]);
            auto frame = beat; frame.resize ((size_t) (0.12 * sr));
            double low = 0, all = 0;
            for (double hz = 25; hz < 16000; hz += 25) { const double t = sig::tone (frame, hz, sr); all += t * t; if (hz < 300) low += t * t; }
            CHECK_MSG (10 * std::log10 (low / all) < -20, Metronome::kSounds[(size_t) k] << " below 300 Hz " << 10 * std::log10 (low / all) << " dB");
            for (auto& other : heard) CHECK (other != b);
            heard.push_back (b);
        }
    }
}

TEST (sound_change_while_running)
{
    Metronome::Params p { true, 240, 1, -6, 0 };
    Made m (48000, p);
    const auto c = listen (m, 10, 48000, { 100 }, [&] (double t) { p.sound = (int) (t * 7) % (int) Metronome::kSounds.size(); m.setParams (p); });
    CHECK (c.size() == 40);
    for (size_t i = 0; i < c.size(); ++i) CHECK (c[i].beat == (int) i % 3 && std::abs (c[i].at - (long long) i * 12000) <= 1);
}

TEST (tap_exact_tempo)
{
    for (double bpm : { 40.0, 97.0, 120.0, 133.0, 174.0, 240.0 })
    {
        TapTempo tap;
        CHECK (! tap.tap (100));
        for (int i = 1; i < 20; ++i)
        {
            const auto v = tap.tap (100 + i * 60 / bpm);
            CHECK (v.has_value()); CHECK_NEAR (v.value_or (0), bpm, 1e-6);
        }
    }
}

TEST (tap_averages_human_jitter)
{
    std::mt19937 rng (7); std::normal_distribution<double> jitter (0, 0.012);
    double all = 0, missed = 0, wrong = 0;
    const int trials = 4000;
    for (int k = 0; k < trials; ++k)
    {
        TapTempo a, b, c; double va = 0, vb = 0, vc = 0;
        for (int i = 0; i < 8; ++i) va = a.tap (i * 0.5 + jitter (rng)).value_or (0);
        for (int i = 0; i < 9; ++i) if (i != 4) vb = b.tap (i * 0.5 + jitter (rng)).value_or (0);
        for (int i = 0; i < 9; ++i) vc = c.tap (i * 0.5 + jitter (rng) + (i == 4 ? 0.19 : 0)).value_or (0);
        all += std::pow (va / 120 - 1, 2); missed += std::pow (vb / 120 - 1, 2); wrong += std::pow (vc / 120 - 1, 2);
    }
    const auto rms = [&] (double s) { return 100 * std::sqrt (s / trials); };
    INFO ("RMS error: 8 taps " << rms (all) << " %, one missed " << rms (missed) << " %, one tap 190 ms late " << rms (wrong) << " %");
    CHECK (rms (all) < 0.5); CHECK (rms (missed) < 1); CHECK (rms (wrong) < 1);
}

TEST (tap_ignores_bounces_and_stray_taps)
{
    for (double extra : { 0.04, 0.12, 0.25, 0.31 })
    {
        TapTempo t; double v = 0;
        for (int i = 0; i < 9; ++i)
        {
            v = t.tap (i * 0.5).value_or (0);
            if (i == 5) v = t.tap (i * 0.5 + extra).value_or (0);
            if (i > 0) CHECK_MSG (std::abs (v - 120) < 1e-6, "extra tap after " << extra << " s: " << v);
        }
    }
    TapTempo first; double v = 0; // the very first tap is the bad one
    for (int i = 0; i < 6; ++i) v = first.tap (i == 0 ? 0.2 : i * 0.5).value_or (0);
    CHECK_NEAR (v, 120, 1e-6);
}

TEST (tap_starts_over)
{
    TapTempo t;
    for (int i = 0; i < 8; ++i) t.tap (i * 0.5);
    CHECK (! t.tap (10));                                      // a pause of 6.5 s
    CHECK_NEAR (t.tap (10.75).value_or (0), 80, 1e-6);
    for (int i = 0; i < 8; ++i) t.tap (10.75 + i * 0.75);      // then a new tempo without a pause
    double v = 0;
    for (int i = 1; i < 4; ++i) v = t.tap (16 + i * 0.4).value_or (0);
    CHECK_NEAR (v, 150, 1e-6);
    CHECK (! t.tap (3)); CHECK_NEAR (t.tap (3.5).value_or (0), 120, 1e-6); // the clock jumped back
    t.reset(); CHECK (! t.tap (4));
    CHECK (! t.tap (std::nan ("")));
}

TEST (tap_result_is_clamped)
{
    TapTempo t; t.tap (0); CHECK_NEAR (t.tap (0.2).value_or (0), 240, 0);
    t.reset(); t.tap (0); CHECK_NEAR (t.tap (2.2).value_or (0), 40, 0);
}
