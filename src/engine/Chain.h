#pragma once
#include "../dsp/Amp300.h"
#include "../dsp/AmpCapture.h"
#include "../dsp/AmpDrive.h"
#include "../dsp/AmpSplit.h"
#include "../dsp/Analyser.h"
#include "../dsp/AutoWah.h"
#include "../dsp/Cabinet.h"
#include "../dsp/Chorus.h"
#include "../dsp/Compressor.h"
#include "../dsp/Delay.h"
#include "../dsp/DigitalWah.h"
#include "../dsp/Doubler.h"
#include "../dsp/Equaliser.h"
#include "../dsp/Fuzz.h"
#include "../dsp/Gate.h"
#include "../dsp/Metronome.h"
#include "../dsp/Octaver.h"
#include "../dsp/Overdrive.h"
#include "../dsp/Reverb.h"
#include "../dsp/Transposer.h"
#include "../dsp/Tuner.h"
#include "../dsp/core/DelayLine.h"
#include "../dsp/core/Smooth.h"
#include "../params/ParamTable.h"
#include <map>
#include <mutex>

namespace nyz
{

/** The recording that replaces the input when no bass is connected. Shared by all instances. */
struct TestBass
{
    std::vector<float> samples; // mono
    double sampleRate = 48000.0;

    /** The recording at another sample rate, converted once and kept as long as somebody uses it. Not real-time safe. */
    std::shared_ptr<const std::vector<float>> at (double rate) const;

private:
    mutable std::mutex lock;
    mutable std::map<double, std::weak_ptr<const std::vector<float>>> converted;
};

/** The whole signal path, without any framework. */
class Chain
{
public:
    /** What is not a sound parameter: transport and helpers of the bottom bar. */
    struct Transport
    {
        double bpm = 120.0;
        double quarterNotes = 0.0; // host position, used while playing is true
        bool playing = false;
        bool testBass = false;
        bool tunerMute = false;
        bool offline = false;      // rendering: responses are built on the spot, waiting is fine
        Metronome::Params metronome;
    };

    /** Peaks since the last call to take(). */
    struct Meter
    {
        void push (const float* x, int n) noexcept;
        float take() noexcept { return peak.exchange (0.0f, std::memory_order_relaxed); }
    private:
        std::atomic<float> peak { 0.0f };
    };

    /** Not real-time safe; call before prepare(). */
    void setTestBass (std::shared_ptr<const TestBass>);

    /** Not real-time safe, may be called again at any time while processing is stopped. */
    void prepare (const Spec&, const Values&);
    void reset() noexcept;

    /** io: two channels. In: the instrument, one input copied to both channels or a stereo pair. Out: stereo. */
    void process (Audio io, const Values&, const Transport&) noexcept;

    /** Delay added by the transposer and Nyzyna Capture, in samples. */
    int latencySamples() const noexcept { return latency.load (std::memory_order_relaxed); }
    /** Longest time the sound rings on after the input stops, in seconds. The tempo counts while the delay follows it. */
    static double tailSeconds (const Values&, double bpm = 120.0) noexcept;

    /** The amp that is heard: 0 to 2 as in amp.select, 3 = Nyzyna Capture. */
    static constexpr int kAmps = 4, kCapture = 3;
    static int ampIndex (const Values& v) noexcept { return v.on (Pid::capOn) ? kCapture : clamp (v.index (Pid::ampSelect), 0, 2); }

    /** Block settings that the interface also needs for its graphs. */
    static AmpSplit::Params splitParams (const Values&) noexcept;
    static Cabinet::Params cabParams (const Values&) noexcept;
    static Equaliser::Params eqParams (const Values&) noexcept;
    static double delayMs (const Values&, double bpm) noexcept;

    Meter meterIn, meterOutL, meterOutR;
    Tuner tuner;
    Analyser analyser;  // after the amp, for the Split display
    Cabinet cabinet;    // buildPending() belongs on a background thread
    Metronome metronome;
    Amp300 amp300;
    AmpDrive ampDrive;
    AmpSplit ampSplit;
    AmpCapture capture; // buildPending() belongs on a background thread
    DigitalWah digitalWah;

private:
    void apply (const Values&, const Transport&) noexcept;
    void run (Audio io) noexcept;
    bool runAmps (Audio pre) noexcept; // true while the Split amp is heard
    void resetMono() noexcept;         // everything before the cabinet
    void updateLatency() noexcept;
    static bool powerOn (const Values&, int index) noexcept;
    void playTestBass (Audio io) noexcept;
    template <typename Fx> void pedal (Switcher&, Fx&, Audio) noexcept;

    Spec spec;
    bool stereo = false;           // how many channels run before the cabinet
    bool stereoWanted = false;
    int amp = 0;

    Gate gate;
    Transposer transposer;
    Compressor compressor;
    AutoWah autoWah;
    Octaver octaver;
    Overdrive overdrive;
    Fuzz fuzz;
    Equaliser equaliser;
    Chorus chorus;
    Delay delay;
    Reverb reverb;
    Doubler doubler;

    Switcher gateSw, compSw, awahSw, dwahSw, octSw, odSw, fuzzSw, chorusSw, delaySw, reverbSw, doublerSw;
    std::array<Switcher, kAmps> power;     // not used for Nyzyna Capture, which fades inside
    std::array<Ramp, kAmps> ampMix, lowGate; // lowGate follows the power switch for the Split amp's separate low band
    std::array<bool, kAmps> ampRuns {};
    Smoothed inGain, outGain;
    Ramp duck;                     // closes the output while the channel count changes
    Ramp mute, wet;                // tuner mute; 1 = processed, 0 = bypassed
    Ramp bassMix, bassGain;        // 1 = test bass instead of the input
    std::array<DelayLine, 2> dryDelay;
    Ramp dryMove;                  // from the old delay of the untouched input to the new one
    int dryFrom = 0, dryTo = 0;
    std::atomic<int> latency { 0 };
    Values applied;
    double appliedBpm = 0.0;
    bool fresh = true;

    using Pair = std::array<std::vector<float>, 2>;
    static Audio view (Pair& p, int numCh, int n) noexcept { return { { p[0].data(), p[1].data() }, numCh, n }; }
    Pair dry, copy, sum, low, lowPart;

    std::shared_ptr<const TestBass> bassSource;
    std::shared_ptr<const std::vector<float>> bass; // at the current sample rate
    double bassRate = 0.0;
    size_t bassPos = 0;
};

} // namespace nyz
