#include "WavIr.h"
#include "CabModel.h"
#include "core/Fft.h"

namespace nyz
{
namespace
{
constexpr double kLongestFile = 30.0;     // seconds
constexpr double kKept = 0.2, kFade = 0.01;
constexpr double kLowestRate = 1000.0, kHighestRate = 768000.0;
constexpr size_t kShortest = 16;          // samples
constexpr double kOutside = 0.1;          // weight of the range above the top of the file, see replaceLead()

constexpr const char* kNotWav = "This is not a WAV file.";
constexpr const char* kDamaged = "The WAV file is damaged.";
constexpr const char* kFormat = "Only 16, 24 and 32 bit PCM and 32 and 64 bit float WAV files are supported.";
constexpr const char* kRate = "The sample rate of the file is not supported.";
constexpr const char* kTooLong = "The file is longer than 30 seconds.";
constexpr const char* kTooShort = "The file is too short to be an impulse response.";
constexpr const char* kSilent = "The file contains only silence.";
constexpr const char* kBadSamples = "The file contains broken samples.";

bool fail (std::string& error, const char* text) { error = text; return false; }

/** Little-endian number of 1..8 bytes. The caller has checked the bounds. */
std::uint64_t number (const std::uint8_t* p, int bytes) noexcept
{
    std::uint64_t v = 0;
    for (int i = 0; i < bytes; ++i)
        v |= (std::uint64_t) p[i] << (8 * i);
    return v;
}

bool validRate (double rate) noexcept { return isFinite (rate) && rate >= kLowestRate && rate <= kHighestRate; }

double sample (const std::uint8_t* p, int bytes, bool isFloat) noexcept
{
    const auto raw = number (p, bytes);
    if (isFloat)
        return bytes == 4 ? (double) std::bit_cast<float> ((std::uint32_t) raw) : std::bit_cast<double> (raw);
    const auto shifted = (std::int64_t) (raw << (64 - 8 * bytes)); // the sign bit goes to the top
    return (double) shifted * 0x1.0p-63;
}

/** Windowed sinc for one side: 32 zero crossings, Kaiser window with beta 9. */
class Kernel
{
public:
    static constexpr int kCrossings = 32;

    Kernel() : table ((size_t) kCrossings * kSteps + 2, 0.0)
    {
        auto bessel = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 40; ++k)
                sum += term *= (0.5 * x / k) * (0.5 * x / k);
            return sum;
        };
        const double top = bessel (9.0);
        for (int i = 0; i < kCrossings * kSteps; ++i)
        {
            const double u = (double) i / kSteps, r = u / kCrossings;
            table[(size_t) i] = (i == 0 ? 1.0 : std::sin (kPi * u) / (kPi * u)) * bessel (9.0 * std::sqrt (1.0 - r * r)) / top;
        }
    }

    double operator() (double u) const noexcept // 0 <= u <= kCrossings
    {
        const double t = u * kSteps;
        const auto i = (size_t) t;
        return table[i] + (t - (double) i) * (table[i + 1] - table[i]);
    }

private:
    static constexpr int kSteps = 1024;
    std::vector<double> table;
};

/** The curve through the samples of a response also has a part before time zero, large if the response starts at once.
    Cutting it off costs up to 5 dB of level at the top when 44.1 kHz becomes 192 kHz, keeping it costs latency. So the
    first 16 samples take its place: they are chosen for the least relative error of the spectrum up to 18 kHz, and with
    little weight for no new content above the top of the file. That is a small system of linear equations.
    lead[k] stands k + 1 samples before y[0]; x is the response before resampling, for the size of the spectrum. */
