#include "AmpSplit.h"
#include "core/Filters.h"
#include "core/Oversampler.h"
#include "core/Smooth.h"

namespace nyz
{
namespace
{
constexpr double kVolts = 4.467;      // volts at the jack for a full-scale sample
constexpr double kDesignVolts = 0.3;  // peak of a normal bass note
constexpr double kDesignDb = -23.5;   // the same in dBFS
constexpr double kInputLimit = 8.0;   // +18 dBFS
constexpr double kOutputLimit = 10.0; // +20 dBFS
constexpr int kTick = 64;             // oversampled samples between two control updates (1/3 ms)
constexpr double kSmoothMs = 20.0;
constexpr double kOffDb = -120.0;
constexpr double kDbPerNeper = 8.685889638065037;

// Mid band: two high-pass and two low-pass one-poles around 400 Hz
constexpr double kMidLow = 400.0 / 1.5, kMidHigh = 400.0 * 1.5;
constexpr double kMidGain = (3.25 / 2.25) * (3.25 / 2.25);

constexpr double kDcHz = 5.0, kShaperDcHz = 20.0, kHighTopHz = 9000.0;
constexpr double kMidRangeDb = 36.0, kHighRangeDb = 44.0, kDriveOffset = 1.6;

// ------------------------------------------------------------------------------------------------------ curves

/** Memoryless curve on a table, with its exact integral. Beyond the ends the curve stays constant and the integral
    goes on linearly. Zero lies in the middle of a cell: a node there would put a kink into the quietest signals. */
class Curve
{
public:
    template <typename F>
    void build (double range, F&& f)
    {
        step = 2.0 * range / kNodes;
        first = -range + 0.5 * step;
        perStep = 1.0 / step;
        node.resize (kNodes);
        for (int k = 0; k < kNodes; ++k)
            node[(size_t) k].y = f (first + k * step);
        const double offset = value (0.0); // f(0) = 0 for the table, not only for the formula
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
            return node.back().integral + node.back().y * (u + first);
        const int k = (int) t;
        const double r = t - k;
        const Node* n = node.data() + k;
        return n[0].integral + step * r * (n[0].y + 0.5 * r * (n[1].y - n[0].y));
    }

private:
    static constexpr int kNodes = 4096;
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

double midCurve (double u) noexcept { return std::tanh (u + 0.35) - std::tanh (0.35); }

double highCurve (double u) noexcept
{
    auto h = [] (double v) { return v / std::cbrt (1.0 + std::abs (v * v * v)); };
    return u >= 0.0 ? h (u) : 0.75 * h (u / 0.75);
}

/** One overdriven band: the curve and, for 101 knob positions, the output gain that keeps a normal note at its level. */
struct Drive
{
    Curve curve;
    double rangeDb = 0.0;
    std::array<double, 101> makeup {};

    template <typename F>
    void build (double tableRange, double driveRangeDb, F&& f)
    {
        curve.build (tableRange, f);
        rangeDb = driveRangeDb;
        for (size_t k = 0; k < makeup.size(); ++k)
        {
            constexpr int points = 512;
            const double g = gainAt (0.01 * (double) k);
            double sum = 0.0, squares = 0.0;
            for (int i = 0; i < points; ++i)
            {
                const double y = f (g * kDesignVolts * std::sin (kTwoPi * (i + 0.5) / points));
                sum += y;
                squares += y * y;
            }
            const double mean = sum / points; // the filter after the curve removes it
            makeup[k] = kDesignVolts * (std::numbers::sqrt2 / 2) / std::sqrt (squares / points - mean * mean);
        }
    }

    double gainAt (double knob) const noexcept { return kDriveOffset * dbToGain (rangeDb * knob); }

