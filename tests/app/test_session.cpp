// Undo, presets, locks, IR files, MIDI control and saved state, without a window.
#include "App.h"
#include "../harness/Capture.h"
#include <Assets.h>

using namespace nyz;

namespace
{
    constexpr size_t kFactory = 8; // sounds that come with the program

    juce::File temp (const char* name)
    {
        const auto f = Settings::folder().getChildFile ("tmp").getChildFile (name);
        f.getParentDirectory().createDirectory();
        return f;
    }

    juce::MidiBuffer cc (int number, int value, int channel = 1)
    {
        juce::MidiBuffer b;
        b.addEvent (juce::MidiMessage::controllerEvent (channel, number, value), 0);
        return b;
    }

    /** One cycle of an impulse response as a real WAV file. */
    juce::File wav (const char* name, double decay)
    {
        const auto f = temp (name);
        f.deleteFile();
        juce::AudioBuffer<float> b (1, 4800);
        for (int i = 0; i < 4800; ++i)
            b.setSample (0, i, (float) std::exp (-i / decay) * (i % 2 == 0 ? 0.5f : 0.4f));
        std::unique_ptr<juce::OutputStream> out = f.createOutputStream();
        juce::WavAudioFormat format;
        if (auto w = format.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (48000).withNumChannels (1).withBitsPerSample (24)))
            w->writeFromAudioSampleBuffer (b, 0, 4800);
        return f;
    }
}

TEST (undo_and_redo)
{
    App app;
    auto& s = app.session;
    CHECK (! s.canUndo() && ! s.canRedo());
    s.begin (Pid::a300Gain);
    for (float v = 4.0f; v <= 9.0f; v += 0.1f)
        s.drag (Pid::a300Gain, v);
    s.end (Pid::a300Gain);
    s.toggle (Pid::compOn);
    CHECK (s.history().size() == 3); // one drag is one step
    s.undo();
    CHECK (! s.on (Pid::compOn));
    s.undo();
    CHECK_NEAR (s.get (Pid::a300Gain), 4.0, 1e-4);
    CHECK (! s.canUndo() && s.canRedo());
    s.redo();
    CHECK_NEAR (s.get (Pid::a300Gain), 9.0, 0.15);
    s.set (Pid::a300Bass, 2.0f); // a new edit cuts off the old future
    CHECK (! s.canRedo() && s.history().size() == 3);
    s.goTo (0);
    CHECK_NEAR (s.get (Pid::a300Bass), 5.0, 1e-4);
}

TEST (presets_save_load_export_import)
{
    App app;
    auto& s = app.session;
    CHECK (s.presets().size() == kFactory);
    s.set (Pid::odDrive, 77.0f);
    s.set (Pid::ampSelect, 2.0f);
    CHECK (s.savePreset ("", {}).isNotEmpty());
    CHECK (s.savePreset ("My Growl", { "rock", "pick" }).isEmpty());
    CHECK (s.currentPreset() != nullptr && s.currentPreset()->name == "My Growl" && ! s.presetModified());
    CHECK (s.presets().size() == kFactory + 1);
    const auto id = s.currentPreset()->id;
    s.set (Pid::odDrive, 10.0f);
    CHECK (s.presetModified());
    s.setFavourite (id, true);

    CHECK (s.loadPreset (s.presets().front().id).isEmpty());
    CHECK (s.index (Pid::ampSelect) != 2);
    CHECK (s.loadPreset (id).isEmpty());
    CHECK_NEAR (s.get (Pid::odDrive), 77.0, 1e-3);
    CHECK (s.index (Pid::ampSelect) == 2);

    const auto file = temp ("export.nyzyna");
    CHECK (s.exportPreset (file).isEmpty() && file.existsAsFile());
    CHECK (s.deletePreset (id).isEmpty() && s.presets().size() == kFactory);
    CHECK (s.importPreset (file).isEmpty() && s.presets().size() == kFactory + 1);
    CHECK_NEAR (s.get (Pid::odDrive), 77.0, 1e-3);
    for (const auto& p : s.presets())
        if (p.factory)
            CHECK (s.deletePreset (p.id).isNotEmpty());

    App second; // another instance sees the same folder
    CHECK (second.session.presets().size() == kFactory + 1);
}

