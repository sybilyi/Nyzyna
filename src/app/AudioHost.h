#pragma once
#include "Processor.h"
#include <juce_audio_devices/juce_audio_devices.h>

namespace nyz
{

/** Sound card and MIDI inputs of the standalone program. Message thread, except the callbacks. */
class AudioHost final : private juce::AudioIODeviceCallback, private juce::MidiInputCallback, private juce::Timer
{
public:
    explicit AudioHost (Processor&);
    ~AudioHost() override;

    struct Choice
    {
        juce::String type, output, input; // empty input: no live bass
        int channel = 0;                  // first input channel
        bool pair = false;                // two channels instead of one
        double rate = 0.0;                // 0 = the device's own choice
        int buffer = 0;
        int outputChannel = 0;            // first of the two output channels
        bool operator== (const Choice&) const = default;
    };

    /** Opens what was used last time, or only the default output on the very first start. */
    void openSaved();
    /** Returns an error text for the user, empty when it works. Never falls back to another device. */
    juce::String open (const Choice&);
    void close();

    const Choice& choice() const noexcept { return wanted; }
    juce::StringArray types();
    juce::StringArray outputs (const juce::String& type);
    juce::StringArray inputs (const juce::String& type);
    juce::StringArray inputChannels() const;
    /** "1/2", "3/4" ... : entry i starts at output channel 2 i. */
    juce::StringArray outputPairs() const;
    /** The output channels that the driver really has open. */
    juce::BigInteger openOutputs() const { return device() != nullptr ? device()->getActiveOutputChannels() : juce::BigInteger(); }
    juce::Array<double> rates() const;
    juce::Array<int> buffers() const;
    bool hasDriverPanel() const;
    void showDriverPanel();

    bool running() const { return device() != nullptr && ! lost; }
    juce::String problem() const { return error; }
    /** From the string to the ear, as far as driver and program know it. */
    double latencyMs() const;
    double bufferMs() const;
    /** 0..1 of the time one block may take; the worst of the last second. */
    float load() const noexcept { return shownLoad; }
    int dropouts() const noexcept { return drops.load (std::memory_order_relaxed); }
    float inputPeak() noexcept { return peak.exchange (0.0f); }

    /** One more kind of sound card, for tests. */
    void addType (std::unique_ptr<juce::AudioIODeviceType> t) { manager.addAudioDeviceType (std::move (t)); }

    juce::ChangeBroadcaster changes;

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void audioDeviceError (const juce::String&) override;
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override { midi.addMessageToQueue (m); }
    void timerCallback() override;

    juce::AudioIODevice* device() const { return manager.getCurrentAudioDevice(); }
    juce::AudioIODeviceType* typeNamed (const juce::String&);
    void remember();
    void lose();

    Processor& processor;
    juce::AudioDeviceManager manager;
    juce::MidiMessageCollector midi;
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midiBlock;
    Choice wanted;
    juce::String error;
    bool lost = false;
    bool opened = false;                // a device was open and nobody closed it
    juce::uint32 revivedAt = 0;         // when a silent driver was last given a new start
    int midiCheck = 0;
    double rate = 48000.0;
    std::atomic<juce::uint32> lastCallback { 0 };
    std::atomic<float> worst { 0.0f }, peak { 0.0f };
    float shownLoad = 0.0f;
    int loadHold = 0;
    std::atomic<int> drops { 0 };
    std::atomic<bool> failed { false };
    juce::CriticalSection failedLock;
    juce::String failedText;

    JUCE_DECLARE_NON_COPYABLE (AudioHost)
};

} // namespace nyz
