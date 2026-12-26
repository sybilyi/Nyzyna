#include <juce_audio_plugin_client/detail/juce_CheckSettingMacros.h>
#include "AudioHost.h"
#include "Updater.h"
#include "../ui/Editor.h"
#include "../ui/Theme.h"
#include <windows.h>
#include <dwmapi.h>

#if JucePlugin_Build_Standalone

namespace nyz
{

/** The program: one window around the same processor and interface as in the plugin. */
class Program final : public juce::JUCEApplication, private juce::Timer
{
public:
    const juce::String getApplicationName() override { return "Nyzyna"; }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    /** One copy for each settings folder. */
    bool moreThanOneInstanceAllowed() override
    {
        waitForOldProgram(); // the first question JUCE asks
        return Settings::ownFolder().isNotEmpty();
    }
    void anotherInstanceStarted (const juce::String&) override
    {
        if (window != nullptr)
            window->toFront (true);
    }

    void initialise (const juce::String& arguments) override
    {
        const auto program = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        Updater::tidyUp (program);
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
        processor = std::make_unique<Processor>();
        juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);

        const auto file = stateFile();
        const bool refused = file.existsAsFile() && ! processor->session().restoreState (saved = file.loadFileAsString());
        const auto aside = refused ? Processor::setAside (file) : juce::File();

        host = std::make_unique<AudioHost> (*processor);
        processor->session().audio = host.get();
        updater = std::make_unique<Updater> (JucePlugin_VersionString, program);
        processor->session().updater = updater.get();
        if (! arguments.contains ("--no-audio"))
            host->openSaved();

        window = std::make_unique<Window> (*this, *processor);
        if (refused)
            juce::NativeMessageBox::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Nyzyna",
                "The settings of the last session could not be read. The file is damaged or comes from a newer version.\n\n"
                "Nyzyna starts with its default settings. "
                    + (aside == juce::File() ? "The old file could not be kept." : "The old file is kept as\n" + aside.getFullPathName()),
                window.get());
        startTimer (2000);
    }

    void shutdown() override
    {
        stopTimer();
        if (processor == nullptr)
            return; // the program is open already and this copy never started
        save();
        window = nullptr;
        host = nullptr;
        processor = nullptr;
        if (updater->restartWanted)
            updater->program().startAsProcess (getCommandLineParameters().upToFirstOccurrenceOf (kAfter, false, false).trim() + " " + kAfter + juce::String (GetCurrentProcessId()));
        updater = nullptr;
    }

    void systemRequestedQuit() override { quit(); }

private:
    struct Window final : juce::DocumentWindow
    {
        Window (Program& p, Processor& processor)
            : DocumentWindow ("Nyzyna", ui::colour::ground, minimiseButton | closeButton), program (p)
        {
            setUsingNativeTitleBar (true);
            setResizable (false, false);
            setContentOwned (processor.createEditorAndMakeActive(), true);
            centreWithSize (getWidth(), getHeight());
            paintTitleBar();
            setVisible (true);
        }

        /** The title bar continues the top strip of the interface. Windows 10 knows only the dark mode and refuses the colours. */
        void paintTitleBar()
        {
            const auto set = [w = (HWND) getWindowHandle()] (DWORD what, DWORD value) { DwmSetWindowAttribute (w, what, &value, sizeof (value)); };
            const auto rgb = [] (juce::Colour c) { return RGB (c.getRed(), c.getGreen(), c.getBlue()); };
            set (DWMWA_USE_IMMERSIVE_DARK_MODE, TRUE); // light symbols on the buttons
            set (DWMWA_CAPTION_COLOR, rgb (ui::colour::ground));
            set (DWMWA_TEXT_COLOR, rgb (ui::colour::ink));
        }

        ~Window() override { clearContentComponent(); }
        void closeButtonPressed() override { program.systemRequestedQuit(); }

        /** The window itself has no use for keys: Ctrl+Z and the others belong to the editor. */
        void focusGained (FocusChangeType) override
        {
            if (auto* editor = getContentComponent())
                editor->grabKeyboardFocus();
        }

        Program& program;
    };

    static constexpr const char* kAfter = "--after-update=";

    /** After an update the old program is still on its way out: it holds the sound card, its file and the settings. */
    static void waitForOldProgram()
    {
        const auto id = (DWORD) getCommandLineParameters().fromFirstOccurrenceOf (kAfter, false, false).getLargeIntValue();
        if (const auto old = id != 0 ? OpenProcess (SYNCHRONIZE, FALSE, id) : nullptr)
        {
            WaitForSingleObject (old, 10000);
            CloseHandle (old);
        }
    }

    static juce::File stateFile() { return Settings::folder().getChildFile ("state.json"); }

    void save()
    {
        const auto now = processor->session().saveState();
        if (now == saved)
            return;
        stateFile().getParentDirectory().createDirectory();
        if (stateFile().replaceWithText (now)) // writes a temporary file and swaps it in
            saved = now;
    }

    void timerCallback() override { save(); }

    std::unique_ptr<Processor> processor;
    std::unique_ptr<AudioHost> host;
    std::unique_ptr<Updater> updater;
    std::unique_ptr<Window> window;
    juce::String saved;
};

} // namespace nyz

JUCE_CREATE_APPLICATION_DEFINE (nyz::Program)

#endif