TEST (files_put_into_the_folder_appear_without_a_restart)
{
    App app;
    auto& s = app.session;
    const auto put = [] (const char* file, const char* text) { Session::presetFolder().createDirectory(); Session::presetFolder().getChildFile (file).replaceWithData (text, std::strlen (text)); };
    CHECK (! s.rescanIfChanged() && s.presets().size() == kFactory);
    put ("Mine.nyzyna", R"({"format":1,"name":"Mine","params":{"overdrive.drive":77}})");
    CHECK (s.rescanIfChanged() && s.presets().size() == kFactory + 1 && s.presets().back().name == "Mine");
    put ("Mine.nyzyna", "\xef\xbb\xbf{\"format\":1,\"name\":\"Mine\",\"params\":{\"overdrive.drive\":77}}"); // PowerShell writes this mark
    CHECK (s.rescanIfChanged() && s.presets().size() == kFactory + 1 && s.loadPreset ("Mine.nyzyna").isEmpty());
    CHECK_NEAR (s.get (Pid::odDrive), 77.0, 1e-3);
    CHECK (! s.rescanIfChanged()); // nothing new, nothing to do
    put ("Mine.nyzyna", R"({"format":1,"name":"Mine, louder","params":{"overdrive.drive":77}})");
    CHECK (s.rescanIfChanged() && s.presets().back().name == "Mine, louder");
    put ("Zero.nyzyna", R"({"format":1,"name":"Zero","params":{"overdrive.drive":12}})");
    CHECK (s.loadPreset (s.presets().front().id).isEmpty());
    s.stepPreset (-1); // the arrows know it too
    CHECK (s.currentPreset() != nullptr && s.currentPreset()->name == "Zero");
    CHECK_NEAR (s.get (Pid::odDrive), 12.0, 1e-3);
    CHECK (Session::presetFolder().getChildFile ("Mine.nyzyna").deleteFile());
    CHECK (s.rescanIfChanged() && s.presets().size() == kFactory + 1);
}

TEST (presets_folder_can_be_changed)
{
    App app;
    auto& s = app.session;
    const auto standard = Session::presetFolder(), other = Settings::folder().getChildFile ("My sounds"), guide = other.getChildFile ("CLAUDE.md");
    s.set (Pid::odDrive, 77.0f);
    CHECK (s.savePreset ("Mine", {}).isEmpty() && s.savePreset ("Both", {}).isEmpty());
    CHECK (other.createDirectory() && other.getChildFile ("Both.nyzyna").replaceWithText (R"({"format":1,"name":"Both, the other one","params":{}})"));

    CHECK (s.usePresetFolder (other).isEmpty() && Session::presetFolder() == other && guide.existsAsFile());
    CHECK (s.presets().size() == kFactory + 2); // own presets come along, nothing is replaced, nothing is taken away
    CHECK (other.getChildFile ("Both.nyzyna").loadFileAsString().contains ("the other one") && standard.getChildFile ("Mine.nyzyna").existsAsFile());
    CHECK (s.savePreset ("New", {}).isEmpty() && other.getChildFile ("New.nyzyna").existsAsFile());

    App second; // the next start knows it
    CHECK (second.session.presets().size() == kFactory + 3);

    const auto file = temp ("a file"); // no folder can be made here
    file.replaceWithText ("x");
    CHECK (s.usePresetFolder (file).isNotEmpty() && Session::presetFolder() == other);
    CHECK (other.moveFileTo (Settings::folder().getChildFile ("Away"))); // a disk that is not connected
    CHECK (Session::presetFolder() == standard && s.rescanIfChanged() && s.presets().size() == kFactory + 2);
    CHECK (s.usePresetFolder (standard).isEmpty());
}

TEST (instruction_for_claude_lies_in_the_folder)
{
    App app;
    const juce::String text = juce::String::fromUTF8 (assets::CLAUDE_md, assets::CLAUDE_mdSize);
    const auto file = Session::presetFolder().getChildFile ("CLAUDE.md");
    auto& settings = app.session.settings->file;
    CHECK (Session::preparePresetFolder() && file.loadFileAsString() == text);
    // written by an older version: replaced
    file.replaceWithText ("old text");
    settings.setValue ("guide", juce::String (juce::String ("old text").hashCode64()));
    CHECK (Session::preparePresetFolder() && file.loadFileAsString() == text);
    // edited by the player: left alone
    file.replaceWithText (text + "I play in drop D.");
    CHECK (Session::preparePresetFolder() && file.loadFileAsString().endsWith ("drop D."));
}

