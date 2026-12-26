#include "CabModel.h"
#include "core/Fft.h"
#include "core/Filters.h"
#include <string_view>

namespace nyz
{
namespace
{
using Complex = std::complex<double>;

// ------------------------------------------------------------------------------------------------- constants

constexpr double kSound = 343.0;        // m/s
constexpr double kCone = 0.1056;        // radius of a ten-inch cone, m
constexpr double kCap = 0.045;          // voice coil and dust cap, stay stiff at all frequencies
constexpr double kRecess = 0.035;       // cone behind the grille
constexpr double kNear = kSound / kTwoPi; // proximity effect: the boost is kNear / (f R)
constexpr double kReferenceTweeter = 0.5;

/** One analogue filter section, evaluated as a formula and never run, so nothing is warped at any sample rate. */
struct Section
{
    enum Kind { none, peak, highPass, lowPass, lowPass1 } kind = none;
    double f = 1.0, db = 0.0, q = 1.0;

    Complex at (double freq) const noexcept
    {
        const Complex s (0.0, freq / f), s2 = s * s;
        switch (kind)
        {
            case peak:
            {
                const double a = std::pow (10.0, db / 40.0);
                return (s2 + s * (a / q) + 1.0) / (s2 + s / (a * q) + 1.0);
            }
            case highPass: return s2 / (s2 + s / q + 1.0);
            case lowPass:  return 1.0 / (s2 + s / q + 1.0);
            case lowPass1: return 1.0 / (1.0 + s);
            default:       return 1.0;
        }
    }
};

constexpr Section pk (double f, double db, double q) { return { Section::peak, f, db, q }; }
constexpr Section hp (double f, double q) { return { Section::highPass, f, 0.0, q }; }
constexpr Section lp (double f, double q) { return { Section::lowPass, f, 0.0, q }; }
constexpr Section lp1 (double f) { return { Section::lowPass1, f, 0.0, 1.0 }; }

using Chain = std::array<Section, 7>;
Complex respond (const Chain& chain, double f) noexcept
{
    Complex h = 1.0;
    for (const auto& s : chain)
        if (s.kind != Section::none)
            h *= s.at (f);
    return h;
}

struct Mic
{
    const char* id;
    const char* name;
    double pattern;     // 1 omni, 0.5 cardioid, 0 figure of eight
    double proximity;   // strength of the low boost near the source
    double boostEnd;    // Hz, the boost stops growing below
    double depth;       // capsule behind the front of the microphone, m
    double radius;      // of the capsule, m
    double reference;   // distance the curve belongs to, m
    Chain curve;
};

constexpr Mic kMics[] {
    { "stage_dyn", "Stage Dynamic", 0.50, 0.50, 20, 0.015, 0.0125, 0.61,
      { hp (47, 0.40), pk (186, 2.8, 1.0), pk (1050, 2.0, 0.6), pk (4300, 4.0, 0.75), pk (5800, 3.5, 2.0), lp (11500, 1.4) } },
    { "kick_round", "Round Kick", 0.50, 0.30, 200, 0.030, 0.016, 1.0,
      { hp (49, 0.75), pk (100, 3.3, 1.0), pk (270, -1.0, 1.4), pk (3100, 2.2, 1.3), pk (6600, -1.0, 1.5), lp (11400, 1.0) } },
    { "kick_scoop", "Scooped Kick", 0.45, 0.45, 60, 0.020, 0.016, 0.80,
      { hp (43, 1.04), pk (270, -6.9, 0.40), pk (860, -5.7, 0.67), pk (4140, 7.2, 0.93), pk (10700, 2.7, 2.1), lp (9300, 1.07) } },
    { "broadcast_dyn", "Broadcast Dynamic", 0.50, 0.10, 100, 0.060, 0.016, 0.60,
      { hp (40, 0.61), pk (115, 1.4, 0.36), pk (1240, 1.3, 0.67), pk (2900, 0.9, 2.8), pk (5470, 1.3, 3.1), lp (13200, 1.05) } },
    { "studio_dyn", "Studio Dynamic", 0.45, 0.45, 60, 0.025, 0.013, 1.0,
      { hp (45, 0.50), pk (81, 1.5, 0.9), pk (1350, -0.9, 0.9), pk (4700, 5.6, 0.6), lp (15800, 1.2) } },
    { "hyper_dyn", "Hyper Dynamic", 0.25, 0.58, 10, 0.017, 0.013, 1.0,
      { hp (61, 0.40), pk (100, 0.8, 1.7), pk (500, -1.8, 0.4), pk (4100, 2.5, 0.55), pk (10300, 1.0, 3.0), lp (10900, 1.05) } },
    { "ribbon_8", "Figure-8 Ribbon", 0.00, 0.90, 10, 0.020, 0.012, 1.0,
      { hp (33, 0.89), pk (246, 0.5, 1.45), pk (560, -0.8, 0.35), pk (2600, 0.9, 0.54), pk (7300, -0.8, 2.4), lp (16100, 0.62) } },
    { "ribbon_hyper", "Hyper Ribbon", 0.25, 0.60, 10, 0.018, 0.012, 1.0,
      { hp (35, 0.40), pk (79, 1.1, 1.3), pk (3900, 2.2, 0.6), pk (6900, 1.1, 1.9), lp (20000, 0.6) } },
    { "fet_large", "Large FET Condenser", 0.50, 0.45, 15, 0.022, 0.013, 1.0,
      { hp (17, 0.50), pk (300, -0.8, 0.3), pk (2100, 0.3, 1.2), pk (5400, 1.0, 0.9), pk (12900, -1.0, 3.4), lp (13800, 1.1) } },
    { "small_cond", "Small Condenser", 0.50, 0.48, 10, 0.010, 0.008, 1.0,
      { hp (16, 0.40), pk (60, -0.6, 0.65), pk (3550, -0.2, 1.2), pk (7900, 0.6, 1.2), lp (20400, 0.92) } },
    { "flat_omni", "", 1.00, 0.00, 10, 0.005, 0.007, 1.0, { hp (8, 0.7), lp (22000, 0.8) } } };

const Mic& micById (std::string_view id) noexcept
{
    for (const auto& m : kMics)
        if (id == m.id)
            return m;
    return kMics[0];
}

struct Point { double x, y; };

struct Speaker
{
    size_t numDrivers;
    std::array<Point, 8> drivers;        // centres, m; x from the middle, y from the floor
    size_t own;                          // the driver in front of the microphone, on the left; the right one mirrors it
    double fs, qts, vas, vb;             // driver data and litres per driver
    double qb;                           // losses of a closed box
    double tuning, tuningReflex;         // Hz, 0: closed box
    Chain cone;
    Point tweeter;
    double crossover, tweeterTop, tweeterGain; // gain 0: none
    double hold;                         // flat response below this frequency, 0: none
    std::array<const char*, 9> mics;
};

constexpr Speaker kSpeakers[] {
    { 2, { { { -0.145, 0.235 }, { 0.145, 0.235 } } }, 0, 45, 0.42, 68, 31, 6, 50, 50,
      { pk (640, -0.8, 2.0), pk (1050, 1.2, 1.5), pk (2250, -3.6, 4.0), pk (2900, 1.5, 3.5), pk (6100, -4.0, 4.0), lp (5200, 0.8), lp1 (9000) },
      { 0, 0.375 }, 4200, 15000, -0.7, 0,
      { "stage_dyn", "kick_round", "kick_scoop", "broadcast_dyn", "studio_dyn", "ribbon_8", "fet_large" } },
    { 8, { { { -0.145, 0.19 }, { 0.145, 0.19 }, { -0.145, 0.47 }, { 0.145, 0.47 }, { -0.145, 0.75 }, { 0.145, 0.75 }, { -0.145, 1.03 }, { 0.145, 1.03 } } },
      4, 46, 0.62, 60, 35, 60, 0, 48,
      { pk (690, -2.8, 2.2), pk (1650, 4.5, 2.6), pk (2080, -4.5, 5.0), pk (2550, 6.0, 4.2), pk (4000, 3.0, 4.0), lp (4700, 0.95), lp (5200, 0.75) },
      { 0, 0.89 }, 4800, 13000, 0.7, 0,
      { "stage_dyn", "kick_round", "kick_scoop", "broadcast_dyn", "studio_dyn", "ribbon_8", "fet_large", "hyper_dyn", "small_cond" } },
    { 4, { { { -0.145, 0.17 }, { 0.145, 0.17 }, { -0.145, 0.45 }, { 0.145, 0.45 } } }, 2, 50, 0.45, 65, 30, 20, 0, 0,
      { pk (560, -1.8, 1.8), pk (1300, 3.0, 2.0), pk (2300, -2.5, 4.0), pk (3000, 5.5, 3.0), lp (4300, 1.0), lp (5000, 0.7) },
      { 0, 0 }, 1, 1, 0, 80,
      { "stage_dyn", "kick_scoop", "studio_dyn", "hyper_dyn", "ribbon_hyper", "small_cond" } } };

const Speaker& speaker (CabType type) noexcept { return kSpeakers[(size_t) clamp ((int) type, 0, 2)]; }

// ------------------------------------------------------------------------------------------------------- tools

/** Directivity 2 J1(x) / x of a round piston, from a table. */
class Piston
{
public:
    Piston()
    {
        constexpr int points = 24; // the midpoint rule is exact here for x below about 90
        for (size_t i = 0; i < table.size(); ++i)
        {
            double sum = 0.0;
            for (int k = 0; k < points; ++k)
            {
                const double t = 0.5 * kPi * (k + 0.5) / points, s = std::sin (t);
                sum += std::cos ((double) i / kPerUnit * std::cos (t)) * s * s;
            }
            table[i] = 2.0 * sum / points;
        }
    }

