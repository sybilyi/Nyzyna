#pragma once
#include "core/Filters.h"
#include "core/Oversampler.h"
#include "core/Smooth.h"

namespace nyz
{

/** Building blocks of the two drive pedals. */
namespace shaper
{
    /** Memoryless curve stored as straight segments, 64 per octave of (|x| + knee): fine around zero, and still
        covering several decades. Constant beyond the last node, so the integral goes on as a straight line there.

        The integral is the exact one of the straight segments. Interpolating the integral itself would turn into
        audible noise when the anti-aliasing takes the difference of two close values. */
    class SegmentCurve
    {
    public:
        struct Place { int node; double r; };

        /** Not real-time safe. The last node is at knee * (2^octaves - 1). */
        template <typename Function>
        void build (double knee, int octaves, Function&& f)
        {
            scale = 1.0 / knee;
            count = octaves * kPerOctave;
            top = std::ldexp (1.0, octaves);
            nodes.assign (2 * ((size_t) count + 1), {});

            const auto edge = [&] (int k) { return knee * (std::ldexp (1.0 + (double) (k % kPerOctave) / kPerOctave, k / kPerOctave) - 1.0); };
            for (int side = 0; side < 2; ++side)
            {
                const double sign = side == 0 ? 1.0 : -1.0;
                double area = 0.0, y = f (0.0);
                for (int k = 0; k <= count; ++k)
                {
                    const double next = k < count ? f (sign * edge (k + 1)) : y;
                    const Node n { y, next - y, sign * (edge (k + 1) - edge (k)), area };
                    nodes[(size_t) (side * (count + 1) + k)] = n;
                    area += n.width * (n.y + 0.5 * n.rise);
                    y = next;
                }
            }
        }

        /** Curves built with the same knee and octaves share their places. */
        Place locate (double x) const noexcept
        {
            // The exponent and the top mantissa bits of |x| / knee + 1 are the segment number.
            const double t = std::abs (x) * scale + 1.0;
            const auto bits = std::bit_cast<std::uint64_t> (t);
            int k = (int) (bits >> (52 - kBits)) - (1023 << kBits);
            double r = std::bit_cast<double> (((bits << kBits) & 0x000fffffffffffffull) | 0x3ff0000000000000ull) - 1.0;
            if (k >= count)
            {
                k = count;
                r = (t / top - 1.0) * kPerOctave;
            }
            return { x < 0.0 ? k + count + 1 : k, r };
        }

        double value (Place p) const noexcept
        {
            const Node& n = nodes[(size_t) p.node];
            return n.y + p.r * n.rise;
        }

        double integral (Place p) const noexcept
        {
            const Node& n = nodes[(size_t) p.node];
            return n.area + n.width * p.r * (n.y + 0.5 * p.r * n.rise);
        }

        double value (double x) const noexcept { return value (locate (x)); }
        double integral (double x) const noexcept { return integral (locate (x)); }

        /** Below this distance between two inputs the mean is taken as the value in the middle. */
        double nearly() const noexcept { return 1.0e-5 / scale; }

    private:
        static constexpr int kBits = 6, kPerOctave = 1 << kBits;
        struct Node { double y = 0.0, rise = 0.0, width = 0.0, area = 0.0; };
        std::vector<Node> nodes;
        double scale = 1.0, top = 1.0;
        int count = 0;
    };

    /** Mean of a curve between the previous and the current input (first-order antiderivative anti-aliasing).
        Delays by half a sample. */
    struct Smear
    {
        double x1 = 0.0, area1 = 0.0;

        void reset() noexcept { x1 = area1 = 0.0; }

        double process (const SegmentCurve& c, double x) noexcept
        {
            const double area = c.integral (x), dx = x - x1;
            const double y = std::abs (dx) > c.nearly() ? (area - area1) / dx : c.value (0.5 * (x + x1));
            x1 = x;
            area1 = area;
            return y;
        }
    };

    /** Knob smoother made of two one-poles: it starts and lands without a corner, so not even a jump over the whole
        range of a level knob ticks. next() once per control step. */
    class Glide
    {
    public:
        void prepare (double rate, double ms) noexcept { first.prepare (rate, ms); second.prepare (rate, ms); }
        void snap (double v) noexcept { first.snap (v); second.snap (v); }
        void target (double v) noexcept { first.target (v); }
        double next() noexcept { second.target (first.next()); return second.next(); }
        double aim() const noexcept { return first.aim(); }
        bool settled() const noexcept { return first.settled() && second.settled(); }

    private:
        Smoothed first, second;
    };

    inline constexpr double kVt = 0.02585;       // thermal voltage at room temperature
    inline constexpr double kDiodeIs = 2.52e-9;  // saturation current of a small silicon diode

    /** Voltage across a resistor in parallel with two opposed diodes that a current i flows into.
        a1, a2: emission factor times kVt of the diode for positive and for negative voltage. */
    inline double diodeCell (double i, double r, double a1, double a2) noexcept
    {
        double v = i >= 0.0 ? std::min (i * r, a1 * std::log1p (i / kDiodeIs))
                            : std::max (i * r, -a2 * std::log1p (-i / kDiodeIs));
        for (int step = 0; step < 50; ++step)
        {
            const double e1 = kDiodeIs * std::exp (v / a1), e2 = kDiodeIs * std::exp (-v / a2);
            const double dv = (v / r + e1 - e2 - i) / (1.0 / r + e1 / a1 + e2 / a2);
            v -= dv;
            if (std::abs (dv) < 1.0e-13)
                break;
        }
        return v;
    }
}

/** Overdrive pedal: the clean signal plus a copy that is boosted above 146 Hz and squeezed by two unequal diodes.
    The clean part keeps the low notes solid and makes hard notes cleaner than soft ones at full drive.
*/
class Overdrive
{
public:
    struct Params { float drive = 45, tone = 50, level = 50; }; // 0..100

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

private:
    static constexpr int kBanks = 17;

    struct Channel
    {
        Oversampler os;
        OnePole body, tone, dc;
        BiquadState air, warmth;
        double clean1 = 0.0, current1 = 0.0, areaLow1 = 0.0, areaHigh1 = 0.0, rail1 = 0.0;
        int bank = 0;
    };

    void updateControls() noexcept;
    void render (Channel&, float* x, int n, Ramp& bank, Ramp& gain) noexcept;

    std::array<shaper::SegmentCurve, kBanks> cells; // diode cell for a row of feedback resistances
    std::array<Channel, kMaxChannels> channels;
    shaper::Glide drive, tone, level; // advance once per control step
    Ramp bankRamp, gainRamp;          // straight lines between two control steps
    BiquadCoefs air, warmth;
    double fs = 192000.0;
    int step = 16, phase = 0;
    bool fresh = true, tablesReady = false;
};

} // namespace nyz
