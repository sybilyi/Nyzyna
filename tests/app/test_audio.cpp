// The real default sound card through Windows Audio, muted: nothing is heard, no input is opened.
// Exclusive mode and ASIO are left out on purpose, they could take the card away from other programs; the one ASIO test
// runs only when NYZ_ASIO names the driver.
#include "App.h"
#include "../../src/app/AudioHost.h"

using namespace nyz;

namespace
{
    juce::String defaultOutput (AudioHost&, const juce::String& typeName)
    {
        juce::AudioDeviceManager m;
        m.initialise (0, 0, nullptr, false);
        for (auto* t : m.getAvailableDeviceTypes())
            if (t->getTypeName() == typeName)
                return t->getDeviceNames (false)[t->getDefaultDeviceIndex (false)];
        return {};
    }
}

namespace
{
    /** A sound card with four outputs that exists only in memory. Like an ASIO driver under JUCE it hands the program
        nothing but the channels that were asked for. */
    struct FourOutputs final : public juce::AudioIODevice
    {
        FourOutputs (const juce::String& name, const juce::String& type) : AudioIODevice (name, type) { current = this; made.add (type + ": " + name); }
        ~FourOutputs() override { if (current == this) current = nullptr; }

        juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2", "Out 3", "Out 4" }; }
        juce::StringArray getInputChannelNames() override { return { "In 1", "In 2" }; }
        juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
        juce::Array<int> getAvailableBufferSizes() override { return { 64 }; }
        int getDefaultBufferSize() override { return 64; }
        juce::String open (const juce::BigInteger& in, const juce::BigInteger& out, double, int) override
        {
            ins = in;
            outs = out;
            outs.setRange (4, 256, false);
            return {};
        }
        void close() override { stop(); }
        bool isOpen() override { return true; }
        void start (juce::AudioIODeviceCallback* c) override { c->audioDeviceAboutToStart (this); callback = c; }
        void stop() override { if (auto* c = std::exchange (callback, nullptr)) c->audioDeviceStopped(); }
        bool isPlaying() override { return callback != nullptr; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return 64; }
        double getCurrentSampleRate() override { return 48000.0; }
        int getCurrentBitDepth() override { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { return outs; }
        juce::BigInteger getActiveInputChannels() const override { return ins; }
        int getOutputLatencyInSamples() override { return 64; }
        int getInputLatencyInSamples() override { return 64; }

        /** Plays for a while. Returns the peak at each of the four sockets. */
        std::array<float, 4> listen (double seconds)
        {
            std::array<float, 4> peaks {};
            juce::AudioBuffer<float> sockets (4, 64);
            for (int left = (int) (seconds * 48000.0); left > 0 && callback != nullptr; left -= 64)
            {
                sockets.clear();
                std::vector<float*> asked;
                for (int c = 0; c < 4; ++c)
                    if (outs[c])
                        asked.push_back (sockets.getWritePointer (c));
                callback->audioDeviceIOCallbackWithContext (nullptr, 0, asked.data(), (int) asked.size(), 64, {});
                for (int c = 0; c < 4; ++c)
                    peaks[(size_t) c] = juce::jmax (peaks[(size_t) c], sockets.getMagnitude (c, 0, 64));
            }
            return peaks;
        }

        juce::BigInteger ins, outs;
        juce::AudioIODeviceCallback* callback = nullptr;
        static inline FourOutputs* current = nullptr;
        static inline juce::StringArray made; // every device that was ever touched
    };

    struct TestCards final : public juce::AudioIODeviceType
    {
        explicit TestCards (const char* type) : AudioIODeviceType (type) {}
        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool) const override { return names; }
        int getDefaultDeviceIndex (bool) const override { return 0; }
        int getIndexOfDevice (juce::AudioIODevice*, bool) const override { return 0; }
        bool hasSeparateInputsAndOutputs() const override { return false; }
        juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override { return new FourOutputs (out.isNotEmpty() ? out : in, getTypeName()); }
        void unplug (const char* name) { names.removeString (name); callDeviceChangeListeners(); }
        juce::StringArray names { "Laptop", "Four Outputs" }; // the first one is the default
    };

    /** One start of the standalone program with the card above. */
    struct Program
    {
        App app;
        AudioHost host { app.processor };
        Program()
        {
            FourOutputs::made.clear();
            for (const char* type : { "Test", "Other" })
            {
                auto t = std::make_unique<TestCards> (type);
                cards.push_back (t.get());
                host.addType (std::move (t));
            }
            app.session.audio = &host;
            app.session.testBass = true;
        }
        ~Program() { app.session.audio = nullptr; }
        std::vector<TestCards*> cards; // owned by the host
    };
}