    double operator() (double x) const noexcept
    {
        const double t = std::min (x * kPerUnit, (double) kSize - 1.001);
        const auto i = (size_t) t;
        return table[i] + (t - (double) i) * (table[i + 1] - table[i]);
    }

private:
    static constexpr int kPerUnit = 100, kSize = 4096;
    std::array<double, kSize> table;
};

const Piston& piston() { static const Piston p; return p; }

/** exp (-2 pi j t) for t >= 0, error below 1e-8. Much faster than the library. */
inline Complex turn (double t) noexcept
{
    t -= (double) (std::int64_t) (t + 0.5);       // -0.5 .. 0.5
    const double h = kPi * t, x = h * h;          // sine and cosine of half the angle
    const double s = h * (1.0 + x * (-1.0 / 6 + x * (1.0 / 120 + x * (-1.0 / 5040 + x * (1.0 / 362880 + x * (-1.0 / 39916800 + x / 6227020800.0))))));
    const double c = 1.0 + x * (-0.5 + x * (1.0 / 24 + x * (-1.0 / 720 + x * (1.0 / 40320 + x * (-1.0 / 3628800 + x * (1.0 / 479001600 - x / 87178291200.0))))));
    return { c * c - s * s, -2.0 * s * c };
}

/** Radius that still radiates: the cone breaks up from the rim inwards. */
double effectiveRadius (double f) noexcept
{
    const double s = std::pow (1.0 + std::pow (f / 2200.0, 2.8), -0.25);
    return std::pow ((std::pow (kCone * s, 4) + std::pow (kCap, 4)) / (1.0 + std::pow (kCap / kCone, 4)), 0.25);
}

/** Integration nodes on the cone: Gauss-Legendre in radius, midpoint rule in angle. Half a circle is enough, because the
    microphone stands on its axis of symmetry. */
struct Ring
{
    double r, weight;               // weight of one node
    std::vector<Point> nodes;       // upper half; `twice` tells which count for two
    std::vector<double> twice;
};

const std::vector<Ring>& rings()
{
    static const auto all = []
    {
        constexpr std::array<std::array<double, 2>, 5> five { { { 0.0, 0.5688888888888889 }, { 0.5384693101056831, 0.47862867049936647 }, { -0.5384693101056831, 0.47862867049936647 },
                                                                { 0.906179845938664, 0.23692688505618908 }, { -0.906179845938664, 0.23692688505618908 } } };
        constexpr std::array<std::array<double, 2>, 4> eight { { { 0.1834346424956498, 0.362683783378362 }, { 0.525532409916329, 0.31370664587788727 },
                                                                 { 0.7966664774136267, 0.22238103445337448 }, { 0.9602898564975363, 0.10122853629037626 } } };
        std::vector<Ring> rows;
        auto add = [&] (double lo, double hi, double x, double w)
        {
            Ring ring;
            ring.r = 0.5 * (hi - lo) * x + 0.5 * (hi + lo);
            const int m = std::max (6, (int) std::ceil (kTwoPi * ring.r * 7.0 / kCone));
            ring.weight = 0.5 * (hi - lo) * w * ring.r * kTwoPi / m;
            for (int i = 0; i < (m + 1) / 2; ++i)
            {
                const double t = (i + 0.5) * kTwoPi / m;
                ring.nodes.push_back ({ ring.r * std::cos (t), ring.r * std::sin (t) });
                ring.twice.push_back (2 * i + 1 == m ? 1.0 : 2.0);
            }
            rows.push_back (std::move (ring));
        };
        for (auto [x, w] : five)
            add (0.0, kCap, x, w);
        for (auto [x, w] : eight)
        {
            add (kCap, kCone, x, w);
            add (kCap, kCone, -x, w);
        }
        return rows;
    }();
    return all;
}

/** Everything that depends on the frequency alone. */
struct Grid
{
    std::vector<double> f, radius;
    std::vector<std::vector<double>> share;  // per ring: weight of one node in the average over the cone

