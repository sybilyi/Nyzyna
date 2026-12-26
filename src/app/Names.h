#pragma once
#include "../params/ParamTable.h"
#include <juce_core/juce_core.h>

/** Every text that describes a parameter to the user: all of them English. */
namespace nyz::names
{
    /** UTF-8 literal to string. */
    inline juce::String u8 (const char* text) { return juce::String (juce::CharPointer_UTF8 (text)); }

    /** "Compressor: Comp", "Input", ... */
    juce::String full (int pid);
    /** "Comp", "Input", ... : what stands at the control itself. */
    juce::String shortName (int pid);
    /** Value with its unit: "-6.0 dB", "1.2 kHz", "on". */
    juce::String value (int pid, float v);
    /** Reads what the user typed; units and decimal comma are fine. A choice is found by its text. Empty when there is no
        such value. */
    std::optional<float> parse (int pid, const juce::String& text);
    juce::String hertz (double hz);
}
