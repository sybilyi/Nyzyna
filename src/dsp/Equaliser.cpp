#include "Equaliser.h"

namespace nyz
{
namespace
{
constexpr double kSmoothMs = 12.0, kSwitchMs = 20.0;
constexpr double kFlatQ = std::numbers::sqrt2 / 2.0; // Butterworth cuts

/** Analogue section (n0 + n1 s + n2 s^2) / (1 + s / q + s^2) with s in units of `freq`. */
struct Analogue
{
    double freq, q, n0, n1, n2;

    double power (double f) const noexcept // |H|^2
    {
        const double x = f / freq, x2 = x * x;
        const double top = (n0 - n2 * x2) * (n0 - n2 * x2) + n1 * n1 * x2, bottom = (1.0 - x2) * (1.0 - x2) + x2 / (q * q);
        return top / bottom;
    }
};

/** Poles exactly where the analogue filter has them. */
void setPoles (BiquadCoefs& c, const Analogue& h, double sr) noexcept
{
    const double w = kTwoPi * h.freq / sr, damping = 0.5 / h.q, r = std::exp (-damping * w);
    const double turn = std::sqrt (std::abs (1.0 - damping * damping)) * w;
    c.a1 = -2.0 * r * (damping < 1.0 ? std::cos (turn) : std::cosh (turn));
    c.a2 = r * r;
}

/** Digital filter that has the power of the analogue one at zero, at `match` and at the end of the spectrum
    (M. Vicanek, "Matched second order digital filters", 2016). The bilinear transform would squeeze the top. */
BiquadCoefs matched (const Analogue& h, double sr, double match) noexcept
{
    BiquadCoefs c;
    setPoles (c, h, sr);
    const double s = std::sin (kPi * match / sr), p1 = s * s, p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double A0 = (1.0 + c.a1 + c.a2) * (1.0 + c.a1 + c.a2), A1 = (1.0 - c.a1 + c.a2) * (1.0 - c.a1 + c.a2), A2 = -4.0 * c.a2;
    const double B0 = h.power (0.0) * A0, B1 = h.power (0.5 * sr) * A1;
    const double B2 = (h.power (match) * (A0 * p0 + A1 * p1 + A2 * p2) - B0 * p0 - B1 * p1) / p2;
    const double r0 = std::sqrt (B0), r1 = std::sqrt (B1), w = 0.5 * (r0 + r1);
    c.b0 = 0.5 * (w + std::sqrt (std::max (0.0, w * w + B2)));
    c.b1 = 0.5 * (r0 - r1);
    c.b2 = -B2 / (4.0 * c.b0);
    return c;
}

BiquadCoefs inverse (const BiquadCoefs& c) noexcept
{
    const double k = 1.0 / c.b0;
    return { k, c.a1 * k, c.a2 * k, c.b1 * k, c.b2 * k };
}

/** The boost of |db|; a cut is its exact mirror image, which is also the more accurate way. */
BiquadCoefs boostOrCut (const Analogue& boost, double sr, double match, double db) noexcept
{
    auto c = matched (boost, sr, match);
    if (db == 0.0) // exactly nothing, but with the poles in place, so the filter can start to move from here
        return { 1.0, c.a1, c.a2, c.a1, c.a2 };
    return db > 0.0 ? c : inverse (c);
}

/** The analogue peak of a band for a boost of |db|. */
Analogue boostOf (size_t band, double db) noexcept
{
    const double a = std::pow (10.0, std::abs (db) / 40.0), q = Equaliser::kQ[band];
    return { Equaliser::kNine[band], q * a, 1.0, a / q, 1.0 };
}

BiquadCoefs peak (size_t band, double db, double sr) noexcept { return boostOrCut (boostOf (band, db), sr, Equaliser::kNine[band], db); }

/** Filters of a graphic equaliser overlap, so their gains differ from the faders (V. Valimaki, J. Liski, "Accurate
    cascade graphic equalizer", 2017). Newton's method with one fixed matrix: how much every filter does at the
    frequencies of the others. */
class Balance
{
public:
    Balance() noexcept
    {
        constexpr double kUsual = 9.0; // the shares change little with the gain; measured here
        std::array<Row, 9> m {};
        for (size_t r = 0; r < 9; ++r)
        {
            back[r][r] = 1.0;
            for (size_t c = 0; c < 9; ++c)
                m[r][c] = levelDb (c, kUsual, r) / kUsual;
        }
        for (size_t p = 0; p < 9; ++p) // Gauss-Jordan; the diagonal is always the largest
        {
            const double k = 1.0 / m[p][p];
            for (size_t c = 0; c < 9; ++c)
            {
                m[p][c] *= k;
                back[p][c] *= k;
            }
            for (size_t r = 0; r < 9; ++r)
                if (const double f = m[r][p]; r != p)
                    for (size_t c = 0; c < 9; ++c)
                    {
                        m[r][c] -= f * m[p][c];
                        back[r][c] -= f * back[p][c];
                    }
        }
    }

