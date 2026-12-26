#include "Amp300.h"

namespace nyz
{

//==============================================================================
namespace amp300
{

namespace
{
/** ln (1 + e^x) without overflow. */
double softPlus (double x) noexcept { return x > 30.0 ? x : std::log1p (std::exp (x)); }

/** Root of a falling function between lo and hi. */
template <typename Function>
double fallingRoot (double lo, double hi, Function&& f)
{
    for (int i = 0; i < 48; ++i)
    {
        const double middle = 0.5 * (lo + hi);
        (f (middle) > 0.0 ? lo : hi) = middle;
    }
    return 0.5 * (lo + hi);
}

// Small-signal triode with grid current, after Dempwolf and Zoelzer (DAFx 2011).
double cathodeCurrent (double plate, double grid)
{
    return 2.242e-3 * std::pow (softPlus (3.40 * (plate / 103.2 + grid)) / 3.40, 1.26);
}
double gridCurrent (double grid)
{
    return 6.177e-4 * std::pow (softPlus (9.901 * grid) / 9.901, 1.314) + 8.025e-8;
}
constexpr double kPreSupply = 300.0, kPlateLoad = 100.0e3;

// Beam power tube after Koren.
double powerCurrent (double plate, double screen, double grid)
{
    const double e = screen / 60.0 * softPlus (60.0 * (1.0 / 7.9 + grid / screen));
    return 2.0 * std::pow (e, 1.35) / 890.0 * std::atan (std::max (0.0, plate) / 24.0);
}
constexpr double kScreen = 340.0, kBias = -41.1, kTubesPerSide = 3.0;
constexpr double kLoopGain = 0.9;                        // feedback around the power stage

/** Fills a uniform grid from points with rising x by straight interpolation. */
class Resampler
{
public:
    explicit Resampler (const std::vector<std::array<double, 3>>& p) : points (p) {}