TEST (instruction_for_claude_is_right)
{
    App app;
    const juce::String text = juce::String::fromUTF8 (assets::CLAUDE_md, assets::CLAUDE_mdSize);
    const auto lines = juce::StringArray::fromLines (text);
    const auto number = [] (float v) { return juce::String (juce::roundToInt (v * 1000.0f) / 1000.0); };
    for (const auto& p : kParams)
    {
        const juce::String id = p.id, device = id.upToLastOccurrenceOf (".", false, false), control = id.fromLastOccurrenceOf (".", false, false);
        const auto range = [&] (const juce::String& s) { return s.trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
        const auto shown = [&] (float v) { const auto s = number (v); return s.containsChar ('.') ? range (s) : s; };
        const auto entry = "`" + control + "` " + shown (p.min) + ".." + shown (p.max) + " (" + shown (p.def) + ")";
        bool found = false;
        for (const auto& l : lines)
            found = found || (l.contains (entry) && (device.isEmpty() || device == id || l.startsWith ("| `" + device + "`")));
        CHECK_MSG (found, (id + " as " + entry).toRawUTF8());
    }
    int sounds = 0;
    for (int i = 0; i < assets::namedResourceListSize; ++i)
        if (juce::String (assets::originalFilenames[i]).endsWith (".nyzyna"))
        {
            int size = 0;
            const auto* data = assets::getNamedResource (assets::namedResourceList[i], size);
            const auto wanted = juce::JSON::toString (juce::JSON::parse (juce::String::fromUTF8 (data, size)));
            for (const auto& l : lines)
                sounds += l.startsWith ("{\"format\"") && juce::JSON::toString (juce::JSON::parse (l)) == wanted ? 1 : 0;
        }
    CHECK_MSG (sounds == (int) kFactory, sounds);
}

TEST (broken_preset_files_change_nothing)
{
    App app;
    auto& s = app.session;
    s.set (Pid::a300Gain, 7.0f);
    const std::pair<const char*, juce::String> bad[] { { "empty.nyzyna", "" }, { "text.nyzyna", "hello" }, { "cut.nyzyna", "{\"format\":\"nyz" }, { "list.nyzyna", "[1,2,3]" }, { "other.nyzyna", "{\"a\":1}" } };
    for (const auto& [name, text] : bad)
    {
        temp (name).replaceWithText (text);
        CHECK_MSG (s.importPreset (temp (name)).isNotEmpty(), name);
    }
    CHECK (s.importPreset (temp ("missing.nyzyna")).isNotEmpty());
    CHECK_NEAR (s.get (Pid::a300Gain), 7.0, 1e-4);
    CHECK (s.presets().size() == kFactory);
}

TEST (locked_controls_survive_a_preset)
{
    App app;
    auto& s = app.session;
    s.set (Pid::inGain, 6.5f);
    s.setLocked (Pid::inGain, true);
    s.set (Pid::a300Gain, 0.3f);
    for (const auto& p : s.presets())
    {
        CHECK (s.loadPreset (p.id).isEmpty());
        CHECK_NEAR (s.get (Pid::inGain), 6.5, 1e-3);
    }
    CHECK (std::abs (s.get (Pid::a300Gain) - 0.3f) > 0.01f);
}

TEST (factory_presets_name_real_controls)
{
    // A misspelt name or a value out of range would be dropped without a word.
    int seen = 0;
    for (int i = 0; i < assets::namedResourceListSize; ++i)
    {
        const juce::String file = assets::originalFilenames[i];
        if (! file.endsWith (".nyzyna"))
            continue;
        ++seen;
        int size = 0;
        const auto* data = assets::getNamedResource (assets::namedResourceList[i], size);
        const auto root = juce::JSON::parse (juce::String::fromUTF8 (data, size));
        CHECK_MSG (root["name"].toString().isNotEmpty() && root["tags"].size() > 0, file);
        const auto* params = root["params"].getDynamicObject();
        CHECK_MSG (params != nullptr, file);
        if (params == nullptr)
            continue;
        for (const auto& [name, value] : params->getProperties())
        {
            const int pid = findParam (name.toString().toRawUTF8());
            CHECK_MSG (pid >= 0, file << ": " << name.toString());
            if (pid >= 0)
                CHECK_MSG ((float) value >= kParams[(size_t) pid].min && (float) value <= kParams[(size_t) pid].max, file << ": " << name.toString() << " = " << value.toString());
        }
    }
    CHECK (seen == (int) kFactory);
}

TEST (factory_presets_are_equally_loud_and_safe)
{
    double loud[kFactory] {};
    for (size_t i = 0; i < kFactory; ++i)
    {
        App app;
        CHECK (app.session.loadPreset (app.session.presets()[i].id).isEmpty());
        app.session.testBass = true;
        app.play (1.0);
        juce::AudioBuffer<float> b (2, 256);
        juce::MidiBuffer none;
        double sum = 0.0;
        float peak = 0.0f;
        const int blocks = 12 * 48000 / 256;
        for (int k = 0; k < blocks; ++k)
        {
            b.clear();
            app.processor.processBlock (b, none);
            sum += 0.5 * (std::pow (b.getRMSLevel (0, 0, 256), 2.0) + std::pow (b.getRMSLevel (1, 0, 256), 2.0));
            peak = juce::jmax (peak, b.getMagnitude (0, 256));
        }
        loud[i] = 10.0 * std::log10 (sum / blocks);
        INFO (app.session.presets()[i].name << ": " << loud[i] << " dB RMS, peak " << juce::Decibels::gainToDecibels (peak) << " dBFS");
        CHECK_MSG (peak < 0.98f, app.session.presets()[i].name << " peak " << peak);
    }
    for (size_t i = 1; i < kFactory; ++i)
        CHECK_MSG (std::abs (loud[i] - loud[0]) < 2.0, loud[i] << " against " << loud[0]);
}

TEST (state_travels_between_instances)
{
    App a;
    a.session.set (Pid::ampSelect, 1.0f);
    a.session.set (Pid::drvDrive, 8.5f);
    a.session.set (Pid::delaySync, 1.0f);
    a.session.setLocked (Pid::outGain, true);
    a.session.setTempo (97.0);
    a.session.windowScale = 1.37f;
    CHECK (a.session.loadIr (0, wav ("room.wav", 200.0)).isEmpty());
    a.session.set (Pid::micASource, (float) kIrSource);
    juce::MemoryBlock data;
    a.processor.getStateInformation (data);

    App b;
    b.processor.setStateInformation (data.getData(), (int) data.getSize());
    App::pump (50);
    for (int p = 0; p < Pid::count; ++p)
        CHECK_MSG (std::abs (a.session.get (p) - b.session.get (p)) < 1e-3f, kParams[(size_t) p].id);
    CHECK (b.session.locked (Pid::outGain));
    CHECK_NEAR (b.session.tempo.load(), 97.0, 1e-6);
    CHECK_NEAR (b.session.windowScale.load(), 1.37, 1e-6);
    CHECK (b.session.ir (0).name == a.session.ir (0).name && b.session.ir (0).error.isEmpty());

    for (const char* junk : { "", "junk", "{\"values\":7}" }) // a damaged project must not crash the host
        b.processor.setStateInformation (junk, (int) std::strlen (junk));
    CHECK_NEAR (b.session.get (Pid::drvDrive), 8.5, 1e-3);
}

TEST (window_size_of_older_projects)
{
    App a, b;
    a.session.windowScale = 0.62f;
    const auto saved = a.session.saveState();
    const auto with = [&] (const char* text)
    {
        auto root = juce::JSON::parse (saved);
        const auto extra = juce::JSON::parse (text);
        root.getDynamicObject()->removeProperty ("windowScale");
        for (auto& p : extra.getDynamicObject()->getProperties())
            root.getDynamicObject()->setProperty (p.name, p.value);
        CHECK (b.session.restoreState (juce::JSON::toString (root)));
        return (double) b.session.windowScale.load();
    };
    CHECK_NEAR (with ("{\"window\": 0}"), 0.70, 1e-6); // up to 1.4.1: the number in the list, -1 = never opened
    CHECK_NEAR (with ("{\"window\": 3}"), 1.25, 1e-6);
    CHECK_NEAR (with ("{\"window\": 4}"), 1.50, 1e-6);
    CHECK_NEAR (with ("{\"window\": -1}"), 0.0, 1e-6);
    CHECK_NEAR (with ("{\"window\": 77}"), 1.50, 1e-6);
    CHECK_NEAR (with ("{}"), 0.0, 1e-6);
    CHECK_NEAR (with ("{\"window\": 3, \"windowScale\": 0.9}"), 0.9, 1e-6);
    CHECK_NEAR (with ("{\"windowScale\": -3}"), 0.0, 1e-6);
    CHECK_NEAR (with ("{\"windowScale\": 1e300}"), 10.0, 1e-6);
}

TEST (tunings_are_saved)
{
    App a, b;
    for (int i = 0; i < (int) Tuner::kTunings.size(); ++i)
    {
        a.session.setTuning (i);
        CHECK (b.session.restoreState (a.session.saveState()));
        CHECK_MSG (b.session.tuning == i, Tuner::kTunings[(size_t) i].name);
    }
    CHECK (b.session.restoreState (a.session.saveState().replace ("0 Chromatic", "4 Nonsense")) && b.session.tuning == 0);
    CHECK (b.session.restoreState (a.session.saveState().replace ("\"tuning\"", "\"unknown\"")) && b.session.tuning == 0); // saved by 1.1.0
}

TEST (a_pedal_that_was_taken_off_the_board_stays_silent)
{
    App a, b;
    a.session.set (Pid::fuzzOn, 1.0f);
    a.session.set (Pid::delayOn, 1.0f);
    const auto saved = a.session.saveState();
    const auto old = [&] (const char* add) { return saved.replaceFirstOccurrenceOf ("\"params\": {", juce::String ("\"params\": {") + add); };
    CHECK (old ("x") != saved);
    CHECK (b.session.restoreState (old ("\"fuzz.in\": 0.0, \"delay.in\": 1.0,")));
    CHECK (! b.session.on (Pid::fuzzOn) && b.session.on (Pid::delayOn));
    CHECK (b.session.restoreState (saved));
    CHECK (b.session.on (Pid::fuzzOn) && b.session.on (Pid::delayOn));
}

TEST (metronome_settings_are_saved)
{
    App a, b;
    for (int sg = 0; sg < (int) Metronome::kSignatures.size(); ++sg)
    {
        a.session.signature = sg;
        a.session.clickSound = sg % (int) Metronome::kSounds.size();
        CHECK (b.session.restoreState (a.session.saveState()));
        CHECK_MSG (b.session.signature == sg && b.session.clickSound == a.session.clickSound, Metronome::kSignatures[(size_t) sg].name);
    }
    // Numbers of the first version, and nonsense.
    const char* const old[] { "4/4", "3/4", "6/8", "2/4" };
    for (int i = 0; i < 4; ++i)
        CHECK_MSG (juce::String (Metronome::kSignatures[(size_t) i].name) == old[i], old[i]);
    CHECK (b.session.restoreState (a.session.saveState().replace ("\"signature\": 20", "\"signature\": 9999")));
    CHECK (b.session.signature >= 0 && b.session.signature < (int) Metronome::kSignatures.size());
}

TEST (user_ir_changes_the_sound)
{
    App app;
    auto& s = app.session;
    s.set (Pid::micASource, (float) kIrSource);
    CHECK (s.loadIr (0, wav ("bright.wav", 3.0)).isEmpty());
    App::pump (100);
    CHECK (app.play (0.5, {}, 0.2f) > 0.001f);
    temp ("fake.wav").replaceWithText ("this is no sound");
    CHECK (s.loadIr (0, temp ("fake.wav")).isNotEmpty());
    CHECK (s.ir (0).name.contains ("bright")); // the old one stays
    s.clearIr (0);
    CHECK (s.ir (0).name.isEmpty());
}

namespace
{
    /** Copies of example models in a folder of their own, as a player would have them. */
    juce::File models (const char* folder, const juce::StringArray& names)
    {
        const auto to = temp (folder);
        to.deleteRecursively();
        to.createDirectory();
        for (const auto& n : names)
            CHECK (juce::File (examples::path (n.toStdString())).copyFileTo (to.getChildFile (n + ".nam")));
        return to;
    }

    /** What the program makes of one plucked string, rendered offline so that everything is ready at once. */
    std::vector<float> render (App& app)
    {
        app.processor.setNonRealtime (true);
        app.processor.prepareToPlay (48000.0, 256);
        std::vector<float> out;
        juce::AudioBuffer<float> b (2, 256);
        juce::MidiBuffer none;
        for (int k = 0; k < 150; ++k)
        {
            for (int i = 0; i < 256; ++i)
                for (int c = 0; c < 2; ++c)
                {
                    const double t = (k * 256 + i) / 48000.0;
                    b.setSample (c, i, (float) (0.4 * std::exp (-3.0 * t) * std::sin (6.283185307 * 55.0 * t)));
                }
            app.processor.processBlock (b, none);
            out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + 256);
        }
        app.processor.setNonRealtime (false);
        return out;
    }

    double apart (const std::vector<float>& a, const std::vector<float>& b)
    {
        double d = 0.0, r = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            d += std::pow ((double) a[i] - b[i], 2.0);
            r += std::pow ((double) b[i], 2.0);
        }
        return 10.0 * std::log10 ((d + 1e-30) / (r + 1e-30));
    }
}