    explicit Grid (std::vector<double> frequencies) : f (std::move (frequencies))
    {
        for (double x : f)
            radius.push_back (effectiveRadius (x));
        std::vector<double> sum (f.size(), 0.0);
        for (const auto& ring : rings())
        {
            share.emplace_back();
            for (size_t i = 0; i < f.size(); ++i)
            {
                const double v = ring.weight / (1.0 + std::pow (ring.r / radius[i], 4));
                share.back().push_back (v);
                for (double t : ring.twice)
                    sum[i] += t * v;
            }
        }
        for (auto& row : share)
            for (size_t i = 0; i < f.size(); ++i)
                row[i] /= sum[i];
    }
};

// ------------------------------------------------------------------------------------------------------- model

/** Sum of cone and port, or of the cone in a closed box. */
Complex box (const Speaker& c, bool reflex, double f) noexcept
{
    const Complex s (0.0, kTwoPi * f), s2 = s * s;
    const double alpha = c.vas / c.vb, tuning = reflex ? c.tuningReflex : c.tuning;
    if (tuning <= 0.0)
    {
        const double k = std::sqrt (1.0 + alpha), w = kTwoPi * c.fs * k;
        return s2 / (s2 + s * (w * (1.0 / (c.qts * k) + 1.0 / c.qb)) + w * w);
    }
    constexpr double leak = 7.0;
    const double ts = 1.0 / (kTwoPi * c.fs), tb = 1.0 / (kTwoPi * tuning), q = c.qts;
    const Complex top = s2 * s2 * (tb * tb * ts * ts);
    return top / (top + s2 * s * (tb * tb * ts / q + tb * ts * ts / leak)
                      + s2 * ((alpha + 1.0) * tb * tb + tb * ts / (leak * q) + ts * ts) + s * (tb / leak + ts / q) + 1.0);
}

/** Sound at the microphone, split into the parts that Tweeter and Bass Reflex change and the part they do not. */
struct Pressure
{
    std::vector<Complex> cones, tweeter; // both already heard by the microphone; tweeter at gain 1
    const Speaker& cab;
    const Grid& grid;