    double makeupAt (double knob) const noexcept
    {
        const double t = clamp (knob, 0.0, 1.0) * (double) (makeup.size() - 1);
        const size_t k = std::min ((size_t) t, makeup.size() - 2);
        return lerp (makeup[k], makeup[k + 1], t - (double) k);
    }
};

// ----------------------------------------------------------------------------------------------------------- filters

/** Straight line between two control updates; i counts oversampled samples inside the tick, 1..kTick. */
struct Line
{
    double from = 0.0, to = 0.0;

    void next (double goal, bool snap) noexcept
    {
        from = snap ? goal : to;
        to = goal;
    }
    double at (int i) const noexcept { return from + (to - from) * (i * (1.0 / kTick)); }
};

/** A movable corner frequency: Butterworth state-variable coefficients for every sample of one tick. */
struct Corner
{
    struct Coefs { double a1, a2, a3; };
    std::array<Coefs, kTick> c {};
    Smoothed logFreq;
    Line g;

    void tick (double rate, bool snap) noexcept
    {
        const bool still = logFreq.settled() && g.from == g.to && ! snap;
        if (still)
            return;
        g.next (std::tan (kPi * std::exp (logFreq.next()) / rate), snap);
        for (int i = 0; i < kTick; ++i)
        {
            const double v = g.at (i + 1), a1 = 1.0 / (1.0 + v * (v + std::numbers::sqrt2));
            c[(size_t) i] = { a1, v * a1, v * v * a1 };
        }
    }
};

/** Second-order Butterworth section at a movable corner. */
struct Section
{
    double s1 = 0.0, s2 = 0.0;
    struct Out { double band, low; };

    Out step (double x, const Corner::Coefs& c) noexcept
    {
        const double v3 = x - s2, v1 = c.a1 * s1 + c.a2 * v3, v2 = s2 + c.a2 * s1 + c.a3 * v3;
        s1 = 2.0 * v1 - s1;
        s2 = 2.0 * v2 - s2;
        return { v1, v2 };
    }

    double lowPass (double x, const Corner::Coefs& c) noexcept { return step (x, c).low; }
    double highPass (double x, const Corner::Coefs& c) noexcept
    {
        const auto o = step (x, c);
        return x - std::numbers::sqrt2 * o.band - o.low;
    }
    double allPass (double x, const Corner::Coefs& c) noexcept { return x - 2.0 * std::numbers::sqrt2 * step (x, c).band; }
};

/** Parameters inside their ranges; broken numbers fall back to the default. */
AmpSplit::Params tidy (AmpSplit::Params p) noexcept
{
    const AmpSplit::Params standard;
    auto fix = [] (float& v, float lo, float hi, float fallback) { v = isFinite (v) ? clamp (v, lo, hi) : fallback; };
    fix (p.comp, 0, 100, standard.comp);
    fix (p.lowPass, 70, 400, standard.lowPass);
    fix (p.midDrive, 0, 100, standard.midDrive);
    fix (p.highDrive, 0, 100, standard.highDrive);
    fix (p.highPass, 100, 2000, standard.highPass);
    fix (p.lowLevel, -24, 12, standard.lowLevel);
    fix (p.midLevel, -24, 12, standard.midLevel);
    fix (p.highLevel, -24, 12, standard.highLevel);
    return p;
}
} // namespace

// ------------------------------------------------------------------------------------------------------------ block

/*  All three bands share one phase curve. With X = AP1(267) AP1(600), L = Low Pass, H = High Pass:
        LOW  = LP4(L)                          AP2(H) X
        MID  = -HP1(267)^2 LP1(600)^2  AP2(L)  AP2(H)
        HIGH = HP4(H)                  AP2(L)         X
    LP4 and HP4 have the phase of AP2 at their corner, the middle term has the phase of X.  */
struct AmpSplit::Impl
{
    Params params;
    std::atomic<float> reductionOut { 0.0f };

    bool ready = false, snap = true;
    int factor = 4, tickBase = 16, tickPos = 0; // tick length and position in host samples
    double rate = 192000.0;