TEST (output_pair_is_chosen_and_remembered)
{
    {
        Program p;
        CHECK_MSG (p.host.open ({ "Test", "Four Outputs" }).isEmpty(), p.host.problem());
        const auto at = FourOutputs::current->listen (1.0);
        CHECK_MSG (at[0] > 0.01f && at[1] > 0.01f, "1/2 unless something else is chosen");
        CHECK (at[2] == 0.0f && at[3] == 0.0f);

        auto c = p.host.choice();
        c.outputChannel = 2;
        CHECK_MSG (p.host.open (c).isEmpty(), p.host.problem());
        const auto then = FourOutputs::current->listen (1.0);
        CHECK (then[0] == 0.0f && then[1] == 0.0f);
        CHECK (then[2] > 0.01f && then[3] > 0.01f);
    }
    {
        Program p; // the next start reads settings.xml again
        p.host.openSaved();
        CHECK_MSG (p.host.problem().isEmpty(), p.host.problem());
        CHECK (p.host.choice().outputChannel == 2);
        const auto at = FourOutputs::current->listen (1.0);
        CHECK (at[0] == 0.0f && at[1] == 0.0f);
        CHECK (at[2] > 0.01f && at[3] > 0.01f);

        // A pair that the card does not have: say so, play nowhere, keep the last good choice.
        auto c = p.host.choice();
        c.outputChannel = 4;
        CHECK (p.host.open (c).contains ("5/6"));
        for (const float x : FourOutputs::current->listen (0.2))
            CHECK (x == 0.0f);
    }
    {
        Program p;
        p.host.openSaved();
        CHECK (p.host.choice().outputChannel == 2);

        // Settings of a version without this choice.
        auto& file = p.app.session.settings->file;
        auto x = file.getXmlValue ("audio");
        x->removeAttribute ("outputChannel");
        file.setValue ("audio", x.get());
        p.host.openSaved();
        CHECK (p.host.problem().isEmpty() && p.host.choice().outputChannel == 0);
    }
}

TEST (only_the_chosen_device_is_ever_touched)
{
    Program p;
    CHECK (p.host.open ({ "Test", "Four Outputs", "Four Outputs" }).isEmpty());
    CHECK (p.host.open ({ "Other", "Four Outputs", "Four Outputs" }).isEmpty());
    CHECK (p.host.open ({ "Test", "Four Outputs", {}, 0, false, 0.0, 0, 2 }).isEmpty());
    CHECK_MSG (FourOutputs::made.joinIntoString (", ") == "Test: Four Outputs, Other: Four Outputs, Test: Four Outputs", FourOutputs::made.joinIntoString (", "));
}

TEST (unplugged_card_is_not_replaced_by_another)
{
    Program p;
    CHECK (p.host.open ({ "Test", "Four Outputs", "Four Outputs" }).isEmpty());
    CHECK (p.host.running());
    p.cards[0]->unplug ("Four Outputs");
    App::pump (400);
    CHECK (FourOutputs::current == nullptr);
    CHECK (! p.host.running());
    CHECK_MSG (p.host.problem().isNotEmpty(), "the user is told");
    CHECK (p.host.choice().output == "Four Outputs");
    CHECK_MSG (FourOutputs::made.size() == 1, FourOutputs::made.joinIntoString (", "));
}

TEST (silent_driver_is_restarted_once_then_reported)
{
    Program p;
    CHECK (p.host.open ({ "Test", "Four Outputs", "Four Outputs", 0, false, 0.0, 0, 2 }).isEmpty());
    App::pump (1500); // the card in memory never calls by itself: like an ASIO interface without its cable
    CHECK_MSG (FourOutputs::made.size() == 2, FourOutputs::made.joinIntoString (", "));
    CHECK (p.host.running() && p.host.choice().outputChannel == 2);
    App::pump (1300);
    CHECK (! p.host.running());
    CHECK (p.host.problem().isNotEmpty());
    CHECK (FourOutputs::made.size() == 2);
}