    Pressure (const cabmodel::Setting& set, const Grid& g)
        : cones (g.f.size()), tweeter (g.f.size()), cab (speaker (set.type)), grid (g)
    {
        const auto& mic = micById (set.mic);
        const auto& directivity = piston();
        const size_t n = g.f.size();
        const Point own = cab.drivers[cab.own];
        const double off = 0.95 * kCone * set.position;     // sideways from the centre of the cone
        const double x = own.x - off, z = set.metres + mic.depth, depth = z + kRecess;

        std::vector<Complex> boost (n); // 1 / (j f + fL)
        for (size_t i = 0; i < n; ++i)
            boost[i] = 1.0 / Complex (mic.boostEnd, g.f[i]);

        // A source at distance r seen under an angle with cosine c, as the microphone picks it up.
        struct Path { double r, sine, still, near; };
        auto path = [&] (double dx, double dy, double dz)
        {
            const double r = std::sqrt (dx * dx + dy * dy + dz * dz), c = dz / r;
            return Path { r, std::sqrt (std::max (0.0, 1.0 - c * c)), mic.pattern + (1.0 - mic.pattern) * c, mic.proximity * c * kNear / r };
        };
        auto heard = [&] (const Path& p, size_t i)
        {
            const double k = kTwoPi * g.f[i] / kSound;
            return turn (g.f[i] * p.r / kSound) * (p.still + p.near * boost[i]) * (directivity (k * mic.radius * p.sine) / p.r);
        };

        // The driver in front of the microphone, as a surface.
        for (size_t q = 0; q < rings().size(); ++q)
        {
            const auto& ring = rings()[q];
            for (size_t a = 0; a < ring.nodes.size(); ++a)
            {
                const Path p = path (off + ring.nodes[a].x, ring.nodes[a].y, depth);
                for (size_t i = 0; i < n; ++i)
                    cones[i] += heard (p, i) * (g.share[q][i] * ring.twice[a]);
            }
        }

        // The other drivers and all mirror images below the floor, as points.
        for (size_t d = 0; d < cab.numDrivers; ++d)
            for (const bool image : { false, true })
            {
                if (d == cab.own && ! image)
                    continue;
                const Point at = cab.drivers[d];
                const Path p = path (x - at.x, own.y - (image ? -at.y : at.y), depth);
                for (size_t i = 0; i < n; ++i)
                {
                    const double f = g.f[i], together = 0.35 + 0.65 / (1.0 + (f / 500.0) * (f / 500.0));
                    const Complex floor = image ? 0.9 / Complex (1.0, f / 9000.0) : Complex (1.0);
                    cones[i] += heard (p, i) * floor * (together * directivity (kTwoPi * f / kSound * g.radius[i] * p.sine));
                }
            }

        const double beside = std::max (0.0, off - kCap), travel = std::sqrt (depth * depth + beside * beside);
        const double level = std::abs (respond (mic.curve, 1000.0)); // the curves are relative to 1 kHz

        Path t {};
        if (cab.tweeterGain != 0.0)
        {
            // It never counts as further than 50 degrees off axis, or the knob would do nothing.
            const double aside = std::hypot (x - cab.tweeter.x, own.y - cab.tweeter.y);
            t = path (aside, 0.0, std::max (z, aside / std::tan (50.0 * kPi / 180.0)));
        }

        for (size_t i = 0; i < n; ++i)
        {
            const double f = g.f[i];
            const Complex curve = respond (mic.curve, f) / level / (1.0 + mic.proximity * kNear / (mic.reference + mic.depth) * boost[i]);
            cones[i] *= respond (cab.cone, f) * std::conj (turn (f * travel / kSound)) * curve;

            if (cab.tweeterGain != 0.0)
            {
                // The source of the tweeter lies in the plane of the grille and keeps its own travel time out.
                const double k = kTwoPi * f / kSound;
                const Complex mike = (t.still + t.near * boost[i]) * (directivity (k * mic.radius * t.sine) / t.r);
                tweeter[i] = mike * curve * hp (cab.crossover, 0.707).at (f) * lp (cab.tweeterTop, 0.7).at (f)
                           * (cab.tweeterGain * std::sqrt (0.5 * (double) cab.numDrivers) * directivity (k * 0.012 * t.sine));
            }
        }
    }

