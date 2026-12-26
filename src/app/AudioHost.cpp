#include "AudioHost.h"

namespace nyz
{

using names::u8;

namespace
{
    constexpr const char* kMarker = "openingDevice"; // stands in the settings while a driver is being opened

    juce::String pairName (int first) { return juce::String (first + 1) + "/" + juce::String (first + 2); }
}

AudioHost::AudioHost (Processor& p) : processor (p)
{
    processor.setPlayHead (nullptr);
    processor.session().stereoSource = false; // nothing is open yet
    manager.initialise (0, 0, nullptr, false); // creates the driver types, opens nothing
    manager.closeAudioDevice();
    manager.addAudioCallback (this);
    manager.addMidiInputDeviceCallback ({}, this);
    startTimerHz (10);
}

AudioHost::~AudioHost()
{
    stopTimer();
    manager.removeMidiInputDeviceCallback ({}, this);
    manager.removeAudioCallback (this);
    manager.closeAudioDevice();
}

juce::AudioIODeviceType* AudioHost::typeNamed (const juce::String& name)
{
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == name)
            return t;
    return nullptr;
}

juce::StringArray AudioHost::types()
{
    juce::StringArray names;
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() != "DirectSound") // old and slow, only confuses
            names.add (t->getTypeName());
    return names;
}

juce::StringArray AudioHost::outputs (const juce::String& type)
{
    auto* t = typeNamed (type);
    return t != nullptr ? t->getDeviceNames (false) : juce::StringArray();
}

juce::StringArray AudioHost::inputs (const juce::String& type)
{
    auto* t = typeNamed (type);
    return t != nullptr ? t->getDeviceNames (true) : juce::StringArray();
}

juce::StringArray AudioHost::inputChannels() const { return device() != nullptr ? device()->getInputChannelNames() : juce::StringArray(); }

juce::StringArray AudioHost::outputPairs() const
{
    juce::StringArray pairs;
    const int n = device() != nullptr ? device()->getOutputChannelNames().size() : 0;
    for (int i = 0; i + 1 < n; i += 2)
        pairs.add (pairName (i));
    return pairs;
}

juce::Array<double> AudioHost::rates() const { return device() != nullptr ? device()->getAvailableSampleRates() : juce::Array<double>(); }
juce::Array<int> AudioHost::buffers() const { return device() != nullptr ? device()->getAvailableBufferSizes() : juce::Array<int>(); }
bool AudioHost::hasDriverPanel() const { return device() != nullptr && device()->hasControlPanel(); }

void AudioHost::showDriverPanel()
{
    if (hasDriverPanel() && device()->showControlPanel())
        open (wanted);
}

juce::String AudioHost::open (const Choice& c)
{
    auto& file = processor.session().settings->file;
    wanted = c;
    error = {};
    lost = false;

    file.setValue (kMarker, true);
    file.save();

    if (manager.getCurrentAudioDeviceType() != c.type)
        manager.setCurrentAudioDeviceType (c.type, true);

    juce::AudioDeviceManager::AudioDeviceSetup s;
    s.outputDeviceName = c.output;
    s.inputDeviceName = c.type == "ASIO" ? c.output : c.input; // one ASIO driver serves both directions
    s.sampleRate = c.rate > 0.0 ? c.rate : 48000.0;
    s.bufferSize = c.buffer;
    s.useDefaultInputChannels = false;
    s.useDefaultOutputChannels = false;
    s.outputChannels.setRange (c.outputChannel, 2, true);
    if (c.input.isNotEmpty())
        s.inputChannels.setRange (c.channel, c.pair ? 2 : 1, true);

    error = manager.setAudioDeviceSetup (s, true);
    if (error.isEmpty() && device() == nullptr)
        error = "The device did not open.";
    if (error.isEmpty() && ! device()->getActiveOutputChannels()[c.outputChannel])
        error = "This device has no outputs " + pairName (c.outputChannel) + ". Choose another pair in Output channels.";

    file.setValue (kMarker, false);
    if (error.isEmpty())
    {
        wanted.rate = device()->getCurrentSampleRate();
        wanted.buffer = device()->getCurrentBufferSizeSamples();
        remember();
    }
    file.save();
    opened = device() != nullptr;
    processor.session().stereoSource = opened && c.pair && c.input.isNotEmpty();
    lastCallback = juce::Time::getMillisecondCounter();
    drops = 0;
    changes.sendChangeMessage();
    return error;
}

void AudioHost::close()
{
    manager.closeAudioDevice();
    opened = false;
    processor.session().stereoSource = false;
    changes.sendChangeMessage();
}

void AudioHost::lose()
{
    manager.closeAudioDevice();
    lost = true;
    error = "The audio device is gone. Reconnect it and choose it again.";
    changes.sendChangeMessage();
}

void AudioHost::remember()
{
    juce::XmlElement x ("audio");
    x.setAttribute ("type", wanted.type);
    x.setAttribute ("output", wanted.output);
    x.setAttribute ("input", wanted.input);
    x.setAttribute ("channel", wanted.channel);
    x.setAttribute ("pair", wanted.pair);
    x.setAttribute ("rate", wanted.rate);
    x.setAttribute ("buffer", wanted.buffer);
    x.setAttribute ("outputChannel", wanted.outputChannel);
    processor.session().settings->file.setValue ("audio", &x);
}

