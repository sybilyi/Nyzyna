#include "Processor.h"
#include "../ui/Editor.h"
#include <Assets.h>

namespace nyz
{

Processor::SharedBass::SharedBass() : bass (std::make_shared<TestBass>())
{
    int size = 0;
    const auto* data = assets::getNamedResource ("test_bass_flac", size);
    if (data == nullptr)
        return;
    juce::FlacAudioFormat flac;
    const std::unique_ptr<juce::AudioFormatReader> reader (flac.createReaderFor (new juce::MemoryInputStream (data, (size_t) size, false), true));
    if (reader == nullptr)
        return;
    juce::AudioBuffer<float> buffer (1, (int) reader->lengthInSamples);
    reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, false);
    bass->samples.assign (buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples());
    for (auto& x : bass->samples)
        x *= 0.295f; // -10.6 dB: the level of a passive bass
    bass->sampleRate = reader->sampleRate;
}

Processor::Processor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo()).withOutput ("Output", juce::AudioChannelSet::stereo())),
      Thread ("Nyzyna speaker builder")
{
    std::array<Parameter*, Pid::count> list {};
    for (int i = 0; i < Pid::count; ++i)
        addParameter (list[(size_t) i] = new Parameter (i));
    bypassParameter = list[Pid::bypass];

    chain.setTestBass (sharedBass->bass);
    sessionPtr = std::make_unique<Session> (chain, list);
    sessionPtr->edited = [this] { updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); };
    startThread (juce::Thread::Priority::normal);
    startTimerHz (10);
}

Processor::~Processor()
{
    stopTimer();
    stopThread (4000);
}

void Processor::run()
{
    while (! threadShouldExit())
    {
        chain.cabinet.buildPending();
        chain.capture.buildPending();
        wait (10);
    }
}

bool Processor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay (double sampleRate, int)
{
    // Longer host blocks are cut into pieces that stay in the processor's cache.
    if (sessionPtr->audio == nullptr) // in the standalone the audio host knows
        sessionPtr->stereoSource = getMainBusNumInputChannels() > 1;
    chain.prepare ({ sampleRate, 512 }, soundValues());
    setLatencySamples (chain.latencySamples());
}

void Processor::timerCallback()
{
    if (chain.latencySamples() != getLatencySamples())
        setLatencySamples (chain.latencySamples());
}

void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    auto& s = *sessionPtr;
    for (const auto m : midi)
        s.midi (m.getMessage());

    const int n = buffer.getNumSamples();
    if (n == 0 || buffer.getNumChannels() < 2)
        return;
    if (getMainBusNumInputChannels() == 1)
        buffer.copyFrom (1, 0, buffer, 0, 0, n);

    Chain::Transport t;
    double hostBpm = 0.0;
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
        {
            hostBpm = position->getBpm().orFallback (0.0);
            t.playing = position->getIsPlaying() && position->getPpqPosition().hasValue();
            t.quarterNotes = position->getPpqPosition().orFallback (0.0);
        }
    s.hostTempo.store (isFinite (hostBpm) && hostBpm > 0.0 ? hostBpm : 0.0, std::memory_order_relaxed);

    t.bpm = s.bpm();
    t.testBass = s.testBass.load (std::memory_order_relaxed);
    t.tunerMute = s.tunerMute.load (std::memory_order_relaxed);
    t.offline = isNonRealtime();
    t.metronome.running = s.metronomeOn.load (std::memory_order_relaxed);
    t.metronome.bpm = t.bpm;
    t.metronome.signature = s.signature.load (std::memory_order_relaxed);
    t.metronome.sound = s.clickSound.load (std::memory_order_relaxed);
    t.metronome.volumeDb = s.clickVolume.load (std::memory_order_relaxed);

    chain.process ({ { buffer.getWritePointer (0), buffer.getWritePointer (1) }, 2, n }, soundValues(), t);
}

Values Processor::soundValues() const noexcept
{
    auto v = sessionPtr->values();
    v[Pid::inputStereo] = sessionPtr->stereo() ? 1.0f : 0.0f;
    return v;
}

juce::File Processor::setAside (const juce::File& file)
{
    const auto place = file.getParentDirectory().getNonexistentChildFile (file.getFileNameWithoutExtension() + ".bad", file.getFileExtension(), false);
    return file.moveFileTo (place) ? place : juce::File();
}

juce::AudioProcessorEditor* Processor::createEditor() { return new ui::Editor (*this); }

void Processor::getStateInformation (juce::MemoryBlock& out)
{
    const auto json = sessionPtr->saveState();
    out.replaceAll (json.toRawUTF8(), json.getNumBytesAsUTF8());
}

void Processor::setStateInformation (const void* data, int size)
{
    if (size > 0)
        sessionPtr->restoreState (juce::String::fromUTF8 (static_cast<const char*> (data), size));
}

} // namespace nyz

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new nyz::Processor(); }