TEST (capture_belongs_to_presets_projects_and_history)
{
    const auto folder = models ("captures", { "A2", "wavenet_a1_standard" });
    App app;
    auto& s = app.session;
    s.setAmp (1);
    CHECK (s.capture().name.isEmpty() && ! s.captureInfo() && ! s.canStepCapture());
    CHECK (s.loadCapture (folder.getChildFile ("A2.nam")).isEmpty());
    CHECK (s.amp() == Chain::kCapture && s.index (Pid::ampSelect) == 1); // recorded automation of the old switch keeps its meaning
    CHECK (s.capture().name == "A2" && s.captureInfo() && s.captureInfo()->knowsLevel);
    CHECK (s.history().back().text == "Capture: A2");
    s.set (Pid::capInput, 3.0f);
    const auto want = render (app);

    // A preset carries the file, but not the place it came from.
    CHECK (s.savePreset ("With a capture", {}).isEmpty() && ! s.presetModified());
    const auto id = s.currentPreset()->id;
    CHECK (! s.currentPreset()->file.loadFileAsString().contains ("origin"));
    const auto project = s.saveState();

    // Undo takes both back in one step.
    s.undo();
    s.undo();
    CHECK (s.amp() == 1 && s.capture().name.isEmpty() && ! s.captureInfo());
    s.redo();
    CHECK (s.amp() == Chain::kCapture && s.capture().name == "A2");
    CHECK (s.loadPreset (s.presets().front().id).isEmpty());
    CHECK (s.amp() == 0 && s.capture().name.isEmpty()); // a missing control takes its default

    // The original is gone, and so is our copy: the preset alone is enough.
    folder.deleteRecursively();
    CHECK (Session::captureFolder().getNumberOfChildFiles (juce::File::findFiles) == 1);
    Session::captureFolder().deleteRecursively();
    App other;
    CHECK (other.session.loadPreset (id).isEmpty() && ! other.session.presetModified());
    CHECK_MSG (apart (render (other), want) < -90.0, apart (render (other), want));

    // A project names the copy.
    App third;
    CHECK (third.session.restoreState (project));
    App::pump (50);
    CHECK (third.session.capture().name == "A2" && third.session.capture().error.isEmpty() && ! third.session.presetModified());
    CHECK_MSG (apart (render (third), want) < -90.0, apart (render (third), want));

    // Without it the signal passes, and the panel says why.
    Session::captureFolder().deleteRecursively();
    App fourth;
    CHECK (fourth.session.restoreState (project));
    App::pump (50);
    CHECK (fourth.session.capture().error.contains ("not found") && ! fourth.session.captureInfo());
    fourth.session.set (Pid::cabOn, 0.0f);
    fourth.session.set (Pid::eqOn, 0.0f);
    CHECK (app.play (0.2, {}, 0.3f) > 0.0f);
    CHECK_NEAR (fourth.play (0.2, {}, 0.3f), 0.3, 0.01);
}

