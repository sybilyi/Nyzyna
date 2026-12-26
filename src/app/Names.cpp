#include "Names.h"
#include "../dsp/CabModel.h"

namespace nyz::names
{

namespace
{
    struct Special { int pid; const char* full; const char* brief; };

    const Special specials[] {
        { Pid::inGain, "Input", "Input" },
        { Pid::gateOn, "Gate", "Gate" },
        { Pid::gateThreshold, "Gate Threshold", "Threshold" },
        { Pid::transpose, "Transpose", "Transpose" },
        { Pid::inputStereo, "Input Mode", "Input Mode" },
        { Pid::doublerOn, "Doubler", "Doubler" },
        { Pid::doublerSpread, "Doubler Spread", "Spread" },
        { Pid::outGain, "Output", "Output" },
        { Pid::bypass, "Bypass", "Bypass" },
        { Pid::ampSelect, "Amp", "Amp" },
        { Pid::drvLink, "Distortion EQ Link", "Distortion EQ Link" },
        { Pid::cabOn, "Cabinet", "Cabinet" },
        { Pid::cabType, "Cabinet Model", "Cabinet" },
        { Pid::cabTweeter, "Tweeter", "Tweeter" },
        { Pid::cabReflex, "Bass Reflex", "Bass Reflex" },
        { Pid::micAOn, "Mic A", "Mic A" },
        { Pid::micASource, "Mic A: Source", "Source" },
        { Pid::micAPosition, "Mic A: Position", "Position" },
        { Pid::micADistance, "Mic A: Distance", "Distance" },
        { Pid::micALevel, "Mic A: Level", "Level" },
        { Pid::micAPan, "Mic A: Pan", "Pan" },
        { Pid::micAPhase, "Mic A: Phase", "Phase" },
        { Pid::micBOn, "Mic B", "Mic B" },
        { Pid::micBSource, "Mic B: Source", "Source" },
        { Pid::micBPosition, "Mic B: Position", "Position" },
        { Pid::micBDistance, "Mic B: Distance", "Distance" },
        { Pid::micBLevel, "Mic B: Level", "Level" },
        { Pid::micBPan, "Mic B: Pan", "Pan" },
        { Pid::micBPhase, "Mic B: Phase", "Phase" },
        { Pid::eqOn, "Equalizer", "Equalizer" },
        { Pid::eqHpf, "Equalizer: HPF", "HPF" },
        { Pid::eqLpf, "Equalizer: LPF", "LPF" },
    };

    struct Device { const char* id; const char* name; };
    const Device devices[] {
        { "compressor", "Compressor" }, { "autowah", "Auto Wah" }, { "digitalwah", "Digital Wah" }, { "octaver", "Octaver" },
        { "overdrive", "Overdrive" }, { "fuzz", "Fuzz" }, { "chorus", "Chorus" }, { "delay", "Delay" }, { "reverb", "Reverb" },
        { "amp300", "Nyzyna 300" }, { "drive", "Nyzyna Drive" }, { "split", "Nyzyna Split" }, { "capture", "Nyzyna Capture" },
    };

    const char* const eqNames[] { "32 Hz", "65 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "3.5 kHz", "5 kHz" };

    juce::String number (double v, int decimals)
    {
        if (std::abs (v) < 0.5 * std::pow (10.0, -decimals))
            v = 0.0;
        return (decimals == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, decimals))
                   .replace ("-", u8 ("−"));
    }

    const Special* special (int pid)
    {
        for (auto& s : specials)
            if (s.pid == pid)
                return &s;
        return nullptr;
    }

