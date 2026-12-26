// Nyzyna Capture. The example models come with NeuralAmpModelerCore (third_party, never delivered).
#include "../../src/dsp/AmpCapture.h"
#include "../harness/Capture.h"
#include "../harness/Signal.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <thread>

using namespace nyz;
using sig::Buffer;

// Every use of the heap by the thread that plays the audio is counted.
static thread_local bool onAudioThread = false;
static std::atomic<int> heapUses { 0 };
void* operator new (std::size_t n)
{
    if (onAudioThread) ++heapUses;
    if (void* p = std::malloc (n > 0 ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { if (onAudioThread && p != nullptr) ++heapUses; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }

namespace
{
using examples::fileText;

AmpCapture::ModelPointer parse (const std::string& text, std::string* why = nullptr)
{
    std::string error;
    auto m = AmpCapture::read (text.data(), text.size(), error);
    CHECK_MSG ((m == nullptr) == ! error.empty(), error);
    if (why != nullptr)
        *why = error;
    return m;
}

constexpr AmpCapture::Params kPlain { true, 0.0f, 0.0f, false };

struct Rig
{
    AmpCapture amp;
    double sr;
    std::vector<int> blocks { 64 };
    std::function<void (size_t at)> before;
    bool background = false; // true: the test builds by itself

    Rig (const AmpCapture::ModelPointer& m, double rate = 48000.0, AmpCapture::Params p = kPlain) : sr (rate)
    {
        amp.setModel (m);
        amp.setParams (p);
        amp.prepare ({ rate, 512 });
        amp.reset();
    }

    Buffer run (Buffer x)
    {
        const ScopedFlushDenormals flush;
        for (size_t at = 0, k = 0; at < x.size();)
        {
            const int n = (int) std::min ((size_t) blocks[k++ % blocks.size()], x.size() - at);
            if (before) before (at);
            if (! background) amp.buildNow();
            onAudioThread = true;
            amp.process ({ { x.data() + at, nullptr }, 1, n });
            onAudioThread = false;
            at += (size_t) n;
        }
        return x;
    }
};

double errorDb (const Buffer& a, const Buffer& b, size_t from = 0)
{
    double d = 0, r = 0;
    for (size_t i = from; i < std::min (a.size(), b.size()); ++i) { d += std::pow ((double) a[i] - b[i], 2); r += std::pow ((double) b[i], 2); }
    return 10 * std::log10 (std::max (d, 1e-30) / std::max (r, 1e-30));
}

/** The samples of a mono WAV with 24 bit or 32 bit float. */
Buffer wav (const std::string& path)
{
    const auto f = fileText (path);
    Buffer x;
    int bits = 0;
    for (size_t at = 12; at + 8 <= f.size();)
    {
        std::uint32_t size = 0;
        std::memcpy (&size, f.data() + at + 4, 4);
        const auto* p = reinterpret_cast<const std::uint8_t*> (f.data()) + at + 8;
        if (f.compare (at, 4, "fmt ") == 0) bits = p[14];
        if (f.compare (at, 4, "data") == 0)
            for (size_t i = 0; i + (size_t) bits / 8 <= size; i += (size_t) bits / 8)
            {
                float v = 0.0f;
                if (bits == 32) std::memcpy (&v, p + i, 4);
                else v = (float) ((std::int32_t) ((std::uint32_t) p[i] << 8 | (std::uint32_t) p[i + 1] << 16 | (std::uint32_t) p[i + 2] << 24) / 2147483648.0);
                x.push_back (v);
            }
        at += 8 + size + (size & 1);
    }
    return x;
}

/** Loudest 1 ms of what a steep high-pass leaves, in dB: a click is broadband. */
double click (const Buffer& b, double sr, size_t from, size_t to)
{
    const auto win = (size_t) (0.001 * sr);
    double worst = 0.0, acc = 0.0;
    size_t n = 0;
    for (size_t i = std::max<size_t> (from, 4); i < std::min (to, b.size()); ++i)
    {
        const double y = ((double) b[i] - 4.0 * b[i - 1] + 6.0 * b[i - 2] - 4.0 * b[i - 3] + b[i - 4]) / 16.0;
        acc += y * y;
        if (++n == win)
        {
            worst = std::max (worst, acc / (double) win);
            acc = 0.0;
            n = 0;
        }
    }
    return 10.0 * std::log10 (worst + 1e-30);
}

std::string replaced (std::string s, const std::string& a, const std::string& b)
{
    const auto at = s.find (a);
    CHECK_MSG (at != std::string::npos, a);
    return at == std::string::npos ? s : s.replace (at, a.size(), b);
}
}

// A1
TEST (capture_sounds_like_the_library)
{
    const auto folder = std::filesystem::temp_directory_path() / "nyzyna_capture_test";
    std::filesystem::create_directories (folder);
    const std::string input = NYZ_NAM_DIR "/example_audio/input.wav";
    const auto x = wav (input);
    CHECK (x.size() == 96000);
    for (const std::string name : { "wavenet_a1_standard", "A2", "lstm", "wavenet_condition_dsp", "wavenet_a2_feature_test" })
    {
        const auto out = (folder / (name + ".wav")).string();
        const auto command = "\"\"" NYZ_NAM_RENDER "\" \"" + examples::path (name) + "\" \"" + input + "\" \"" + out + "\" 2>nul >nul\"";
        CHECK (std::system (command.c_str()) == 0);
        auto want = wav (out);
        CHECK (want.size() == x.size() && x[0] == 0.0f);
        // Ours starts at zero whatever the model gives for silence, and lets no direct current through (5 Hz).
        double last = want[0], y = 0.0;
        for (auto& v : want)
        {
            y = v - std::exchange (last, (double) v) + std::exp (-kTwoPi * 5.0 / 48000.0) * y;
            v = (float) y;
        }

        auto m = examples::model (name);
        AmpCapture::Params p = kPlain;
        if (AmpCapture::info (*m).knowsLevel) // the tool knows nothing of levels
            p.input = (float) (AmpCapture::info (*m).level - AmpCapture::kFullScaleDbu);
        for (const auto& blocks : { std::vector<int> { 64 }, std::vector<int> { 1, 512, 7, 100, 33 } })
        {
            Rig r (m, 48000.0, p);
            r.blocks = blocks;
            CHECK (r.amp.latencySamples() == 0);
            const double error = errorDb (r.run (x), want);
            INFO (name << ": " << error << " dB, load " << 100.0 * r.amp.load() << " %");
            CHECK_MSG (error < -100.0, name << ": " << error);
        }
    }
}

// A2, and the reported delay
TEST (capture_sounds_the_same_at_every_rate)
{
    const std::vector<double> tones { 41.0, 100.0, 400.0, 1000.0, 2500.0, 5000.0, 8000.0, 10000.0 };
    const auto m = examples::model ("wavenet_a1_standard");
    struct Line { double gain, phase; };
    const auto measure = [&] (double sr)
    {
        std::vector<Line> all;
        for (const double f : tones)
        {
            Rig r (m, sr);
            const auto x = sig::sine (f, 0.05, 0.5, sr);
            const auto y = r.run (x);
            std::complex<double> a = 0.0, b = 0.0;
            for (size_t i = y.size() / 2; i < y.size(); ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (kTwoPi * (double) (i - y.size() / 2) / (double) (y.size() / 2));
                const auto e = std::polar (w, -kTwoPi * f * (double) i / sr);
                a += e * (double) x[i];
                b += e * (double) y[i];
            }
            const auto h = b / a * std::polar (1.0, kTwoPi * f * r.amp.latencySamples() / sr);
            all.push_back ({ gainToDb (std::abs (h)), std::arg (h) });
        }
        return all;
    };
    const auto want = measure (48000.0);
    for (const double sr : { 44100.0, 88200.0, 96000.0, 192000.0, 47999.0 })
    {
        const auto got = measure (sr);
        double worst = 0.0, turn = 0.0;
        for (size_t i = 0; i < tones.size(); ++i)
        {
            worst = std::max (worst, std::abs (got[i].gain - want[i].gain));
            turn = std::max (turn, std::abs (std::remainder (got[i].phase - want[i].phase, kTwoPi)));
        }
        Rig r (m, sr);
        INFO (sr << " Hz: " << worst << " dB, " << turn << " rad, delay " << r.amp.latencySamples() << " samples");
        CHECK_MSG (worst < 0.5, sr << ": " << worst);
        CHECK_MSG (turn < 0.05, sr << ": " << turn);
        CHECK (r.amp.latencySamples() > 0 && r.amp.latencySamples() <= r.amp.maxLatencySamples());
        CHECK (r.amp.latencySamples() < 0.003 * sr);
    }
}

TEST (capture_does_not_care_about_block_lengths)
{
    const auto m = examples::model ("A2");
    const auto x = sig::pluck (55.0, 0.4, 0.7, 44100.0);
    for (const double sr : { 44100.0, 192000.0 })
    {
        Rig a (m, sr), b (m, sr);
        b.blocks = { 1, 3, 512, 17, 256, 1, 1 };
        const double e = errorDb (a.run (x), b.run (x));
        CHECK_MSG (e < -110.0, sr << ": " << e);
    }
}

TEST (capture_without_a_model_or_power_is_a_wire)
{
    const auto x = sig::pluck (55.0, 0.4, 0.5, 44100.0);
    Rig none (nullptr, 44100.0);
    CHECK (none.amp.latencySamples() == 0 && none.amp.load() == 0.0f);
    CHECK (none.run (x) == x);

    auto p = kPlain;
    p.power = false;
    Rig off (examples::model ("A2"), 44100.0, p);
    const auto late = (size_t) off.amp.latencySamples();
    CHECK (late > 0);
    const auto y = off.run (x);
    bool same = true;
    for (size_t i = late; i < x.size(); ++i)
        same = same && y[i] == x[i - late];
    CHECK (same);
}

TEST (capture_levels)
{
    const auto text = fileText (examples::path ("A2"));
    const auto m = parse (text);
    const auto& i = AmpCapture::info (*m);
    CHECK (i.knowsLevel && ! i.hasCabinet && i.sampleRate == 48000.0);
    CHECK_NEAR (i.level, 14.76, 1e-6);
    CHECK (AmpCapture::info (*parse (replaced (text, "\"input_level_dbu\": 14.76", "\"gear_type\": \"amp_cab\""))).hasCabinet);

    const auto x = sig::pluck (55.0, 0.2, 0.5, 48000.0);
    const auto plain = Rig (m).run (x);
    auto p = kPlain;
    p.output = 6.0f;
    CHECK_NEAR (sig::rmsDb (Rig (m, 48000.0, p).run (x)) - sig::rmsDb (plain), 6.0, 0.01);
    p = kPlain;
    p.normalize = true;
    for (const char* name : { "wavenet_a1_standard", "A2", "wavenet_a2_feature_test" }) // whatever the file says about itself
    {
        Buffer line;
        for (const double f : { 41.2, 61.7, 55.0, 98.0 })
        {
            const auto one = sig::pluck (f, 0.06, 0.25, 48000.0);
            line.insert (line.end(), one.begin(), one.end());
        }
        const double got = sig::rmsDb (Rig (examples::model (name), 48000.0, p).run (line));
        INFO (name << ": " << got << " dB RMS from " << sig::rmsDb (line));
        CHECK_NEAR (got, AmpCapture::kLoudness, 5.0); // another line than the one it measures with; the app tests use the real test bass
    }
    // Input 0 dB of a file without a level equals the calibrated one turned back by its difference.
    p = kPlain;
    p.input = (float) (14.76 - AmpCapture::kFullScaleDbu);
    const auto uncalibrated = parse (replaced (text, "\"input_level_dbu\": 14.76", "\"input_level_dbu\": null"));
    CHECK (! AmpCapture::info (*uncalibrated).knowsLevel);
    CHECK (errorDb (Rig (m, 48000.0, p).run (x), Rig (uncalibrated).run (x)) < -90.0);
}

// A3: everything that can be switched while a note sounds, with the builder on its own thread
TEST (capture_changes_without_clicks_or_heap)
{
    const std::array<AmpCapture::ModelPointer, 3> models { examples::model ("wavenet_a1_standard"), examples::model ("A2"), nullptr };
    for (const double sr : { 48000.0, 44100.0 })
    {
        auto p = kPlain;
        p.normalize = true;
        Rig r (models[0], sr, p);
        r.background = true;
        const auto x = sig::sine (55.0, 0.2, 3.0, sr);
        size_t step = 0;
        std::vector<size_t> moments;
        r.before = [&] (size_t at)
        {
            if (at % 640 == 0) // 13 ms, as the thread of the program does it
                r.amp.buildPending();
            if (at < (size_t) (0.25 * sr) * (step + 1))
                return;
            moments.push_back (at);
            switch (step++ % 6)
            {
                case 0: r.amp.setModel (models[1]); break;
                case 1: p.power = false; r.amp.setParams (p); break;
                case 2: p.power = true; r.amp.setParams (p); break;
                case 3: r.amp.setModel (models[2]); break;
                case 4: r.amp.setModel (models[0]); break;
                case 5: p.normalize = ! p.normalize; p.input = 6.0f; p.output = -6.0f; r.amp.setParams (p); break;
            }
        };
        heapUses = 0;
        const auto y = r.run (x);
        CHECK_MSG (heapUses == 0, heapUses);
        CHECK (moments.size() >= 10);
        CHECK (sig::allFinite (y));
        // The distorted model, started by change 4, answers even a note that swells within 20 ms with a rough start of its own.
        double own = -80.0;
        for (int phase = 0; phase < 8; ++phase)
        {
            auto swell = sig::sine (55.0, 0.2, 0.2, sr, 0.25 * kPi * phase);
            for (size_t i = 0; i < (size_t) (0.02 * sr); ++i)
                swell[i] *= (float) ((double) i / (0.02 * sr));
            own = std::max (own, click (Rig (models[0], sr, p).run (swell), sr, 4, swell.size()));
        }
        double worst = -300.0;
        for (const auto& at : moments)
        {
            const double quiet = std::max (click (y, sr, at - 6000, at), click (y, sr, at + 5000, at + 10000));
            const double loud = click (y, sr, at, at + 5000);
            INFO (&at - moments.data() << ": " << loud << " dB, before and after " << quiet << " dB");
            worst = std::max (worst, loud - std::max (quiet, (&at - moments.data()) % 6 == 4 ? own : -80.0));
        }
        INFO (sr << " Hz: loudest moment of a change is " << worst << " dB over the note itself");
        CHECK_MSG (worst < 6.0, worst);
    }
}

TEST (capture_wakes_up_clean)
{
    const auto m = examples::model ("wavenet_a1_standard");
    const auto x = sig::pluck (82.4, 0.5, 0.5, 48000.0);
    const auto want = Rig (m).run (x);
    Rig r (m);
    r.run (sig::noise (0.8, 0.3, 48000.0));
    r.amp.sleep();
    r.amp.buildPending();
    const auto y = r.run (x);
    // Its input opens within 20 ms, and it remembers 8191 samples: from then on nothing of the noise may be left.
    CHECK_MSG (errorDb (y, want, 9200) < -100.0, errorDb (y, want, 9200));
}

// A6
TEST (capture_refuses_what_it_can_not_play)
{
    const auto good = fileText (examples::path ("wavenet_a1_standard")), lstm = fileText (examples::path ("lstm"));
    const auto why = [] (const std::string& text)
    {
        std::string error;
        CHECK (parse (text, &error) == nullptr);
        INFO (error);
        CHECK (error.size() > 10 && error.size() < 90 && error.back() == '.');
        return error;
    };
    CHECK (why ("").find ("not a .nam file") != std::string::npos);
    CHECK (why ("RIFF....WAVE").find ("not a .nam file") != std::string::npos);
    CHECK (why ("{\"name\": 1}").find ("not a .nam file") != std::string::npos);
    CHECK (why ("[1, 2, 3]").find ("not a .nam file") != std::string::npos);
    CHECK (why (good.substr (0, good.size() / 2)).find ("damaged") != std::string::npos);
    CHECK (why (std::string (AmpCapture::kMaxBytes + 1, ' ')).find ("10 MB") != std::string::npos);
    CHECK (why (replaced (good, "0.5.0", "0.9.0")).find ("0.9.0") != std::string::npos);
    CHECK (why (replaced (good, "0.5.0", "banana")).find ("banana") != std::string::npos);
    CHECK (why (replaced (good, "WaveNet", "ConvNet")).find ("ConvNet") != std::string::npos);
    why (replaced (lstm, "\"architecture\": \"LSTM\"", "\"architecture\": \"WaveNet\""));
    why (std::string (200000, '['));

    // Weights missing or too many: the library itself would read on past the end.
    const auto at = good.rfind ("\"weights\"");
    const auto open = good.find ('[', at), comma = good.find (',', open), close = good.find (']', open);
    CHECK (at != std::string::npos);
    why (good.substr (0, open + 1) + good.substr (comma + 1));
    why (good.substr (0, open + 1) + "0.5]" + good.substr (close + 1));
    why (good.substr (0, open + 1) + "]" + good.substr (close + 1));
    why (good.substr (0, open + 1) + "1.0, " + good.substr (open + 1));
    why (good.substr (0, open + 1) + "\"x\"" + good.substr (comma));
    why (good.substr (0, open + 1) + "1e39" + good.substr (comma));
}

TEST (capture_survives_changed_files)
{
    // One number or one letter of a small model changed at random, thousands of times. It may play or refuse, never crash.
    std::uint32_t seed = 7;
    const auto random = [&] (size_t n) { seed = seed * 1664525u + 1013904223u; return (size_t) (seed >> 8) % n; };
    int plays = 0, refused = 0;
    for (const std::string name : { "wavenet", "lstm", "wavenet_condition_dsp", "wavenet_a2_feature_test", "slimmable_wavenet", "slimmable_container" })
    {
        const auto good = fileText (examples::path (name));
        CHECK_MSG (parse (good) != nullptr, name);
        const auto weights = good.find ("\"weights\"");
        for (int round = 0; round < 500; ++round)
        {
            auto bad = good;
            for (size_t changes = 1 + random (2); changes > 0; --changes)
            {
                const auto at = random (round % 4 == 0 ? bad.size() : std::max<size_t> (weights, 300));
                static const char* const kValues[] { "0", "-1", "2", "3", "7", "1000", "999999999", "1e30", "null", "[]", "{}", "true", "\"\"", "9", "16" };
                const auto digit = bad.find_first_of ("0123456789", at);
                if (random (4) == 0) bad[at] = (char) (32 + random (95));
                else if (digit != std::string::npos)
                {
                    const auto end = bad.find_first_not_of ("0123456789.e-+", digit);
                    bad.replace (digit, end - digit, kValues[random (std::size (kValues))]);
                }
            }
            std::string error;
            const auto m = AmpCapture::read (bad.data(), bad.size(), error);
            if (m == nullptr) { ++refused; continue; }
            ++plays;
            if (plays % 8 == 0)
                CHECK (sig::allFinite (Rig (m, 44100.0).run (sig::noise (0.5, 0.02, 44100.0))));
        }
    }
    INFO (plays << " play, " << refused << " refused");
    CHECK (plays > 100 && refused > 500);
}

TEST (capture_falls_silent_instead_of_exploding)
{
    // An LSTM whose output weight is huge: finite for a quiet note, infinite for a loud one.
    const auto text = fileText (examples::path ("wavenet"));
    const auto open = text.find ('[', text.rfind ("\"weights\"")), close = text.find (']', open);
    const auto last = text.rfind (',', close);
    const auto m = parse (text.substr (0, last + 1) + " 3e37" + text.substr (close)); // head_scale
    if (m == nullptr)
        return;
    Rig r (m);
    auto x = sig::sine (110.0, 0.0, 0.6, 48000.0);
    for (size_t i = 9600; i < 14400; ++i)
        x[i] = 60.0f * (float) std::sin (0.3 * (double) i);
    const auto y = r.run (x);
    CHECK (sig::allFinite (y));
    CHECK (sig::peak (y) <= 64.0);
}

// The interface reads a file while the background thread builds the one before it, and a host may hold many plug-ins.
TEST (capture_reads_and_builds_side_by_side)
{
    std::atomic<int> good { 0 };
    std::vector<std::thread> all;
    for (int t = 0; t < 6; ++t)
        all.emplace_back ([&good, t]
        {
            for (int k = 0; k < 6; ++k)
            {
                const auto file = examples::fileText (examples::path ((t + k) % 3 == 0 ? "A2" : (t + k) % 3 == 1 ? "wavenet_a1_standard" : "lstm"));
                std::string error;
                const auto m = AmpCapture::read (file.data(), file.size(), error);
                AmpCapture amp;
                amp.setModel (m);
                amp.prepare ({ 48000.0, 128 });
                good += m != nullptr && amp.load() > 0.0f;
            }
        });
    for (auto& t : all)
        t.join();
    CHECK (good == 36);
}

TEST (capture_starts_while_the_sound_card_runs)
{
    // The real arrangement: one thread plays, one builds, one chooses files.
    const std::array<AmpCapture::ModelPointer, 3> models { examples::model ("wavenet"), examples::model ("lstm"), examples::model ("wavenet_a2_feature_test") };
    Rig r (nullptr);
    r.background = true;
    std::atomic<bool> stop { false };
    std::thread builder ([&] { while (! stop) { r.amp.buildPending(); std::this_thread::sleep_for (std::chrono::milliseconds (1)); } });
    std::thread player ([&] { for (int i = 0; ! stop; ++i) { r.amp.setModel (models[(size_t) i % 3]); std::this_thread::sleep_for (std::chrono::microseconds (2700)); } });
    Buffer all;
    for (int i = 0; i < 60; ++i)
    {
        const auto y = r.run (sig::noise (0.3, 0.05, 48000.0));
        if (i % 7 == 3) r.amp.sleep();
        if (i % 11 == 5) r.amp.reset();
        all.insert (all.end(), y.begin(), y.end());
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    }
    stop = true;
    builder.join();
    player.join();
    CHECK (sig::allFinite (all) && sig::peak (all) > 0.0);
}