void AudioHost::openSaved()
{
    auto& file = processor.session().settings->file;
    Choice c;
    const bool crashed = file.getBoolValue (kMarker);
    if (const auto x = file.getXmlValue ("audio"); x != nullptr && ! crashed)
    {
        c = { x->getStringAttribute ("type"), x->getStringAttribute ("output"), x->getStringAttribute ("input"),
              juce::jlimit (0, 255, x->getIntAttribute ("channel")), x->getBoolAttribute ("pair"),
              x->getDoubleAttribute ("rate"), x->getIntAttribute ("buffer"),
              juce::jlimit (0, 254, x->getIntAttribute ("outputChannel")) / 2 * 2 };
        open (c);
        return;
    }

    c.type = "Windows Audio";
    if (auto* t = typeNamed (c.type))
        c.output = t->getDeviceNames (false)[t->getDefaultDeviceIndex (false)];
    open (c);
    if (crashed)
    {
        error = "Last time the program closed while opening the audio driver. Please choose the device again.";
        changes.sendChangeMessage();
    }
}

double AudioHost::bufferMs() const
{
    return device() != nullptr ? 1000.0 * device()->getCurrentBufferSizeSamples() / juce::jmax (1.0, device()->getCurrentSampleRate()) : 0.0;
}

double AudioHost::latencyMs() const
{
    auto* d = device();
    if (d == nullptr)
        return 0.0;
    return 1000.0 * (d->getInputLatencyInSamples() + d->getOutputLatencyInSamples() + processor.getLatencySamples())
                  / juce::jmax (1.0, d->getCurrentSampleRate());
}

// --- Audio thread ----------------------------------------------------------------------------------------------------

void AudioHost::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    rate = d->getCurrentSampleRate();
    const int block = juce::jmax (d->getCurrentBufferSizeSamples(), 16);
    buffer.setSize (2, juce::jmax (block, 4096));
    midiBlock.ensureSize (4096);
    midi.reset (rate);
    processor.setRateAndBufferSizeDetails (rate, block);
    processor.prepareToPlay (rate, block);
    lastCallback = juce::Time::getMillisecondCounter();
}

void AudioHost::audioDeviceStopped() {}

void AudioHost::audioDeviceError (const juce::String& e)
{
    const juce::ScopedLock sl (failedLock);
    failedText = e;
    failed = true;
}

void AudioHost::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int total,
                                                  const juce::AudioIODeviceCallbackContext&)
{
    const auto started = juce::Time::getHighResolutionTicks();
    lastCallback.store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed);

    for (int start = 0; start < total; start += buffer.getNumSamples())
    {
        const int n = juce::jmin (buffer.getNumSamples(), total - start);
        const float* a = numIn > 0 ? in[0] : nullptr;
        const float* b = numIn > 1 && in[1] != nullptr ? in[1] : a;
        for (int c = 0; c < 2; ++c)
        {
            if (const auto* x = c == 0 ? a : b)
                buffer.copyFrom (c, 0, x + start, n);
            else
                buffer.clear (c, 0, n);
        }
        peak.store (juce::jmax (peak.load (std::memory_order_relaxed), buffer.getMagnitude (0, n)), std::memory_order_relaxed);

        midiBlock.clear();
        midi.removeNextBlockOfMessages (midiBlock, n);
        juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), 2, n);
        if (const juce::ScopedTryLock sl (processor.getCallbackLock()); sl.isLocked())
            processor.processBlock (block, midiBlock);
        else
            block.clear();

        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
            {
                if (c < 2)
                    juce::FloatVectorOperations::copy (out[c] + start, block.getReadPointer (c), n);
                else
                    juce::FloatVectorOperations::clear (out[c] + start, n);
            }
    }

    const auto took = (float) (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - started) * rate / juce::jmax (1, total));
    if (took > worst.load (std::memory_order_relaxed))
        worst.store (took, std::memory_order_relaxed);
    if (took > 1.0f)
        drops.fetch_add (1, std::memory_order_relaxed);
}

// --- Watching over the device ----------------------------------------------------------------------------------------

void AudioHost::timerCallback()
{
    const float now = worst.exchange (0.0f);
    if (now >= shownLoad || ++loadHold > 10)
    {
        shownLoad = now;
        loadHold = 0;
    }

    if (failed.exchange (false))
    {
        const juce::ScopedLock sl (failedLock);
        error = juce::String ("Audio device error: ") + failedText;
        changes.sendChangeMessage();
    }

    // An unplugged Windows device disappears; an unplugged ASIO interface, or one whose rate was changed in the driver's own
    // panel, only stops calling back.
    if (opened && ! lost)
    {
        const auto time = juce::Time::getMillisecondCounter();
        if (device() == nullptr)
            lose();
        else if (time - lastCallback.load() > 1000)
        {
            const bool again = time - revivedAt < 5000; // it was just restarted and still says nothing
            revivedAt = time;
            manager.closeAudioDevice(); // the same settings on an open device would do nothing
            if (again || open (wanted).isNotEmpty())
                lose();
        }
        else if (const int size = device()->getCurrentBufferSizeSamples(); size != wanted.buffer) // changed in the driver's panel
        {
            wanted.buffer = size;
            wanted.rate = device()->getCurrentSampleRate();
            remember();
            changes.sendChangeMessage();
        }
    }

    if (++midiCheck >= 20) // every 2 s: controllers can be plugged in at any time
    {
        midiCheck = 0;
        for (const auto& m : juce::MidiInput::getAvailableDevices())
            if (! manager.isMidiInputDeviceEnabled (m.identifier))
                manager.setMidiInputDeviceEnabled (m.identifier, true);
    }
}

} // namespace nyz
