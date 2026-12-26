#include "Metronome.h"

namespace nyz
{
namespace
{
constexpr double kMinBpm = 40.0, kMaxBpm = 240.0;

/** Noise with a level of 1/3 as a sum of fixed sines, so that it is the same at every sample rate. */
std::vector<double> renderNoise (double low, double high, double seconds, double sr)
{
    struct Partial { double freq, phase; };
    std::array<Partial, 48> partials;
    std::uint32_t seed = 11;
    const auto random = [&seed] { seed = seed * 1664525u + 1013904223u; return (double) seed / 4294967296.0; };
    for (auto& p : partials)
    {
        p.freq = expMap (random(), low, high);
        p.phase = kTwoPi * random();
    }
    std::vector<double> out ((size_t) std::lround (seconds * sr));
    for (size_t i = 0; i < out.size(); ++i)
        for (auto& p : partials)
            out[i] += std::sin (kTwoPi * p.freq * (double) i / sr + p.phase) * std::sqrt (2.0 / (double) partials.size()) / 3.0;
    return out;
}

struct Moment { double t, hiss, metal; }; // seconds since the start, noise from 3 kHz up, noise from 6 kHz up
struct Recipe { double seconds; double (*shape) (const Moment&, bool accent); };

double tone (const Moment& m, double freq) noexcept { return std::sin (kTwoPi * freq * m.t); }
double rise (const Moment& m, double seconds) noexcept { return std::min (1.0, m.t / seconds); }
double fall (const Moment& m, double seconds) noexcept { return std::exp (-m.t / seconds); }

constexpr double kLongest = 0.100; // eighths at 240 BPM are 125 ms apart
const std::array<Recipe, Metronome::kSounds.size()> kRecipes { {
    { 0.060, [] (const Moment& m, bool accent)
        { return 0.85 * tone (m, accent ? 1800.0 : 1200.0) * rise (m, 0.0005) * fall (m, 0.012) + 0.15 * m.hiss * rise (m, 0.0002) * fall (m, 0.0025); } },
    // Wood block: a bar rings at 1 and 2.76 times its pitch, the upper tone only for a moment.
    { kLongest, [] (const Moment& m, bool accent)
        {
            const double f = accent ? 1300.0 : 950.0;
            return tone (m, f) * fall (m, 0.022) + 0.5 * tone (m, 2.76 * f) * fall (m, 0.005) + 0.4 * m.hiss * rise (m, 0.0002) * fall (m, 0.0015);
        } },
    // Cowbell: two hollow tones a little more than a fifth apart, a hard knock and a short ring.
    { kLongest, [] (const Moment& m, bool accent)
        {
            double x = 0.0;
            for (double f : { 565.0, 860.0 })
                for (int k = 1; k <= 7; k += 2)
                    x += tone (m, (accent ? 1.26 : 1.0) * f * k) / k;
            return x * (0.45 * fall (m, 0.008) + 0.55 * fall (m, 0.045));
        } },
    // Closed hi-hat; the accent stays open a little longer.
    { kLongest, [] (const Moment& m, bool accent) { return m.metal * rise (m, 0.0003) * fall (m, accent ? 0.045 : 0.028); } },
    { 0.060, [] (const Moment& m, bool accent) { return tone (m, accent ? 2000.0 : 1000.0) * rise (m, 0.001); } },
} };

/** Energy after a low cut at 1 kHz: close enough to what the ear makes of something this short. */
double loudness (const std::vector<float>& sound, double sr)
{
    const double a = std::exp (-kTwoPi * 1000.0 / sr);
    double y = 0.0, before = 0.0, sum = 0.0;
    for (float x : sound)
    {
        y = a * (y + x - before);
        before = x;
        sum += y * y;
    }
    return sum;
}

/** Peak of 1. */
std::vector<float> renderSound (const Recipe& recipe, bool accent, const std::vector<double>& hiss, const std::vector<double>& metal, double sr)
{
    std::vector<float> out ((size_t) std::lround (recipe.seconds * sr));
    double peak = 0.0;
    for (size_t i = 0; i < out.size(); ++i)
    {
        const Moment m { (double) i / sr, hiss[i], metal[i] };
        const double fade = (m.t - recipe.seconds + 0.016) / 0.016;
        const double x = recipe.shape (m, accent) * (fade > 0.0 ? 0.5 + 0.5 * std::cos (kPi * fade) : 1.0);
        out[i] = (float) x;
        peak = std::max (peak, std::abs (x));
    }
    for (auto& x : out)
        x = (float) (x / peak);
    return out;
}

double beatsPerQuarter (int signature) noexcept { return Metronome::signature (signature).eighths ? 2.0 : 1.0; }
double quartersPerBar (int signature) noexcept { return Metronome::beatsPerBar (signature) / beatsPerQuarter (signature); }
} // namespace

void Metronome::prepare (const Spec& s)
{
    sampleRate = s.sampleRate;
    const auto hiss = renderNoise (3000.0, 14000.0, kLongest, sampleRate), metal = renderNoise (6000.0, 16000.0, kLongest, sampleRate);
    for (size_t k = 0; k < sounds.size(); ++k)
        for (size_t accent = 0; accent < 2; ++accent)
        {
            auto& sound = sounds[k][accent];
            sound = renderSound (kRecipes[k], accent == 1, hiss, metal, sampleRate);
            const double level = std::sqrt (loudness (sounds[0][accent], sampleRate) / loudness (sound, sampleRate));
            for (auto& x : sound)
                x *= (float) std::min (1.0, level); // as loud as the first one
        }
    volume.prepare (sampleRate, 10.0);
    reset();
}

void Metronome::reset() noexcept
{
    voices = {};
    volume.snap (volume.aim());
    rewind();
}

void Metronome::rewind() noexcept
{
    position = 0.0;
    nextBeat = 0;
    beat.store (params.running ? 0 : -1, std::memory_order_relaxed);
}

void Metronome::setParams (const Params& p) noexcept
{
    const Params old = params;
    params = p;
    params.bpm = isFinite (p.bpm) ? clamp (p.bpm, kMinBpm, kMaxBpm) : old.bpm;
    params.signature = p.signature < 0 || p.signature >= (int) kSignatures.size() ? 0 : p.signature;
    params.sound = p.sound < 0 || p.sound >= (int) kSounds.size() ? 0 : p.sound;
    volume.target (isFinite (p.volumeDb) ? dbToGain (std::min (p.volumeDb, 12.0f)) : volume.aim());
    if (! ringing())
        volume.snap (volume.aim());

    if (params.running != old.running)
        rewind();
    else if (params.running && params.signature != old.signature)
    {
        // The quarter notes go on. After a click the position is always past it, so nothing is struck twice.
        position = std::fmod (position, quartersPerBar (params.signature));
        nextBeat = (int) std::ceil (position * beatsPerQuarter (params.signature));
    }
}

void Metronome::strike() noexcept
{
    if (nextBeat >= beatsPerBar (params.signature))
    {
        nextBeat = 0;
        position -= quartersPerBar (params.signature);
    }

    // The bar line, then the start of a group or a quarter note, then the eighths inside a group.
    const auto& bar = signature (params.signature);
    const bool group = bar.startsGroup (nextBeat);
    const double db = nextBeat == 0 ? 0.0 : group || ! bar.eighths ? -5.0 : -13.0;
    voices[(size_t) nextVoice] = { &sounds[(size_t) params.sound][group ? 1 : 0], 0, (float) dbToGain (db) };
    nextVoice ^= 1; // a click is shorter than the shortest beat, so the second voice serves quick restarts only
    beat.store (nextBeat++, std::memory_order_relaxed);
}

void Metronome::process (Audio a) noexcept
{
    if (sounds[0][0].empty() || (! params.running && ! ringing()))
        return;

    const double step = params.bpm / (60.0 * sampleRate);
    const double toQuarters = 1.0 / beatsPerQuarter (params.signature);
    for (int i = 0; i < a.n; ++i)
    {
        if (params.running)
        {
            // The sample nearest to the beat. The rounding errors of ten minutes add up to less than 0.001 samples.
            if (position + 0.5 * step >= nextBeat * toQuarters)
                strike();
            position += step;
        }

        const auto gain = (float) volume.next();
        float x = 0.0f;
        for (auto& v : voices)
            if (v.sound != nullptr)
            {
                x += (*v.sound)[(size_t) v.pos] * v.gain;
                if (++v.pos == (int) v.sound->size())
                    v.sound = nullptr;
            }
        for (int c = 0; c < a.numCh; ++c)
            a.ch[(size_t) c][i] += x * gain;
    }
}

std::optional<double> TapTempo::tap (double t) noexcept
{
    constexpr double kBounce = 0.15, kPause = 2.5;
    if (! isFinite (t))
        return estimate();

    if (count > 0)
    {
        const double gap = t - times[(size_t) count - 1];
        if (gap >= 0.0 && gap < kBounce)
            return estimate();
        if (gap < 0.0 || gap > kPause)
            count = 0;
    }

    // Three equal intervals that do not fit the old tempo: the player has changed their mind. Two are not enough, a
    // stray tap in the middle of a beat makes two equal halves.
    if (count >= 4)
    {
        TapTempo old = *this;
        old.count -= 2;
        const double before = 60.0 / *old.estimate();
        const double c = t - times[(size_t) count - 1], b = times[(size_t) count - 1] - times[(size_t) count - 2],
                     a = times[(size_t) count - 2] - times[(size_t) count - 3];
        const double longest = std::max ({ a, b, c }), shortest = std::min ({ a, b, c });
        if (longest / shortest < 1.15 && (shortest > 1.15 * before || longest < 0.85 * before))
        {
            std::copy (times.begin() + (count - 3), times.begin() + count, times.begin());
            count = 3;
        }
    }

    if (count == kMax)
    {
        std::copy (times.begin() + 1, times.end(), times.begin());
        --count;
    }
    times[(size_t) count++] = t;
    return estimate();
}

std::optional<double> TapTempo::estimate() const noexcept
{
    if (count < 2)
        return std::nullopt;

    std::array<double, kMax> gaps {};
    for (int i = 1; i < count; ++i)
        gaps[(size_t) i - 1] = times[(size_t) i] - times[(size_t) i - 1];
    std::sort (gaps.begin(), gaps.begin() + (count - 1));
    const double typical = gaps[(size_t) (count - 2) / 2]; // the lower one of an even number: a missed tap only makes gaps longer

    // Number the taps in beats and leave out those that fall between two beats. Any tap may be the bad one, also the
    // first, so try every tap as the start and keep the longest run. Then the slope of the regression line is the beat.
    int best = 0;
    double beat = typical;
    for (int start = 0; start < count - 1; ++start)
    {
        double k = 0, last = times[(size_t) start], n = 1, sk = 0, st = 0, skk = 0, skt = 0;
        for (int i = start + 1; i < count; ++i)
        {
            const double ratio = (times[(size_t) i] - last) / typical, whole = std::round (ratio);
            if (whole < 1.0 || std::abs (ratio - whole) > 0.25)
                continue;
            k += whole;
            last = times[(size_t) i];
            const double x = last - times[(size_t) start];
            n += 1; sk += k; st += x; skk += k * k; skt += k * x;
        }
        if ((int) n > best && n > 1)
        {
            best = (int) n;
            beat = (n * skt - sk * st) / (n * skk - sk * sk);
        }
    }
    return clamp (60.0 / beat, kMinBpm, kMaxBpm);
}

} // namespace nyz
