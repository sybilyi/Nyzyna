// SOURCES:
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/core/DelayLine.h"
#include "../../src/dsp/core/Fifo.h"
#include "../../src/dsp/core/Filters.h"
#include "../../src/dsp/core/Oversampler.h"
#include "../../src/dsp/core/Smooth.h"
using namespace nyz;

TEST (fft_round_trip_and_bins)
{
    for (int size : { 4, 64, 1024, 8192 })
    {
        RealFft fft (size);
        auto x = sig::noise (0.5, size / 48000.0, 48000);
        std::vector<std::complex<float>> bins ((size_t) fft.numBins());
        std::vector<float> y ((size_t) size);
        fft.forward (x.data(), bins.data());
        fft.inverse (bins.data(), y.data());
        double err = 0;
        for (size_t i = 0; i < x.size(); ++i) err = std::max (err, (double) std::abs (x[i] - y[i]));
        CHECK_MSG (err < 2e-6, size << " error " << err);
        // against the definition of the DFT
        const int k = size / 4 - (size > 4 ? 3 : 0);
        std::complex<double> direct = 0;
        for (int i = 0; i < size; ++i) direct += (double) x[(size_t) i] * std::polar (1.0, -kTwoPi * k * i / size);
        CHECK_MSG (std::abs (direct - std::complex<double> (bins[(size_t) k])) < 1e-3, size);
    }
}

TEST (biquad_designs)
{
    const double sr = 48000;
    CHECK_NEAR (design::lowPass (sr, 1000).magnitudeDb (1000, sr), -3.01, 0.02);
    CHECK_NEAR (design::highPass (sr, 80).magnitudeDb (80, sr), -3.01, 0.02);
    CHECK_NEAR (design::peak (sr, 400, 1, 9).magnitudeDb (400, sr), 9, 0.01);
    CHECK_NEAR (design::lowShelf (sr, 100, -12).magnitudeDb (5, sr), -12, 0.1);
    CHECK_NEAR (design::highShelf (sr, 5000, 12).magnitudeDb (23000, sr), 12, 0.1);
    CHECK_NEAR (design::onePoleLowPass (sr, 500).magnitudeDb (500, sr), -3.01, 0.02);
    CHECK_NEAR (design::onePoleHighPass (sr, 500).magnitudeDb (500, sr), -3.01, 0.02);
}

TEST (svf_matches_theory)
{
    Svf f; f.set (500, 4, 48000);
    auto x = sig::sine (500, 0.1, 0.5, 48000);
    for (auto& v : x) v = (float) f.process (v).bp;
    CHECK_NEAR (gainToDb (sig::tone (x, 500, 48000, 12000) / 0.1), 20 * std::log10 (4.0), 0.05);
}

struct Os { Oversampler os; bool clip = false; void reset() { os.reset(); }
    void process (Audio a) { double* h = os.up (a.ch[0], a.n); if (clip) for (int i = 0; i < a.n * os.factor(); ++i) h[i] = clamp (6 * h[i], -0.5, 0.5); os.down (h, a.ch[0], a.n); } };

TEST (oversampler_is_transparent)
{
    for (int f : { 0, 1, 2, 3 })
    {
        Os o; o.os.prepare (f, 512);
        for (double hz : { 40.0, 1000.0, 10000.0, 20000.0 })
            CHECK_MSG (std::abs (sig::gainAt (o, hz, 48000)) < 0.05, "factor " << (1 << f) << " at " << hz << " Hz: " << sig::gainAt (o, hz, 48000));
        // delay at low frequencies
        o.reset();
        auto x = sig::sine (200, 0.5, 0.2, 48000), y = x; sig::run (o, y);
        std::complex<double> a = 0, b = 0;
        for (size_t i = 4800; i < x.size(); ++i) { auto e = std::polar (1.0, -kTwoPi * 200 * (double) i / 48000); a += e * (double) x[i]; b += e * (double) y[i]; }
        const double delay = -std::arg (b / a) / (kTwoPi * 200) * 48000;
        INFO ("factor " << (1 << f) << " delay " << delay << " samples");
        CHECK (delay >= -0.01 && delay < 8);
    }
}

TEST (oversampler_reduces_aliasing)
{
    double last = 0;
    for (int f : { 0, 1, 2, 3 })
    {
        Os o; o.clip = true; o.os.prepare (f, 512);
        auto x = sig::sine (1234.5, 0.5, 1.0, 48000); sig::run (o, x);
        const double al = sig::aliasDb (x, 1234.5, 48000);
        INFO ("factor " << (1 << f) << " worst alias " << al << " dB");
        CHECK (al < last - 5); last = al;
    }
    CHECK (last < -50); // hard clipping, the worst case; soft stages are far below
}

TEST (delay_line_reads)
{
    DelayLine d; d.prepare (100);
    for (int i = 0; i < 500; ++i) d.write ((float) i);
    CHECK_NEAR (d.at (0), 499, 0); CHECK_NEAR (d.at (100), 399, 0);
    CHECK_NEAR (d.linear (10.25), 488.75, 1e-3); CHECK_NEAR (d.cubic (10.25), 488.75, 1e-3);
}

TEST (switcher_and_fifo)
{
    Switcher s; s.prepare ({ 48000, 256 }); s.snap (false);
    auto x = sig::sine (100, 0.5, 0.2, 48000), ref = x; int resets = 0;
    struct W { Switcher& s; int& r; int t = 0; void process (Audio a) { s.setOn (t++ > 10); s.process (a, [] (Audio b) { for (int i = 0; i < b.n; ++i) b.ch[0][i] *= -1; }, [this] { ++r; }); } } w { s, resets };
    sig::run (w, x, { 256 });
    CHECK (resets == 1); CHECK_NEAR (x[100], ref[100], 0); CHECK_NEAR (x[9000], -ref[9000], 0);
    CHECK (sig::clickDb (x, 48000) < -55);
    SampleFifo f (1024); float v[600] {}; v[5] = 3; f.push (v, 600); f.push (v, 600);
    float o[600]; CHECK (f.pull (o, 600) == 600); CHECK_NEAR (o[5], 3, 0); CHECK (f.available() == 424);
}