    Drive midDrive, highDrive;
    Corner lowPass, highPass;
    Smoothed comp, midKnob, highKnob, lowGain, midGain, highGain;
    Line makeupDb, lowOut, midIn, midOut, highIn, highOut;
    double threshold = 0.0, attack = 0.0, release = 0.0;

    struct Channel
    {
        Oversampler os, osLow; // osLow only brings the low band down, so that both buses have the same delay
        struct Memory
        {
            OnePole dc, ap1, ap2, hp1, hp2, lp1, lp2, midDc, highDc, highTop;
            Section low1, low2, lowAp, midApL, midApH, high1, high2, highAp;
            Shaper mid, high;
            double average = 0.0, reduction = 0.0, lastGain = -1.0;
        } m;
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

        for (auto& c : channel)
        {
            c.os.prepare (log2, tickBase);
            c.osLow.prepare (log2, tickBase);
        }
        for (auto* v : { &comp, &midKnob, &highKnob, &lowGain, &midGain, &highGain, &lowPass.logFreq, &highPass.logFreq })
            v->prepare (rate / kTick, kSmoothMs);
        attack = timeCoef (3.0, s.sampleRate);
        release = timeCoef (600.0, s.sampleRate);
        if (! ready) // the curves do not depend on the rate
        {
            midDrive.build (12.0, kMidRangeDb, midCurve);
            highDrive.build (24.0, kHighRangeDb, highCurve);
        }
        ready = true;
        apply();
        reset();
    }

    void reset() noexcept
    {
        if (! ready)
            return;
        for (auto& c : channel)
        {
            c.os.reset();
            c.osLow.reset();
            auto& m = c.m;
            m = {};
            m.dc.set (kDcHz, rate);
            for (auto* f : { &m.ap1, &m.hp1, &m.hp2 })
                f->set (kMidLow, rate);
            for (auto* f : { &m.ap2, &m.lp1, &m.lp2 })
                f->set (kMidHigh, rate);
            m.midDc.set (kShaperDcHz, rate);
            m.highDc.set (kShaperDcHz, rate);
            m.highTop.set (kHighTopHz, rate);
            m.mid.reset (midDrive.curve);
            m.high.reset (highDrive.curve);
        }
        snap = true;
        tickPos = 0;
        reductionOut.store (0.0f, std::memory_order_relaxed);
    }

    void apply() noexcept
    {
        params = tidy (params);
        const auto& p = params;
        comp.target (0.01 * p.comp);
        lowPass.logFreq.target (std::log (p.lowPass));
        highPass.logFreq.target (std::log (p.highPass));
        midKnob.target (0.01 * p.midDrive);
        highKnob.target (0.01 * p.highDrive);
        lowGain.target (p.lowOn ? dbToGain (p.lowLevel) : 0.0);
        midGain.target (p.midOn ? dbToGain (p.midLevel) : 0.0);
        highGain.target (p.highOn ? dbToGain (p.highLevel) : 0.0);
    }

    /** Runs every kTick oversampled samples, counted from the stream and not from the block. */
    void tick() noexcept
    {
        if (snap)
            for (auto* v : { &comp, &midKnob, &highKnob, &lowGain, &midGain, &highGain, &lowPass.logFreq, &highPass.logFreq })
                v->snap (v->aim());

        lowPass.tick (rate, snap);
        highPass.tick (rate, snap);
        threshold = -20.0 - 30.0 * comp.next(); // 7.4
        makeupDb.next (std::max (0.0, 0.6 * 0.75 * (kDesignDb - threshold)), snap);
        lowOut.next (lowGain.next() / kVolts, snap);
        const double mid = midKnob.next(), high = highKnob.next();
        midIn.next (midDrive.gainAt (mid), snap);
        midOut.next (midDrive.makeupAt (mid) * midGain.next() / kVolts, snap);
        highIn.next (highDrive.gainAt (high), snap);
        highOut.next (highDrive.makeupAt (high) * highGain.next() / kVolts, snap);
        snap = false;
    }