    double magnitude (size_t i, double tweeterGain, bool reflex) const noexcept
    {
        return std::abs (box (cab, reflex, grid.f[i]) * cones[i] + tweeterGain * tweeter[i]);
    }
};

// ------------------------------------------------------------------------------------------- from pressure to response

constexpr size_t kGridPoints = 256;
constexpr double kGridLow = 10.0, kGridHigh = 24000.0;
using Curve = std::array<double, kGridPoints>;

/** The fixed frequencies on which a response is computed, whatever the session rate. */
struct Fixed
{
    Grid grid;
    std::array<std::vector<double>, kGridPoints> blur; // weights of the neighbours, 1/6 octave wide; empty below 250 Hz
    std::array<size_t, kGridPoints> blurFrom {};

    static constexpr int kLoudness = 400;
    std::array<double, kLoudness> weight, place;       // loudness weight and position on the grid

    static std::vector<double> frequencies()
    {
        std::vector<double> f (kGridPoints);
        for (size_t i = 0; i < f.size(); ++i)
            f[i] = expMap ((double) i / (kGridPoints - 1), kGridLow, kGridHigh);
        return f;
    }

    Fixed() : grid (frequencies())
    {
        const double sigma = 1.0 / 6.0 / 2.355, step = std::log2 (kGridHigh / kGridLow) / (kGridPoints - 1);
        for (size_t i = 0; i < kGridPoints; ++i)
        {
            if (grid.f[i] < 250.0)
                continue;
            const auto reach = (size_t) std::ceil (7.0 * sigma / step); // beyond it a weight is below 1e-10
            blurFrom[i] = i - std::min (i, reach);
            double sum = 0.0;
            for (size_t k = blurFrom[i]; k < std::min (kGridPoints, i + reach + 1); ++k)
            {
                const double d = ((double) k - (double) i) * step / sigma;
                blur[i].push_back (std::exp (-0.5 * d * d));
                sum += blur[i].back();
            }
            for (auto& w : blur[i])
                w /= sum;
        }
        for (int i = 0; i < kLoudness; ++i)
        {
            const double f = expMap ((double) i / (kLoudness - 1), 20.0, 20000.0);
            weight[(size_t) i] = loudnessWeight (f);
            place[(size_t) i] = position (f);
        }
    }

