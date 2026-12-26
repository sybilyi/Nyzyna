#pragma once
#include "Tuner.h" // pitch::dot and peak interpolation
#include "core/DelayLine.h"
#include "core/Smooth.h"

namespace nyz
{

/** Pitch shifter, -12..+12 semitones, for single notes and simple chords.

    One read position moves through a delay line at the new speed. When it runs out of room it jumps by a whole number of
    periods and the two positions are crossfaded; the jump is the lag at which the sound matches itself best, measured
    below 200 Hz (below 900 Hz right after a pick, when only a few ms of the note exist). At every pick the read position is moved right behind the attack, so a pick is heard after 3 to 12 ms
    although a splice needs 40 ms of memory. A frequency-domain shifter would need 85 to 170 ms for the same notes.

    Both channels share one read position, otherwise the stereo image would wander.
*/
class Transposer
{
public:
    struct Params { int semitones = 0; }; // -12..12

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

    /** Delay of a pick at the interval set last; 0 at 0 semitones. Any thread. */
    int latencySamples() const noexcept { return latencyOf (target.load (std::memory_order_relaxed)); }

    /** The largest latencySamples() of all intervals. Valid after prepare(). */
    int maxLatencySamples() const noexcept { return *std::max_element (latencies.begin(), latencies.end()); }

private:
    static constexpr int kThin = 512, kCells = 50; // kThin: a power of two, 128 ms at 4 kHz

    struct Channel
    {
        DelayLine wave;
        BiquadState low1, low2, wide1, wide2;
        // Copies at about 4 kHz for the search, written twice so that any window is contiguous: one below 200 Hz, one below 900 Hz.
        std::array<float, 2 * kThin> thin {}, wide {};
    };

    /** Finds the attack of a note: the energy above a corner frequency against the last 50 ms. */
    struct Onset
    {
        BiquadCoefs high;
        std::array<BiquadState, kMaxChannels> state;
        std::array<double, kCells> cells {}; // loudest moment of each ms
        double coef = 0.0, rise = 2.0, energy = 0.0, top = 0.0, loudest = 0.0, softest = 0.0;
        int pos = 0, phase = 0, length = 48;

        void prepare (double sampleRate, double corner, double averageMs, double riseFactor) noexcept;
        void reset() noexcept;
        bool process (const std::array<double, kMaxChannels>& x, int numCh) noexcept;
    };

    struct Jump { double distance = 0.0, match = 0.0; };

    int latencyOf (int semitones) const noexcept { return latencies[(size_t) (semitones + 12)]; }
    double landing (double ratio) const noexcept;
    void listen (const std::array<double, kMaxChannels>& x, int numCh) noexcept;
    void start() noexcept;
    void land() noexcept;
    void splice (int numCh) noexcept;
    Jump search (double shortest, double longest, double window, bool towardsNew, bool useWide, int numCh) const noexcept;
    double similarity (double from, double to, double window, int numCh) const noexcept;
    void beginFade (double newDelay, double length, double match) noexcept;

    std::array<Channel, kMaxChannels> channels;
    std::array<int, 25> latencies {};
    std::atomic<int> target { 0 };

    double sr = 48000.0, ms = 48.0;
    int every = 12, thinPos = 0, thinPhase = 0;
    BiquadCoefs low1, low2, wide1, wide2;

    std::array<Onset, 2> onsets;
    int sincePick = 0;
    bool pick = false;

    // read positions, as delays in samples
    double interval = 0.0, intervalStep = 0.0, ratio = 1.0; // interval in semitones, glides between two settings
    double delay = 0.0, next = 0.0, retry = 0.0;
    bool fading = false;
    int fadePos = 0, fadeLength = 1;
    double fadeMatch = 0.0;
    double heldDelay = 0.0, heldGain = 0.0, ownGain = 1.0; // second voice of a fade that a pick has interrupted
    Ramp wet;
};

} // namespace nyz