    /** Splits the call at the control grid. body (offset, length) handles one piece of at most kTick samples. */
    template <typename Body>
    void forEachPiece (int numSamples, int numCh, Body&& body) noexcept
    {
        for (int pos = 0; pos < numSamples;)
        {
            if (tickPos == 0)
                tick();
            const int n = std::min (tickBase - tickPos, numSamples - pos);
            body (pos, n);
            tickPos = (tickPos + n) % tickBase;
            pos += n;
        }
        double most = 0.0;
        for (int c = 0; c < numCh; ++c)
            most = std::max (most, channel[(size_t) c].m.reduction);
        reductionOut.store (params.lowOn ? (float) most : 0.0f, std::memory_order_relaxed);
    }

    /** x: input, replaced by mid + high. low: receives the low band. */
    void processPiece (Channel& c, float* x, float* low, int n) noexcept
    {
        const int count = n * factor, start = tickPos * factor;
        for (int i = 0; i < n; ++i)
            x[i] = (float) (kVolts * clamp ((double) sanitise (x[i]), -kInputLimit, kInputLimit));
        double* hi = c.os.up (x, n);
        double lows[kTick];
        auto& m = c.m;

        for (int i = 0; i < count; ++i)
        {
            const int t = start + i + 1;
            const auto &L = lowPass.c[(size_t) (t - 1)], &H = highPass.c[(size_t) (t - 1)];
            const double in = m.dc.highPass (hi[i]);
            double shared = 2.0 * m.ap1.lowPass (in) - in;
            shared = 2.0 * m.ap2.lowPass (shared) - shared;

            const double l = m.lowAp.allPass (m.low2.lowPass (m.low1.lowPass (shared, L), L), H);
            lows[i] = 0.5 * (l + m.average); // the half sample that the shapers below cost
            m.average = l;

            double mid = m.lp2.lowPass (m.lp1.lowPass (m.hp2.highPass (m.hp1.highPass (in))));
            mid = m.midApH.allPass (m.midApL.allPass (-kMidGain * mid, L), H);
            mid = m.midDc.highPass (m.mid.process (midDrive.curve, mid * midIn.at (t)));

            double high = m.highAp.allPass (m.high2.highPass (m.high1.highPass (shared, H), H), L);
            high = m.highTop.lowPass (m.highDc.highPass (m.high.process (highDrive.curve, high * highIn.at (t))));

            hi[i] = mid * midOut.at (t) + high * highOut.at (t);
        }
        compress (m, lows, n, start);

        c.os.down (hi, x, n);
        c.osLow.down (lows, low, n);
        const auto limit = (float) kOutputLimit;
        for (int i = 0; i < n; ++i)
        {
            x[i] = clamp (x[i], -limit, limit);
            low[i] = clamp (low[i], -limit, limit);
        }
    }

