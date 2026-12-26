#pragma once
#include "core/Filters.h"
#include "core/Oversampler.h"
#include "core/Smooth.h"

namespace nyz
{

/** Building blocks of the 300 head. Voltages are in volts, times in seconds; they run at the oversampled rate.
    The per-sample functions are forced inline, that saves a third of the processor time. */
namespace amp300
{
    /** Triode gain stage, solved once into a table of the plate voltage over the grid drive. The bias shift of the
        coupling capacitor is a slow state in front of the table. Inverts. */
    class Triode
    {
    public:
        struct Circuit
        {
            double cathode, stopper, load; // ohm
            double coupling, leak;         // farad, ohm; coupling 0 means a direct connection
        };
        struct State { double shift = 0.0, u1 = 0.0, y1 = 0.0, area1 = 0.0; };

        /** Not real-time safe. */
        void build (const Circuit&);
        void prepare (double fs) noexcept;
        void reset (State&) const noexcept;

        [[msvc::forceinline]] double process (State& s, double in) const noexcept
        {
            const double u = in - s.shift, du = u - s.u1;
            const Node now = look (u);
            // Mean of the curve over the way from the last input to this one, against aliasing.
            const double y = std::abs (du) > 1.0e-6 ? (now.area - s.area1) / du : 0.5 * (now.y + s.y1);
            s.shift += charge * (now.grid + u * leakage);
            s.u1 = u;
            s.y1 = now.y;
            s.area1 = now.area;
            return y;
        }

        /** Static transfer from grid drive to plate voltage, both relative to the idle point. */
        double curve (double in) const noexcept { return look (idle + in).y; }

    private:
        struct Node { double y = 0.0, area = 0.0, grid = 0.0; };
        static constexpr int kNodes = 4097;
        static constexpr double kFrom = -12.0, kTo = 90.0, kStep = (kTo - kFrom) / (kNodes - 1);

        /** Curve, its integral and the grid current at u. The curve is constant outside the table. */
        [[msvc::forceinline]] Node look (double u) const noexcept
        {
            const double t = (u - kFrom) * (1.0 / kStep);
            if (t <= 0.0)
                return { nodes.front().y, nodes.front().area + nodes.front().y * (u - kFrom), nodes.front().grid };
            if (t >= kNodes - 1)
            {
                const Node &a = nodes[kNodes - 2], &b = nodes[kNodes - 1];
                return { b.y, b.area + b.y * (u - kTo), b.grid + (t - (kNodes - 1)) * (b.grid - a.grid) };
            }
            const int k = (int) t;
            const double r = t - k;
            const Node &a = nodes[(size_t) k], &b = nodes[(size_t) k + 1];
            return { a.y + r * (b.y - a.y), a.area + kStep * r * (a.y + 0.5 * r * (b.y - a.y)), a.grid + r * (b.grid - a.grid) };
        }

        std::vector<Node> nodes;
        Circuit circuit {};
        double idle = 0.0, charge = 0.0, leakage = 0.0;
    };

    /** Passive bass and treble network (James), solved as a whole. */
    class ToneStack
    {
    public:
        /** Rows: output, next history of the 4 capacitors. Columns: input, present history of the 4 capacitors. */
        using Matrix = std::array<std::array<double, 5>, 5>;
        struct State { std::array<double, 4> h {}; };

        /** bass, treble: 0..1. */
        static Matrix solve (double fs, double bass, double treble) noexcept;

        [[msvc::forceinline]] static double process (const Matrix& m, State& s, double in) noexcept
        {
            const auto h = s.h;
            const auto row = [&] (size_t r) { return m[r][0] * in + m[r][1] * h[0] + m[r][2] * h[1] + m[r][3] * h[2] + m[r][4] * h[3]; };
            for (size_t j = 0; j < 4; ++j)
                s.h[j] = row (1 + j);
            return row (0);
        }
    };

    /** Push-pull output stage with its feedback folded into the curve, and a supply that sags under load. */
    class PowerStage
    {
    public:
        static constexpr double kSupply = 660.0, kClip = 614.0, kHalfLoad = 500.0; // volts, volts, ohms
        struct State { double supply = kSupply, x1 = 0.0, y1 = 0.0, areaA1 = 0.0, areaB1 = 0.0, amps = 0.0; int bank = 0; };

        /** Not real-time safe. */
        void build();
        void prepare (double fs) noexcept;
        void reset (State&) const noexcept;

        /** Grid drive in volts to volts on half the primary. Leaves the supply current in State::amps. */
        [[msvc::forceinline]] double process (State& s, double x) const noexcept
        {
            // Position between the curves for two supply voltages.
            const double position = clamp ((1.0 - s.supply / kSupply) * 10.0, 0.0, kBanks - 1.0);
            const int bank = std::min ((int) position, kBanks - 2);
            const double w = position - bank;
            if (bank != s.bank)
            {
                s.areaA1 = look (bank, s.x1).area;
                s.areaB1 = look (bank + 1, s.x1).area;
                s.bank = bank;
            }

            const Node a = look (bank, x), b = look (bank + 1, x);
            const double dx = x - s.x1, here = lerp (a.y, b.y, w);
            const double y = std::abs (dx) > 1.0e-6 ? lerp (a.area - s.areaA1, b.area - s.areaB1, w) / dx : 0.5 * (here + s.y1);
            s.x1 = x;
            s.y1 = here;
            s.areaA1 = a.area;
            s.areaB1 = b.area;

            s.amps = lerp (a.amps, b.amps, w);
            s.supply += dt / kSourceFarads * ((open - s.supply) / kSourceOhms - s.amps);
            return y;
        }