    std::array<double, 9> gains (const std::array<float, 9>& fader, double sr) const noexcept
    {
        Row g {};
        if (std::all_of (fader.begin(), fader.end(), [] (float v) { return v == 0.0f; }))
            return g;
        constexpr int kRounds = 7;
        for (int round = 0; round < kRounds; ++round)
        {
            const bool last = round == kRounds - 1; // with the real filters, which differ a little from the analogue ones
            Row missing;
            for (size_t r = 0; r < 9; ++r)
                missing[r] = fader[r];
            for (size_t c = 0; c < 9; ++c)
            {
                const auto filter = last ? peak (c, g[c], sr) : BiquadCoefs();
                for (size_t r = 0; r < 9; ++r)
                    missing[r] -= last ? filter.magnitudeDb (Equaliser::kNine[r], sr) : levelDb (c, g[c], r);
            }
            for (size_t r = 0; r < 9; ++r)
                for (size_t c = 0; c < 9; ++c)
                    g[r] += back[r][c] * missing[c];
        }
        for (auto& v : g)
            if (std::abs (v) < 0.002) // nobody hears it, and the filter can rest
                v = 0.0;
        return g;
    }

private:
    using Row = std::array<double, 9>;

    /** What a band does at the frequency of another one. */
    static double levelDb (size_t band, double db, size_t at) noexcept
    {
        return db == 0.0 ? 0.0 : std::copysign (10.0 * std::log10 (boostOf (band, db).power (Equaliser::kNine[at])), db);
    }