    /** Call with rising x only. */
    std::array<double, 2> at (double x)
    {
        while (k + 2 < points.size() && points[k + 1][0] < x)
            ++k;
        const auto &a = points[k], &b = points[k + 1];
        const double t = clamp ((x - a[0]) / (b[0] - a[0]), 0.0, 1.0);
        return { lerp (a[1], b[1], t), lerp (a[2], b[2], t) };
    }

private:
    const std::vector<std::array<double, 3>>& points;
    size_t k = 0;
};
}

//==============================================================================
void Triode::build (const Circuit& c)
{
    circuit = c;
    const double rk = c.cathode, rac = kPlateLoad * c.load / (kPlateLoad + c.load);

    // Idle point, then every grid voltage on the load line that the next stage gives.
    const double ik0 = fallingRoot (0.0, kPreSupply / (kPlateLoad + rk), [&] (double i)
                                    { return cathodeCurrent (kPreSupply - (kPlateLoad + rk) * i, -rk * i) - i; });
    const double plate0 = kPreSupply - kPlateLoad * ik0;

    std::vector<std::array<double, 3>> points; // grid drive, plate swing, grid current
    for (double vgk = -14.0; points.empty() || points.back()[0] < kTo; vgk += 0.003)
    {
        const double ig = gridCurrent (vgk);
        const auto line = [&] (double ik) { return plate0 - rac * (ik - ig - ik0) - rk * ik; };
        double vpk = fallingRoot (0.0, 2.0 * kPreSupply, [&] (double v) { return line (cathodeCurrent (v, vgk)) - v; });
        double ik = cathodeCurrent (vpk, vgk);
        if (vpk < 1.0e-9) // the plate cannot go below the cathode: the load sets the current
        {
            vpk = 0.0;
            ik = (plate0 + rac * (ig + ik0)) / (rac + rk);
        }
        points.push_back ({ vgk + rk * ik + c.stopper * ig, vpk + rk * ik - plate0, ig });
    }

    nodes.assign (kNodes, {});
    Resampler table (points);
    for (int k = 0; k < kNodes; ++k)
    {
        const auto v = table.at (kFrom + k * kStep);
        nodes[(size_t) k].y = v[0];
        nodes[(size_t) k].grid = v[1];
    }

    // Behind a capacitor the grid rests where the leak resistor carries away the grid current.
    leakage = 1.0 / (c.leak + c.stopper);
    idle = c.coupling > 0.0 ? fallingRoot (-2.0, 0.0, [&] (double u) { return -(look (u).grid + u * leakage); }) : 0.0;

    // Output and integral count from the idle point, which keeps small differences exact.
    const double rest = look (idle).y;
    for (auto& n : nodes)
        n.y -= rest;
    for (size_t k = 1; k < nodes.size(); ++k)
        nodes[k].area = nodes[k - 1].area + 0.5 * kStep * (nodes[k - 1].y + nodes[k].y);
    const double area = look (idle).area;
    for (auto& n : nodes)
        n.area -= area;
}

void Triode::prepare (double fs) noexcept { charge = circuit.coupling > 0.0 ? 1.0 / (fs * circuit.coupling) : 0.0; }
void Triode::reset (State& s) const noexcept { s = { -idle, idle }; }

//==============================================================================
ToneStack::Matrix ToneStack::solve (double fs, double bass, double treble) noexcept
{
    const auto taper = [] (double x) { return (std::pow (32.1, x) - 1.0) / 31.1; };
    constexpr double pot = 1.0e6, floor = 1.0;
    const double b = taper (bass) * pot, t = taper (treble) * pot;

    // Nodes: 0 behind the driver, 1/2/3 bass pot top, wiper, bottom, 4/5/6 treble pot top, wiper (output), bottom.
    // Left half: conductances. Right half: what the input and the four capacitor histories feed into each node.
    double m[7][12] {};
    const auto stamp = [&] (int p, int q, double g)
    {
        m[p][p] += g;
        if (q >= 0) { m[q][q] += g; m[p][q] -= g; m[q][p] -= g; }
    };
    const auto ohms = [&] (int p, int q, double r) { stamp (p, q, 1.0 / r); };

    ohms (0, -1, 2.2e3); // driver, its source is column 7
    m[0][7] = 1.0 / 2.2e3;
    ohms (0, 1, 390.0e3);
    ohms (1, 2, pot - b + floor);
    ohms (2, 3, b + floor);
    ohms (3, -1, 33.0e3);
    ohms (2, 5, 82.0e3);
    ohms (4, 5, pot - t + floor);
    ohms (5, 6, t + floor);
    ohms (5, -1, 1.0e6);

    struct Cap { int p, q; double farads; };
    constexpr Cap caps[] { { 1, 2, 1.2e-9 }, { 2, 3, 3.9e-9 }, { 0, 4, 220.0e-12 }, { 6, -1, 2.7e-9 } };
    for (int j = 0; j < 4; ++j)
    {
        stamp (caps[j].p, caps[j].q, 2.0 * caps[j].farads * fs); // trapezoidal rule: a conductance and a source
        m[caps[j].p][8 + j] = 1.0;
        if (caps[j].q >= 0)
            m[caps[j].q][8 + j] = -1.0;
    }

    // Gauss-Jordan; the matrix is diagonally dominant, so no pivoting.
    for (int p = 0; p < 7; ++p)
    {
        const double d = 1.0 / m[p][p];
        for (int c = p; c < 12; ++c)
            m[p][c] *= d;
        for (int r = 0; r < 7; ++r)
            if (const double g = m[r][p]; r != p && g != 0.0)
                for (int c = p; c < 12; ++c)
                    m[r][c] -= g * m[p][c];
    }

    Matrix out {};
    for (size_t c = 0; c < 5; ++c)
    {
        out[0][c] = m[5][7 + c];
        for (size_t j = 0; j < 4; ++j)
        {
            const double volts = m[caps[j].p][7 + c] - (caps[j].q >= 0 ? m[caps[j].q][7 + c] : 0.0);
            out[1 + j][c] = 4.0 * caps[j].farads * fs * volts - (c == 1 + j ? 1.0 : 0.0);
        }
    }
    return out;
}

//==============================================================================
void PowerStage::build()
{
    // Both grids are held just above zero volts by their own current.
    const auto grid = [] (double v) { return 0.5 - 0.5 * softPlus ((0.5 - v) / 0.5); };
    double feedback = 0.0;

    for (int bank = 0; bank < kBanks; ++bank)
    {
        const double ratio = 1.0 - 0.1 * bank, plate = kSupply * ratio, screen = kScreen * (1.0 - 0.6 * (1.0 - ratio));
        const auto solve = [&] (double v)
        {
            const double push = grid (kBias + v), pull = grid (kBias - v);
            const auto currents = [&] (double vh) { return std::pair { kTubesPerSide * powerCurrent (plate - vh, screen, push), kTubesPerSide * powerCurrent (plate + vh, screen, pull) }; };
            const double vh = fallingRoot (0.0, plate, [&] (double y) { const auto [a, b] = currents (y); return kHalfLoad * (a - b) - y; });
            const auto [a, b] = currents (vh);
            return std::pair { vh, a + b };
        };
        if (bank == 0)
            feedback = kLoopGain / (solve (0.01).first / 0.01);

        std::vector<std::array<double, 3>> points; // drive with the feedback added, output, current
        points.push_back ({ 0.0, 0.0, solve (0.0).second });
        for (double v = 0.1; points.back()[0] < kRange; v += 0.1)
        {
            const auto [vh, amps] = solve (v);
            points.push_back ({ (v + feedback * vh) / (1.0 + kLoopGain), vh, amps });
        }

        // The two halves are equal, so the curve is odd and the current even.
        auto& nodes = banks[(size_t) bank];
        nodes.assign (kNodes, {});
        Resampler table (points);
        constexpr int middle = (kNodes - 1) / 2;
        for (int k = 0; k <= middle; ++k)
        {
            const auto v = table.at (k * kStep);
            nodes[(size_t) (middle + k)] = { v[0], 0.0, v[1] };
            nodes[(size_t) (middle - k)] = { -v[0], 0.0, v[1] };
        }
        for (int k = 1; k <= middle; ++k)
        {
            const Node& before = nodes[(size_t) (middle + k - 1)];
            nodes[(size_t) (middle + k)].area = before.area + 0.5 * kStep * (before.y + nodes[(size_t) (middle + k)].y);
            nodes[(size_t) (middle - k)].area = nodes[(size_t) (middle + k)].area;
        }
    }
    idle = look (0, 0.0).amps;
    open = kSupply + kSourceOhms * idle;
}

void PowerStage::prepare (double fs) noexcept { dt = 1.0 / fs; }
void PowerStage::reset (State& s) const noexcept
{
    s = {};
    s.amps = idle;
}

//==============================================================================
double Transformer::process (State& s, double in) const noexcept
{
    constexpr double corner = kTwoPi * 9.0, limit = kTwoPi * 33.0;
    const double r = s.flux * limit, r2 = r * r;
    const double out = in - corner * s.flux * (1.0 + r2 * r2 * r2);
    s.flux += dt * out;
    return out;
}

} // namespace amp300

//==============================================================================
using namespace amp300;

namespace
{
constexpr double kVolts = 4.467;     // 1.0 in the signal is this many volts at the jack
constexpr int kControlStep = 64;     // internal samples between two control updates
constexpr double kPowerGain = 3.0;   // from the Master pot to the power tubes
constexpr double kMakeup = 0.17;     // clip level of the power stage in digital full scale
constexpr double kFullCurrent = 0.84; // supply current in ampere with the stage flat out

// The first stage has no input capacitor: hard slaps would charge it and choke the note that follows.
constexpr Triode::Circuit kFirst { 1.5e3, 10.0e3, 1.0e6, 0.0, 1.0e6 };
constexpr Triode::Circuit kSecond { 3.3e3, 100.0e3, 220.0e3, 22.0e-9, 470.0e3 };
constexpr Triode::Circuit kThird { 2.2e3, 100.0e3, 470.0e3, 22.0e-9, 470.0e3 };

double taper (double x) noexcept { return (std::pow (32.1, x) - 1.0) / 31.1; }

/** First-order shelf: 0 dB at low frequencies, db at high ones, centred at f. */
BiquadCoefs softShelf (double fs, double f, double db) noexcept
{
    const double g = std::sqrt (dbToGain (db)), kz = std::tan (kPi * f / g / fs), kp = std::tan (kPi * f * g / fs);
    return design::normalise (1.0 + 1.0 / kz, 1.0 - 1.0 / kz, 0.0, 1.0 + 1.0 / kp, 1.0 - 1.0 / kp, 0.0);
}
}

void Amp300::prepare (const Spec& s)
{
    const int stages = s.sampleRate < 66000.0 ? 2 : (s.sampleRate < 132000.0 ? 1 : 0);
    fs = s.sampleRate * (1 << stages);
    step = kControlStep >> stages;

    if (! tablesReady)
    {
        v1.build (kFirst);
        v2.build (kSecond);
        v3.build (kThird);
        power.build();
        tablesReady = true;
    }
    for (auto* v : { &v1, &v2, &v3 })
        v->prepare (fs);
    power.prepare (fs);
    iron.prepare (fs);

    for (auto& c : channels)
    {
        c.os.prepare (stages, step);
        c.coupling.set (5.0, fs);
    }
    // Stray capacitance at the grids of the third stage and of the power tubes. Second order, because the soft edges
    // it leaves are what keeps the next clipping stage free of aliasing.
    grid = design::lowPass (fs, 16500.0, 0.72);
    speakerLow = design::peak (fs, 65.0, 1.0, 4.0);
    speakerHigh = softShelf (fs, 2500.0, 3.0);

    for (auto& k : knobs)
        k.prepare (fs / kControlStep, 10.0);
    moves.bell.prepare (fs);
    for (auto* r : { &moves.gain, &moves.master, &moves.mid, &moves.trim })
        r->prepare (kControlStep * 1000.0, 1.0);
    glowRise = timeCoef (60.0, fs / kControlStep);
    glowFall = timeCoef (250.0, fs / kControlStep);
    setParams ({});
    reset();
}

void Amp300::reset() noexcept
{
    for (auto& c : channels)
    {
        c.os.reset();
        v1.reset (c.v1);
        v2.reset (c.v2);
        v3.reset (c.v3);
        c.stack = {};
        power.reset (c.power);
        c.iron = {};
        c.mid = {};
        c.coupling.reset();
        for (auto* f : { &c.grid3, &c.grid4, &c.speakerLow, &c.speakerHigh })
            f->reset();
        c.amps = 0.0;
    }
    glowNow = 0.0;
    glowOut.store (0.0f, std::memory_order_relaxed);
    phase = 0;
    fresh = true;
}

void Amp300::setParams (const Params& p) noexcept
{
    const float values[] { p.gain, p.bass, p.mid, p.treble, p.master };
    for (size_t k = 0; k < knobs.size(); ++k)
        knobs[k].target (clamp (values[k] * 0.1, 0.0, 1.0));
}

void Amp300::updateControls() noexcept
{
    const bool stackTurns = fresh || ! knobs[1].settled() || ! knobs[3].settled();
    std::array<double, 5> turn;
    for (size_t k = 0; k < knobs.size(); ++k)
    {
        if (fresh)
            knobs[k].snap (knobs[k].aim());
        turn[k] = knobs[k].next();
    }

    // Mid: -14 .. 0 .. +10 dB, straight in dB on both sides of noon. Trim takes back a quarter of what
    // Gain and Master add above their default, so that they are felt as character more than as volume.
    const double gain = taper (turn[0]), master = taper (turn[4]), mid = turn[2] - 0.5;
    const double extra = std::max (1.0, gain / taper (0.4)) * std::max (1.0, master / taper (0.5));
    const std::pair<Ramp*, double> goals[] { { &moves.gain, gain },
                                             { &moves.master, master * kPowerGain },
                                             { &moves.mid, std::pow (10.0, (mid < 0.0 ? 28.0 : 20.0) * mid / 40.0) },
                                             { &moves.trim, -kMakeup * std::pow (extra, -0.25) } };
    for (auto [ramp, goal] : goals)
    {
        if (fresh)
            ramp->snap (goal);
        ramp->target (goal);
    }
    if (fresh)
        moves.bell.set (moves.mid.current());

    if (stackMoves)
        moves.stack = stackGoal; // where the last straight line was heading
    stackMoves = false;
    if (stackTurns)
    {
        stackGoal = ToneStack::solve (fs, turn[1], turn[3]);
        if (fresh)
            moves.stack = stackGoal;
        for (size_t r = 0; r < 5; ++r)
            for (size_t c = 0; c < 5; ++c)
                stackStep[r][c] = (stackGoal[r][c] - moves.stack[r][c]) / kControlStep;
        stackMoves = ! fresh;
    }

    fresh = false;
}

void Amp300::process (Audio a) noexcept
{
    for (int pos = 0; pos < a.n;)
    {
        if (phase == 0)
            updateControls();
        const int n = std::min (step - phase, a.n - pos);
        Moves moved = moves;
        for (int c = 0; c < a.numCh; ++c)
        {
            moved = moves;
            render (channels[(size_t) c], a.ch[(size_t) c] + pos, n, moved);
        }
        moves = moved;
        phase += n;
        pos += n;
        if (phase == step)
        {
            phase = 0;
            updateGlow();
        }
    }
    glowOut.store ((float) glowNow, std::memory_order_relaxed);
}

void Amp300::updateGlow() noexcept
{
    double amps = 0.0;
    for (auto& c : channels)
    {
        amps = std::max (amps, c.amps / kControlStep);
        c.amps = 0.0;
    }
    const double load = clamp ((amps - power.idleCurrent()) / (kFullCurrent - power.idleCurrent()), 0.0, 1.0);
    glowNow = load + (glowNow - load) * (load > glowNow ? glowRise : glowFall);
}

void Amp300::render (Channel& c, float* x, int n, Moves& m) noexcept
{
    for (int i = 0; i < n; ++i)
        x[i] = clamp (sanitise (x[i]), -8.0f, 8.0f);

    double* hi = c.os.up (x, n);
    const int count = n * c.os.factor();
    for (int i = 0; i < count; ++i)
    {
        double v = v1.process (c.v1, hi[i] * kVolts);
        v = v2.process (c.v2, v * m.gain.next());

        if (stackMoves)
            for (size_t r = 0; r < 5; ++r)
                for (size_t k = 0; k < 5; ++k)
                    m.stack[r][k] += stackStep[r][k];
        v = ToneStack::process (m.stack, c.stack, v);

        v = v3.process (c.v3, c.grid3.process (grid, v));
        if (! m.mid.settled())
            m.bell.set (m.mid.next());
        v = m.bell.process (c.mid, v);
        v = power.process (c.power, c.grid4.process (grid, c.coupling.highPass (v)) * m.master.next());
        c.amps += c.power.amps;
        v = iron.process (c.iron, v * (1.0 / PowerStage::kClip));
        v = c.speakerHigh.process (speakerHigh, c.speakerLow.process (speakerLow, v));
        hi[i] = v * m.trim.next(); // negative: three stages above invert
    }
    c.os.down (hi, x, n);
}

} // namespace nyz
