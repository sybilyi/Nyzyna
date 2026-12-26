#define main harness_main
#include "../harness/main.cpp"
#undef main
#include <juce_gui_basics/juce_gui_basics.h>

int main (int argc, char** argv)
{
    // Never touch the user's own settings: everything goes to a fresh folder.
    const auto home = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile (juce::String ("test-home-") + (argc > 1 ? argv[1] : "all")); // tests may run side by side
    home.deleteRecursively();
    home.createDirectory();
    _putenv_s ("NYZYNA_HOME", home.getFullPathName().toRawUTF8());
    const juce::ScopedJuceInitialiser_GUI juce;
    return harness_main (argc, argv);
}