    static double position (double f) noexcept
    {
        static const double perNeper = (kGridPoints - 1) / std::log (kGridHigh / kGridLow);
        return std::log (f / kGridLow) * perNeper;
    }
};

const Fixed& fixed() { static const Fixed f; return f; }

double interpolate (const Curve& c, double place) noexcept
{
    place = clamp (place, 0.0, kGridPoints - 1.0);
    const auto i = std::min ((size_t) place, kGridPoints - 2);
    return lerp (c[i], c[i + 1], place - (double) i);
}

/** Power response on the fixed grid: smoothed above 250 Hz, held flat at the bottom where the cabinet wants it. */
Curve shape (const Pressure& p, double tweeter, bool reflex)
{
    const auto& fix = fixed();
    Curve raw, out;
    for (size_t i = 0; i < kGridPoints; ++i)
    {
        const double m = p.magnitude (i, tweeter, reflex);
        raw[i] = m * m;
    }
    for (size_t i = 0; i < kGridPoints; ++i)
    {
        out[i] = raw[i];
        if (const auto& w = fix.blur[i]; ! w.empty())
        {
            out[i] = 0.0;
            for (size_t k = 0; k < w.size(); ++k)
                out[i] += w[k] * raw[fix.blurFrom[i] + k];
        }
    }
    if (p.cab.hold > 0.0)
    {
        Curve magnitude;
        for (size_t i = 0; i < kGridPoints; ++i)
            magnitude[i] = std::sqrt (out[i]);
        const double level = interpolate (magnitude, Fixed::position (p.cab.hold));
        for (size_t i = 0; i < kGridPoints && fix.grid.f[i] < p.cab.hold; ++i)
            out[i] = level * level;
    }
    return out;
}

/** Response in dB on the fixed grid with the levelling included. */
struct Target
{
    Curve db;
    double gainDb = 0.0;
    double fallBelow = 24.0; // dB per octave under the grid

