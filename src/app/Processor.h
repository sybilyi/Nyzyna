#pragma once
#include "Session.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace nyz
{

/** The plugin and, inside the standalone program, the sound engine. */
class Processor final : public juce::AudioProcessor, private juce::Thread, private juce::Timer
{
public:
    Processor();
    ~Processor() override;

    Session& session() noexcept { return *sessionPtr; }

    void prepareToPlay (double sampleRate, int blockSize) override;
    void releaseResources() override {}
    void reset() override { chain.reset(); }
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Nyzyna"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return Chain::tailSeconds (sessionPtr->values(), sessionPtr->bpm()); }
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParameter; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    /** Moves a file that cannot be read out of the way, next to its old place: name.bad.json, name.bad2.json...
        Returns the new place, or no file if it could not be moved. */
    static juce::File setAside (const juce::File&);

private:
    /** The test bass, decoded once and shared by all instances in the host. */
    struct SharedBass
    {
        SharedBass();
        std::shared_ptr<TestBass> bass;
    };

    Values soundValues() const noexcept; // the parameters as they can be used with this input
    void run() override;            // builds speaker responses and captures away from the audio thread
    void timerCallback() override;  // tells the host about a changed delay

    juce::SharedResourcePointer<SharedBass> sharedBass;
    Chain chain;
    juce::AudioProcessorParameter* bypassParameter = nullptr;
    std::unique_ptr<Session> sessionPtr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
};

} // namespace nyz