    /** "delay.tapeSat" gives "Tape Sat", "octaver.octave1" gives "Octave 1". */
    juce::String control (const juce::String& id)
    {
        juce::String out;
        for (auto c : id.fromLastOccurrenceOf (".", false, false))
        {
            if (out.isNotEmpty() && (juce::CharacterFunctions::isUpperCase (c) || juce::CharacterFunctions::isDigit (c)))
                out << ' ';
            out << juce::String::charToString (out.isEmpty() ? juce::CharacterFunctions::toUpperCase (c) : c);
        }
        return out;
    }
}

juce::String shortName (int pid)
{
    if (auto* s = special (pid))
        return u8 (s->brief);
    if (pid >= Pid::eq9b1 && pid <= Pid::eq9b9)
        return u8 (eqNames[pid - Pid::eq9b1]);
    if (pid == Pid::octDry)
        return "Dry Level";
    const juce::String id (kParams[(size_t) pid].id);
    if (id.endsWith (".on") || id.endsWith (".power"))
        for (auto& d : devices)
            if (id.upToFirstOccurrenceOf (".", false, false) == d.id)
                return id.endsWith (".power") ? juce::String ("Power") : juce::String (d.name);
    return control (id);
}

juce::String full (int pid)
{
    if (auto* s = special (pid))
        return u8 (s->full);
    if (pid >= Pid::eq9b1 && pid <= Pid::eq9b9)
        return juce::String ("Equalizer: ") + shortName (pid);
    const juce::String id (kParams[(size_t) pid].id);
    for (auto& d : devices)
        if (id.upToFirstOccurrenceOf (".", false, false) == d.id)
        {
            if (id.endsWith (".on"))
                return d.name;
            return juce::String (d.name) + ": " + shortName (pid);
        }
    return shortName (pid);
}

juce::String hertz (double hz)
{
    return hz >= 1000.0 ? number (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : number (hz, hz < 10.0 ? 2 : 0) + " Hz";
}

juce::String value (int pid, float v)
{
    const auto& p = kParams[(size_t) pid];
    v = p.legal (v);
    if (pid == Pid::transpose)
        return (v > 0 ? "+" : "") + number (v, 0) + " st";
    if (pid == Pid::inputStereo)
        return u8 (v < 0.5f ? "Mono" : "Stereo");
    if (pid == Pid::micADistance || pid == Pid::micBDistance)
        return number (micDistanceCm (v), 1) + " cm";
    if (pid == Pid::micAPan || pid == Pid::micBPan)
        return std::abs (v) < 0.5f ? juce::String ("center") : (v < 0 ? juce::String ("L ") : juce::String ("R ")) + number (std::abs (v), 0);
    if ((pid == Pid::eqHpf && v <= p.min) || (pid == Pid::eqLpf && v >= p.max))
        return "off";
    if (p.isSwitch())
        return v >= 0.5f ? "on" : "off";
    if (p.kind == ParamKind::choice)
        return u8 (juce::StringArray::fromTokens (p.choices, "|", "")[(int) v].toRawUTF8());

    const juce::String unit (p.unit);
    if (unit == "dB")
        return (v >= 0.05f ? "+" : "") + number (v, 1) + " dB";
    if (unit == "Hz")
        return hertz (v);
    if (unit == "ms")
        return v >= 1000.0f ? number (v / 1000.0f, 2) + " s" : number (v, 0) + " ms";
    if (unit == "%")
        return number (v, 0) + " %";
    return number (v, 1);
}

std::optional<float> parse (int pid, const juce::String& text)
{
    const auto& p = kParams[(size_t) pid];
    if (p.kind == ParamKind::choice)
    {
        // The whole text, or a piece that only one choice has: "400" is enough for "400 Hz".
        const auto wanted = text.removeCharacters (" ");
        std::optional<float> found;
        int fits = 0;
        for (float v = p.min; v <= p.max; v += 1.0f)
        {
            const auto name = value (pid, v).removeCharacters (" ");
            if (name.equalsIgnoreCase (wanted))
                return v;
            if (wanted.isNotEmpty() && name.containsIgnoreCase (wanted))
            {
                found = v;
                ++fits;
            }
        }
        return fits == 1 ? found : std::nullopt;
    }
    auto t = text.trim().toLowerCase().replaceCharacter (',', '.').replace (u8 ("−"), "-");
    if (! t.containsAnyOf ("0123456789"))
        return {};
    double v = t.retainCharacters ("0123456789.-+").getDoubleValue();
    const juce::String unit (p.unit);
    if (unit == "Hz" && t.contains ("k"))
        v *= 1000.0;
    if (unit == "ms" && t.endsWith (" s"))
        v *= 1000.0;
    if (pid == Pid::micADistance || pid == Pid::micBDistance)
        v = 100.0 * std::log (std::max (1.5, v) / 1.5) / std::log (micDistanceCm (100.0f) / 1.5);
    if ((pid == Pid::micAPan || pid == Pid::micBPan) && t.startsWith ("l"))
        v = -std::abs (v);
    return p.legal ((float) v);
}

} // namespace nyz::names