    explicit Target (const cabmodel::Setting& s)
    {
        const auto& fix = fixed();
        const Pressure pressure (s, fix.grid);

        // Levelled in a fixed state of Tweeter and Bass Reflex, or these controls would be levelled away.
        const Curve reference = shape (pressure, kReferenceTweeter, false);
        double all = 0.0, passed = 0.0;
        for (size_t i = 0; i < fix.weight.size(); ++i)
        {
            all += fix.weight[i];
            passed += fix.weight[i] * interpolate (reference, fix.place[i]);
        }
        gainDb = 10.0 * std::log10 (all / passed);

        const bool same = (pressure.cab.tweeterGain == 0.0 || s.tweeter == kReferenceTweeter) && (! s.reflex || pressure.cab.tuning == pressure.cab.tuningReflex);
        const Curve power = same ? reference : shape (pressure, s.tweeter, s.reflex);
        for (size_t i = 0; i < kGridPoints; ++i)
            db[i] = 10.0 * std::log10 (power[i]);
        if (pressure.cab.hold > 0.0)
            fallBelow = 0.0;
    }

    double at (double f) const noexcept
    {
        if (f < kGridLow)
            return db.front() + fallBelow * std::log2 (std::max (f, 1.0e-3) / kGridLow);
        if (f > kGridHigh)
            return db.back() - 24.0 * std::log2 (f / kGridHigh);
        return interpolate (db, Fixed::position (f));
    }
};

double limited (float v) noexcept { return isFinite (v) ? clamp ((double) v, 0.0, 100.0) * 0.01 : 0.0; }

cabmodel::Setting fromKnobs (CabType type, int mic, float position, float distance, float tweeter, bool reflex) noexcept
{
    return { type, micId (type, mic), limited (position), 0.01 * micDistanceCm (distance), 1.4 * std::pow (limited (tweeter), 1.5), reflex };
}
} // namespace

// ------------------------------------------------------------------------------------------------------------- public

int micCount (CabType type) noexcept { return type == CabType::twoTen ? 7 : type == CabType::eightTen ? 9 : 6; }

const char* micId (CabType type, int mic) noexcept
{
    return speaker (type).mics[(size_t) clamp (mic, 0, micCount (type) - 1)];
}

const char* micName (CabType type, int mic) noexcept { return micById (micId (type, mic)).name; }
bool hasTweeter (CabType type) noexcept { return speaker (type).tweeterGain != 0.0; }
bool hasReflex (CabType type) noexcept { return speaker (type).tuning != speaker (type).tuningReflex; }
double micDistanceCm (float distance) noexcept { return 1.5 * std::pow (40.0, limited (distance)); }

double loudnessWeight (double f) noexcept
{
    // K weighting of BS.1770. Its 48 kHz coefficients are used as a formula, so every rate gets the same weight.
    static constexpr BiquadCoefs shelf { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 };
    static constexpr BiquadCoefs cut { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
    const double k = std::abs (shelf.response (f, 48000.0) * cut.response (f, 48000.0));
    return k * k / ((1.0 + std::pow (60.0 / f, 4)) * (1.0 + std::pow (f / 700.0, 2.5)));
}

std::vector<float> makeResponse (CabType type, int mic, float position, float distance, float tweeter, bool reflex, double sampleRate)
{
    return cabmodel::impulse (fromKnobs (type, mic, position, distance, tweeter, reflex), sampleRate);
}

std::vector<float> responseDb (CabType type, int mic, float position, float distance, float tweeter, bool reflex,
                               const std::vector<float>& frequencies)
{
    const auto db = cabmodel::targetDb (fromKnobs (type, mic, position, distance, tweeter, reflex), { frequencies.begin(), frequencies.end() });
    std::vector<float> out;
    for (double v : db)
        out.push_back ((float) v);
    return out;
}

namespace cabmodel
{
std::vector<double> pressureDb (const Setting& s, const std::vector<double>& frequencies)
{
    const Grid grid (frequencies);
    const Pressure p (s, grid);
    std::vector<double> out;
    for (size_t i = 0; i < frequencies.size(); ++i)
        out.push_back (20.0 * std::log10 (p.magnitude (i, s.tweeter, s.reflex)));
    return out;
}

std::vector<double> targetDb (const Setting& s, const std::vector<double>& frequencies)
{
    const Target target (s);
    std::vector<double> out;
    for (double f : frequencies)
        out.push_back (target.at (f) + target.gainDb);
    return out;
}

std::vector<double> farFieldDb (CabType type, bool reflex, const std::vector<double>& frequencies)
{
    const auto& cab = speaker (type);
    double middle = 0.0;
    for (size_t d = 0; d < cab.numDrivers; ++d)
        middle += cab.drivers[d].y / (double) cab.numDrivers;

    std::vector<double> out;
    for (double f : frequencies)
    {
        Complex sum = 0.0;
        for (size_t d = 0; d < cab.numDrivers; ++d)
        {
            const double z = 4.0 + kRecess, side = std::hypot (cab.drivers[d].x, cab.drivers[d].y - middle), r = std::hypot (z, side);
            sum += turn (f * r / kSound) * (piston() (kTwoPi * f / kSound * effectiveRadius (f) * side / r) / r);
        }
        out.push_back (20.0 * std::log10 (std::abs (sum * box (cab, reflex, f) * respond (cab.cone, f))));
    }
    return out;
}

std::vector<float> impulse (const Setting& s, double sampleRate)
{
    sampleRate = isFinite (sampleRate) ? clamp (sampleRate, 8000.0, 768000.0) : 48000.0;
    const auto length = (size_t) std::ceil (0.064 * sampleRate / 64.0) * 64;
    const auto size = (size_t) 8192 * std::bit_ceil ((size_t) std::ceil (sampleRate / 48000.0));
    const Target target (s);
    const double lowest = *std::max_element (target.db.begin(), target.db.end()) - 90.0;

    // Minimum phase: the cepstrum of the log magnitude, folded onto positive time.
    RealFft fft ((int) size);
    std::vector<std::complex<float>> bins (size / 2 + 1);
    std::vector<float> time (size);
    constexpr double neper = std::numbers::ln10 / 20.0;
    for (size_t k = 0; k < bins.size(); ++k)
        bins[k] = (float) (neper * std::max (lowest, target.at ((double) k * sampleRate / (double) size)));
    fft.inverse (bins.data(), time.data());
    for (size_t i = 1; i < size / 2; ++i)
        time[i] *= 2.0f;
    std::fill (time.begin() + (std::ptrdiff_t) size / 2 + 1, time.end(), 0.0f);
    fft.forward (time.data(), bins.data());
    for (auto& b : bins)
        b = std::polar (std::exp (b.real()), b.imag());
    fft.inverse (bins.data(), time.data());

    time.resize (length);
    const double gain = dbToGain (target.gainDb);
    const size_t fade = length / 4, from = length - fade;
    for (size_t i = 0; i < length; ++i)
    {
        const double end = i < from ? 1.0 : 0.5 * (1.0 + std::cos (kPi * (double) (i - from + 1) / (double) fade));
        time[i] = (float) (time[i] * gain * end);
    }
    return time;
}
} // namespace cabmodel
} // namespace nyz