TEST (stereo_mode_needs_two_inputs)
{
    Program p;
    auto& s = p.app.session;
    s.testBass = false;
    s.set (Pid::inputStereo, 1.0f);
    s.set (Pid::doublerOn, 1.0f);
    std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (p.app.processor.createEditorAndMakeActive()));
    editor->setWindowSize (2);
    auto *mode = find (*editor, "Input Mode"), *doubler = find (*editor, "Doubler");
    CHECK (mode != nullptr && doubler != nullptr);
    if (mode == nullptr || doubler == nullptr)
        return;

    AudioHost::Choice c { "Test", "Four Outputs", "Four Outputs" };
    for (const bool pair : { false, true })
    {
        c.pair = pair;
        CHECK_MSG (p.host.open (c).isEmpty(), p.host.problem());
        frames (*editor, 3);
        CHECK_MSG (mode->isEnabled() == pair, "Input Mode can be changed only with two inputs: " << pair);
        CHECK_MSG (doubler->isEnabled() == ! pair, "one input can always be doubled: " << pair);
        savePicture (*editor, pair ? "input_pair" : "input_single");

        juce::AudioBuffer<float> b (2, 256);
        juce::MidiBuffer midi;
        float apart = 0.0f; // the doubler, and only the doubler, makes left and right differ here
        for (int n = 0; n < 200; ++n)
        {
            for (int i = 0; i < 256; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    b.setSample (ch, i, 0.1f * (float) std::sin (6.283185307 * 220.0 * (n * 256 + i) / 48000.0));
            p.app.processor.processBlock (b, midi);
            for (int i = 0; n > 100 && i < 256; ++i)
                apart = juce::jmax (apart, std::abs (b.getSample (0, i) - b.getSample (1, i)));
        }
        CHECK_MSG ((apart > 0.001f) == ! pair, "left and right differ by " << apart << ", pair " << pair);
    }
    p.host.close();
    frames (*editor, 3);
    CHECK_MSG (! mode->isEnabled(), "no input at all");
}

TEST (output_pair_in_the_settings_panel)
{
    Program p;
    p.host.open ({ "Test", "Four Outputs" });
    std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (p.app.processor.createEditorAndMakeActive()));
    editor->setWindowSize (2);
    CHECK (press (*editor, "Settings"));
    auto* list = dynamic_cast<ui::Chooser*> (find (*editor, "Output channels"));
    CHECK (list != nullptr);
    if (list == nullptr)
        return;
    CHECK (list->getSelected() == 0);
    CHECK (p.host.outputPairs() == juce::StringArray ({ "1/2", "3/4" }));
    list->onChange (1);
    App::pump (50);
    CHECK (p.host.choice().outputChannel == 2);
    CHECK (list->getSelected() == 1);
    savePicture (*editor, "panel_audio_outputs");

    auto* buffer = dynamic_cast<ui::Chooser*> (find (*editor, "Buffer"));
    CHECK (buffer != nullptr);
    if (buffer != nullptr)
        buffer->onChange (0);
    CHECK_MSG (p.host.choice().outputChannel == 2, "other settings leave the pair alone");
}

// A real interface, almost silent. NYZ_ASIO = driver name, NYZ_ASIO_LOOPBACK = number of the first of two input channels
// that carry what the computer plays (optional). Which outputs the loopback carries is set in the interface's own mixer.
TEST (output_pair_on_a_real_asio_card)
{
    const auto env = [] (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); };
    const auto driver = env ("NYZ_ASIO");
    if (driver.isEmpty())
    {
        INFO ("NYZ_ASIO is not set, skipped");
        return;
    }
    const int loopback = env ("NYZ_ASIO_LOOPBACK").getIntValue();
    const auto pair = [] (int first) { juce::BigInteger b; b.setRange (first, 2, true); return b; };
    {
        Program p;
        p.app.session.set (Pid::outGain, -24.0f);
        p.app.session.set (Pid::micALevel, -12.0f);
        p.app.session.tunerMute = loopback == 0; // nothing to measure: then nothing has to sound either
        for (const int first : { 0, 2 })
        {
            const auto error = p.host.open ({ "ASIO", driver, driver, juce::jmax (0, loopback - 1), loopback > 0, 48000.0, 256, first });
            CHECK_MSG (error.isEmpty(), error);
            if (error.isNotEmpty())
                return;
            CHECK_MSG (p.host.openOutputs() == pair (first), "the driver has just this pair open");
            CHECK (p.host.running() && p.host.choice().outputChannel == first);
            INFO ("outputs " << first + 1 << "/" << first + 2 << " of " << p.host.outputPairs().joinIntoString (", ") << "; latency " << p.host.latencyMs() << " ms; inputs " << p.host.inputChannels().joinIntoString (", "));
            // The interface may carry sound of other programs too, so the bass is switched on and off.
            for (int i = 0; i < 4; ++i)
            {
                p.app.session.testBass = i % 2 == 0;
                App::pump (600);
                p.host.inputPeak();
                p.app.session.chain.meterOutL.take();
                App::pump (1000);
                INFO ("   bass " << (i % 2 == 0 ? "on " : "off") << ": sent " << juce::Decibels::gainToDecibels (p.app.session.chain.meterOutL.take(), -200.0f)
                      << " dB, " << (loopback > 0 ? "loopback " : "instrument ") << juce::Decibels::gainToDecibels (p.host.inputPeak(), -200.0f) << " dB");
            }
            CHECK_MSG (p.host.dropouts() == 0, p.host.dropouts());
        }
    }
    Program next; // the next start of the program
    next.app.session.tunerMute = true;
    next.host.openSaved();
    CHECK_MSG (next.host.problem().isEmpty(), next.host.problem());
    CHECK_MSG (next.host.openOutputs() == pair (2), "the pair is still 3/4");
    INFO ("after a restart: open channels " << next.host.openOutputs().toString (2) << " (binary)");
}

