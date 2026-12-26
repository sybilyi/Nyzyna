#include "App.h"
#include "../../src/app/AudioHost.h"
#include "../../src/app/Updater.h"

using namespace nyz;

namespace
{
    /** GitHub without a network. */
    struct Pretend final : public Updater::Source
    {
        bool read (const juce::String& address, juce::int64 most, juce::MemoryBlock& data, const std::function<bool (juce::int64)>& progress) override
        {
            asked.add (address);
            if (! online)
                return false;
            const auto& answer = address == Updater::kFeed ? feed : file;
            if ((juce::int64) answer.getSize() > most || ! progress ((juce::int64) answer.getSize()))
                return false;
            data = answer;
            return true;
        }
        void cancel() override {}

        /** What GitHub would say about `file`. */
        void announce (const juce::String& version, const juce::String& digest = {}, juce::int64 size = -1, const juce::String& address = {})
        {
            const auto sum = digest.isNotEmpty() ? digest : juce::SHA256 (file).toHexString();
            const auto json = R"({"tag_name":"v)" + version + R"(","assets":[{"name":"CLAUDE.md","size":3,"digest":"sha256:00","browser_download_url":"https://github.com/x"},)"
                R"({"name":"Nyzyna.exe","size":)" + juce::String (size < 0 ? (juce::int64) file.getSize() : size) + R"(,"digest":"sha256:)" + sum + R"(","browser_download_url":")"
                + (address.isNotEmpty() ? address : Updater::kFiles + ("v" + version) + "/Nyzyna.exe") + R"("}]})";
            feed.replaceAll (json.toRawUTF8(), json.getNumBytesAsUTF8());
        }

        juce::MemoryBlock feed, file { "the new program", 15 };
        juce::StringArray asked;
        bool online = true;
    };

    struct Fixture
    {
        explicit Fixture (const char* version = "1.3.0")
            : folder (Settings::folder().getChildFile ("program")), program (folder.getChildFile ("Nyzyna.exe")), source (new Pretend), updater (version, program, std::unique_ptr<Updater::Source> (source))
        {
            folder.createDirectory();
            program.replaceWithText ("the old program");
        }
        Updater::State wait()
        {
            for (int i = 0; i < 500 && updater.busy(); ++i)
                App::pump (5);
            return updater.state();
        }
        Updater::State check() { updater.check(); return wait(); }
        Updater::State install() { updater.install(); return wait(); }

        juce::File folder, program;
        Pretend* source;
        Updater updater;
    };

    juce::MemoryBlock systemProgram (const char* name)
    {
        juce::MemoryBlock b;
        juce::File::getSpecialLocation (juce::File::windowsSystemDirectory).getChildFile (name).loadFileAsData (b);
        return b;
    }
}

using S = Updater::State;

TEST (update_versions)
{
    CHECK (Updater::newer ("1.3.0", "1.2.9") && Updater::newer ("1.10.0", "1.3.0") && Updater::newer ("2.0", "1.99.99") && Updater::newer ("1.3.0.1", "1.3.0"));
    CHECK (! Updater::newer ("1.3.0", "1.3.0") && ! Updater::newer ("1.2.9", "1.3.0") && ! Updater::newer ("1.3", "1.3.0") && ! Updater::newer ("", "1.3.0"));
}

TEST (update_reads_the_answer)
{
    Fixture f;
    f.source->announce ("1.10.0");
    CHECK (f.source->asked.isEmpty()); // nothing goes to the network by itself
    CHECK (f.check() == S::available && f.updater.version() == "1.10.0" && f.updater.canInstall());
    f.source->announce ("1.3.0");
    CHECK (f.check() == S::latest);
    f.source->announce ("1.2.9");
    CHECK (f.check() == S::latest);

    for (const char* bad : { "", "{", "[]", "null", "17", "{\"tag_name\":7}", "{\"tag_name\":\"\"}", "{\"tag_name\":\"latest\"}", "<html>Not here</html>", "{\"message\":\"API rate limit exceeded\"}" })
    {
        f.source->feed.replaceAll (bad, std::strlen (bad));
        CHECK_MSG (f.check() == S::failed && f.updater.problem().isNotEmpty(), bad);
    }
    f.source->online = false;
    CHECK (f.check() == S::failed && f.updater.problem().contains ("No connection"));

    // newer, but nothing that may be installed: only the page is offered
    f.source->online = true;
    for (const char* bad : { "{\"tag_name\":\"v9.0\"}", "{\"tag_name\":\"v9.0\",\"assets\":7}", "{\"tag_name\":\"v9.0\",\"assets\":[{}, 1, null]}" })
    {
        f.source->feed.replaceAll (bad, std::strlen (bad));
        CHECK_MSG (f.check() == S::available && ! f.updater.canInstall(), bad);
    }
    f.source->announce ("9.0", "abc");
    CHECK (f.check() == S::available && ! f.updater.canInstall());
    for (const char* elsewhere : { "https://example.com/Nyzyna.exe", "http://github.com/sybilyi/Nyzyna/releases/download/v9.0/Nyzyna.exe", "https://github.com/sybilyi/Nyzyna/releases/download/../../../../x/y.exe" })
    {
        f.source->announce ("9.0", {}, -1, elsewhere);
        CHECK_MSG (f.check() == S::available && ! f.updater.canInstall(), elsewhere);
    }
    const int before = f.source->asked.size();
    f.updater.install();
    CHECK (f.wait() == S::available && f.source->asked.size() == before);
}

