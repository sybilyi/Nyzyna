// Every control changes the sound. Walks over the whole parameter table, so a control that
// is added later and forgotten in the chain fails here.
#include "../../src/engine/Chain.h"
#include "../harness/Capture.h"
#include "../harness/Signal.h"
#include <string>

using namespace nyz;
using sig::Buffer;

namespace
{
    constexpr double kRate = 48000.0;

    /** Four plucked strings, half a second each. */
    Buffer riff (double shift)
    {
        Buffer b;
        for (const double f : { 41.2, 55.0, 73.4, 98.0 })
        {
            const auto one = sig::pluck (f * shift, 0.4, 0.5, kRate);
            b.insert (b.end(), one.begin(), one.end());
        }
        return b;
    }

    std::array<Buffer, 2> play (const Values& v, bool twoBasses)
    {
        auto chain = std::make_unique<Chain>();
        Chain::Transport t;
        t.offline = true;
        if (v.on (Pid::capOn))
            chain->capture.setModel (examples::model ("A2"));
        chain->prepare ({ kRate, 256 }, v);
        std::array<Buffer, 2> o { riff (1.0), riff (twoBasses ? 1.5 : 1.0) };
        for (int at = 0, n = (int) o[0].size(); at < n; at += 256)
            chain->process ({ { o[0].data() + at, o[1].data() + at }, 2, std::min (256, n - at) }, v, t);
        return o;
    }

    /** Settings under which the control has to be heard: its device is on, and whatever it acts on is there. */
    Values context (int p)
    {
        Values v;
        const std::string id = kParams[(size_t) p].id, device = id.substr (0, id.find ('.'));
        if (const int sw = findParam ((device + ".on").c_str()); sw >= 0)
            v[sw] = 1.0f;
        if (device == "amp300" || device == "drive" || device == "split")
            v[Pid::ampSelect] = device == "amp300" ? 0.0f : device == "drive" ? 1.0f : 2.0f;
        if (device == "eq9" || device == "eq")
        {
            v[Pid::ampSelect] = 1.0f;
            v[Pid::cabOn] = 0.0f; // the loudspeaker leaves little at 5 kHz
            v[Pid::eq9b5] = 6.0f; // something to switch off
        }
        if (id.starts_with ("drive.dist") && p != Pid::drvDist)
            v[Pid::drvLink] = 0.0f;
        if (p == Pid::drvLink)
            v[Pid::dstBass] = 12.0f;
        if (p == Pid::drvLoMidsFreq)
            v[Pid::drvLoMids] = 12.0f;
        if (p == Pid::drvHiMidsFreq)
            v[Pid::drvHiMids] = 12.0f;
        if (p == Pid::dstLoMidsFreq)
            v[Pid::dstLoMids] = 12.0f;
        if (p == Pid::dstHiMidsFreq)
            v[Pid::dstHiMids] = 12.0f;
        if (p == Pid::cabReflex || p == Pid::micASource || p == Pid::micBSource)
            v[Pid::cabType] = 1.0f; // the big cabinet has the reflex port and all nine microphones
        if (id.starts_with ("digitalwah.step"))
            v[Pid::dwahInterval] = 2.0f; // all eight steps within the riff
        if (p == Pid::gateOn)
            v[Pid::gateThreshold] = -20.0f; // at the default the riff never gets quiet enough to be cut
        if (p == Pid::delayDivision)
            v[Pid::delaySync] = 1.0f;
        return v;
    }

    double differenceDb (const std::array<Buffer, 2>& a, const std::array<Buffer, 2>& b)
    {
        double d = 0.0, ref = 0.0;
        for (size_t ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < a[ch].size(); ++i)
            {
                d += ((double) a[ch][i] - b[ch][i]) * ((double) a[ch][i] - b[ch][i]);
                ref += std::max ((double) a[ch][i] * a[ch][i], (double) b[ch][i] * b[ch][i]);
            }
        return 10.0 * std::log10 ((d + 1e-30) / (ref + 1e-30));
    }

    void walk (int part, int parts)
    {
        for (int p = part; p < Pid::count; p += parts)
        {
            const auto& info = kParams[(size_t) p];
            const bool source = p == Pid::micASource || p == Pid::micBSource;
            const int last = source ? kIrSource - 1 : (int) info.max; // an IR needs a file: tests/app does that
            auto v = context (p);
            v[p] = info.min;
            auto before = play (v, p == Pid::inputStereo);
            // Switches and lists: every position differs from the one before it. Knobs: one end from the other.
            for (int at = info.kind == ParamKind::choice ? (int) info.min + 1 : last; at <= last; ++at)
            {
                v[p] = info.kind == ParamKind::choice ? (float) at : info.max;
                const auto after = play (v, p == Pid::inputStereo);
                const double db = differenceDb (before, after);
                CHECK_MSG (db > -50.0, info.id << " at " << v[p] << ": " << db << " dB");
                before = after;
            }
        }
    }
}

TEST (every_control_is_heard_1) { walk (0, 6); }
TEST (every_control_is_heard_2) { walk (1, 6); }
TEST (every_control_is_heard_3) { walk (2, 6); }
TEST (every_control_is_heard_4) { walk (3, 6); }
TEST (every_control_is_heard_5) { walk (4, 6); }
TEST (every_control_is_heard_6) { walk (5, 6); }
