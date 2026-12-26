#include "AmpDrive.h"
#include "core/Filters.h"
#include "core/Oversampler.h"
#include "core/Smooth.h"

namespace nyz
{
namespace
{
constexpr double kVolts = 4.467;   // volts at the jack for a full-scale sample
constexpr double kDesignVolts = 0.3; // peak of a normal bass note
constexpr double kDesignHz = 82.4;
constexpr double kInputLimit = 8.0;  // +18 dBFS
constexpr double kOutputLimit = 10.0; // +20 dBFS
constexpr int kTick = 64;          // oversampled samples between two control updates (1/3 ms)
constexpr double kSmoothMs = 20.0;

template <typename F>
double bisect (double lo, double hi, F&& risingFunction) noexcept
{
    for (int i = 0; i < 48; ++i)
    {
        const double mid = 0.5 * (lo + hi);
        (risingFunction (mid) < 0.0 ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

// ------------------------------------------------------------------------------------------------------ curves

/** Memoryless curve on a table, with its exact integral. Beyond the ends the curve stays constant and the integral
    goes on linearly. Zero lies in the middle of a cell: a node there would put a kink into the quietest signals. */
class Curve
{
public:
    static constexpr int kNodes = 4096;

    /** 0 must be a whole number of steps away from lo. The curve is shifted so that f(0) = 0. */
    template <typename F>
    void build (double lo, double hi, F&& f)
    {
        step = (hi - lo) / kNodes;
        first = lo + 0.5 * step;
        perStep = 1.0 / step;
        node.resize (kNodes);
        for (int k = 0; k < kNodes; ++k)
            node[(size_t) k].y = f (first + k * step);
        const double offset = value (0.0);
        double sum = 0.0;
        for (int k = 0; k < kNodes; ++k)
        {
            auto& n = node[(size_t) k];
            n.y -= offset;
            if (k > 0)
                sum += 0.5 * step * (node[(size_t) k - 1].y + n.y);
            n.integral = sum;
        }
    }

    bool empty() const noexcept { return node.empty(); }

    double value (double u) const noexcept
    {
        const double x = (u - first) * perStep;
        const double t = x > 0.0 ? std::min (x, (double) (kNodes - 1)) : 0.0; // also safe for NaN
        const int k = std::min ((int) t, kNodes - 2);
        const Node* n = node.data() + k;
        return n[0].y + (t - k) * (n[1].y - n[0].y);
    }

    double integral (double u) const noexcept
    {
        const double t = (u - first) * perStep;
        if (! (t > 0.0)) // also safe for NaN
            return node.front().y * (u - first);
        if (t >= kNodes - 1)
            return node.back().integral + node.back().y * (u - first - (kNodes - 1) * step);
        const int k = (int) t;
        const double r = t - k;
        const Node* n = node.data() + k;
        return n[0].integral + step * r * (n[0].y + 0.5 * r * (n[1].y - n[0].y));
    }

private:
    struct Node { double y = 0.0, integral = 0.0; };
    std::vector<Node> node;
    double first = 0.0, step = 1.0, perStep = 1.0;
};

/** First-order antiderivative antialiasing. Delays by half a sample. */
struct Shaper
{
    double u1 = 0.0, F1 = 0.0;

    void reset (const Curve& c) noexcept { u1 = 0.0; F1 = c.integral (0.0); }

    double process (const Curve& c, double u) noexcept
    {
        const double F = c.integral (u), du = u - u1;
        const double y = std::abs (du) > 1.0e-6 ? (F - F1) / du : c.value (0.5 * (u + u1));
        u1 = u;
        F1 = F;
        return y;
    }
};

/** Self-biased CMOS inverter, used as an amplifier with feedback resistor rf. Input in volts at rin. */
void buildCmos (Curve& curve, double vdd, double rin, double rf)
{
    auto fet = [] (double alpha, double lambda, double vov, double vds)
    {
        if (vov <= 0.0)
            return 0.0;
        return alpha * (vds < vov ? (vov - 0.5 * vds) * vds : 0.5 * vov * vov) * (1.0 + lambda * vds);
    };
    auto surplus = [=] (double vg, double vo) // current that would pull the output down
    {
        return fet (5.1021e-3, 0.02, vg - 1.5702, vo) - fet (8.2246e-4, 0.06, vdd - vg - 0.48476, vdd - vo) + (vo - vg) / rf;
    };
    const double bias = bisect (0.0, vdd, [&] (double v) { return surplus (v, v); });
    const double r = rin / rf;
    curve.build (-6.0, 6.0, [&] (double x)
    {
        return bisect (0.0, vdd, [&] (double vo) { return surplus ((x + bias + vo * r) / (1.0 + r), vo); }) - bias;
    });
}

/** Common-cathode triode with an unbypassed cathode resistor. Output in volts at the plate, divided by 10. */
void buildTriode (Curve& curve, double vb, double ra, double rk, double rs, double rl)
{
    auto softplus = [] (double x) { return x > 30.0 ? x : std::log1p (std::exp (x)); };
    auto cathode = [=] (double vgk, double vpk) { return 2.242e-3 * std::pow (softplus (3.40 * (vpk / 103.2 + vgk)) / 3.40, 1.26); };
    auto grid = [=] (double vgk) { return 6.177e-4 * std::pow (softplus (9.901 * vgk) / 9.901, 1.314) + 8.025e-8; };

    // plate-to-cathode voltage on a load line: vpk = open - load (ik - ig) - rk ik
    auto plate = [&] (double vgk, double open, double load)
    {
        const double ig = grid (vgk);
        return bisect (0.0, open + 50.0, [&] (double vpk) { const double ik = cathode (vgk, vpk); return vpk - open + load * (ik - ig) + rk * ik; });
    };
    const double idleGrid = bisect (-20.0, 0.0, [&] (double vgk) { return vgk + rk * cathode (vgk, plate (vgk, vb, ra)) + rs * grid (vgk); });
    const double idlePlate = plate (idleGrid, vb, ra);
    const double idleCurrent = cathode (idleGrid, idlePlate) - grid (idleGrid);
    const double load = ra * rl / (ra + rl);
    const double open = vb - ra * idleCurrent + load * idleCurrent; // the AC load line passes through the idle point

    struct Point { double u, y; };
    auto solve = [&] (double vgk)
    {
        const double ig = grid (vgk), vpk = plate (vgk, open, load);
        double ik = cathode (vgk, vpk);
        if (vpk < 1.0e-6)
            ik = (open + load * ig) / (load + rk); // bottomed: the load line decides, not the tube
        return Point { vgk + rk * ik + rs * ig, vpk + rk * ik - (vb - ra * idleCurrent) };
    };

    // Walk along the grid voltage with steps finer than the table and read the table's nodes off that line.
    const double lo = -24.0, hi = 40.0, wanted = 0.5 * (hi - lo) / Curve::kNodes;
    double vgk = lo - 1.0, step = wanted;
    Point a = solve (vgk), b = a;
    curve.build (lo, hi, [&] (double u)
    {
        while (b.u < u)
        {
            a = b;
            vgk += step;
            b = solve (vgk);
            step = clamp (wanted * step / std::max (b.u - a.u, 1.0e-9), 0.5 * step, 2.0 * step);
        }
        return 0.1 * (b.u > a.u ? a.y + (b.y - a.y) * (u - a.u) / (b.u - a.u) : b.y);
    });
}

/** Rounded, slightly asymmetric limiter of the vintage character. */
double softLimit (double x) noexcept
{
    auto g = [] (double v) { return v / std::pow (1.0 + std::pow (std::abs (v / 2.2), 2.2), 1.0 / 2.2); };
    return x >= 0.0 ? g (x) : 1.55 * g (x / 1.55);
}

// ------------------------------------------------------------------------------------------------ the two characters

struct Character
{
    bool vintage;
    double driveDb, driveRangeDb; // gain before curve A = driveDb + driveRangeDb * knob
    double between;               // gain between the curves
    double lowPass;               // two equal one-poles after curve B; the clean path gets the matching all-pass
    double postFreq, postDb;      // peak after curve B, Q 0.6
    double polarity;
    double glowRange;             // peak before curve B that makes 63 % of the full glow
};
constexpr Character kCharacters[2] { { false, -14.0, 42.0, 0.16, 5600.0, 620.0, -5.0, 1.0, 0.24 },
                                     { true, -2.0, 36.0, 0.5, 3000.0, 300.0, 3.0, -1.0, 2.2 } };

constexpr double kGruntHz[3] { 480.0, 160.0, 40.0 };
constexpr double kAttackDb[3] { -10.0, 0.0, 9.0 };
constexpr double kLoMidHz[3] { 200.0, 400.0, 800.0 };
constexpr double kHiMidHz[3] { 1000.0, 2000.0, 4000.0 };

/** Straight line between two control updates; i counts oversampled samples inside the tick, 1..kTick. */
struct Line
{
    double from = 0.0, to = 0.0;

    void next (double goal) noexcept { from = to; to = goal; }
    double at (int i) const noexcept { return from + (to - from) * (i * (1.0 / kTick)); }
};

double poleCoef (double freq, double rate) noexcept
{
    const double g = std::tan (kPi * freq / rate);
    return g / (1.0 + g);
}

/** One-pole low-pass whose coefficient may change every sample. */
struct Pole
{
    double s = 0.0;

    double lowPass (double x, double G) noexcept
    {
        const double v = (x - s) * G, y = v + s;
        s = y + v;
        return y;
    }
    double highPass (double x, double G) noexcept { return x - lowPass (x, G); }
};

/** Controls of the driven path before the first curve, shared by both channels. */
struct FrontEnd
{
    Line grunt, attackPole, attackGain;
};

/** Everything of one character that does not change while playing. */
struct Circuit
{
    Curve a, b;
    double prePole = 0, preGain = 1, dcPole = 0, topPole = 0, lowPassPole = 0, cleanPole = 0;
    BiquadCoefs prePeak, post;
    std::array<double, 11> makeup {}; // for 11 positions of Drive

    double makeupAt (double knob) const noexcept
    {
        const double t = clamp (knob, 0.0, 1.0) * (double) (makeup.size() - 1);
        const size_t k = std::min ((size_t) t, makeup.size() - 2);
        return lerp (makeup[k], makeup[k + 1], t - (double) k);
    }
};

/** Audio memory of one character for one channel. */
struct Voice
{
    Pole grunt, attack, pre, dcA, top, dcB, lp1, lp2, cleanHp, cleanAp;
    BiquadState prePeak, post;
    Shaper a, b;
    double delay1 = 0, delay2 = 0, average1 = 0, average2 = 0;

    void reset (const Circuit& d) noexcept
    {
        *this = {};
        a.reset (d.a);
        b.reset (d.b);
    }

    /** Adds weight * output to clean and wet. start: position inside the tick. Returns the peak before curve B. */
    double process (const Character& c, const Circuit& d, const FrontEnd& f, const Line& gain, const Line& weight,
                    const Line& makeup, const double* x, double* clean, double* wet, int n, int start) noexcept
    {
        double hottest = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const int t = start + i + 1;
            const double in = x[i], w = weight.at (t);

            // Clean: same phase as the two low-passes below. Two shapers and two averages delay the driven path
            // by exactly two samples.
            const double y = cleanHp.highPass (in, d.cleanPole);
            clean[i] += w * delay2;
            delay2 = delay1;
            delay1 = 2.0 * cleanAp.lowPass (y, d.lowPassPole) - y;

            double v = grunt.highPass (in, f.grunt.at (t));
            const double low = attack.lowPass (v, f.attackPole.at (t));
            v = low + f.attackGain.at (t) * (v - low);
            if (c.vintage)
                v = prePeak.process (d.prePeak, v);
            else
            {
                const double l = pre.lowPass (v, d.prePole);
                v = l + d.preGain * (v - l);
            }
            v = a.process (d.a, v * gain.at (t));
            v = top.lowPass (dcA.highPass (v, d.dcPole), d.topPole) * c.between;
            // Two averages remove what is left near the Nyquist rate; curve B would fold it. 6 dB less aliasing.
            const double v1 = 0.5 * (v + average1);
            average1 = v;
            v = 0.5 * (v1 + average2);
            average2 = v1;
            hottest = std::max (hottest, std::abs (v));
            v = dcB.highPass (b.process (d.b, v), d.dcPole);
            v = post.process (d.post, lp2.lowPass (lp1.lowPass (v, d.lowPassPole), d.lowPassPole));
            wet[i] += w * makeup.at (t) * v;
        }
        return hottest;
    }
};

// ------------------------------------------------------------------------------------------------------- equaliser

/** One equaliser band: a state-variable filter with an output mix (Simper's shelves and bell, equal to the cookbook). */
struct Band
{
    enum Type { lowShelf, bell, highShelf };

    struct Coefs { double g = 0.1, k = 1.0, m0 = 1.0, m1 = 0.0, m2 = 0.0; };
    struct State { double s1 = 0.0, s2 = 0.0; };

    Type type = bell;
    Smoothed logFreq, db;
    Coefs from, to;
    bool moving = false;

    void prepare (Type t, double tickRate) noexcept
    {
        type = t;
        logFreq.prepare (tickRate, kSmoothMs);
        db.prepare (tickRate, kSmoothMs);
    }

    void target (double freq, double gainDb) noexcept
    {
        logFreq.target (std::log (freq));
        db.target (gainDb);
    }

    void tick (double rate, bool snap) noexcept
    {
        if (snap)
        {
            logFreq.snap (logFreq.aim());
            db.snap (db.aim());
        }
        moving = ! (logFreq.settled() && db.settled());
        from = to;
        if (moving || snap)
        {
            to = make (std::exp (logFreq.next()), db.next(), rate);
            if (snap)
                from = to;
        }
    }

    Coefs make (double freq, double gainDb, double rate) const noexcept
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = std::tan (kPi * freq / rate);
        if (type == bell)
        {
            const double k = 1.0 / (0.8 * A);
            return { w, k, 1.0, k * (A * A - 1.0), 0.0 };
        }
        const double k = std::sqrt ((A + 1.0 / A) * (1.0 / 0.85 - 1.0) + 2.0); // shelf slope 0.85
        if (type == lowShelf)
            return { w / std::sqrt (A), k, 1.0, k * (A - 1.0), A * A - 1.0 };
        return { w * std::sqrt (A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A };
    }

    void process (State& state, double* x, int n, int start) const noexcept
    {
        double s1 = state.s1, s2 = state.s2;
        auto run = [&] (double& v, const Coefs& c, double a1)
        {
            const double a2 = c.g * a1, a3 = c.g * a2;
            const double v3 = v - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            v = c.m0 * v + c.m1 * v1 + c.m2 * v2;
        };
        auto first = [] (const Coefs& c) { return 1.0 / (1.0 + c.g * (c.g + c.k)); };

        if (moving)
            for (int i = 0; i < n; ++i)
            {
                const double t = (start + i + 1) * (1.0 / kTick);
                const Coefs c { lerp (from.g, to.g, t), lerp (from.k, to.k, t), lerp (from.m0, to.m0, t),
                                lerp (from.m1, to.m1, t), lerp (from.m2, to.m2, t) };
                run (x[i], c, first (c));
            }
        else
        {
            const Coefs c = to;
            const double a1 = first (c);
            for (int i = 0; i < n; ++i)
                run (x[i], c, a1);
        }
        state = { s1, s2 };
    }
};
using Eq = std::array<Band, 4>;
using EqState = std::array<Band::State, 4>;
} // namespace

// ------------------------------------------------------------------------------------------------------------ block

struct AmpDrive::Impl
{
    Params params;
    std::atomic<float> glowOut { 0.0f };

    bool ready = false, snap = true;
    int factor = 4, tickBase = 16, tickPos = 0; // tick length and position in host samples
    double rate = 192000.0;

    std::array<Circuit, 2> circuit;
    Smoothed drive, level, master, blend, gruntLog, attackDb;
    Ramp character; // 0 modern, 1 vintage
    FrontEnd front;
    std::array<Line, 2> gain, weight, makeup;
    std::array<bool, 2> active { true, false };
    Line outClean, outWet;
    std::array<Eq, 2> eq; // clean path, driven path

    double hottest = 0.0, glowNow = 0.0, glowUp = 0.0, glowDown = 0.0;

    struct Channel
    {
        Oversampler os;
        std::array<Voice, 2> voice;
        std::array<EqState, 2> eq {};
    };
    std::array<Channel, kMaxChannels> channel;

    void prepare (const Spec& s)
    {
        int log2 = 0;
        while (log2 < 3 && s.sampleRate * (1 << log2) < 150000.0)
            ++log2;
        factor = 1 << log2;
        tickBase = kTick / factor;
        rate = s.sampleRate * factor;
        const double tickRate = rate / kTick;

        for (auto& c : channel)
            c.os.prepare (log2, tickBase);
        for (auto* v : { &drive, &level, &master, &blend, &gruntLog, &attackDb })
            v->prepare (tickRate, kSmoothMs);
        character.prepare (tickRate, 20.0);
        for (auto& e : eq)
        {
            e[0].prepare (Band::lowShelf, tickRate);
            e[1].prepare (Band::bell, tickRate);
            e[2].prepare (Band::bell, tickRate);
            e[3].prepare (Band::highShelf, tickRate);
        }
        glowUp = 1.0 - timeCoef (15.0, tickRate);
        glowDown = 1.0 - timeCoef (150.0, tickRate);

        if (circuit[0].a.empty()) // the curves do not depend on the rate
        {
            buildCmos (circuit[0].a, 6.5, 47.0e3, 680.0e3);
            buildCmos (circuit[0].b, 5.0, 47.0e3, 1.0e6);
            buildTriode (circuit[1].a, 250.0, 100.0e3, 1.0e3, 100.0e3, 470.0e3);
            circuit[1].b.build (-32.0, 32.0, softLimit);
        }
        for (size_t v = 0; v < 2; ++v)
        {
            const auto& c = kCharacters[v];
            auto& d = circuit[v];
            const double preShelf = dbToGain (6.0);
            d.prePole = poleCoef (900.0 * std::sqrt (preShelf), rate);
            d.preGain = preShelf;
            d.prePeak = design::peak (rate, 450.0, 0.6, 4.0);
            d.dcPole = poleCoef (20.0, rate);
            d.topPole = poleCoef (14000.0, rate);
            d.lowPassPole = poleCoef (c.lowPass, rate);
            d.cleanPole = poleCoef (18.0, rate);
            d.post = design::peak (rate, c.postFreq, 0.6, c.postDb);
            for (size_t k = 0; k < d.makeup.size(); ++k)
                d.makeup[k] = c.polarity / referenceGain (c, d, (double) k / (double) (d.makeup.size() - 1));
        }
        ready = true;
        apply();
        reset();
    }

    /** Level of the driven path for a normal low note at one Drive position, Attack and Grunt in the middle. */
    double referenceGain (const Character& c, const Circuit& d, double knob) const
    {
        FrontEnd f;
        f.grunt.from = f.grunt.to = poleCoef (kGruntHz[1], rate);
        f.attackPole.from = f.attackPole.to = poleCoef (2200.0, rate);
        f.attackGain.from = f.attackGain.to = 1.0;
        const double g = dbToGain (c.driveDb + c.driveRangeDb * knob);
        const Line pre { g, g }, one { 1.0, 1.0 };
        Voice voice;
        voice.reset (d);
        const int cycle = (int) std::lround (rate / kDesignHz);
        double energy = 0.0;
        for (int i = 0; i < 4 * cycle; ++i) // three cycles settle the DC filters, one is measured
        {
            const double x = kDesignVolts * std::sin (kTwoPi * i / cycle);
            double clean = 0.0, wet = 0.0;
            voice.process (c, d, f, pre, one, one, &x, &clean, &wet, 1, 0);
            if (i >= 3 * cycle)
                energy += wet * wet;
        }
        return std::sqrt (energy / cycle) / (kDesignVolts * std::numbers::sqrt2 / 2);
    }

    void reset() noexcept
    {
        if (! ready)
            return;
        for (auto& c : channel)
        {
            c.os.reset();
            for (size_t v = 0; v < 2; ++v)
                c.voice[v].reset (circuit[v]);
            c.eq = {};
        }
        snap = true;
        tickPos = 0;
        hottest = glowNow = 0.0;
        glowOut.store (0.0f, std::memory_order_relaxed);
    }

    /** Hands the parameters to the smoothers. Broken numbers fall back to the default. */
    void apply() noexcept
    {
        auto safe = [] (float v, float lo, float hi, float fallback) { return (double) (isFinite (v) ? clamp (v, lo, hi) : fallback); };
        const Params standard;
        const auto& p = params;

        drive.target (0.1 * safe (p.drive, 0, 10, standard.drive));
        const double l = 0.2 * safe (p.level, 0, 10, standard.level), b = 0.01 * safe (p.blend, 0, 100, standard.blend);
        level.target (l * l);                                         // -inf / 0 / +12 dB
        master.target (0.2 * safe (p.master, 0, 10, standard.master)); // -inf / 0 / +6 dB
        blend.target (p.distortion ? b : 0.0);
        gruntLog.target (std::log (kGruntHz[clamp (p.grunt, 0, 2)]));
        attackDb.target (kAttackDb[clamp (p.attack, 0, 2)]);
        character.target (p.vintage ? 1.0 : 0.0);

        for (size_t path = 0; path < 2; ++path)
        {
            const auto& e = path == 0 || p.eqLink ? p.eq : p.distEq;
            auto gainDb = [&] (float v) { return safe (v, -12, 12, 0); };
            eq[path][0].target (100.0, gainDb (e.bass));
            eq[path][1].target (kLoMidHz[clamp (e.loMidFreq, 0, 2)], gainDb (e.loMid));
            eq[path][2].target (kHiMidHz[clamp (e.hiMidFreq, 0, 2)], gainDb (e.hiMid));
            eq[path][3].target (5000.0, gainDb (e.treble));
        }
    }

    /** Runs every kTick oversampled samples, counted from the stream and not from the block. */
    void tick() noexcept
    {
        if (snap)
        {
            for (auto* v : { &drive, &level, &master, &blend, &gruntLog, &attackDb })
                v->snap (v->aim());
            character.snap (character.aim());
        }

        const double before = character.current(), now = character.next();
        const double vintage = 0.5 - 0.5 * std::cos (kPi * now);
        const double d = drive.next(), attack = attackDb.next();
        front.grunt.next (poleCoef (std::exp (gruntLog.next()), rate));
        front.attackPole.next (poleCoef (2200.0 * dbToGain (0.5 * attack), rate));
        front.attackGain.next (dbToGain (attack));
        for (size_t v = 0; v < 2; ++v)
        {
            const double silent = v == 0 ? 1.0 : 0.0;
            const bool wanted = ! (before == silent && now == silent);
            if (wanted && ! active[v] && ! snap)
                for (auto& c : channel)
                    c.voice[v].reset (circuit[v]);
            active[v] = wanted;
            gain[v].next (dbToGain (kCharacters[v].driveDb + kCharacters[v].driveRangeDb * d));
            makeup[v].next (circuit[v].makeupAt (d));
            weight[v].next (v == 0 ? 1.0 - vintage : vintage);
        }

        const double m = master.next(), b = blend.next(), l = level.next();
        // The driven path has less bass than the clean one, so a plain mix loses level around the middle of Blend.
        const double lift = 1.0 + 0.9 * b * (1.0 - b); // 0 dB at both ends, +1.8 dB at 50 %
        outClean.next (m * lift * (1.0 - b) / kVolts);
        outWet.next (m * lift * b * l / kVolts);
        for (auto& e : eq)
            for (auto& band : e)
                band.tick (rate, snap);

        if (snap)
            for (auto* line : { &front.grunt, &front.attackPole, &front.attackGain, &gain[0], &gain[1], &makeup[0], &makeup[1],
                                &weight[0], &weight[1], &outClean, &outWet })
                line->from = line->to;
        snap = false;

        // glow: how hard curve B is driven
        const double goal = params.distortion ? 1.0 - std::exp (-hottest) : 0.0;
        glowNow += (goal - glowNow) * (goal > glowNow ? glowUp : glowDown);
        if (glowNow < 1.0e-6)
            glowNow = 0.0;
        glowOut.store ((float) glowNow, std::memory_order_relaxed);
        hottest = 0.0;
    }

    void process (Audio a) noexcept
    {
        if (! ready)
            return;
        for (int pos = 0; pos < a.n;)
        {
            if (tickPos == 0)
                tick();
            const int n = std::min (tickBase - tickPos, a.n - pos);
            for (int c = 0; c < a.numCh; ++c)
                processChannel (channel[(size_t) c], a.ch[(size_t) c] + pos, n);
            tickPos = (tickPos + n) % tickBase;
            pos += n;
        }
    }

    void processChannel (Channel& c, float* x, int n) noexcept
    {
        const int m = n * factor, start = tickPos * factor;
        for (int i = 0; i < n; ++i)
            x[i] = (float) (kVolts * clamp ((double) sanitise (x[i]), -kInputLimit, kInputLimit));
        double* hi = c.os.up (x, n);

        double clean[kTick] {}, wet[kTick] {};
        for (size_t v = 0; v < 2; ++v)
            if (active[v])
                hottest = std::max (hottest, c.voice[v].process (kCharacters[v], circuit[v], front, gain[v], weight[v], makeup[v],
                                                                 hi, clean, wet, m, start) / kCharacters[v].glowRange);
        for (size_t band = 0; band < 4; ++band)
        {
            eq[0][band].process (c.eq[0][band], clean, m, start);
            eq[1][band].process (c.eq[1][band], wet, m, start);
        }
        for (int i = 0; i < m; ++i)
            hi[i] = outClean.at (start + i + 1) * clean[i] + outWet.at (start + i + 1) * wet[i];

        c.os.down (hi, x, n);
        for (int i = 0; i < n; ++i)
            x[i] = clamp (x[i], (float) -kOutputLimit, (float) kOutputLimit);
    }
};

AmpDrive::AmpDrive() : impl (std::make_unique<Impl>()) {}
AmpDrive::~AmpDrive() = default;
void AmpDrive::prepare (const Spec& s) { impl->prepare (s); }
void AmpDrive::reset() noexcept { impl->reset(); }
void AmpDrive::process (Audio a) noexcept { impl->process (a); }
float AmpDrive::glow() const noexcept { return impl->glowOut.load (std::memory_order_relaxed); }

void AmpDrive::setParams (const Params& p) noexcept
{
    impl->params = p;
    impl->apply();
}

} // namespace nyz