TEST (capture_files_that_cannot_be_used)
{
    const auto folder = models ("bad captures", { "lstm", "wavenet" });
    App app;
    auto& s = app.session;
    CHECK (s.loadCapture (folder.getChildFile ("lstm.nam")).isEmpty());
    const auto steps = s.history().size();
    folder.getChildFile ("mine.nam").replaceWithText ("this is no model");
    CHECK (s.loadCapture (folder.getChildFile ("mine.nam")).isNotEmpty());
    CHECK (s.loadCapture (folder.getChildFile ("nothing.nam")).isNotEmpty());
    {
        juce::FileOutputStream big (folder.getChildFile ("big.nam"));
        big.setPosition (12 * 1024 * 1024);
        big.writeByte (32);
    }
    CHECK (s.loadCapture (folder.getChildFile ("big.nam")).contains ("10 MB"));
    CHECK (s.capture().name == "lstm" && s.history().size() == steps); // the old one plays on

    // < and > pass over them: big, lstm, mine, wavenet
    CHECK (s.canStepCapture() && s.stepCapture (1).isEmpty() && s.capture().name == "wavenet");
    CHECK (s.stepCapture (1).isEmpty() && s.capture().name == "lstm");
    CHECK (s.stepCapture (-1).isEmpty() && s.capture().name == "wavenet");
    folder.getChildFile ("lstm.nam").deleteFile();
    CHECK (s.stepCapture (1).isNotEmpty() && s.capture().name == "wavenet");
    s.clearCapture();
    CHECK (s.capture().name.isEmpty() && ! s.canStepCapture() && s.amp() == Chain::kCapture);
    s.undo();
    CHECK (s.capture().name == "wavenet");
    s.setAmp (2);
    CHECK (s.amp() == 2 && ! s.on (Pid::capOn) && s.history().back().text == "Amp  Nyzyna Split");
    s.undo();
    CHECK (s.amp() == Chain::kCapture);
}