void replaceLead (std::vector<float>& y, const std::vector<double>& lead, const std::vector<float>& x, double from, double to)
{
    constexpr int size = 16, inside = 96, points = inside + 32;
    if (y.size() < (size_t) size)
        return;
    const double top = std::min (18000.0, 0.41 * std::min (from, to));
    auto spectrum = [] (const auto& v, double w, int first) // sum of v[n] e^(-jw(n + first))
    {
        const auto turn = std::polar (1.0, -w);
        auto phase = std::polar (1.0, -w * first);
        std::complex<double> sum = 0.0;
        for (const double value : v)
        {
            sum += value * phase;
            phase *= turn;
        }
        return sum;
    };

    std::array<double, inside> power {};
    double loudest = 0.0;
    for (int i = 0; i < inside; ++i)
        loudest = std::max (loudest, power[(size_t) i] = std::norm (spectrum (x, kTwoPi * top * i / (inside - 1) / from, 0)));

    // Normal equations: the matrix depends only on the distance of row and column.
    std::array<double, size> distance {}, wanted {};
    for (int i = 0; i < points; ++i)
    {
        const bool audible = i < inside;
        const double f = audible ? top * i / (inside - 1) : lerp (top, 0.5 * to, (double) (i - inside + 1) / (points - inside));
        const double w = kTwoPi * f / to, importance = audible ? loudest / (power[(size_t) i] + 1.0e-5 * loudest) : kOutside;
        const auto target = std::conj (spectrum (lead, w, 1)); // the lead-in runs backwards in time
        for (int k = 0; k < size; ++k)
        {
            distance[(size_t) k] += importance * std::cos (w * k);
            wanted[(size_t) k] += importance * (target * std::polar (1.0, w * k)).real();
        }
    }
    double m[size][size + 1];
    for (int r = 0; r < size; ++r)
    {
        for (int c = 0; c < size; ++c)
            m[r][c] = distance[(size_t) std::abs (r - c)] * (r == c ? 1.0 + 1.0e-5 : 1.0);
        m[r][size] = wanted[(size_t) r];
    }
    for (int k = 0; k < size; ++k) // elimination; the matrix is positive definite, so no pivoting
        for (int r = k + 1; r < size; ++r)
        {
            const double f = m[r][k] / m[k][k];
            for (int c = k; c <= size; ++c)
                m[r][c] -= f * m[k][c];
        }
    for (int r = size - 1; r >= 0; --r)
    {
        double v = m[r][size];
        for (int c = r + 1; c < size; ++c)
            v -= m[r][c] * wanted[(size_t) c];
        wanted[(size_t) r] = v / m[r][r];
        y[(size_t) r] += (float) wanted[(size_t) r];
    }
}
} // namespace

bool parseWav (const std::uint8_t* data, size_t size, IrData& out, std::string& error)
{
    auto isTag = [&] (size_t at, const char* tag) { return std::memcmp (data + at, tag, 4) == 0; };
    if (data == nullptr || size < 12 || ! isTag (0, "RIFF") || ! isTag (8, "WAVE"))
        return fail (error, kNotWav);

    int format = 0, bits = 0;
    size_t channels = 0, frame = 0, from = 0, length = 0;
    double rate = 0.0;
    bool found = false;

    for (size_t pos = 12; size - pos >= 8 && ! (found && format != 0);)
    {
        const size_t body = pos + 8, wanted = (size_t) number (data + pos + 4, 4), there = std::min (wanted, size - body);
        const auto* p = data + body;
        if (isTag (pos, "fmt "))
        {
            if (there < 16)
                return fail (error, kDamaged);
            format = (int) number (p, 2);
            channels = (size_t) number (p + 2, 2);
            rate = (double) number (p + 4, 4);
            frame = (size_t) number (p + 12, 2);
            bits = (int) number (p + 14, 2);
            if (format == 0xFFFE)
            {
                // the real format hides in the first two bytes of a GUID
                static constexpr std::uint8_t rest[14] { 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 };
                if (there < 40)
                    return fail (error, kDamaged);
                if (std::memcmp (p + 26, rest, sizeof (rest)) != 0)
                    return fail (error, kFormat);
                format = (int) number (p + 24, 2);
            }
        }
        else if (isTag (pos, "data"))
        {
            from = body;
            length = there; // less than announced if the file was cut off
            found = true;
        }
        const size_t next = wanted + (wanted & 1);
        if (next > size - body)
            break;
        pos = body + next;
    }

    if (format == 0 || ! found)
        return fail (error, kDamaged);
    const bool pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32), isFloat = format == 3 && (bits == 32 || bits == 64);
    if (! pcm && ! isFloat)
        return fail (error, kFormat);
    const int bytes = bits / 8;
    if (channels == 0 || frame != channels * (size_t) bytes)
        return fail (error, kDamaged);
    if (! validRate (rate))
        return fail (error, kRate);
    const size_t frames = length / frame;
    if (frames < kShortest)
        return fail (error, kTooShort);
    if ((double) frames > kLongestFile * rate)
        return fail (error, kTooLong);

    IrData d;
    d.rate = rate;
    for (size_t c = 0; c < std::min (channels, (size_t) 2); ++c)
    {
        auto& side = c == 0 ? d.left : d.right;
        side.resize (frames);
        for (size_t i = 0; i < frames; ++i)
        {
            const double v = sample (data + from + i * frame + c * (size_t) bytes, bytes, isFloat);
            if (! isFinite (v) || std::abs (v) > 1.0e30)
                return fail (error, kBadSamples);
            side[i] = (float) v;
        }
    }
    out = std::move (d);
    return true;
}