    /** Peak detector in dB, 4:1 with a 6 dB knee, one gain value per host sample. */
    void compress (Channel::Memory& m, double* x, int n, int start) noexcept
    {
        for (int i = 0; i < n; ++i, x += factor)
        {
            double peak = 0.0;
            for (int k = 0; k < factor; ++k)
                peak = std::max (peak, std::abs (x[k]));
            const double over = kDbPerNeper * std::log (peak / kVolts + 1.0e-6) - threshold;
            const double wanted = over <= -3.0 ? 0.0 : over < 3.0 ? 0.75 * (over + 3.0) * (over + 3.0) / 12.0 : 0.75 * over;
            m.reduction = wanted + (m.reduction - wanted) * (wanted > m.reduction ? attack : release);
            if (m.reduction < 1.0e-6)
                m.reduction = 0.0;

            const int t = start + (i + 1) * factor;
            const double gain = std::exp ((makeupDb.at (t) - m.reduction) / kDbPerNeper);
            if (m.lastGain < 0.0)
                m.lastGain = gain;
            const double slope = (gain - m.lastGain) / factor;
            for (int k = 0; k < factor; ++k)
                x[k] *= (m.lastGain + slope * (k + 1)) * lowOut.at (t - factor + k + 1);
            m.lastGain = gain;
        }
    }
};

AmpSplit::AmpSplit() : impl (std::make_unique<Impl>()) {}
AmpSplit::~AmpSplit() = default;
void AmpSplit::prepare (const Spec& s) { impl->prepare (s); }
void AmpSplit::reset() noexcept { impl->reset(); }
float AmpSplit::gainReductionDb() const noexcept { return impl->reductionOut.load (std::memory_order_relaxed); }

void AmpSplit::setParams (const Params& p) noexcept
{
    impl->params = p;
    impl->apply();
}

void AmpSplit::process (Audio a) noexcept
{
    if (! impl->ready)
        return;
    impl->forEachPiece (a.n, a.numCh, [&] (int pos, int n)
    {
        const auto limit = (float) kOutputLimit;
        float low[kTick];
        for (int c = 0; c < a.numCh; ++c)
        {
            float* x = a.ch[(size_t) c] + pos;
            impl->processPiece (impl->channel[(size_t) c], x, low, n);
            for (int i = 0; i < n; ++i)
                x[i] = clamp (x[i] + low[i], -limit, limit);
        }
    });
}

void AmpSplit::processSplit (Audio a, Audio low) noexcept
{
    if (! impl->ready)
    {
        for (int c = 0; c < a.numCh; ++c)
            std::fill_n (low.ch[(size_t) c], a.n, 0.0f);
        return;
    }
    impl->forEachPiece (a.n, a.numCh, [&] (int pos, int n)
    {
        for (int c = 0; c < a.numCh; ++c)
            impl->processPiece (impl->channel[(size_t) c], a.ch[(size_t) c] + pos, low.ch[(size_t) c] + pos, n);
    });
}

AmpSplit::Response AmpSplit::response (double freq, const Params& raw) noexcept
{
    using C = std::complex<double>;
    const auto p = tidy (raw);
    const double f = isFinite (freq) ? std::max (freq, 0.01) : 0.01;
    auto lp1 = [f] (double f0) { return 1.0 / C (1.0, f / f0); };
    auto hp1 = [&] (double f0) { return 1.0 - lp1 (f0); };
    auto ap1 = [&] (double f0) { return 2.0 * lp1 (f0) - 1.0; };
    auto butterworth = [f] (double f0) { const double x = f / f0; return C (1.0 - x * x, std::numbers::sqrt2 * x); };
    auto ap2 = [&] (double f0) { const C d = butterworth (f0); return std::conj (d) / d; };
    auto square = [] (C v) { return v * v; };

    const double L = p.lowPass, H = p.highPass;
    const C shared = ap1 (kMidLow) * ap1 (kMidHigh) * hp1 (kDcHz);
    const C low = square (1.0 / butterworth (L)) * ap2 (H) * shared;
    const C mid = -kMidGain * square (hp1 (kMidLow) * lp1 (kMidHigh)) * ap2 (L) * ap2 (H) * hp1 (kDcHz) * hp1 (kShaperDcHz);
    const C high = square (f / H * f / H / butterworth (H)) * ap2 (L) * shared * hp1 (kShaperDcHz) * lp1 (kHighTopHz);

    const C bands[] { p.lowOn ? low * dbToGain (p.lowLevel) : C(), p.midOn ? mid * dbToGain (p.midLevel) : C(),
                      p.highOn ? high * dbToGain (p.highLevel) : C() };
    auto db = [] (C v) { return (float) gainToDb (std::abs (v), kOffDb); };
    return { db (bands[0]), db (bands[1]), db (bands[2]), db (bands[0] + bands[1] + bands[2]) };
}

} // namespace nyz