TEST (capture_is_as_loud_as_the_factory_sounds)
{
    for (const char* name : { "A2", "wavenet_a1_standard", "wavenet_a2_feature_test" })
    {
        App app;
        CHECK (app.session.loadCapture (juce::File (examples::path (name))).isEmpty());
        app.processor.setNonRealtime (true);
        app.session.testBass = true;
        app.play (1.0);
        juce::AudioBuffer<float> b (2, 256);
        juce::MidiBuffer none;
        double sum = 0.0;
        const int blocks = 12 * 48000 / 256;
        for (int k = 0; k < blocks; ++k)
        {
            b.clear();
            app.processor.processBlock (b, none);
            sum += 0.5 * (std::pow (b.getRMSLevel (0, 0, 256), 2.0) + std::pow (b.getRMSLevel (1, 0, 256), 2.0));
        }
        const double loud = 10.0 * std::log10 (sum / blocks);
        INFO (name << ": " << loud << " dB RMS");
        CHECK_MSG (std::abs (loud + 23.0) < 3.0, name << ": " << loud); // Warm Clean: -23
    }
}

TEST (midi_learn_and_control)
{
    App app;
    auto& s = app.session;
    s.learn (kParams[Pid::odDrive].id);
    app.play (0.01, cc (20, 64));
    App::pump (120);
    CHECK (s.learning().isEmpty() && s.midiRules().size() == 1);
    app.play (0.01, cc (20, 127));
    App::pump (120);
    CHECK_NEAR (s.get (Pid::odDrive), 100.0, 1e-3);
    app.play (0.01, cc (20, 0));
    App::pump (120);
    CHECK_NEAR (s.get (Pid::odDrive), 0.0, 1e-3);

    s.learn (kParams[Pid::compOn].id); // a foot switch: every press flips
    app.play (0.01, cc (21, 127));
    App::pump (120);
    const bool first = s.on (Pid::compOn);
    app.play (0.01, cc (21, 0));
    app.play (0.01, cc (21, 127));
    App::pump (120);
    CHECK (s.on (Pid::compOn) != first);
    s.removeMidi (kParams[Pid::odDrive].id);
    CHECK (s.midiRules().size() == 1);

    juce::MidiBuffer pc;
    pc.addEvent (juce::MidiMessage::programChange (1, 1), 0);
    app.play (0.01, pc);
    App::pump (150);
    CHECK (s.currentPreset() != nullptr && s.currentPreset()->id == s.presets()[1].id);
}

