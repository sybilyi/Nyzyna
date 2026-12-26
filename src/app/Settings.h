#pragma once
#include <juce_data_structures/juce_data_structures.h>

namespace nyz
{

/** What belongs to the user and not to one project: favourites, window size, renderer, the standalone's audio device.
    Use through juce::SharedResourcePointer, message thread only. */
class Settings
{
public:
    Settings() : file (folder().getChildFile ("settings.xml"), options()) {}

    /** NYZYNA_HOME redirects everything for tests. */
    static juce::String ownFolder() { return juce::SystemStats::getEnvironmentVariable ("NYZYNA_HOME", {}); }

    static juce::File folder()
    {
        const auto home = ownFolder();
        return home.isNotEmpty() ? juce::File (home)
                                 : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Nyzyna");
    }

    /** Every open program and every host has its own copy of the settings: a change starts from what is on disk now and is
        written at once, so nobody puts back the old values of the others. */
    class File final : public juce::PropertiesFile
    {
    public:
        using PropertiesFile::PropertiesFile;

        template <typename Value>
        void setValue (juce::StringRef key, const Value& value) { change ([&] { PropertiesFile::setValue (key, value); }); }

        /** For a value that is made from the old one. */
        template <typename Function>
        void change (Function&& function)
        {
            const bool mine = mutex.enter (1000); // another program that hangs must not stop this one
            reload();
            function();
            if (mine)
                mutex.exit();
        }

        /** setValue() has saved already; writing this copy again could undo what another program did since. */
        bool save() { return saveIfNeeded(); }

    private:
        juce::InterProcessLock mutex { "Nyzyna settings" };
    };

    File file;

private:
    static juce::PropertiesFile::Options options()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "Nyzyna";
        o.millisecondsBeforeSaving = 0; // at once
        return o;
    }
};

} // namespace nyz
