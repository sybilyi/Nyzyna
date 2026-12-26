// SOURCES: Analyser.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Analyser.h"
#include <cstdlib>
#include <new>
#include <thread>
using namespace nyz;
using sig::Buffer;

static thread_local bool audioThread = false;
static std::atomic<int> onAudioThread { 0 };
void* operator new (std::size_t n) { if (audioThread) ++onAudioThread; if (void* p = std::malloc (n > 0 ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { if (audioThread) ++onAudioThread; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }

namespace
{
constexpr double kPicture = 1.0 / 60;

/** Plays a signal in blocks of 256 samples and asks for 60 pictures per second. Returns the last one. */
std::vector<float> play (Analyser& a, const Buffer& x, double sr)
{
    double due = 0; std::vector<float> levels = a.update (0.0);
    for (size_t pos = 0; pos < x.size(); pos += 256)
    {
        const int n = (int) std::min ((size_t) 256, x.size() - pos);
        audioThread = true; a.push (x.data() + pos, n); audioThread = false;
        for (due += n / sr; due >= kPicture; due -= kPicture) levels = a.update (kPicture);
    }
    return levels;
}

int pointAt (double f) { return (int) std::lround ((Analyser::kPoints - 1) * std::log (f / 20) / std::log (1000.0)); }
float highest (const std::vector<float>& v) { return *std::max_element (v.begin(), v.end()); }
Buffer sum (Buffer a, const Buffer& b) { for (size_t i = 0; i < a.size(); ++i) a[i] += b[i]; return a; }
}

TEST (points)
{
    CHECK_NEAR (Analyser::frequency (0), 20, 1e-9); CHECK_NEAR (Analyser::frequency (Analyser::kPoints - 1), 20000, 1e-6);
    Analyser a; a.prepare (48000); CHECK (a.update().size() == (size_t) Analyser::kPoints); CHECK (highest (a.update()) == Analyser::kFloorDb);
}

TEST (a_sine_reads_its_level_at_its_place)
{
    double worst = 0, worstPlace = 0;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double f : { 25.0, 31.0, 41.2, 55.0, 73.4, 98.0, 150.0, 300.0, 440.0, 600.0, 800.0, 1000.0, 1500.0, 3000.0, 7000.0, 12000.0, 19000.0 })
        {
            Analyser a; a.prepare (sr);
            const auto v = play (a, sig::sine (f, 0.25, 1.5, sr), sr); // long enough for the hard start to fall away
            const auto top = std::max_element (v.begin(), v.end());
            worst = std::max (worst, std::abs (*top - gainToDb (0.25))); worstPlace = std::max (worstPlace, std::abs (std::log2 (Analyser::frequency ((int) (top - v.begin())) / f)));
            CHECK_MSG (std::abs (*top - gainToDb (0.25)) < 1.0, f << " Hz at " << sr << ": " << *top);
            CHECK_MSG (std::abs (std::log2 (Analyser::frequency ((int) (top - v.begin())) / f)) < 0.09, f << " Hz at " << sr << ": seen at " << Analyser::frequency ((int) (top - v.begin())));
            // far away there is nothing
            for (int i = 0; i < Analyser::kPoints; ++i) if (std::abs (std::log2 (Analyser::frequency (i) / f)) > 1.6) CHECK_MSG (v[(size_t) i] < -62, f << " Hz at " << sr << ": " << v[(size_t) i] << " dB at " << Analyser::frequency (i));
        }
    INFO ("level within " << worst << " dB, place within " << worstPlace << " octaves");
}

TEST (low_notes_stand_apart)
{
    for (double sr : { 44100.0, 192000.0 })
    {
        Analyser a; a.prepare (sr);
        const auto v = play (a, sum (sig::sine (41.2, 0.25, 1.0, sr), sig::sine (55, 0.25, 1.0, sr)), sr);
        const float dip = *std::min_element (v.begin() + pointAt (41.2), v.begin() + pointAt (55));
        INFO ("between E and A at " << sr << ": " << dip - gainToDb (0.25) << " dB"); CHECK (dip < gainToDb (0.25) - 8);
        CHECK_NEAR (v[(size_t) pointAt (41.2)], -12, 1.5); CHECK_NEAR (v[(size_t) pointAt (55)], -12, 1.5);
    }
}

TEST (noise_is_smooth_and_the_two_transforms_meet)
{
    Analyser a; a.prepare (48000); std::vector<double> mean ((size_t) Analyser::kPoints, 0.0); int count = 0;
    const auto x = sig::noise (0.3, 12.0, 48000);
    for (size_t pos = 0; pos + 800 <= x.size(); pos += 800) { a.push (x.data() + pos, 800); const auto& v = a.update (kPicture); if (pos > 48000) { ++count; for (size_t i = 0; i < mean.size(); ++i) mean[i] += v[i]; } }
    for (auto& m : mean) m /= count;
    double jump = 0; for (int i = pointAt (100) + 1; i <= pointAt (15000); ++i) jump = std::max (jump, std::abs (mean[(size_t) i] - mean[(size_t) i - 1]));
    INFO ("noise: " << mean[(size_t) pointAt (100)] << " dB at 100 Hz, " << mean[(size_t) pointAt (600)] << " at 600 Hz, " << mean[(size_t) pointAt (1500)] << " at 1.5 kHz, " << mean[(size_t) pointAt (10000)] << " at 10 kHz; largest step " << jump);
    CHECK (jump < 1.5);
}

TEST (fast_up_slow_down)
{
    Analyser a; a.prepare (48000);
    auto v = play (a, sig::sine (1000, 0.25, 0.06, 48000), 48000); CHECK_MSG (v[(size_t) pointAt (1000)] > -15, v[(size_t) pointAt (1000)]); // 60 ms
    v = play (a, sig::sine (1000, 0.25, 0.3, 48000), 48000); const float full = v[(size_t) pointAt (1000)];
    v = play (a, sig::silence (0.2, 48000), 48000); const float later = v[(size_t) pointAt (1000)];
    INFO ("falls " << full - later << " dB in 0.2 s"); CHECK (full - later > 2); CHECK (full - later < 15);
    v = play (a, sig::silence (6, 48000), 48000); CHECK (highest (v) == Analyser::kFloorDb);
    // a low note is visible after a tenth of a second
    v = play (a, sig::sine (41.2, 0.25, 0.12, 48000), 48000); CHECK_MSG (v[(size_t) pointAt (41.2)] > -24, v[(size_t) pointAt (41.2)]);
}

TEST (falls_the_same_way_at_any_picture_rate)
{
    double after[2];
    for (int k : { 0, 1 })
    {
        Analyser a; a.prepare (48000); play (a, sig::sine (1000, 0.25, 0.5, 48000), 48000);
        const int n = k ? 400 : 1600; const Buffer zero ((size_t) n, 0.0f);
        for (int i = 0; i < 16000 / n; ++i) { a.push (zero.data(), n); a.update (n / 48000.0); }
        after[k] = a.update (0.0)[(size_t) pointAt (1000)];
    }
    CHECK_NEAR (after[0], after[1], 1.0);
}

TEST (audio_that_stops_does_not_freeze_the_picture)
{
    Analyser a; a.prepare (48000); play (a, sig::sine (100, 0.5, 0.5, 48000), 48000);
    CHECK (highest (a.update (0.0)) > -7);
    for (int i = 0; i < 60 * 6; ++i) a.update (kPicture);
    CHECK (highest (a.update (kPicture)) == Analyser::kFloorDb);
}

TEST (broken_samples_leave_no_trace)
{
    Analyser a; a.prepare (48000);
    Buffer bad (4800, std::nanf ("")); for (size_t i = 0; i < bad.size(); i += 3) bad[i] = INFINITY;
    auto v = play (a, bad, 48000); CHECK (sig::allFinite (v));
    v = play (a, sig::sine (440, 0.25, 6.0, 48000), 48000); CHECK_NEAR (highest (v), -12, 1); CHECK (v[0] < -70);
}

TEST (long_pauses_between_pictures)
{
    Analyser a; a.prepare (192000); const auto x = sig::sine (55, 0.25, 4.0, 192000);
    a.push (x.data(), (int) x.size()); // much more than the queue holds
    for (int i = 0; i < 5; ++i) CHECK (sig::allFinite (a.update (1.0)));
    const auto v = play (a, x, 192000); CHECK_NEAR (highest (v), -12, 1);
    CHECK (sig::allFinite (a.update (-5.0)) && sig::allFinite (a.update (1e9)) && sig::allFinite (a.update (std::nan (""))));
}

TEST (sample_rate_changes_while_running)
{
    Analyser a;
    for (double sr : { 48000.0, 192000.0, 44100.0, 96000.0 }) { a.prepare (sr); const auto v = play (a, sig::sine (300, 0.25, 1.0, sr), sr); CHECK_NEAR (highest (v), -12, 1); CHECK_NEAR (v[(size_t) pointAt (300)], -12, 1.5); }
    a.prepare (0); CHECK (sig::allFinite (a.update (kPicture))); a.prepare (std::nan ("")); CHECK (sig::allFinite (a.update (kPicture)));
}

TEST (two_threads_and_cost)
{
    Analyser a; a.prepare (48000); std::atomic<bool> stop { false };
    std::thread audio ([&] { const auto x = sig::noise (0.3, 1.0, 48000); size_t pos = 0; audioThread = true; while (! stop) { a.push (x.data() + pos, 64); pos = (pos + 64) % 47000; std::this_thread::yield(); } audioThread = false; });
    bool finite = true; for (int i = 0; i < 200; ++i) { finite = finite && sig::allFinite (a.update()); std::this_thread::sleep_for (std::chrono::milliseconds (1)); }
    stop = true; audio.join(); CHECK (finite); CHECK_MSG (onAudioThread == 0, onAudioThread);
    for (double sr : { 48000.0, 192000.0 })
    {
        Analyser b; b.prepare (sr); const auto x = sig::noise (0.3, 1.0, sr); const auto n = (int) (sr * kPicture); double best = 1e9;
        for (int i = 0; i < 50; ++i) { b.push (x.data() + i * n, n); const auto start = std::chrono::steady_clock::now(); b.update (kPicture); best = std::min (best, 1000 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count()); }
        INFO ("one picture at " << sr << " Hz costs " << best << " ms"); CHECK (best < 2);
    }
}
