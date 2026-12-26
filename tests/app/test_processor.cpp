// The shell around the sound engine: what the host is told and what instances share.
#include "App.h"
#include <chrono>

using namespace nyz;

namespace
{
    /** A host that only knows its tempo. */
    struct Host final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setBpm (bpm);
            return p;
        }
        double bpm = 60.0;
    };
}

TEST (tail_follows_the_tempo_of_the_host)
{
    App a;
    Host host;
    a.processor.setPlayHead (&host);
    a.session.set (Pid::delayOn, 1.0f);
    a.session.set (Pid::delaySync, 1.0f);
    a.session.set (Pid::delayTime, 7.0f);      // not in use while Sync is on
    a.session.set (Pid::delayDivision, 12.0f); // 1/1
    a.session.set (Pid::delayFeedback, 0.0f);
    a.play (0.1);
    CHECK_MSG (a.processor.getTailLengthSeconds() > 4.0, a.processor.getTailLengthSeconds()); // four beats of one second
    INFO (a.processor.getTailLengthSeconds() << " s at 60 BPM");
    host.bpm = 240.0;
    a.play (0.1);
    CHECK_MSG (a.processor.getTailLengthSeconds() > 1.0 && a.processor.getTailLengthSeconds() < 10.0, a.processor.getTailLengthSeconds());
    a.processor.setPlayHead (nullptr);
}

TEST (instances_share_the_converted_test_bass)
{
    const auto ms = [] (Processor& p, double sr)
    {
        const auto begin = std::chrono::steady_clock::now();
        p.prepareToPlay (sr, 256);
        return 1000.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count();
    };
    double plain = 0.0; // at the rate of the recording nothing is converted
    for (const double sr : { 48000.0, 44100.0, 96000.0 })
    {
        double first = 1.0e9, next = 1.0e9;
        for (int k = 0; k < 3; ++k) // the best of several: other tests run at the same time
        {
            Processor a, b; // nothing is left of the previous pair
            first = juce::jmin (first, ms (a, sr));
            next = juce::jmin (next, ms (b, sr));
        }
        INFO (sr << " Hz: first instance " << first << " ms, second " << next << " ms");
        if (sr == 48000.0)
            plain = next;
        CHECK_MSG (first - plain < 100.0, sr << " Hz: " << first - plain << " ms more than at 48 kHz");
        CHECK_MSG (next - plain < 50.0, sr << " Hz: " << next - plain << " ms more than at 48 kHz");
    }
}

TEST (unreadable_state_file_is_kept)
{
    const auto folder = Settings::folder().getChildFile ("tmp").getChildFile ("aside");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto file = folder.getChildFile ("state.json");
    App a;
    const char* names[] = { "state.bad.json", "state.bad2.json", "state.bad3.json" };
    const char* texts[] = { "", "{ \"format\": 1, \"par", "not json at all" };
    for (int i = 0; i < 3; ++i)
    {
        file.replaceWithText (texts[i]);
        CHECK (! a.session.restoreState (file.loadFileAsString()));
        const auto place = Processor::setAside (file);
        CHECK_MSG (place.getFileName() == names[i], place.getFileName());
        CHECK (! file.exists());
    }
    for (int i = 0; i < 3; ++i) // none has replaced another
        CHECK (folder.getChildFile (names[i]).loadFileAsString() == texts[i]);
    CHECK (Processor::setAside (file) == juce::File()); // nothing there
}
