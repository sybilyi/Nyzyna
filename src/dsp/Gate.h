#pragma once
#include "core/Filters.h"
#include "core/Smooth.h"

namespace nyz
{

/** Helpers shared by the dynamics, wah and time blocks. */
namespace fx
{
    /** Largest level of the last few milliseconds. Keeps a detector still between the peaks of a low note. */
    class PeakHold
    {
    public:
        /** Covers at least 7/8 of the given time. */
        void prepare (double sampleRate, double ms) noexcept
        {
            length = std::max (1, (int) std::lround (sampleRate * ms * 0.001 / kCells));
            reset();
        }

        void reset() noexcept
        {
            cells.fill (0.0);
            older = 0.0;
            index = left = 0;
        }

        double process (double level) noexcept
        {
            if (left == 0)
            {
                left = length;
                index = (index + 1) % kCells;
                cells[index] = 0.0;
                older = *std::max_element (cells.begin(), cells.end());
            }
            --left;
            cells[index] = std::max (cells[index], level);
            return std::max (older, cells[index]);
        }

    private:
        static constexpr size_t kCells = 8;
        std::array<double, kCells> cells {};
        double older = 0.0;
        size_t index = 0;
        int length = 1, left = 0;
    };

    /** Knob smoother made of two one-poles: it starts and lands without a corner, so even a jump over the whole range
        makes no tick. */
    class Knob
    {
    public:
        void prepare (double rate, double ms) noexcept { first.prepare (rate, ms); second.prepare (rate, ms); }
        void snap() noexcept { first.snap (first.aim()); second.snap (first.aim()); }
        void target (double v) noexcept { first.target (v); }
        double next() noexcept { second.target (first.next()); return second.next(); }
        double current() const noexcept { return second.current(); }
        double aim() const noexcept { return first.aim(); }
        bool settled() const noexcept { return first.settled() && second.settled(); }

    private:
        Smoothed first, second;
    };
}

/** Noise gate. Opens at once on a peak, closes only after a whole period of the lowest string stayed quiet, so a
    dying note never flutters. Both channels share one detector. An open gate passes the signal bit by bit.
*/
class Gate
{
public:
    struct Params { float threshold = -60.0f; }; // dB, -80..-20

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    struct Channel { BiquadState rumble; OnePole hiss; };

    std::array<Channel, kMaxChannels> channels;
    BiquadCoefs rumble;
    fx::PeakHold recent;
    double threshold = 0.001, recentLevel = 0.0, gain = 0.0;
    double quick = 0.0, gentle = 0.0, opening = 0.0, closing = 0.0;
    int hold = 1, holdLeft = 0;
    bool open = false;
};

} // namespace nyz
