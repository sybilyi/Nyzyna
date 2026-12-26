#include "Overdrive.h"

namespace nyz
{
using namespace shaper;

namespace
{
constexpr double kVolts = 4.467;    // 1.0 in the signal is this many volts at the jack
constexpr int kControlStep = 64;    // internal samples between two control updates
constexpr double kGround = 3.3e3;   // sets the gain of the stage together with the feedback resistance
constexpr double kFeedbackLow = 4.7e3, kFeedbackHigh = 334.7e3;
constexpr double kBodyHz = 146.0;   // the boost starts here, low notes pass mostly clean
constexpr double kRail = 4.0;       // supply limit of the stage in volts
constexpr double kMakeup = 0.30;    // the default settings are as loud as the input
constexpr double kKnee = 5.0e-7;    // finest range of the diode tables, in ampere
constexpr int kOctaves = 16;        // up to 33 mA; the hottest input gives 22 mA

double taper (double x) noexcept { return (std::pow (32.1, x) - 1.0) / 31.1; }

/** Mean of a hard limit at +/-kRail over the way from x1 to x. */
double railMean (double x, double x1) noexcept
{
    const double dx = x - x1;
    if ((std::abs (x) <= kRail && std::abs (x1) <= kRail) || std::abs (dx) < 1.0e-6)
        return clamp (0.5 * (x + x1), -kRail, kRail);
    const auto area = [] (double v)
    {
        const double m = std::abs (v);
        return m <= kRail ? 0.5 * m * m : kRail * (m - 0.5 * kRail);
    };
    return (area (x) - area (x1)) / dx;
}
}

void Overdrive::prepare (const Spec& s)
{
    const int stages = s.sampleRate < 66000.0 ? 2 : (s.sampleRate < 132000.0 ? 1 : 0);
    fs = s.sampleRate * (1 << stages);
    step = kControlStep >> stages;

    if (! tablesReady)
        for (int b = 0; b < kBanks; ++b)
            cells[(size_t) b].build (kKnee, kOctaves, [r = expMap ((double) b / (kBanks - 1), kFeedbackLow, kFeedbackHigh)] (double i)
                                     { return diodeCell (i, r, 1.752 * kVt, 2.6 * kVt); });
    tablesReady = true;

    for (auto& c : channels)
    {
        c.os.prepare (stages, step);
        c.body.set (kBodyHz, fs);
        c.dc.set (8.0, fs);
    }
    air = design::lowPass (fs, 9000.0, 0.7);
    warmth = design::lowShelf (fs, 70.0, 3.0);

    for (auto* k : { &drive, &tone, &level })
        k->prepare (fs / kControlStep, 10.0);
    for (auto* r : { &bankRamp, &gainRamp })
        r->prepare (kControlStep * 1000.0, 1.0);
    setParams ({});
    reset();
}

void Overdrive::reset() noexcept
{
    for (auto& c : channels)
    {
        c.os.reset();
        for (auto* f : { &c.body, &c.tone, &c.dc })
            f->reset();
        c.air.reset();
        c.warmth.reset();
        c.clean1 = c.current1 = c.areaLow1 = c.areaHigh1 = c.rail1 = 0.0;
        c.bank = 0;
    }
    phase = 0;
    fresh = true;
}

void Overdrive::setParams (const Params& p) noexcept
{
    drive.target (clamp (p.drive * 0.01, 0.0, 1.0));
    tone.target (clamp (p.tone * 0.01, 0.0, 1.0));
    level.target (clamp (p.level * 0.01, 0.0, 1.0));
}

void Overdrive::updateControls() noexcept
{
    if (fresh)
        for (auto* k : { &drive, &tone, &level })
            k->snap (k->aim());

    if (fresh || ! tone.settled())
    {
        const double hz = expMap (tone.next(), 700.0, 7000.0);
        for (auto& c : channels)
            c.tone.set (hz, fs);
    }

    // Position between the tables, exact in resistance.
    const double r = kFeedbackLow + (kFeedbackHigh - kFeedbackLow) * taper (drive.next());
    const auto resistance = [] (int b) { return expMap ((double) b / (kBanks - 1), kFeedbackLow, kFeedbackHigh); };
    const int bank = clamp ((int) (std::log (r / kFeedbackLow) / std::log (kFeedbackHigh / kFeedbackLow) * (kBanks - 1)), 0, kBanks - 2);
    const double position = bank + clamp ((r - resistance (bank)) / (resistance (bank + 1) - resistance (bank)), 0.0, 1.0);

    // Level: silent at 0, 0 dB at noon, +12 dB at the end.
    const double turn = level.next(), gain = 4.0 * turn * turn * kMakeup / kVolts;

    if (fresh)
    {
        bankRamp.snap (position);
        gainRamp.snap (gain);
    }
    bankRamp.target (position);
    gainRamp.target (gain);
    fresh = false;
}

void Overdrive::process (Audio a) noexcept
{
    for (int pos = 0; pos < a.n;)
    {
        if (phase == 0)
            updateControls();
        const int n = std::min (step - phase, a.n - pos);
        Ramp bank = bankRamp, gain = gainRamp;
        for (int c = 0; c < a.numCh; ++c)
        {
            bank = bankRamp;
            gain = gainRamp;
            render (channels[(size_t) c], a.ch[(size_t) c] + pos, n, bank, gain);
        }
        bankRamp = bank;
        gainRamp = gain;
        phase = (phase + n) % step;
        pos += n;
    }
}

void Overdrive::render (Channel& c, float* x, int n, Ramp& bankPosition, Ramp& gain) noexcept
{
    for (int i = 0; i < n; ++i)
        x[i] = clamp (sanitise (x[i]), -8.0f, 8.0f);

    double* hi = c.os.up (x, n);
    const int count = n * c.os.factor();
    for (int i = 0; i < count; ++i)
    {
        const double in = hi[i] * kVolts, current = c.body.highPass (in) / kGround;

        const double position = bankPosition.next();
        const int bank = std::min ((int) position, kBanks - 2);
        const double w = position - bank;
        const auto& low = cells[(size_t) bank];
        const auto& high = cells[(size_t) bank + 1];
        if (bank != c.bank)
        {
            const auto p = low.locate (c.current1);
            c.areaLow1 = low.integral (p);
            c.areaHigh1 = high.integral (p);
            c.bank = bank;
        }

        // Mean of the cell voltage over the way from the last current to this one.
        const auto place = low.locate (current);
        const double areaLow = low.integral (place), areaHigh = high.integral (place), step1 = current - c.current1;
        double squeezed;
        if (std::abs (step1) > low.nearly())
            squeezed = lerp (areaLow - c.areaLow1, areaHigh - c.areaHigh1, w) / step1;
        else
        {
            const auto middle = low.locate (0.5 * (current + c.current1));
            squeezed = lerp (low.value (middle), high.value (middle), w);
        }
        c.current1 = current;
        c.areaLow1 = areaLow;
        c.areaHigh1 = areaHigh;

        // The clean part takes the same half sample of delay as the squeezed one.
        const double sum = 0.5 * (in + c.clean1) + squeezed;
        c.clean1 = in;
        const double limited = railMean (sum, c.rail1);
        c.rail1 = sum;

        const double voiced = c.air.process (air, c.tone.lowPass (c.dc.highPass (limited)));
        hi[i] = c.warmth.process (warmth, voiced) * gain.next();
    }
    c.os.down (hi, x, n);
}

} // namespace nyz