TEST (sound_card_runs_silently)
{
    App app;
    AudioHost host (app.processor);
    app.session.audio = &host;
    app.session.tunerMute = true;
    app.play (0.2);
    app.session.testBass = true;
    for (const char* type : { "Windows Audio", "Windows Audio (Low Latency Mode)" })
    {
        const auto output = defaultOutput (host, type);
        if (output.isEmpty())
        {
            INFO (type << ": no output on this computer, skipped");
            continue;
        }
        const auto error = host.open ({ type, output });
        CHECK_MSG (error.isEmpty(), type << ": " << error);
        App::pump (300);
        app.session.chain.meterIn.take();
        const int before = host.dropouts();
        App::pump (3000);
        INFO (type << ": buffer " << host.bufferMs() << " ms, latency " << host.latencyMs() << " ms, load " << 100.0f * host.load() << " %, dropouts " << host.dropouts() - before);
        CHECK (host.running());
        CHECK_MSG (app.session.chain.meterIn.take() > 0.01f, "the test bass plays inside");
        CHECK (host.dropouts() - before == 0);
        CHECK (host.load() < 0.7f);
    }
    host.close();
    CHECK (! host.running());
    CHECK (host.open ({ "Windows Audio", "No Such Device" }).isNotEmpty());
    app.session.audio = nullptr;
}

TEST (metronome_panel)
{
    Program p;
    auto& s = p.app.session;
    std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (p.app.processor.createEditorAndMakeActive()));
    editor->setWindowSize (2);
    CHECK (press (*editor, "Metronome"));
    auto* signature = dynamic_cast<ui::Chooser*> (find (*editor, "Time signature"));
    auto* sound = dynamic_cast<ui::Chooser*> (find (*editor, "Metronome sound"));
    CHECK (signature != nullptr && sound != nullptr);
    if (signature == nullptr || sound == nullptr)
        return;

    // The rows of the list, in the order the player sees.
    const char* const rows[] { "2/4", "3/4", "4/4", "5/4", "6/4", "7/4", "8/4", "9/4", "10/4", "11/4", "12/4", "13/4",
                               "3/8", "6/8", "9/8", "12/8", "5/8 (3+2)", "5/8 (2+3)", "7/8 (3+2+2)", "7/8 (2+3+2)", "7/8 (2+2+3)" };
    CHECK (signature->secondColumn == 12);
    for (int i = 0; i < (int) std::size (rows); ++i)
    {
        signature->onChange (i);
        frames (*editor, 2);
        CHECK_MSG (juce::String (Metronome::signature (s.signature).name) == rows[i], rows[i]);
        CHECK_MSG (signature->getSelected() == i, rows[i]);
        if (i == 11 || i == 18)
            savePicture (*editor, i == 11 ? "panel_metronome_13" : "panel_metronome_7");
    }
    sound->onChange (2);
    frames (*editor, 2);
    CHECK (s.clickSound == 2 && sound->getSelected() == 2);
}

TEST (standalone_panels)
{
    App app;
    AudioHost host (app.processor);
    app.session.audio = &host;
    app.session.tunerMute = true;
    const auto output = defaultOutput (host, "Windows Audio");
    if (output.isNotEmpty())
        host.open ({ "Windows Audio", output });
    {
        std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (app.processor.createEditorAndMakeActive()));
        editor->setWindowSize (2);
        for (const auto& [button, file] : { std::pair ("Metronome", "panel_metronome"), std::pair ("Settings", "panel_audio") })
        {
            CHECK_MSG (press (*editor, button), button);
            savePicture (*editor, file);
            CHECK_MSG (press (*editor, "Close"), button);
        }
    }
    app.session.audio = nullptr;
}
