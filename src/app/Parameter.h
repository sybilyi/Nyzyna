#pragma once
#include "../params/ParamTable.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace nyz
{

/** Host parameter that stores its value in user units, so saving and loading never moves it. */
class Parameter final : public juce::AudioProcessorParameterWithID
{
public:
    explicit Parameter (int index)
        : AudioProcessorParameterWithID (juce::ParameterID { kParams[(size_t) index].id, 1 }, kParams[(size_t) index].name,
                                         juce::AudioProcessorParameterWithIDAttributes().withLabel (juce::CharPointer_UTF8 (kParams[(size_t) index].unit))),
          info (kParams[(size_t) index]), value (info.def)
    {
        if (*info.choices != 0)
            choices.addTokens (info.choices, "|", "");
    }

    float plain() const noexcept { return value.load (std::memory_order_relaxed); }

    /** Any thread; the host is not told. */
    void store (float v) noexcept { value.store (isFinite (v) ? info.legal (v) : info.def, std::memory_order_relaxed); }

    /** Message thread; the host is told. */
    void set (float v)
    {
        store (v);
        setValueNotifyingHost (getValue());
    }

    float getValue() const override { return (float) info.toKnob (plain()); }

    void setValue (float knob) override
    {
        if (isFinite (knob) && knob != getValue()) // the host echoes our own values: keep the exact one
            store (info.fromKnob (knob));
    }

    float getDefaultValue() const override { return (float) info.toKnob (info.def); }
    int getNumSteps() const override { return info.isStepped() ? info.steps() : AudioProcessorParameter::getNumSteps(); }
    bool isDiscrete() const override { return info.isStepped(); }
    bool isBoolean() const override { return info.isSwitch(); }

    juce::String getText (float knob, int) const override
    {
        const float v = info.fromKnob (knob);
        if (info.isSwitch())
            return v >= 0.5f ? "On" : "Off";
        if (! choices.isEmpty())
            return choices[(int) std::lround (v)];
        return juce::String (v, info.kind == ParamKind::whole ? 0 : 2);
    }

    float getValueForText (const juce::String& text) const override
    {
        if (info.isSwitch())
            return text.equalsIgnoreCase ("On") || text.getFloatValue() >= 0.5f ? 1.0f : 0.0f;
        if (const int i = choices.indexOf (text.trim(), true); i >= 0)
            return (float) info.toKnob ((float) i);
        return (float) info.toKnob (text.getFloatValue());
    }

    const ParamInfo& info;

private:
    std::atomic<float> value;
    juce::StringArray choices;
};

} // namespace nyz
