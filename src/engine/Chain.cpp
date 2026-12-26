#include "Chain.h"

namespace nyz
{

namespace
{
    int micIndex (CabType type, int source) noexcept
    {
        return source >= kIrSource ? -1 : std::min (source, micCount (type) - 1);
    }

    void add (Audio to, Audio from) noexcept
    {
        for (int c = 0; c < to.numCh; ++c)
            for (int i = 0; i < to.n; ++i)
                to.ch[(size_t) c][i] += from.ch[(size_t) c][i];
    }

    /** Band-limited conversion of the test bass, which plays in a loop. The filter comes from a table
        with 512 steps between two samples and a straight line between the steps: error below -100 dB. */
    std::vector<float> resample (const std::vector<float>& in, double from, double to)
    {
        if (in.empty())
            return in;
        constexpr int kSteps = 512;
        const double step = from / to, cut = std::min (1.0, to / from) * 0.95;
        const int reach = (int) std::ceil (24.0 / cut), taps = 2 * reach;

        std::vector<float> table ((size_t) ((kSteps + 1) * taps));
        for (int s = 0; s <= kSteps; ++s)
            for (int t = 0; t < taps; ++t)
            {
                const double x = t - reach + 1 - (double) s / kSteps;
                const double sinc = x == 0.0 ? cut : std::sin (kPi * cut * x) / (kPi * x);
                table[(size_t) (s * taps + t)] = (float) (sinc * (0.5 + 0.5 * std::cos (kPi * x / reach)));
            }

        // The end before the start and the start after the end.
        const auto size = (std::int64_t) in.size();
        std::vector<float> loop ((size_t) (size + taps));
        for (std::int64_t i = 0; i < size + taps; ++i)
            loop[(size_t) i] = in[(size_t) (((i - reach + 1) % size + size) % size)];

        std::vector<float> out ((size_t) std::llround ((double) size / step));
        for (size_t k = 0; k < out.size(); ++k)
        {
            const double pos = (double) k * step, fine = (pos - std::floor (pos)) * kSteps;
            const int row = (int) fine;
            const auto between = (float) (fine - row);
            const float* const x = loop.data() + (std::int64_t) pos;
            const float* const h = table.data() + (std::int64_t) row * taps;
            const float y = pitch::dot (x, h, taps);
            out[k] = between == 0.0f ? y : lerp (y, pitch::dot (x, h + taps, taps), between);
        }
        return out;
    }
}

std::shared_ptr<const std::vector<float>> TestBass::at (double rate) const
{
    const std::lock_guard guard (lock);
    auto& kept = converted[rate];
    auto result = kept.lock();
    if (result == nullptr)
        kept = result = std::make_shared<const std::vector<float>> (rate == sampleRate ? samples : resample (samples, sampleRate, rate));
    return result;
}

void Chain::Meter::push (const float* x, int n) noexcept
{
    float top = peak.load (std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
        top = std::max (top, std::abs (x[i]));
    peak.store (top, std::memory_order_relaxed);
}

void Chain::setTestBass (std::shared_ptr<const TestBass> b)
{
    bassSource = std::move (b);
    bassRate = 0.0;
}

void Chain::prepare (const Spec& s, const Values& values)
{
    spec = s;

    if (bassSource != nullptr && bassRate != s.sampleRate)
    {
        bass = bassSource->at (s.sampleRate);
        bassRate = s.sampleRate;
        bassPos = 0;
    }

    for (auto* p : { &dry, &copy, &sum, &low, &lowPart })
        for (auto& c : *p)
            c.assign ((size_t) s.maxBlock, 0.0f);

    gate.prepare (s);          transposer.prepare (s);
    compressor.prepare (s);    autoWah.prepare (s);     digitalWah.prepare (s);
    octaver.prepare (s);       overdrive.prepare (s);   fuzz.prepare (s);
    amp300.prepare (s);        ampDrive.prepare (s);    ampSplit.prepare (s);
    capture.prepare (s);
    equaliser.prepare (s);     chorus.prepare (s);      delay.prepare (s);
    reverb.prepare (s);        doubler.prepare (s);     metronome.prepare (s);
    tuner.prepare (s.sampleRate);
    analyser.prepare (s.sampleRate);

    for (auto* w : { &gateSw, &compSw, &awahSw, &dwahSw, &octSw, &odSw, &fuzzSw, &chorusSw, &delaySw, &reverbSw, &doublerSw })
        w->prepare (s);
    for (auto& p : power)   p.prepare (s);
    for (auto& r : lowGate) r.prepare (s.sampleRate, 12.0);
    for (auto& m : ampMix)  m.prepare (s.sampleRate, 25.0);
    for (auto& d : dryDelay) d.prepare (std::max (1, transposer.maxLatencySamples() + capture.maxLatencySamples()));
    inGain.prepare (s.sampleRate, 15.0);
    outGain.prepare (s.sampleRate, 15.0);
    for (auto* r : { &duck, &mute, &wet, &bassMix, &bassGain, &dryMove })
        r->prepare (s.sampleRate, 12.0);

    // Start exactly at the wanted settings, without fades.
    stereo = values.on (Pid::inputStereo);
    fresh = true;
    apply (values, {});
    updateLatency();
    for (size_t i = 0; i < kAmps; ++i)
    {
        ampMix[i].snap ((int) i == amp ? 1.0 : 0.0);
        power[i].snap (powerOn (values, (int) i));
        lowGate[i].snap (powerOn (values, (int) i) ? 1.0 : 0.0);
        ampRuns[i] = (int) i == amp;
    }
    gateSw.snap (values.on (Pid::gateOn));
    compSw.snap (values.on (Pid::compOn));
    awahSw.snap (values.on (Pid::awahOn));
    dwahSw.snap (values.on (Pid::dwahOn));
    octSw.snap (values.on (Pid::octOn));
    odSw.snap (values.on (Pid::odOn));
    fuzzSw.snap (values.on (Pid::fuzzOn));
    chorusSw.snap (values.on (Pid::chorusOn));
    delaySw.snap (values.on (Pid::delayOn));
    reverbSw.snap (values.on (Pid::reverbOn));
    doublerSw.snap (values.on (Pid::doublerOn) && ! stereo);
    inGain.snap (dbToGain (values[Pid::inGain]));
    outGain.snap (dbToGain (values[Pid::outGain]));
    duck.snap (1.0);
    mute.snap (1.0);
    wet.snap (values.on (Pid::bypass) ? 0.0 : 1.0);
    dryMove.snap (1.0);
    dryFrom = dryTo = latencySamples();
    bassMix.snap (0.0);
    bassGain.snap (1.0);
    cabinet.prepare (s);
    cabinet.buildNow();
    reset();
}

void Chain::reset() noexcept
{
    resetMono();
    cabinet.reset();
    equaliser.reset();
    chorus.reset();
    delay.reset();
    reverb.reset();
    doubler.reset();
    metronome.reset();
    for (auto& d : dryDelay)
        d.reset();
}

void Chain::resetMono() noexcept
{
    gate.reset();       transposer.reset();
    compressor.reset(); autoWah.reset();   digitalWah.reset();
    octaver.reset();    overdrive.reset(); fuzz.reset();
    amp300.reset();     ampDrive.reset();  ampSplit.reset();  capture.reset();
}

bool Chain::powerOn (const Values& v, int index) noexcept
{
    return v.on (index == 0 ? Pid::a300Power : index == 1 ? Pid::drvPower : index == 2 ? Pid::splPower : Pid::capPower);
}

void Chain::updateLatency() noexcept
{
    latency.store (transposer.latencySamples() + (amp == kCapture ? capture.latencySamples() : 0), std::memory_order_relaxed);
}

void Chain::apply (const Values& v, const Transport& t) noexcept
{
    using namespace Pid;

    metronome.setParams (t.metronome);
    mute.target (t.tunerMute ? 0.0 : 1.0);
    digitalWah.setPosition (t.quarterNotes, t.playing);

    if (! fresh && v == applied && t.bpm == appliedBpm)
        return;
    fresh = false;
    applied = v;
    appliedBpm = t.bpm;

    gateSw.setOn (v.on (gateOn));
    compSw.setOn (v.on (compOn));
    awahSw.setOn (v.on (awahOn));
    dwahSw.setOn (v.on (dwahOn));
    octSw.setOn (v.on (octOn));
    odSw.setOn (v.on (odOn));
    fuzzSw.setOn (v.on (fuzzOn));
    chorusSw.setOn (v.on (chorusOn));
    delaySw.setOn (v.on (delayOn));
    reverbSw.setOn (v.on (reverbOn));
    doublerSw.setOn (v.on (doublerOn) && ! v.on (inputStereo));

    inGain.target (dbToGain (v[Pid::inGain]));
    outGain.target (dbToGain (v[Pid::outGain]));
    wet.target (v.on (bypass) ? 0.0 : 1.0);
    stereoWanted = v.on (inputStereo);

    gate.setParams ({ v[gateThreshold] });
    transposer.setParams ({ v.index (transpose) });
    compressor.setParams ({ v[compComp], v[compLevel], v[compBlend] });
    autoWah.setParams ({ v[awahSens], v[awahRange], v[awahAttack], v[awahDecay] });
    DigitalWah::Params dw;
    for (int i = 0; i < 8; ++i)
        dw.step[(size_t) i] = v[dwahStep1 + i];
    dw.interval = v.index (dwahInterval);
    dw.bpm = t.bpm;
    digitalWah.setParams (dw);
    octaver.setParams ({ v[oct1], v[oct2], v[octDry] });
    overdrive.setParams ({ v[odDrive], v[odTone], v[odLevel] });
    fuzz.setParams ({ v[fuzzGain], v[fuzzLevel], v[fuzzTone], v[fuzzMix] });

    amp = ampIndex (v);
    for (int i = 0; i < kAmps; ++i)
    {
        ampMix[(size_t) i].target (i == amp ? 1.0 : 0.0);
        power[(size_t) i].setOn (powerOn (v, i));
        lowGate[(size_t) i].target (powerOn (v, i) ? 1.0 : 0.0);
    }

    amp300.setParams ({ v[a300Gain], v[a300Bass], v[a300Mid], v[a300Treble], v[a300Master] });

    AmpDrive::Params d;
    d.vintage = v.index (drvCharacter) == 0;
    d.master = v[drvMaster];
    d.blend = v[drvBlend];
    d.level = v[drvLevel];
    d.drive = v[drvDrive];
    d.attack = v.index (drvAttack);
    d.grunt = v.index (drvGrunt);
    d.eq = { v[drvBass], v[drvLoMids], v[drvHiMids], v[drvTreble], v.index (drvLoMidsFreq), v.index (drvHiMidsFreq) };
    d.distEq = { v[dstBass], v[dstLoMids], v[dstHiMids], v[dstTreble], v.index (dstLoMidsFreq), v.index (dstHiMidsFreq) };
    d.distortion = v.on (drvDist);
    d.eqLink = v.on (drvLink);
    ampDrive.setParams (d);
    ampSplit.setParams (splitParams (v));
    capture.setParams ({ v.on (capPower), v[capInput], v[capOutput], v.on (capNormalize) });

    cabinet.setParams (cabParams (v));
    equaliser.setParams (eqParams (v));

    chorus.setParams ({ v[chorusRate], v[chorusDepth], v[chorusMix], v.on (chorusStereo) });
    delay.setParams ({ v[delayMix], (float) delayMs (v, t.bpm), v[delayFeedback], v[delayTone], v[delaySat], v[delayMod], v.on (delayPingPong) });
    reverb.setParams ({ v[reverbSize], v[reverbTone], v[reverbMix] });
    doubler.setParams ({ v[doublerSpread] });
}

AmpSplit::Params Chain::splitParams (const Values& v) noexcept
{
    using namespace Pid;
    AmpSplit::Params p;
    p.lowOn = v.on (splLowOn);
    p.comp = v[splComp];
    p.lowPass = v[splLowPass];
    p.lowLevel = v[splLowLevel];
    p.midOn = v.on (splMidOn);
    p.midDrive = v[splMidDrive];
    p.midLevel = v[splMidLevel];
    p.highOn = v.on (splHighOn);
    p.highDrive = v[splHighDrive];
    p.highPass = v[splHighPass];
    p.highLevel = v[splHighLevel];
    return p;
}

Cabinet::Params Chain::cabParams (const Values& v) noexcept
{
    using namespace Pid;
    Cabinet::Params p;
    p.type = ampIndex (v) == 2 ? CabType::splitFourTen : v.index (cabType) == 1 ? CabType::eightTen : CabType::twoTen;
    p.on = v.on (cabOn);
    for (int s = 0; s < 2; ++s)
    {
        const int o = s == 0 ? 0 : micBOn - micAOn;
        auto& slot = p.slot[s];
        slot.on = v.on (micAOn + o);
        slot.source = micIndex (p.type, v.index (micASource + o));
        slot.position = v[micAPosition + o];
        slot.distance = v[micADistance + o];
        slot.levelDb = v[micALevel + o];
        slot.pan = v[micAPan + o];
        slot.phase = v.on (micAPhase + o);
    }
    p.tweeter = p.type == CabType::splitFourTen ? 0.0f : v[cabTweeter];
    p.reflex = p.type == CabType::eightTen && v.on (cabReflex);
    return p;
}

Equaliser::Params Chain::eqParams (const Values& v) noexcept
{
    using namespace Pid;
    Equaliser::Params p;
    p.on = v.on (eqOn);
    for (int i = 0; i < 9; ++i)
        p.nine[(size_t) i] = v[eq9b1 + i];
    p.hpf = v[eqHpf];
    p.lpf = v[eqLpf];
    return p;
}

double Chain::delayMs (const Values& v, double bpm) noexcept
{
    const auto info = kParams[Pid::delayTime];
    if (! v.on (Pid::delaySync))
        return v[Pid::delayTime];
    double ms = kDivisions[(size_t) clamp (v.index (Pid::delayDivision), 0, (int) kDivisions.size() - 1)] * 60000.0 / clamp (bpm, 20.0, 400.0);
    while (ms > info.max)
        ms *= 0.5;
    return ms;
}

double Chain::tailSeconds (const Values& v, double bpm) noexcept
{
    double s = 0.3;
    if (v.on (Pid::delayOn))
        s += std::min (30.0, 0.001 * delayMs (v, bpm) * (1.0 + 6.9 / std::max (0.05, 1.0 - 0.01 * v[Pid::delayFeedback])));
    if (v.on (Pid::reverbOn))
        s += 10.0;
    return s;
}

void Chain::playTestBass (Audio io) noexcept
{
    if (bass == nullptr || bass->empty())
        return;
    if (bassMix.settled() && bassMix.current() == 0.0)
    {
        bassPos = 0;
        bassGain.snap (1.0); // the first note comes 4 ms after the start: no fade-in
        return;
    }
    bassGain.target (bassMix.aim());
    for (int i = 0; i < io.n; ++i)
    {
        const auto m = (float) bassMix.next();
        const float x = (*bass)[bassPos] * (float) bassGain.next();
        if (++bassPos == bass->size())
            bassPos = 0;
        for (int c = 0; c < io.numCh; ++c)
            io.ch[(size_t) c][i] = (1.0f - m) * io.ch[(size_t) c][i] + x;
    }
}

void Chain::process (Audio io, const Values& v, const Transport& t) noexcept
{
    const ScopedFlushDenormals flush;
    if (io.numCh < 2)
        return;

    for (int start = 0; start < io.n; start += spec.maxBlock)
    {
        const int n = std::min (spec.maxBlock, io.n - start);
        Transport now = t;
        now.quarterNotes += t.bpm / 60.0 * start / spec.sampleRate;
        bassMix.target (t.testBass ? 1.0 : 0.0);
        apply (v, now);
        if (t.offline)
        {
            cabinet.buildNow();
            capture.buildNow();
        }
        updateLatency(); // a new model may need another one
        run (io.slice (start, n));
    }
}

template <typename Fx>
void Chain::pedal (Switcher& sw, Fx& fx, Audio a) noexcept
{
    sw.process (a, [&] (Audio x) { fx.process (x); }, [&] { fx.reset(); });
}

void Chain::run (Audio io) noexcept
{
    const int n = io.n;
    float* const L = io.ch[0];
    float* const R = io.ch[1];

    for (int i = 0; i < n; ++i)
    {
        L[i] = sanitise (L[i]);
        R[i] = sanitise (R[i]);
    }
    playTestBass (io);

    // The untouched input, as late as the processed one, for the bypass switch. A new delay fades in.
    if (dryMove.settled() && dryTo != latencySamples())
    {
        dryFrom = dryTo;
        dryTo = latencySamples();
        dryMove.snap (0.0);
        dryMove.target (1.0);
    }
    for (int i = 0; i < n; ++i)
    {
        const auto m = (float) dryMove.next();
        for (size_t c = 0; c < 2; ++c)
        {
            dryDelay[c].write (io.ch[c][i]);
            const float x = dryDelay[c].at (dryTo);
            dry[c][(size_t) i] = m == 1.0f ? x : lerp (dryDelay[c].at (dryFrom), x, m);
        }
    }

    // The channel count changes only while the output is closed.
    if (stereoWanted != stereo && duck.settled() && duck.current() == 0.0)
    {
        stereo = stereoWanted;
        resetMono();
    }
    duck.target (stereoWanted == stereo ? 1.0 : 0.0);

    if (! stereo)
        for (int i = 0; i < n; ++i)
            L[i] = 0.5f * (L[i] + R[i]);

    Audio pre = io;
    pre.numCh = stereo ? 2 : 1;
    for (int i = 0; i < n; ++i)
    {
        const auto g = (float) inGain.next();
        for (int c = 0; c < pre.numCh; ++c)
            pre.ch[(size_t) c][i] *= g;
    }
    for (int c = 0; c < pre.numCh; ++c)
        meterIn.push (pre.ch[(size_t) c], n);
    if (stereo) // the bass may be on either input
    {
        for (int i = 0; i < n; ++i)
            copy[0][(size_t) i] = 0.5f * (L[i] + R[i]);
        tuner.push (copy[0].data(), n);
    }
    else
        tuner.push (L, n);

    pedal (gateSw, gate, pre);
    transposer.process (pre);
    pedal (compSw, compressor, pre);
    pedal (awahSw, autoWah, pre);
    pedal (dwahSw, digitalWah, pre);
    pedal (octSw, octaver, pre);
    pedal (odSw, overdrive, pre);
    pedal (fuzzSw, fuzz, pre);

    const bool split = runAmps (pre);
    const Audio head = view (sum, pre.numCh, n), under = view (low, pre.numCh, n);
    if (split)
    {
        std::copy_n (sum[0].data(), n, copy[0].data());
        for (int i = 0; i < n; ++i)
            copy[0][(size_t) i] += low[0][(size_t) i];
        analyser.push (copy[0].data(), n);
    }
    cabinet.process (head, L, R, &under);

    Audio out = io;
    out.numCh = 2;
    equaliser.process (out);
    pedal (doublerSw, doubler, out);
    pedal (chorusSw, chorus, out);
    pedal (delaySw, delay, out);
    pedal (reverbSw, reverb, out);

    float check = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const auto g = (float) (outGain.next() * duck.next());
        const auto w = (float) wet.next(), m = (float) mute.next();
        L[i] = lerp (dry[0][(size_t) i], L[i] * g, w) * m;
        R[i] = lerp (dry[1][(size_t) i], R[i] * g, w) * m;
        check += L[i] + R[i];
    }
    if (! isFinite (check))
    {
        reset();
        std::fill_n (L, n, 0.0f);
        std::fill_n (R, n, 0.0f);
    }
    meterOutL.push (L, n);
    meterOutR.push (R, n);
    metronome.process (out);
}

bool Chain::runAmps (Audio pre) noexcept
{
    const int n = pre.n;
    Audio total = view (sum, pre.numCh, n), under = view (low, pre.numCh, n);
    for (int c = 0; c < pre.numCh; ++c)
    {
        std::fill_n (total.ch[(size_t) c], n, 0.0f);
        std::fill_n (under.ch[(size_t) c], n, 0.0f);
    }

    for (int k = 0; k < kAmps; ++k)
    {
        const auto s = (size_t) k;
        auto& mix = ampMix[s];
        if (mix.settled() && mix.current() == 0.0)
        {
            ampRuns[s] = false;
            if (k == kCapture)
                capture.sleep();
            continue;
        }

        const Audio out = view (copy, pre.numCh, n), part = view (lowPart, pre.numCh, n);
        for (int c = 0; c < pre.numCh; ++c)
        {
            std::copy_n (pre.ch[(size_t) c], n, out.ch[(size_t) c]);
            std::fill_n (part.ch[(size_t) c], n, 0.0f);
        }
        const auto clear = [&]
        {
            if (k == 0) amp300.reset(); else if (k == 1) ampDrive.reset(); else if (k == 2) ampSplit.reset();
        };
        if (! ampRuns[s])
        {
            clear();
            ampRuns[s] = true;
        }
        if (k == kCapture)
            capture.process (out);
        else power[s].process (out, [&] (Audio a)
        {
            if (k == 0) amp300.process (a); else if (k == 1) ampDrive.process (a); else ampSplit.processSplit (a, part);
        }, clear);

        for (int i = 0; i < n; ++i)
        {
            const auto g = (float) mix.next(), u = g * (float) lowGate[s].next();
            for (int c = 0; c < pre.numCh; ++c)
            {
                total.ch[(size_t) c][i] += g * out.ch[(size_t) c][i];
                under.ch[(size_t) c][i] += u * part.ch[(size_t) c][i];
            }
        }
    }
    return ampRuns[2];
}

} // namespace nyz