bool trimIr (IrData& d, std::string& error)
{
    if (! validRate (d.rate))
        return fail (error, kRate);
    if (d.left.size() < kShortest)
        return fail (error, kTooShort);
    if (! d.right.empty())
        d.right.resize (d.left.size(), 0.0f);

    float peak = 0.0f;
    for (auto* side : { &d.left, &d.right })
        for (float v : *side)
        {
            if (! isFinite (v))
                return fail (error, kBadSamples);
            peak = std::max (peak, std::abs (v));
        }
    if (peak < 1.0e-9f)
        return fail (error, kSilent);

    // No lead-in is kept: even eight samples would make comb notches against the other slot.
    size_t start = 0;
    const float threshold = 0.01f * peak;
    while (std::abs (d.left[start]) < threshold && (d.right.empty() || std::abs (d.right[start]) < threshold))
        ++start;
    const size_t end = std::min (d.left.size(), start + (size_t) std::ceil (kKept * d.rate) + 1);
    for (auto* side : { &d.left, &d.right })
        if (! side->empty())
        {
            side->assign (side->begin() + (std::ptrdiff_t) start, side->begin() + (std::ptrdiff_t) end);
            for (auto& v : *side)
                v /= peak;
        }
    return true;
}

std::vector<float> resampleIr (const std::vector<float>& x, double from, double to)
{
    if (from == to || x.empty())
        return x;
    static const Kernel kernel;
    const double cut = 0.95 * std::min (1.0, to / from), step = from / to, reach = Kernel::kCrossings / cut;
    auto at = [&] (double t) // the curve through the samples, at t old samples
    {
        const auto first = (size_t) std::max (0.0, std::ceil (t - reach));
        const double last = std::min ((double) x.size() - 1.0, std::floor (t + reach));
        double sum = 0.0;
        for (size_t k = first; (double) k <= last; ++k)
            sum += (double) x[k] * kernel (std::min (cut * std::abs (t - (double) k), (double) Kernel::kCrossings));
        return sum * cut * step;
    };

    std::vector<float> y ((size_t) std::ceil (((double) x.size() + reach) / step) + 1);
    for (size_t n = 0; n < y.size(); ++n)
        y[n] = (float) at ((double) n * step);

    std::vector<double> lead;
    for (int n = 1; n * step < reach; ++n)
        lead.push_back (at (-n * step));
    replaceLead (y, lead, x, from, to);
    return y;
}

int longestIr (double sampleRate) noexcept { return (int) std::lround (kKept * sampleRate); }

IrData fitIr (const IrData& in, double sampleRate)
{
    IrData out;
    out.rate = sampleRate;
    const auto longest = (size_t) longestIr (sampleRate), fade = (size_t) std::lround (kFade * sampleRate);
    const auto size = (int) std::bit_ceil (std::max (longest, (size_t) (sampleRate / 3.0)));
    RealFft fft (size);
    std::vector<std::complex<float>> bins ((size_t) size / 2 + 1);
    std::vector<float> time ((size_t) size);
    double weights = 0.0, passed = 0.0;

    for (const bool right : { false, true })
    {
        const auto& source = right ? in.right : in.left;
        auto& side = right ? out.right : out.left;
        if (source.empty())
            continue;
        side = resampleIr (source, in.rate, sampleRate);
        if (side.size() >= longest)
        {
            side.resize (longest);
            for (size_t i = 0; i < fade; ++i)
                side[longest - fade + i] *= (float) (0.5 * (1.0 + std::cos (kPi * (double) (i + 1) / (double) fade)));
        }

        // Average power over the ear and bass weighting, per octave.
        std::fill (time.begin(), time.end(), 0.0f);
        std::copy (side.begin(), side.end(), time.begin());
        fft.forward (time.data(), bins.data());
        for (size_t k = 1; k < bins.size(); ++k)
        {
            const double f = (double) k * sampleRate / size;
            if (f < 20.0 || f > 20000.0)
                continue;
            const double w = loudnessWeight (f) / f;
            weights += w;
            passed += w * std::norm (std::complex<double> (bins[k]));
        }
    }

    const auto gain = (float) clamp (std::sqrt (weights / std::max (passed, 1.0e-30)), 1.0e-4, 100.0);
    for (auto* side : { &out.left, &out.right })
        for (auto& v : *side)
            v *= gain;
    return out;
}

} // namespace nyz