        /** Static curves for a supply at 1 - 0.1 * bank of its idle voltage. */
        double voltage (double x, int bank) const noexcept { return look (bank, x).y; }
        double current (double x, int bank) const noexcept { return look (bank, x).amps; }
        double idleCurrent() const noexcept { return idle; }

    private:
        struct Node { double y = 0.0, area = 0.0, amps = 0.0; };
        static constexpr int kBanks = 4, kNodes = 4097;
        static constexpr double kRange = 120.0, kStep = 2.0 * kRange / (kNodes - 1);
        static constexpr double kSourceOhms = 200.0, kSourceFarads = 150.0e-6; // the supply settles in 30 ms

        [[msvc::forceinline]] Node look (int bank, double x) const noexcept
        {
            const auto& nodes = banks[(size_t) bank];
            const double t = (x + kRange) * (1.0 / kStep);
            if (t <= 0.0)
                return { nodes.front().y, nodes.front().area + nodes.front().y * (x + kRange), nodes.front().amps };
            if (t >= kNodes - 1)
                return { nodes.back().y, nodes.back().area + nodes.back().y * (x - kRange), nodes.back().amps };
            const int k = (int) t;
            const double r = t - k;
            const Node &a = nodes[(size_t) k], &b = nodes[(size_t) k + 1];
            return { a.y + r * (b.y - a.y), a.area + kStep * r * (a.y + 0.5 * r * (b.y - a.y)), a.amps + r * (b.amps - a.amps) };
        }

        std::array<std::vector<Node>, kBanks> banks;
        double idle = 0.0, open = kSupply, dt = 0.0;
    };

    /** Output transformer: the core saturates only on low and loud notes. 1.0 is the clip level of the power stage. */
    class Transformer
    {
    public:
        struct State { double flux = 0.0; };
        void prepare (double fs) noexcept { dt = 1.0 / fs; }
        double process (State&, double in) const noexcept;

    private:
        double dt = 0.0;
    };

    /** Mid control: a bell at 600 Hz that may change with every sample. */
    class MidBell
    {
    public:
        struct State { double s1 = 0.0, s2 = 0.0; };
        void prepare (double fs) noexcept { g = std::tan (kPi * 600.0 / fs); }

        /** a: square root of the gain at the centre. */
        void set (double a) noexcept
        {
            const double k = 1.0 / (kQ * a);
            a1 = 1.0 / (1.0 + g * (g + k));
            boost = (a - k * kQ) / kQ;
        }

        double process (State& s, double x) const noexcept
        {
            const double v3 = x - s.s2, v1 = a1 * (s.s1 + g * v3), v2 = s.s2 + g * v1;
            s.s1 = 2.0 * v1 - s.s1;
            s.s2 = 2.0 * v2 - s.s2;
            return x + boost * v1;
        }

    private:
        static constexpr double kQ = 0.7;
        double g = 0.01, a1 = 1.0, boost = 0.0;
    };

    /** Knob smoother made of two one-poles: it starts and lands without a corner. next() once per control step. */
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
}

/** Nyzyna 300: an all-tube bass head. Three triode stages, passive bass and treble, a mid control, a push-pull power
    stage with supply sag, an output transformer and the lift a speaker load gives.
*/
class Amp300
{
public:
    struct Params { float gain = 4, bass = 5, mid = 5, treble = 5, master = 5; }; // 0..10

    /** Not real-time safe. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

    /** Load of the power stage for the tube light: 0 idle, 1 flat out, smoothed. Any thread. */
    float glow() const noexcept { return glowOut.load (std::memory_order_relaxed); }

private:
    struct Channel
    {
        Oversampler os;
        amp300::Triode::State v1, v2, v3;
        amp300::ToneStack::State stack;
        amp300::PowerStage::State power;
        amp300::Transformer::State iron;
        amp300::MidBell::State mid;
        OnePole coupling;
        BiquadState grid3, grid4, speakerLow, speakerHigh;
        double amps = 0.0; // sum of the supply current since the last control step
    };

    struct Moves { Ramp gain, master, mid, trim; amp300::MidBell bell; amp300::ToneStack::Matrix stack; };

    void updateControls() noexcept;
    void render (Channel&, float* x, int n, Moves&) noexcept;
    void updateGlow() noexcept;

    amp300::Triode v1, v2, v3;
    amp300::PowerStage power;
    amp300::Transformer iron;
    std::array<Channel, kMaxChannels> channels;

    std::array<amp300::Glide, 5> knobs; // gain, bass, mid, treble, master; advance once per control step
    Moves moves;                        // what changes from sample to sample between two control steps
    amp300::ToneStack::Matrix stackGoal {}, stackStep {};
    bool stackMoves = false;
    BiquadCoefs grid, speakerLow, speakerHigh;

    double fs = 192000.0;
    int step = 16, phase = 0;
    bool fresh = true, tablesReady = false;

    double glowNow = 0.0, glowRise = 0.0, glowFall = 0.0;
    std::atomic<float> glowOut { 0.0f };
};

} // namespace nyz