TEST (update_refuses_a_changed_file)
{
    Fixture f;
    f.source->announce ("1.4.0", juce::String::repeatedString ("ab", 32));
    CHECK (f.check() == S::available && f.updater.canInstall());
    CHECK (f.install() == S::failed && f.updater.problem().isNotEmpty());
    f.source->announce ("1.4.0", {}, 14); // the sum is right, the size is not
    CHECK (f.check() == S::available && f.install() == S::failed);
    f.source->announce ("1.4.0");
    CHECK (f.check() == S::available);
    f.source->online = false; // the connection breaks
    CHECK (f.install() == S::failed);
    CHECK (f.program.loadFileAsString() == "the old program");
    CHECK (f.folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 1);
}

TEST (update_replaces_a_running_program)
{
    Fixture f;
    CHECK (f.program.deleteFile());
    const auto ping = systemProgram ("ping.exe");
    auto newer = ping;
    newer.append ("a newer version", 15); // Windows does not mind
    CHECK (ping.getSize() > 0 && f.program.replaceWithData (ping.getData(), ping.getSize()));
    juce::ChildProcess running;
    CHECK (running.start (juce::StringArray { f.program.getFullPathName(), "-n", "60", "127.0.0.1" }));

    f.source->file = newer;
    f.source->announce ("1.4.0");
    CHECK (f.check() == S::available);
    CHECK_MSG (f.install() == S::ready, f.updater.problem());
    CHECK (running.isRunning());
    juce::MemoryBlock now;
    CHECK (f.program.loadFileAsData (now) && now == newer);
    juce::ChildProcess fresh;
    CHECK (fresh.start (juce::StringArray { f.program.getFullPathName(), "-n", "1", "127.0.0.1" }) && fresh.waitForProcessToFinish (10000) && fresh.getExitCode() == 0);

    CHECK (f.folder.getNumberOfChildFiles (juce::File::findFiles) == 2); // the old one goes at the next start
    running.kill();
    App::pump (200);
    Updater::tidyUp (f.program);
    CHECK (f.folder.getNumberOfChildFiles (juce::File::findFiles) == 1 && f.program.existsAsFile());
}