    std::array<Row, 9> back {};
};

const Balance kBalance;

BiquadCoefs highPass (double sr, double f) noexcept
{
    const Analogue h { f, kFlatQ, 0.0, 0.0, 1.0 };
    BiquadCoefs c;
    setPoles (c, h, sr);
    // two zeros at 0 Hz; the level is matched at a quarter of the sample rate, where |1 - 1/z|^2 = 2
    const double g = 0.5 * std::sqrt (h.power (0.25 * sr)) * std::abs (1.0 - c.a2 - std::complex<double> (0.0, c.a1));
    c.b0 = c.b2 = g;
    c.b1 = -2.0 * g;
    return c;
}

BiquadCoefs lowPass (double sr, double f) noexcept
{
    return matched ({ f, kFlatQ, 1.0, 0.0, 0.0 }, sr, std::min (f, 0.36 * sr));
}

constexpr double kLowestCut = 20.0, kHighestCut = 20000.0;

/** Takes the corners off a linear crossfade. Two shares that add up to 1 still do. */
double rounded (double w) noexcept { return w * w * (3.0 - 2.0 * w); }
} // namespace

Equaliser::Params Equaliser::tidy (const Params& p) noexcept
{
    auto db = [] (float v) { return isFinite (v) ? clamp (v, -12.0f, 12.0f) : 0.0f; };
    Params t = p;
    for (auto& v : t.nine)
        v = db (v);
    t.hpf = isFinite (p.hpf) ? clamp (p.hpf, 20.0f, 500.0f) : 20.0f;
    t.lpf = isFinite (p.lpf) ? clamp (p.lpf, 1000.0f, 20000.0f) : 20000.0f;
    return t;
}

BiquadCoefs Equaliser::design (int index, double value, double sr) noexcept
{
    if (index == kHighPass)
        return highPass (sr, std::exp (value));
    if (index == kLowPass)
        return lowPass (sr, std::exp (value));
    return peak ((size_t) index, value, sr);
}

std::array<double, 9> Equaliser::bandGains (const Params& p, double sampleRate) noexcept { return kBalance.gains (tidy (p).nine, sampleRate); }

Equaliser::Curve::Curve (const Params& raw, double sampleRate) noexcept : rate (sampleRate)
{
    const auto p = tidy (raw);
    if (! p.on)
        return;
    const auto gains = kBalance.gains (p.nine, rate);
    for (int i = 0; i < 9; ++i)
        if (gains[(size_t) i] != 0.0)
            filter[(size_t) count++] = design (i, gains[(size_t) i], rate);
    if (p.hpf > kLowestCut)
        filter[(size_t) count++] = design (kHighPass, std::log (p.hpf), rate);
    if (p.lpf < kHighestCut)
        filter[(size_t) count++] = design (kLowPass, std::log (p.lpf), rate);
}

double Equaliser::Curve::db (double freq) const noexcept
{
    double sum = 0.0;
    for (int i = 0; i < count; ++i)
        sum += filter[(size_t) i].magnitudeDb (freq, rate);
    return sum;
}

void Equaliser::prepare (const Spec& s)
{
    rate = s.sampleRate;
    weight.prepare (rate, kSwitchMs);
    for (auto& b : bands)
    {
        b.first.prepare (rate / kTick, kSmoothMs);
        b.value.prepare (rate / kTick, kSmoothMs);
        b.mix.prepare (rate, kSwitchMs);
    }
    ready = true;
    aim();
    reset();
}

void Equaliser::reset() noexcept { fresh = true; }

void Equaliser::setParams (const Params& p) noexcept
{
    const auto now = tidy (p);
    if (now == params)
        return;
    params = now;
    aim();
}

void Equaliser::aim() noexcept
{
    weight.target (params.on ? 1.0 : 0.0);
    const auto gains = kBalance.gains (params.nine, rate);
    for (size_t i = 0; i < 9; ++i)
        bands[i].first.target (gains[i]);
    auto &high = bands[kHighPass], &low = bands[kLowPass];
    high.first.target (std::log ((double) params.hpf));
    low.first.target (std::log ((double) params.lpf));
    high.mix.target (params.hpf > kLowestCut ? 1.0 : 0.0);
    low.mix.target (params.lpf < kHighestCut ? 1.0 : 0.0);
}

/** Jumps to the settings and forgets the sound. */
void Equaliser::snap() noexcept
{
    for (int i = 0; i < (int) bands.size(); ++i)
    {
        auto& b = bands[(size_t) i];
        b.first.snap (b.first.aim());
        b.value.snap (b.first.aim());
        b.mix.snap (b.mix.aim());
        b.now = b.next = design (i, b.value.current(), rate);
        b.slope = {};
        b.state = {};
        b.moving = false;
        b.resting = true;
    }
}

void Equaliser::tick() noexcept
{
    for (int i = 0; i < (int) bands.size(); ++i)
    {
        auto& b = bands[(size_t) i];
        const bool cut = i >= kHighPass;
        if (cut && b.mix.settled() && b.mix.current() == 0.0)
        {
            // out: follow silently, so the filter comes in at its new place
            b.first.snap (b.first.aim());
            b.value.snap (b.first.aim());
            b.moving = false;
            b.resting = true;
            continue;
        }
        if (b.resting && cut) // coming in
        {
            b.first.snap (b.first.aim());
            b.value.snap (b.first.aim());
            b.now = b.next = design (i, b.value.current(), rate);
            b.state = {};
            b.resting = false;
        }

        if (b.moving)
            b.now = b.next;
        const double before = b.value.current();
        b.value.target (b.first.next());
        const double value = b.value.next();
        b.moving = value != before;
        if (b.moving)
        {
            b.next = design (i, value, rate);
            constexpr double k = 1.0 / kTick;
            b.slope = { k * (b.next.b0 - b.now.b0), k * (b.next.b1 - b.now.b1), k * (b.next.b2 - b.now.b2), k * (b.next.a1 - b.now.a1), k * (b.next.a2 - b.now.a2) };
        }

        if (! cut)
        {
            // At 0 dB the filter does nothing at all. It is left out as soon as its memory has died away.
            double memory = 0.0;
            for (auto& s : b.state)
                memory = std::max ({ memory, std::abs (s.z1), std::abs (s.z2) });
            b.resting = ! b.moving && value == 0.0 && memory < 1.0e-9;
            if (b.resting)
                b.state = {};
        }
    }
}

void Equaliser::run (float* const* x, int numCh, int n) noexcept
{
    for (int i = 0; i < (int) bands.size(); ++i)
    {
        auto& b = bands[(size_t) i];
        if (b.resting)
            continue;
        const bool mixing = ! b.mix.settled();
        auto coefs = b.now;
        auto mix = b.mix;
        for (int ch = 0; ch < numCh; ++ch)
        {
            coefs = b.now;
            mix = b.mix;
            auto state = b.state[(size_t) ch];
            float* y = x[ch];
            if (! b.moving && ! mixing)
            {
                for (int k = 0; k < n; ++k)
                    y[k] = (float) state.process (coefs, y[k]);
            }
            else
                for (int k = 0; k < n; ++k)
                {
                    if (b.moving)
                    {
                        coefs.b0 += b.slope.b0;
                        coefs.b1 += b.slope.b1;
                        coefs.b2 += b.slope.b2;
                        coefs.a1 += b.slope.a1;
                        coefs.a2 += b.slope.a2;
                    }
                    const double in = y[k], out = state.process (coefs, in);
                    y[k] = (float) (mixing ? in + rounded (mix.next()) * (out - in) : out);
                }
            b.state[(size_t) ch] = state;
        }
        b.now = coefs;
        b.mix = mix;
    }
}

void Equaliser::process (Audio a) noexcept
{
    if (! ready)
        return;
    if (fresh)
    {
        weight.snap (weight.aim());
        running = false;
        tickPos = 0;
        fresh = false;
    }

    for (int pos = 0; pos < a.n;)
    {
        const int n = std::min (kTick - tickPos, a.n - pos);
        float input[kMaxChannels][kTick], wet[kMaxChannels][kTick];
        float* x[kMaxChannels] {};
        for (int ch = 0; ch < a.numCh; ++ch)
        {
            for (int i = 0; i < n; ++i)
                input[ch][i] = sanitise (a.ch[(size_t) ch][pos + i]);
            std::memcpy (wet[ch], input[ch], sizeof (float) * (size_t) n);
            x[ch] = wet[ch];
        }

        const bool needed = ! weight.settled() || weight.current() > 0.0;
        if (needed && ! running)
            snap();
        if (needed && (tickPos == 0 || ! running))
            tick();
        running = needed;
        if (needed)
            run (x, a.numCh, n);

        if (weight.settled())
        {
            for (int ch = 0; ch < a.numCh; ++ch)
                std::memcpy (a.ch[(size_t) ch] + pos, running ? wet[ch] : input[ch], sizeof (float) * (size_t) n);
        }
        else
            for (int i = 0; i < n; ++i)
            {
                const double w = rounded (weight.next());
                for (int ch = 0; ch < a.numCh; ++ch)
                    a.ch[(size_t) ch][pos + i] = (float) ((1.0 - w) * input[ch][i] + w * wet[ch][i]);
            }
        tickPos = (tickPos + n) % kTick;
        pos += n;
    }
}

} // namespace nyz
