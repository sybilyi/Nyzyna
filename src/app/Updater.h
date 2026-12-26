#pragma once
#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>

namespace nyz
{

/** Looks for a newer version of the program and puts it in the place of the running one. It asks GitHub when the player opens
    the settings or presses the button, never at the start; nothing about the player or the computer is sent.

    A thread of its own does the work. Everything here belongs to the message thread, `changes` fires on it too.
*/
class Updater final : private juce::Thread, private juce::AsyncUpdater
{
public:
    static inline const juce::String kFeed { "https://api.github.com/repos/sybilyi/Nyzyna/releases/latest" },
                                     kFiles { "https://github.com/sybilyi/Nyzyna/releases/download/" }, // a file from elsewhere is refused
                                     kPage { "https://github.com/sybilyi/Nyzyna/releases/latest" };

    /** Where answers come from. The tests have their own. */
    struct Source
    {
        virtual ~Source() = default;
        /** On the updater's thread. False: no answer, more bytes than wanted, or progress() said no. */
        virtual bool read (const juce::String& address, juce::int64 most, juce::MemoryBlock&, const std::function<bool (juce::int64 done)>& progress) = 0;
        /** Any thread: a read() that waits returns soon. */
        virtual void cancel() = 0;
    };

    enum class State { idle, checking, latest, available, downloading, ready, failed };

    /** version: of the running program. */
    Updater (juce::String version, juce::File program, std::unique_ptr<Source> = {});
    ~Updater() override;

    void check();
    void install();

    State state() const noexcept { return now; }
    bool busy() const noexcept { return now == State::checking || now == State::downloading; }
    juce::String current() const { return mine; }
    juce::String version() const { return found.version; } // the newest one
    /** False: the release has no program file that can be checked, only the page helps. */
    bool canInstall() const { return found.address.isNotEmpty(); }
    juce::String problem() const { return trouble; }
    float progress() const noexcept { return found.size > 0 ? (float) ((double) loaded.load() / (double) found.size) : 0.0f; }

    /** The program starts itself again on its way out. */
    bool restartWanted = false;
    juce::File program() const { return target; }
    /** Removes the program that an update has replaced. */
    static void tidyUp (const juce::File& program);

    static bool newer (const juce::String& a, const juce::String& b);

    juce::ChangeBroadcaster changes;

private:
    struct Release { juce::String version, address, sum; juce::int64 size = 0; };
    static std::optional<Release> parse (const juce::MemoryBlock&);
    static juce::File aside (const juce::File& program), fresh (const juce::File& program);
    static juce::String replace (const juce::File& program, const juce::MemoryBlock&);

    void start (State);
    void run() override;
    void handleAsyncUpdate() override;

    const juce::String mine;
    const juce::File target;
    std::unique_ptr<Source> source;
    State now = State::idle;
    Release found;
    juce::String trouble;
    std::atomic<juce::int64> loaded { 0 };
    // written by the thread, read after it has finished
    State next = State::idle;
    Release nextFound;
    juce::String nextTrouble;
};

} // namespace nyz