TEST (update_keeps_the_old_program_when_it_can_not_write)
{
    Fixture f;
    f.source->announce ("1.4.0");
    CHECK (f.check() == S::available);
    // a folder that nobody may write into
    const auto rights = [&] (const char* what) { juce::ChildProcess p; return p.start (juce::StringArray { "icacls", f.folder.getFullPathName(), juce::String (what), juce::String (what) == "/deny" ? "*S-1-1-0:(WD,AD)" : "*S-1-1-0" }) && p.waitForProcessToFinish (5000) && p.getExitCode() == 0; };
    CHECK (rights ("/deny"));
    CHECK (f.install() == S::failed && f.updater.problem().isNotEmpty());
    CHECK (rights ("/remove:d"));
    CHECK (f.program.loadFileAsString() == "the old program" && f.folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 1);

    // the last step fails: somebody holds the program so that it can not be renamed
    CHECK (f.check() == S::available);
    const auto held = CreateFileW (f.program.getFullPathName().toWideCharPointer(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK (held != INVALID_HANDLE_VALUE);
    CHECK (f.install() == S::failed);
    CloseHandle (held);
    CHECK (f.program.loadFileAsString() == "the old program" && f.folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 1);
    CHECK (f.check() == S::available && f.install() == S::ready && f.program.loadFileAsString() == "the new program");
}

TEST (update_in_the_settings)
{
    App app;
    AudioHost host (app.processor);
    Fixture f;
    app.session.audio = &host;
    app.session.updater = &f.updater;
    {
        std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (app.processor.createEditorAndMakeActive()));
        editor->setWindowSize (2);
        f.source->announce ("1.3.0");
        CHECK (press (*editor, "Settings") && f.wait() == S::latest);
        CHECK (f.source->asked.size() == 1);
        const auto step = [&] (const char* button, const char* picture)
        {
            CHECK_MSG (press (*editor, button), button);
            f.wait();
            frames (*editor, 3);
            savePicture (*editor, picture);
        };
        f.source->announce ("1.3.0");
        step ("Check for updates", "update_latest");
        f.source->online = false;
        step ("Check for updates", "update_offline");
        f.source->online = true;
        f.source->announce ("1.4.0");
        step ("Check for updates", "update_available");
        CHECK (find (*editor, "Download page") != nullptr);
        f.source->online = false;
        step ("Update", "update_failed");
        CHECK (find (*editor, "Download page") != nullptr);
        f.source->online = true;
        CHECK (press (*editor, "Check for updates") && f.wait() == S::available);
        frames (*editor, 3);
        step ("Update", "update_ready");
        CHECK (find (*editor, "Restart") != nullptr && ! f.updater.restartWanted);
        editor->getAudioProcessor()->editorBeingDeleted (editor.get());
    }
    app.session.audio = nullptr;
    app.session.updater = nullptr;
}

TEST (update_is_looked_for_when_the_settings_open)
{
    App app;
    AudioHost host (app.processor);
    Fixture f;
    app.session.audio = &host;
    app.session.updater = &f.updater;
    {
        std::unique_ptr<ui::Editor> editor (static_cast<ui::Editor*> (app.processor.createEditorAndMakeActive()));
        editor->setWindowSize (2);
        const auto open = [&]
        {
            CHECK (press (*editor, "Settings"));
            const auto s = f.wait();
            frames (*editor, 3);
            return s;
        };
        const auto close = [&] { CHECK (press (*editor, "Close")); };
        frames (*editor, 3);
        for (const char* other : { "Tuner", "MIDI", "About" })
        {
            CHECK_MSG (press (*editor, other), other);
            close();
        }
        CHECK (f.source->asked.isEmpty()); // the start of the program and the other windows ask for nothing

        f.source->online = false;
        CHECK (open() == S::failed && f.source->asked.size() == 1);
        savePicture (*editor, "update_open_offline");
        close();
        f.source->online = true;
        f.source->announce ("1.3.0");
        CHECK (open() == S::latest && f.source->asked.size() == 2); // every time anew
        savePicture (*editor, "update_open_latest");
        close();
        f.source->announce ("1.4.0");
        CHECK (open() == S::available && find (*editor, "Update") != nullptr);
        savePicture (*editor, "update_open_available");
        App::pump (200);
        CHECK (f.source->asked.size() == 3 && f.program.loadFileAsString() == "the old program"); // the download waits for the button
        for (const auto& a : f.source->asked)
            CHECK_MSG (a == Updater::kFeed, a);
        close();
        CHECK (open() == S::available && f.source->asked.size() == 3); // the answer is known
        CHECK (press (*editor, "Update") && f.wait() == S::ready);
        close();
        CHECK (open() == S::ready && f.source->asked.size() == 4);
        editor->getAudioProcessor()->editorBeingDeleted (editor.get());
    }
    app.session.audio = nullptr;
    app.session.updater = nullptr;
}

/** The real thing, only on demand: NYZ_ONLINE=1. */
TEST (update_asks_github)
{
    if (juce::SystemStats::getEnvironmentVariable ("NYZ_ONLINE", {}).isEmpty())
        return;
    const auto folder = Settings::folder().getChildFile ("program");
    folder.createDirectory();
    const auto program = folder.getChildFile ("Nyzyna.exe");
    program.replaceWithText ("the old program");
    Updater u ("1.0.0", program);
    const auto wait = [&] { for (int i = 0; i < 12000 && u.busy(); ++i) App::pump (5); };
    u.check();
    wait();
    CHECK_MSG (u.state() == S::available && u.canInstall(), u.problem());
    INFO ("found " << u.version());
    u.install();
    wait();
    CHECK_MSG (u.state() == S::ready, u.problem());
    INFO (program.getSize() << " bytes");
    CHECK (program.getSize() > 10000000);
}
