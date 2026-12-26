#pragma once
#include <array>
#include <cmath>
#include <cstring>

/** The only list of parameters. The sound chain, the plugin, the interface, presets and tests all read it.

    Ids are written into projects, presets and automation: never rename or reuse one, only append.
    An id is "<device>.<control>", the same names as in assets/layout.json.

    P (enum, id, name, kind, min, max, default, centre, unit, choices)
    centre: value at the middle of the knob's travel; 0 means a straight scale.
*/
#define NYZ_PARAMS(P) \
    P (inGain,        "in.gain",               "Input",               real,   -24, 24, 0, 0,        "dB", "") \
    P (gateOn,        "gate.on",               "Gate On",             toggle, 0, 1, 0, 0,           "", "") \
    P (gateThreshold, "gate.threshold",        "Gate Threshold",      real,   -80, -20, -60, 0,     "dB", "") \
    P (transpose,     "transpose.semitones",   "Transpose",           whole,  -12, 12, 0, 0,        "", "") \
    P (inputStereo,   "in.stereo",             "Input Mode",          choice, 0, 1, 0, 0,           "", "Mono|Stereo") \
    P (doublerOn,     "doubler.on",            "Doubler On",          toggle, 0, 1, 0, 0,           "", "") \
    P (doublerSpread, "doubler.spread",        "Doubler Spread",      real,   0, 100, 50, 0,        "%", "") \
    P (outGain,       "out.gain",              "Output",              real,   -24, 24, 0, 0,        "dB", "") \
    P (bypass,        "bypass",                "Bypass",              toggle, 0, 1, 0, 0,           "", "") \
    P (ampSelect,     "amp.select",            "Amp",                 choice, 0, 2, 0, 0,           "", "Nyzyna 300|Nyzyna Drive|Nyzyna Split") \
    \
    P (compOn,        "compressor.on",         "Compressor On",       toggle, 0, 1, 0, 0,           "", "") \
    P (compComp,      "compressor.comp",       "Compressor Comp",     real,   0, 100, 40, 0,        "%", "") \
    P (compLevel,     "compressor.level",      "Compressor Level",    real,   -12, 12, 0, 0,        "dB", "") \
    P (compBlend,     "compressor.blend",      "Compressor Blend",    real,   0, 100, 100, 0,       "%", "") \
    P (awahOn,        "autowah.on",            "Auto Wah On",         toggle, 0, 1, 0, 0,           "", "") \
    P (awahSens,      "autowah.sensitivity",   "Auto Wah Sensitivity", real,  0, 100, 50, 0,        "%", "") \
    P (awahRange,     "autowah.range",         "Auto Wah Range",      real,   0, 100, 60, 0,        "%", "") \
    P (awahAttack,    "autowah.attack",        "Auto Wah Attack",     real,   1, 100, 10, 10,       "ms", "") \
    P (awahDecay,     "autowah.decay",         "Auto Wah Decay",      real,   30, 1000, 200, 200,   "ms", "") \
    P (dwahOn,        "digitalwah.on",         "Digital Wah On",      toggle, 0, 1, 0, 0,           "", "") \
    P (dwahStep1,     "digitalwah.step1",      "Digital Wah Step 1",  real,   0, 100, 45, 0,        "%", "") \
    P (dwahStep2,     "digitalwah.step2",      "Digital Wah Step 2",  real,   0, 100, 70, 0,        "%", "") \
    P (dwahStep3,     "digitalwah.step3",      "Digital Wah Step 3",  real,   0, 100, 35, 0,        "%", "") \
    P (dwahStep4,     "digitalwah.step4",      "Digital Wah Step 4",  real,   0, 100, 85, 0,        "%", "") \
    P (dwahStep5,     "digitalwah.step5",      "Digital Wah Step 5",  real,   0, 100, 50, 0,        "%", "") \
    P (dwahStep6,     "digitalwah.step6",      "Digital Wah Step 6",  real,   0, 100, 65, 0,        "%", "") \
    P (dwahStep7,     "digitalwah.step7",      "Digital Wah Step 7",  real,   0, 100, 100, 0,       "%", "") \
    P (dwahStep8,     "digitalwah.step8",      "Digital Wah Step 8",  real,   0, 100, 25, 0,        "%", "") \
    P (dwahInterval,  "digitalwah.interval",   "Digital Wah Interval", choice, 0, 2, 1, 0,          "", "1/4|1/8|1/16") \
    P (octOn,         "octaver.on",            "Octaver On",          toggle, 0, 1, 0, 0,           "", "") \
    P (oct1,          "octaver.octave1",       "Octaver Octave 1",    real,   0, 100, 70, 0,        "%", "") \
    P (oct2,          "octaver.octave2",       "Octaver Octave 2",    real,   0, 100, 0, 0,         "%", "") \
    P (octDry,        "octaver.dry",           "Octaver Dry Level",   real,   0, 100, 100, 0,       "%", "") \
    P (odOn,          "overdrive.on",          "Overdrive On",        toggle, 0, 1, 0, 0,           "", "") \
    P (odDrive,       "overdrive.drive",       "Overdrive Drive",     real,   0, 100, 45, 0,        "%", "") \
    P (odTone,        "overdrive.tone",        "Overdrive Tone",      real,   0, 100, 50, 0,        "%", "") \
    P (odLevel,       "overdrive.level",       "Overdrive Level",     real,   0, 100, 50, 0,        "%", "") \
    P (fuzzOn,        "fuzz.on",               "Fuzz On",             toggle, 0, 1, 0, 0,           "", "") \
    P (fuzzGain,      "fuzz.gain",             "Fuzz Gain",           real,   0, 100, 60, 0,        "%", "") \
    P (fuzzLevel,     "fuzz.level",            "Fuzz Level",          real,   0, 100, 50, 0,        "%", "") \
    P (fuzzTone,      "fuzz.tone",             "Fuzz Tone",           real,   0, 100, 50, 0,        "%", "") \
    P (fuzzMix,       "fuzz.mix",              "Fuzz Mix",            real,   0, 100, 100, 0,       "%", "") \
    \
    P (a300Power,     "amp300.power",          "300 Power",           toggle, 0, 1, 1, 0,           "", "") \
    P (a300Gain,      "amp300.gain",           "300 Gain",            real,   0, 10, 4, 0,          "", "") \
    P (a300Bass,      "amp300.bass",           "300 Bass",            real,   0, 10, 5, 0,          "", "") \
    P (a300Mid,       "amp300.mid",            "300 Mid",             real,   0, 10, 5, 0,          "", "") \
    P (a300Treble,    "amp300.treble",         "300 Treble",          real,   0, 10, 5, 0,          "", "") \
    P (a300Master,    "amp300.master",         "300 Master",          real,   0, 10, 5, 0,          "", "") \
    P (drvPower,      "drive.power",           "Drive Power",         toggle, 0, 1, 1, 0,           "", "") \
    P (drvCharacter,  "drive.character",       "Drive Character",     choice, 0, 1, 1, 0,           "", "Vintage|Modern") \
    P (drvMaster,     "drive.master",          "Drive Master",        real,   0, 10, 5, 0,          "", "") \
    P (drvBlend,      "drive.blend",           "Drive Blend",         real,   0, 100, 50, 0,        "%", "") \
    P (drvLevel,      "drive.level",           "Drive Level",         real,   0, 10, 5, 0,          "", "") \
    P (drvDrive,      "drive.drive",           "Drive Drive",         real,   0, 10, 4, 0,          "", "") \
    P (drvAttack,     "drive.attack",          "Drive Attack",        choice, 0, 2, 1, 0,           "", "Cut|Flat|Boost") \
    P (drvGrunt,      "drive.grunt",           "Drive Grunt",         choice, 0, 2, 1, 0,           "", "Cut|Flat|Boost") \
    P (drvDist,       "drive.distortion",      "Drive Distortion",    toggle, 0, 1, 1, 0,           "", "") \
    P (drvLink,       "drive.eqLink",          "Distortion EQ Link",  toggle, 0, 1, 1, 0,           "", "") \
    P (drvBass,       "drive.bass",            "Drive Bass",          real,   -12, 12, 0, 0,        "dB", "") \
    P (drvLoMids,     "drive.loMids",          "Drive Lo Mids",       real,   -12, 12, 0, 0,        "dB", "") \
    P (drvHiMids,     "drive.hiMids",          "Drive Hi Mids",       real,   -12, 12, 0, 0,        "dB", "") \
    P (drvTreble,     "drive.treble",          "Drive Treble",        real,   -12, 12, 0, 0,        "dB", "") \
    P (drvLoMidsFreq, "drive.loMidsFreq",      "Drive Lo Mids Freq",  choice, 0, 2, 1, 0,           "", "200 Hz|400 Hz|800 Hz") \
    P (drvHiMidsFreq, "drive.hiMidsFreq",      "Drive Hi Mids Freq",  choice, 0, 2, 1, 0,           "", "1 kHz|2 kHz|4 kHz") \
    P (dstBass,       "drive.distBass",        "Drive Dist Bass",     real,   -12, 12, 0, 0,        "dB", "") \
    P (dstLoMids,     "drive.distLoMids",      "Drive Dist Lo Mids",  real,   -12, 12, 0, 0,        "dB", "") \
    P (dstHiMids,     "drive.distHiMids",      "Drive Dist Hi Mids",  real,   -12, 12, 0, 0,        "dB", "") \
    P (dstTreble,     "drive.distTreble",      "Drive Dist Treble",   real,   -12, 12, 0, 0,        "dB", "") \
    P (dstLoMidsFreq, "drive.distLoMidsFreq",  "Drive Dist Lo Mids Freq", choice, 0, 2, 1, 0,       "", "200 Hz|400 Hz|800 Hz") \
    P (dstHiMidsFreq, "drive.distHiMidsFreq",  "Drive Dist Hi Mids Freq", choice, 0, 2, 1, 0,       "", "1 kHz|2 kHz|4 kHz") \
    P (splPower,      "split.power",           "Split Power",         toggle, 0, 1, 1, 0,           "", "") \
    P (splLowOn,      "split.lowOn",           "Split Low On",        toggle, 0, 1, 1, 0,           "", "") \
    P (splComp,       "split.compression",     "Split Compression",   real,   0, 100, 50, 0,        "%", "") \
    P (splLowPass,    "split.lowPass",         "Split Low Pass",      real,   70, 400, 200, 167,    "Hz", "") \
    P (splLowLevel,   "split.lowLevel",        "Split Low Level",     real,   -24, 12, 0, 0,        "dB", "") \
    P (splMidOn,      "split.midOn",           "Split Mid On",        toggle, 0, 1, 1, 0,           "", "") \
    P (splMidDrive,   "split.midDrive",        "Split Mid Drive",     real,   0, 100, 50, 0,        "%", "") \
    P (splMidLevel,   "split.midLevel",        "Split Mid Level",     real,   -24, 12, -6, 0,       "dB", "") \
    P (splHighOn,     "split.highOn",          "Split High On",       toggle, 0, 1, 1, 0,           "", "") \
    P (splHighDrive,  "split.highDrive",       "Split High Drive",    real,   0, 100, 50, 0,        "%", "") \
    P (splHighPass,   "split.highPass",        "Split High Pass",     real,   100, 2000, 800, 447,  "Hz", "") \
    P (splHighLevel,  "split.highLevel",       "Split High Level",    real,   -24, 12, -6, 0,       "dB", "") \
    \
    P (cabOn,         "cab.on",                "Cabinet On",          toggle, 0, 1, 1, 0,           "", "") \
    P (cabType,       "cab.type",              "Cabinet",             choice, 0, 1, 0, 0,           "", "2x10|8x10") \
    P (cabTweeter,    "cab.tweeter",           "Tweeter",             real,   0, 100, 35, 0,        "%", "") \
    P (cabReflex,     "cab.reflex",            "Bass Reflex",         toggle, 0, 1, 0, 0,           "", "") \
    P (micAOn,        "micA.on",               "Mic A On",            toggle, 0, 1, 1, 0,           "", "") \
    P (micASource,    "micA.source",           "Mic A Source",        choice, 0, 9, 0, 0,           "", "Mic 1|Mic 2|Mic 3|Mic 4|Mic 5|Mic 6|Mic 7|Mic 8|Mic 9|IR") \
    P (micAPosition,  "micA.position",         "Mic A Position",      real,   0, 100, 35, 0,        "%", "") \
    P (micADistance,  "micA.distance",         "Mic A Distance",      real,   0, 100, 33, 0,        "%", "") \
    P (micALevel,     "micA.level",            "Mic A Level",         real,   -24, 12, 0, 0,        "dB", "") \
    P (micAPan,       "micA.pan",              "Mic A Pan",           real,   -100, 100, 0, 0,      "", "") \
    P (micAPhase,     "micA.phase",            "Mic A Phase",         toggle, 0, 1, 0, 0,           "", "") \
    P (micBOn,        "micB.on",               "Mic B On",            toggle, 0, 1, 0, 0,           "", "") \
    P (micBSource,    "micB.source",           "Mic B Source",        choice, 0, 9, 1, 0,           "", "Mic 1|Mic 2|Mic 3|Mic 4|Mic 5|Mic 6|Mic 7|Mic 8|Mic 9|IR") \
    P (micBPosition,  "micB.position",         "Mic B Position",      real,   0, 100, 60, 0,        "%", "") \
    P (micBDistance,  "micB.distance",         "Mic B Distance",      real,   0, 100, 33, 0,        "%", "") \
    P (micBLevel,     "micB.level",            "Mic B Level",         real,   -24, 12, 0, 0,        "dB", "") \
    P (micBPan,       "micB.pan",              "Mic B Pan",           real,   -100, 100, 0, 0,      "", "") \
    P (micBPhase,     "micB.phase",            "Mic B Phase",         toggle, 0, 1, 0, 0,           "", "") \
    \
    P (eqOn,          "eq.on",                 "EQ On",               toggle, 0, 1, 1, 0,           "", "") \
    P (eq9b1,         "eq9.band1",             "EQ 32 Hz",            real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b2,         "eq9.band2",             "EQ 65 Hz",            real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b3,         "eq9.band3",             "EQ 125 Hz",           real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b4,         "eq9.band4",             "EQ 250 Hz",           real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b5,         "eq9.band5",             "EQ 500 Hz",           real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b6,         "eq9.band6",             "EQ 1 kHz",            real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b7,         "eq9.band7",             "EQ 2 kHz",            real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b8,         "eq9.band8",             "EQ 3.5 kHz",          real,   -12, 12, 0, 0,        "dB", "") \
    P (eq9b9,         "eq9.band9",             "EQ 5 kHz",            real,   -12, 12, 0, 0,        "dB", "") \
    P (eqHpf,         "eq9.hpf",               "EQ HPF",              real,   20, 500, 20, 100,     "Hz", "") \
    P (eqLpf,         "eq9.lpf",               "EQ LPF",              real,   1000, 20000, 20000, 4500, "Hz", "") \
    \
    P (chorusOn,      "chorus.on",             "Chorus On",           toggle, 0, 1, 0, 0,           "", "") \
    P (chorusRate,    "chorus.rate",           "Chorus Rate",         real,   0.05, 8, 0.8, 0.8,    "Hz", "") \
    P (chorusDepth,   "chorus.depth",          "Chorus Depth",        real,   0, 100, 45, 0,        "%", "") \
    P (chorusMix,     "chorus.mix",            "Chorus Mix",          real,   0, 100, 40, 0,        "%", "") \
    P (chorusStereo,  "chorus.stereo",         "Chorus Stereo",       toggle, 0, 1, 1, 0,           "", "") \
    P (delayOn,       "delay.on",              "Delay On",            toggle, 0, 1, 0, 0,           "", "") \
    P (delayMix,      "delay.mix",             "Delay Mix",           real,   0, 100, 25, 0,        "%", "") \
    P (delayTime,     "delay.time",            "Delay Time",          real,   7, 6000, 380, 400,    "ms", "") \
    P (delayDivision, "delay.division",        "Delay Division",      choice, 0, 12, 7, 0,          "", "1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2T|1/2|1/2D|1/1") \
    P (delayFeedback, "delay.feedback",        "Delay Feedback",      real,   0, 100, 30, 0,        "%", "") \
    P (delayTone,     "delay.tone",            "Delay Tone",          real,   0, 100, 50, 0,        "%", "") \
    P (delaySync,     "delay.sync",            "Delay Sync",          toggle, 0, 1, 0, 0,           "", "") \
    P (delayPingPong, "delay.pingPong",        "Delay Ping Pong",     toggle, 0, 1, 0, 0,           "", "") \
    P (delaySat,      "delay.tapeSat",         "Delay Tape Sat",      real,   0, 100, 20, 0,        "%", "") \
    P (delayMod,      "delay.tapeMod",         "Delay Tape Mod",      real,   0, 100, 15, 0,        "%", "") \
    P (reverbOn,      "reverb.on",             "Reverb On",           toggle, 0, 1, 0, 0,           "", "") \
    P (reverbSize,    "reverb.size",           "Reverb Size",         real,   0, 100, 45, 0,        "%", "") \
    P (reverbTone,    "reverb.tone",           "Reverb Tone",         real,   0, 100, 50, 0,        "%", "") \
    P (reverbMix,     "reverb.mix",            "Reverb Mix",          real,   0, 100, 20, 0,        "%", "") \
    \
    P (capOn,         "capture.on",            "Nyzyna Capture On",   toggle, 0, 1, 0, 0,           "", "") /* instead of the amp in amp.select */ \
    P (capPower,      "capture.power",         "Capture Power",       toggle, 0, 1, 1, 0,           "", "") \
    P (capInput,      "capture.input",         "Capture Input",       real,   -24, 24, 0, 0,        "dB", "") \
    P (capOutput,     "capture.output",        "Capture Output",      real,   -24, 24, 0, 0,        "dB", "") \
    P (capNormalize,  "capture.normalize",     "Capture Normalize",   toggle, 0, 1, 1, 0,           "", "")