TEST (nothing_to_undo_after_opening_a_saved_state)
{
    App a;
    a.session.set (Pid::a300Gain, 9.0f);
    a.session.savePreset ("Loud", {});
    App b;
    CHECK (b.session.restoreState (a.session.saveState()));
    App::pump (30);
    CHECK_MSG (! b.session.canUndo() && ! b.session.canRedo() && b.session.history().size() == 1, b.session.history().size());
    CHECK (b.session.history().front().text.isNotEmpty());
    b.session.set (Pid::a300Gain, 2.0f);
    b.session.undo();
    CHECK_NEAR (b.session.get (Pid::a300Gain), 9.0, 1e-4);
    CHECK (b.session.currentPreset() != nullptr && ! b.session.presetModified());
}

TEST (undo_stays_with_the_preset_just_saved)
{
    App app;
    auto& s = app.session;
    s.set (Pid::odDrive, 11.0f);
    CHECK (s.savePreset ("Yellow", {}).isEmpty());
    s.set (Pid::odDrive, 22.0f);
    CHECK (s.savePreset ("Xray", {}).isEmpty());
    s.set (Pid::odTone, 70.0f);
    s.undo();
    CHECK_MSG (s.currentPreset() != nullptr && s.currentPreset()->name == "Xray", "the next Save would hit another preset");
    CHECK (! s.presetModified());
    s.undo(); // back before Save As
    CHECK (s.currentPreset() != nullptr && s.currentPreset()->name == "Yellow" && ! s.presetModified());
}

TEST (undo_compares_with_the_restored_preset)
{
    App app;
    auto& s = app.session;
    CHECK (s.loadPreset (s.presets()[0].id).isEmpty() && s.loadPreset (s.presets()[1].id).isEmpty());
    s.undo();
    CHECK (s.currentPreset()->id == s.presets()[0].id && ! s.presetModified());
    s.redo();
    CHECK (s.currentPreset()->id == s.presets()[1].id && ! s.presetModified());
}

TEST (choices_are_typed_as_text)
{
    for (int pid = 0; pid < Pid::count; ++pid)
        if (const auto& p = kParams[(size_t) pid]; p.kind == ParamKind::choice)
            for (float v = p.min; v <= p.max; v += 1.0f)
                CHECK_MSG (names::parse (pid, names::value (pid, v)) == v, p.id << " " << names::value (pid, v));
    CHECK (names::parse (Pid::drvLoMidsFreq, "400") == 1.0f);
    CHECK (names::parse (Pid::ampSelect, "drive") == 1.0f);
    CHECK (names::parse (Pid::delayDivision, " 1/8t ") == 3.0f);
    CHECK (! names::parse (Pid::delayDivision, "7"));
    CHECK (! names::parse (Pid::delayDivision, "1"));
    CHECK (! names::parse (Pid::drvAttack, ""));
}

