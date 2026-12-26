#pragma once
#include "core/Fft.h"
#include "core/Fifo.h"
#include "core/Filters.h"
#include <chrono>

namespace nyz
{

/** Live spectrum for the screen. The audio thread pushes samples, the interface thread calls update() for every picture.

    Two transforms: 256 ms long below about 600 Hz, so neighbouring low notes stand apart, and 43 ms above, so
    the top follows the playing. A sine of amplitude 1 reads 0 dB.
*/
class Analyser
{
public:
    static constexpr int kPoints = 240;
    static constexpr float kFloorDb = -100.0f;

    /** 20 Hz .. 20 kHz, evenly spaced on a logarithmic scale. */
    static double frequency (int point) noexcept { return 20.0 * std::pow (1000.0, (double) point / (kPoints - 1)); }

    /** Any thread; the interface side follows at its next update(). */
    void prepare (double sampleRate) noexcept { wantedRate.store (sampleRate, std::memory_order_relaxed); }

    /** Audio thread. */
    void push (const float* x, int n) noexcept { fifo.push (x, n); }

    /** Interface thread. One level in dB per point, valid until the next call. */
    const std::vector<float>& update();

    /** The same with a given time since the last call instead of the clock. */
    const std::vector<float>& update (double seconds);

private:
    /** Magnitude spectrum of the newest samples. */
    struct Spectrum
    {
        void prepare (int windowLength, double sampleRate);
        void measure (const std::vector<float>& ring, size_t end);
        double level (double freq) const noexcept;

        RealFft fft;
        std::vector<float> window, frame, magnitude;
        std::vector<std::complex<float>> bins;
        double binsPerHz = 1.0;
    };

    void prepareRate (double sampleRate);
    void take (float x) noexcept;

    SampleFifo fifo { 1 << 17 };
    std::atomic<double> wantedRate { 48000.0 };
    double rate = 0.0;

    Spectrum low, high;
    std::vector<float> ring, slowRing;  // full rate, and thinned out for the low end
    size_t pos = 0, slowPos = 0;
    std::array<BiquadCoefs, 4> thinning;
    std::array<BiquadState, 4> thinningState;
    int keepEvery = 8, untilKept = 0;

    std::vector<float> levels, goal;
    double silentFor = 0.0;
    std::chrono::steady_clock::time_point last {};
};

} // namespace nyz
