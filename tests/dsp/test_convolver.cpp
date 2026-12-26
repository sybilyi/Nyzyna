// SOURCES: Convolver.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Convolver.h"
#include <chrono>
#include <cstdlib>
#include <new>
using namespace nyz;
using sig::Buffer;

static std::atomic<long long> allocations { 0 };
void* operator new (std::size_t n)
{
    ++allocations;
    if (void* p = std::malloc (n > 0 ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
/** Decaying noise with a strong first tap, like a cabinet response. */
Buffer response (int length, std::uint32_t seed = 7)
{
    auto h = sig::noise (0.1, length / 48000.0, 48000, seed);
    for (size_t i = 0; i < h.size(); ++i) h[i] *= (float) std::exp (-6.0 * (double) i / length);
    h[0] = 0.5f;
    return h;
}

std::vector<double> ideal (const Buffer& x, const Buffer& h)
{
    std::vector<double> y (x.size(), 0.0);
    for (size_t k = 0; k < h.size(); ++k)
        for (size_t i = k; i < x.size(); ++i) y[i] += (double) h[k] * x[i - k];
    return y;
}

template <typename A, typename B>
double errorDb (const A& a, const B& b)
{
    double e = 0, r = 0;
    for (size_t i = 0; i < a.size(); ++i) { const double d = (double) a[i] - (double) b[i]; e += d * d; r += (double) b[i] * (double) b[i]; }
    return 10 * std::log10 (std::max (e, 1e-300) / r);
}

struct Swap { size_t at; const ConvKernel* next; };

/** One input, one voice, the loop from the class comment. */
Buffer run (Convolver& c, const Buffer& x, std::vector<int> blocks = { 512 }, std::vector<Swap> swaps = {}, size_t* started = nullptr)
{
    Buffer y (x.size());
    size_t next = 0, pos = 0, b = 0;
    while (pos < x.size())
    {
        const size_t end = std::min (x.size(), pos + (size_t) blocks[b++ % blocks.size()]);
        while (pos < end)
        {
            if (next < swaps.size() && pos >= swaps[next].at && c.canSwap())
            {
                if (started) *started = pos;
                c.swap ({ swaps[next++].next, nullptr, nullptr, nullptr });
            }
            const int n = (int) std::min (end - pos, (size_t) c.room());
            c.write (x.data() + pos, nullptr, n);
            c.render (0, 0, y.data() + pos);
            c.advance();
            pos += (size_t) n;
        }
    }
    return y;
}
}

TEST (C7_equals_direct_convolution_for_every_block_size)
{
    const auto h = response (3072), x = sig::noise (0.5, 0.35, 48000);
    const auto want = ideal (x, h);
    const ConvKernel k (h);
    std::vector<int> random;
    std::uint32_t seed = 5;
    for (int i = 0; i < 97; ++i) { seed = seed * 1664525u + 1013904223u; random.push_back (1 + (int) (seed >> 8) % 700); }
    Buffer first;
    for (auto& blocks : std::vector<std::vector<int>> { { 1 }, { 32 }, { 64 }, { 480 }, { 8192 }, random })
    {
        Convolver c; c.prepare (48000, 3072); c.swap ({ &k }, false);
        const auto y = run (c, x, blocks);
        const double e = errorDb (y, want);
        if (first.empty()) { first = y; INFO ("error " << e << " dB"); }
        CHECK_MSG (e < -120, blocks[0] << ": " << e);
        CHECK_MSG (y == first, blocks[0]); // not one bit depends on the block size
    }
}

TEST (C8_an_impulse_comes_back_at_once)
{
    for (int length : { 1, 63, 64, 65, 128, 1000, 3072, 9600 })
    {
        const auto h = response (length);
        const ConvKernel k (h);
        for (size_t at : { size_t (0), size_t (1), size_t (63), size_t (200) })
        {
            Buffer x (16384, 0.0f), want (16384, 0.0f); x[at] = 1;
            std::copy (h.begin(), h.end(), want.begin() + (std::ptrdiff_t) at);
            Convolver c; c.prepare (48000, 9600); c.swap ({ &k }, false);
            const auto y = run (c, x, { 100 });
            CHECK_MSG (errorDb (y, want) < -120, length << " taps at " << at << ": " << errorDb (y, want));
            CHECK (y[at] == h[0]);
        }
    }
}

TEST (C9_reloading_the_same_response_is_inaudible)
{
    const auto h = response (3072), x = sig::noise (0.5, 0.4, 48000);
    const ConvKernel a (h), b (h), c2 (h);
    Convolver c; c.prepare (48000, 3072); c.swap ({ &a }, false);
    const auto y = run (c, x, { 480 }, { { 3000, &b }, { 3001, &c2 }, { 9000, &a } });
    const double e = errorDb (y, ideal (x, h));
    INFO ("error " << e << " dB");
    CHECK (e < -120);
}

TEST (C10_fade_equals_the_ideal_mix)
{
    const auto h1 = response (3072, 1), h2 = response (2048, 99), x = sig::noise (0.5, 0.4, 48000);
    const ConvKernel a (h1), b (h2);
    for (double sr : { 48000.0, 44100.0, 192000.0 })
    {
        Convolver c; c.prepare (sr, 3072); c.swap ({ &a }, false);
        size_t start = 0;
        const auto y = run (c, x, { 333 }, { { 5000, &b } }, &start);
        CHECK (start >= 5000 && start < 5064 && start % 64 == 0);
        const double length = std::round (1024 * sr / 48000 / 64) * 64;
        const auto y1 = ideal (x, h1), y2 = ideal (x, h2);
        std::vector<double> want (x.size());
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double g = i < start ? 0.0 : std::min (1.0, (double) (i - start + 1) / length);
            want[i] = g * y2[i] + (1 - g) * y1[i];
        }
        const double e = errorDb (y, want);
        INFO (sr << " Hz: error " << e << " dB");
        CHECK (e < -120);
        CHECK (! c.isFading());
    }
}

TEST (silence_is_a_response_too)
{
    const auto h = response (500), x = sig::noise (0.5, 0.2, 48000);
    const ConvKernel k (h);
    Convolver c; c.prepare (48000, 3072);
    auto y = run (c, x); CHECK (sig::peak (y) == 0); // nothing loaded
    y = run (c, x, { 512 }, { { 0, &k }, { 4000, nullptr } });
    CHECK (sig::peak (y) > 0.1); CHECK (sig::peak (y, 4000 + 64 + 1024) == 0);
}

TEST (voices_and_inputs_are_independent)
{
    const auto h1 = response (3000, 1), h2 = response (700, 2), x0 = sig::noise (0.5, 0.2, 48000, 3), x1 = sig::noise (0.5, 0.2, 48000, 4);
    const ConvKernel a (h1), b (h2);
    Convolver c; c.prepare (48000, 3072); c.swap ({ &a, &b, &a, nullptr }, false);
    CHECK (c.inputsEqual());
    Buffer y[4]; for (auto& v : y) v.assign (x0.size(), 0.0f);
    for (size_t pos = 0; pos < x0.size();)
    {
        const int n = (int) std::min ((size_t) std::min (c.room(), 50), x0.size() - pos);
        c.write (x0.data() + pos, x1.data() + pos, n);
        c.render (0, 0, y[0].data() + pos); c.render (1, 1, y[1].data() + pos); c.render (2, 1, y[2].data() + pos);
        c.advance(); pos += (size_t) n;
    }
    CHECK (errorDb (y[0], ideal (x0, h1)) < -120); CHECK (errorDb (y[1], ideal (x1, h2)) < -120); CHECK (errorDb (y[2], ideal (x1, h1)) < -120);
    CHECK (! c.inputsEqual());
}

TEST (a_voice_may_rest_and_change_its_input)
{
    const auto h = response (3072), x0 = sig::noise (0.5, 0.3, 48000, 3), x1 = sig::noise (0.5, 0.3, 48000, 4);
    const ConvKernel k (h);
    Convolver c; c.prepare (48000, 3072); c.swap ({ &k }, false);
    const auto w0 = ideal (x0, h), w1 = ideal (x1, h);
    double worst = 0;
    for (size_t pos = 0; pos < x0.size();)
    {
        const int n = (int) std::min ((size_t) std::min (c.room(), 37), x0.size() - pos);
        c.write (x0.data() + pos, x1.data() + pos, n);
        const size_t phase = pos / 1000 % 3;
        float y[64];
        if (phase < 2)
        {
            c.render (0, (int) phase, y);
            for (int i = 0; i < n; ++i) worst = std::max (worst, std::abs (y[i] - (phase == 0 ? w0 : w1)[pos + (size_t) i]));
        }
        c.advance(); pos += (size_t) n;
    }
    CHECK_MSG (worst < 1e-5, worst);
}

TEST (equal_inputs_are_noticed_after_the_whole_memory)
{
    const auto h = response (3072), x0 = sig::noise (0.5, 0.4, 48000, 3), x1 = sig::noise (0.5, 0.4, 48000, 4);
    const ConvKernel k (h);
    Convolver c; c.prepare (48000, 3072); c.swap ({ &k, &k }, false);
    int until = 0; double worst = 0;
    for (size_t pos = 0; pos + 64 <= x0.size(); pos += 64)
    {
        const bool twin = pos >= 6400;
        c.write (x0.data() + pos, twin ? nullptr : x1.data() + pos, 64);
        float y0[64], y1[64]; c.render (0, 0, y0); c.render (1, 1, y1);
        if (c.inputsEqual()) for (int i = 0; i < 64; ++i) worst = std::max (worst, (double) std::abs (y0[i] - y1[i]));
        else if (twin) ++until;
        c.advance();
    }
    CHECK (worst == 0); CHECK_MSG (until >= 47 && until <= 60, until);
}

TEST (reset_forgets_the_sound_and_ends_a_fade)
{
    const auto h1 = response (3072, 1), h2 = response (3072, 2), x = sig::noise (0.5, 0.1, 48000);
    const ConvKernel a (h1), b (h2);
    Convolver c; c.prepare (48000, 3072); c.swap ({ &a }, false);
    run (c, x); c.reset();
    CHECK (sig::peak (run (c, Buffer (5000, 0.0f))) == 0);
    c.reset(); c.swap ({ &b }); run (c, Buffer (100, 0.1f)); CHECK (c.isFading());
    c.reset(); CHECK (c.canSwap());
    CHECK (errorDb (run (c, x), ideal (x, h2)) < -120);
}

TEST (cost_and_no_allocation)
{
    using Clock = std::chrono::steady_clock;
    const auto h = response (3072);
    const ConvKernel a (h), b (h);
    const auto x = sig::noise (0.5, 2.0, 48000); Buffer y (x.size());
    Convolver c; c.prepare (48000, 9600); c.swap ({ &a, &a, &a, &a }, false);
    double best = 1e9;
    for (int pass = 0; pass < 5; ++pass)
    {
        const auto before = allocations.load(); const auto start = Clock::now();
        bool other = false;
        for (size_t pos = 0; pos + 64 <= x.size(); pos += 64)
        {
            if (c.canSwap() && pos % 4096 == 0) { other = ! other; const auto* k = other ? &b : &a; c.swap ({ k, k, k, k }); }
            c.write (x.data() + pos, x.data() + (x.size() - 64 - pos), 64);
            for (int v = 0; v < 4; ++v) c.render (v, v % 2, y.data() + pos);
            c.advance();
        }
        best = std::min (best, 100 * std::chrono::duration<double> (Clock::now() - start).count() / 2.0);
        const auto made = allocations.load() - before; CHECK (made == 0);
    }
    INFO ("two inputs, four voices, a new response every 85 ms: " << best << " % of real time at 48 kHz");
    CHECK (best < 4);
}