TEST (programs_keep_each_others_settings)
{
    Settings standalone, daw; // two processes, each with its own copy of the file
    standalone.file.setValue ("audio", "interface");
    standalone.file.save();
    daw.file.setValue ("section", 3);
    daw.file.save();
    CHECK (Settings().file.getValue ("audio") == "interface");
    CHECK (Settings().file.getIntValue ("section") == 3);

    App a, b; // two instances in one project
    a.session.setFavourite (a.session.presets()[0].id, true);
    b.session.setFavourite (b.session.presets()[2].id, true);
    daw.file.setValue ("section", 4);
    CHECK (Settings().file.getValue ("favourites").contains (a.session.presets()[0].id) && Settings().file.getValue ("favourites").contains (a.session.presets()[2].id));
    CHECK (a.session.favourite (a.session.presets()[2].id));
    b.session.setFavourite (b.session.presets()[0].id, false);
    CHECK (! a.session.favourite (a.session.presets()[0].id) && a.session.favourite (a.session.presets()[2].id));
}

TEST (next_preset_passes_a_newer_one)
{
    App app;
    auto& s = app.session;
    for (const char* name : { "Aaa", "Bbb", "Ccc" })
        CHECK (s.savePreset (name, {}).isEmpty());
    const auto file = Session::presetFolder().getChildFile ("Bbb.nyzyna");
    file.replaceWithText (file.loadFileAsString().replace ("\"format\": 1", "\"format\": 2"));
    s.rescanPresets();
    CHECK (s.loadPreset ("Aaa.nyzyna").isEmpty());
    s.stepPreset (1);
    CHECK_MSG (s.currentPreset()->name == "Ccc", s.currentPreset()->name);
    s.stepPreset (-1);
    CHECK_MSG (s.currentPreset()->name == "Aaa", s.currentPreset()->name);
}

TEST (programs_count_from_one)
{
    App app;
    juce::MidiBuffer b;
    b.addEvent (juce::MidiMessage::programChange (1, 0), 0);
    app.play (0.01, b);
    CHECK_MSG (app.session.lastMidiText().startsWith (Session::messageName (Session::MidiRule::program, 0)), app.session.lastMidiText());
    CHECK (Session::messageName (Session::MidiRule::program, 0) == "Program 1" && Session::messageName (Session::MidiRule::controller, 0) == "CC 0");
    App::pump (100);
    CHECK (app.session.currentPreset() != nullptr && app.session.currentPreset()->id == app.session.presets()[0].id);
}

TEST (host_is_told_what_is_no_parameter)
{
    struct Host final : public juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override { told += d.nonParameterStateChanged ? 1 : 0; }
        int told = 0;
    };
    App app;
    Host host;
    app.processor.juce::AudioProcessor::addListener (&host);
    auto& s = app.session;
    const auto tells = [&] (auto&& change) { const int before = host.told; change(); return host.told > before; };

    CHECK (tells ([&] { s.setLocked (Pid::outGain, true); }));
    CHECK (tells ([&] { s.setTempo (97.0); }));
    CHECK (tells ([&] { s.setTunerReference (442.0f); }));
    CHECK (tells ([&] { s.setTuning (3); }) && ! tells ([&] { s.setTuning (3); }));
    CHECK (tells ([&] { s.setMidiRules ({ { 0, Session::MidiRule::controller, 20, "action.tap", Session::MidiRule::press } }); }));
    CHECK (tells ([&] { s.removeMidi ("action.tap"); }));
    CHECK (tells ([&] { CHECK (s.loadIr (0, wav ("told.wav", 100.0)).isEmpty()); }));
    CHECK (tells ([&] { s.clearIr (0); }));
    CHECK (tells ([&] { s.undo(); })); // the file is back

    CHECK (! tells ([&] { s.setTempo (97.0); }));
    CHECK (! tells ([&] { s.restoreState (s.saveState()); App::pump (30); }));
    CHECK (! tells ([&] { s.setFavourite (s.presets()[0].id, true); }));
    CHECK (! tells ([&] { s.windowScale = 0.85f; s.notify(); App::pump (30); }));
    CHECK (! tells ([&] { s.set (Pid::a300Gain, 7.0f); }));
    app.processor.juce::AudioProcessor::removeListener (&host);
}