namespace nyz
{

enum class ParamKind { real, whole, toggle, choice };

/** Index of every parameter: Pid::inGain and so on. */
namespace Pid
{
    enum Index : int
    {
       #define NYZ_P(e, ...) e,
        NYZ_PARAMS (NYZ_P)
       #undef NYZ_P
        count
    };
}

struct ParamInfo
{
    const char* id;
    const char* name;
    ParamKind kind;
    float min, max, def, centre;
    const char* unit;
    const char* choices; // separated by |

    bool isSwitch() const noexcept { return kind == ParamKind::toggle; }
    bool isStepped() const noexcept { return kind != ParamKind::real; }
    int steps() const noexcept { return isStepped() ? (int) (max - min) + 1 : 0; }

    /** Nearest legal value. */
    float legal (float v) const noexcept
    {
        v = v < min ? min : (v > max ? max : v);
        return isStepped() ? std::round (v) : v;
    }

    /** Knob position 0..1 to value and back. */
    float fromKnob (double t) const noexcept
    {
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        if (t == 0.0) return min;
        if (t == 1.0) return max;
        return legal ((float) (min + (max - min) * (centre == 0.0f ? t : std::pow (t, shape()))));
    }

    double toKnob (float v) const noexcept
    {
        const double t = ((double) legal (v) - min) / ((double) max - min);
        return centre == 0.0f || t <= 0.0 ? t : std::pow (t, 1.0 / shape());
    }

private:
    double shape() const noexcept { return std::log (((double) centre - min) / ((double) max - min)) / std::log (0.5); }
};

inline constexpr std::array<ParamInfo, Pid::count> kParams { {
   #define NYZ_P(e, id, name, kind, lo, hi, def, centre, unit, choices) \
    ParamInfo { id, name, ParamKind::kind, (float) (lo), (float) (hi), (float) (def), (float) (centre), unit, choices },
    NYZ_PARAMS (NYZ_P)
   #undef NYZ_P
} };

/** -1 when there is no such parameter. */
inline int findParam (const char* id) noexcept
{
    for (int i = 0; i < Pid::count; ++i)
        if (std::strcmp (kParams[(size_t) i].id, id) == 0)
            return i;
    return -1;
}

/** One value per parameter, in user units. */
struct Values
{
    std::array<float, Pid::count> v {};

    Values() noexcept
    {
        for (int i = 0; i < Pid::count; ++i)
            v[(size_t) i] = kParams[(size_t) i].def;
    }

    float operator[] (int i) const noexcept { return v[(size_t) i]; }
    float& operator[] (int i) noexcept { return v[(size_t) i]; }
    bool on (int i) const noexcept { return v[(size_t) i] >= 0.5f; }
    int index (int i) const noexcept { return (int) std::lround (v[(size_t) i]); }
    bool operator== (const Values&) const = default;
};

inline constexpr int kIrSource = 9; // last entry of micA.source and micB.source

/** Length of every entry of delay.division in quarter notes. */
inline constexpr std::array<double, 13> kDivisions { 1.0 / 6, 0.25, 0.375, 1.0 / 3, 0.5, 0.75, 2.0 / 3, 1.0, 1.5, 4.0 / 3, 2.0, 3.0, 4.0 };

} // namespace nyz
