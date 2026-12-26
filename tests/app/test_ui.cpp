#include "App.h"
#include "../harness/Signal.h"
#include "../harness/Capture.h"
#include "../../src/app/AudioHost.h"
#include "../../src/app/Updater.h"

using namespace nyz;
using names::u8;

namespace
{
    struct Window
    {
        explicit Window (App& a) : editor (static_cast<ui::Editor*> (a.processor.createEditorAndMakeActive())) {}
        ~Window()
        {
            App::pump (20);
            editor->getAudioProcessor()->editorBeingDeleted (editor.get()); // as every host does
            editor = nullptr;
            App::pump (20);
        }

        void frames (int n) { ::frames (*editor, n); }
        void save (const juce::String& name) { savePicture (*editor, name); }

        std::unique_ptr<ui::Editor> editor;
    };

    /** Sum of the differences of all colours. */
    int difference (const juce::Image& a, const juce::Image& b)
    {
        int sum = 0;
        for (int y = 0; y < a.getHeight(); ++y)
            for (int x = 0; x < a.getWidth(); ++x)
            {
                const auto p = a.getPixelAt (x, y), q = b.getPixelAt (x, y);
                sum += std::abs (p.getRed() - q.getRed()) + std::abs (p.getGreen() - q.getGreen()) + std::abs (p.getBlue() - q.getBlue());
            }
        return sum;
    }

    const char* const sections[] { "Pre Effects", "Amp", "Cabinet", "Equalizer", "Post Effects" };
    const char* const files[] { "pre", "amp300", "cab210", "eq9", "post" };
}

TEST (screens)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    w.frames (3);
    for (int amp = 0; amp < Chain::kAmps; ++amp)
    {
        app.session.setAmp (amp);
        for (int i = 0; i < 5; ++i)
        {
            if (amp > 0 && (i == 0 || i == 4 || (amp == 1 && i == 3) || (amp == Chain::kCapture && i != 1)))
                continue;
            CHECK_MSG (press (*w.editor, sections[i]), i);
            if (amp == 1 && i == 2)
                app.session.set (Pid::cabType, 1.0f);
            w.frames (3);
            w.save (amp == 0 ? files[i] : juce::String (amp == 1 ? "drive" : amp == 2 ? "split" : "capture") + "_" + juce::String (files[i]).retainCharacters ("abcdefghijklmnopqrstuvwxyz"));
        }
    }
}

TEST (screens_lit)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    for (const int p : { Pid::compOn, Pid::awahOn, Pid::dwahOn, Pid::octOn, Pid::odOn, Pid::fuzzOn, Pid::chorusOn, Pid::delayOn, Pid::reverbOn, Pid::micBOn, Pid::doublerOn, Pid::gateOn })
        app.session.set (p, 1.0f);
    const float wave[] { 0.0f, 6.0f, 2.0f, -2.0f, -7.3f, 0.0f, -5.1f, 10.2f, -5.8f }; // the line has to meet every fader
    for (int i = 0; i < 9; ++i)
        app.session.set (Pid::eq9b1 + i, wave[i]);
    app.session.set (Pid::eqHpf, 45.0f);
    app.session.set (Pid::a300Gain, 9.0f);
    app.session.testBass = true;
    app.play (2.0);
    for (const int i : { 0, 1, 2, 3, 4 })
    {
        w.editor->showSection (i);
        for (int k = 0; k < 70; ++k)
        {
            app.play (0.016);
            w.frames (1); // tubes warm up in real time
        }
        w.save (juce::String ("lit_") + files[i]);
    }
    app.session.set (Pid::ampSelect, 1.0f);
    app.session.set (Pid::drvLink, 0.0f);
    app.session.set (Pid::drvDrive, 9.0f);
    w.editor->showSection (1);
    for (int k = 0; k < 70; ++k)
    {
        app.play (0.016);
        w.frames (1);
    }
    w.save ("lit_drive");
    app.session.set (Pid::ampSelect, 2.0f);
    for (int k = 0; k < 70; ++k)
    {
        app.play (0.016);
        w.frames (1);
    }
    w.save ("lit_split");
}

TEST (capture_panel)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    auto& s = app.session;
    w.editor->showSection (1);
    CHECK (find (*w.editor, "Capture display") == nullptr && find (*w.editor, "Load") == nullptr); // they belong to the fourth amp only
    s.setAmp (Chain::kCapture);
    w.frames (3);
    auto* display = find (*w.editor, "Capture display");
    CHECK (display != nullptr);
    if (display == nullptr)
        return;
    const auto says = [&] (const char* text) { w.frames (2); return display->getDescription().contains (text); };
    const auto button = [&] (const char* name) { return dynamic_cast<juce::Button*> (find (*w.editor, name)); };
    CHECK (says ("Load a .nam file"));
    CHECK (button ("Load") != nullptr && button ("Remove Capture") == nullptr && ! button ("Next Capture")->isEnabled());

    // three files in one folder; the second one says nothing about its level and has a cabinet
    const auto folder = Settings::folder().getChildFile ("models");
    CHECK (folder.createDirectory());
    const auto text = juce::String (examples::fileText (examples::path ("wavenet")));
    CHECK (folder.getChildFile ("1 Old Tube Head.nam").replaceWithText (text));
    auto other = juce::JSON::parse (text);
    if (auto* meta = other["metadata"].getDynamicObject())
    {
        meta->removeProperty ("input_level_dbu");
        meta->setProperty ("gear_type", "amp_cab");
    }
    CHECK (folder.getChildFile ("2 Stack.nam").replaceWithText (juce::JSON::toString (other)));
    CHECK (folder.getChildFile ("3 broken.nam").replaceWithText ("{}"));

    auto* window = dynamic_cast<juce::FileDragAndDropTarget*> (w.editor->getChildComponent (0));
    CHECK (window != nullptr);
    if (window == nullptr)
        return;
    const auto path = [&] (const char* name) { return folder.getChildFile (name).getFullPathName(); };
    CHECK (window->isInterestedInFileDrag ({ path ("2 Stack.nam") }) && ! window->isInterestedInFileDrag ({ "song.wav" }));
    s.setAmp (0);
    w.editor->showSection (3);
    window->filesDropped ({ path ("3 broken.nam") }, 5, 5); // refused: nothing changes
    CHECK (s.amp() == 0 && s.capture().stored.isEmpty());
    window->filesDropped ({ path ("1 Old Tube Head.nam") }, 5, 5);
    CHECK (s.amp() == Chain::kCapture);
    w.frames (3);
    display = find (*w.editor, "Capture display");
    CHECK (display != nullptr);
    if (display == nullptr)
        return;
    CHECK (says ("1 Old Tube Head") && says ("48 kHz") && ! says ("No input level") && ! says ("Cabinet"));
    w.save ("capture_loaded");

    CHECK (press (*w.editor, "Next Capture"));
    CHECK (says ("2 Stack") && says ("No input level") && says ("Cabinet already in capture"));
    w.save ("capture_hints");
    s.set (Pid::cabOn, 0.0f);
    CHECK (! says ("Cabinet already in capture"));
    CHECK (press (*w.editor, "Next Capture")); // passes over the broken one
    CHECK (says ("1 Old Tube Head"));
    CHECK (press (*w.editor, "Previous Capture") && says ("2 Stack"));

    // a project whose file is gone
    juce::MemoryBlock project;
    app.processor.getStateInformation (project);
    CHECK (Session::captureFolder().deleteRecursively());
    app.processor.setStateInformation (project.getData(), (int) project.getSize());
    CHECK (says ("2 Stack") && says ("NAM file not found"));
    w.save ("capture_missing");
    CHECK (press (*w.editor, "Remove Capture") && says ("Load a .nam file"));

    const AmpCapture::Info info;
    CHECK (ui::CaptureText ({ "A", "a.nam", {}, {} }, info, true, 0.6f).warning == "Heavy model");
    CHECK (ui::CaptureText ({ "A", "a.nam", {}, {} }, info, true, 0.2f).warning.isEmpty());
}

TEST (panels)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    w.frames (2);
    const std::pair<const char*, const char*> list[] { { "Tuner", "panel_tuner" }, { "MIDI", "panel_midi" }, { "Settings", "panel_settings" },
                                                       { "History", "panel_history" }, { "About", "panel_about" }, { "Save As", "panel_save" } };
    app.session.set (Pid::a300Gain, 6.0f);
    app.session.set (Pid::compOn, 1.0f);
    for (auto& [button, file] : list)
    {
        CHECK_MSG (press (*w.editor, button), file);
        w.frames (3);
        w.save (file);
        CHECK_MSG (press (*w.editor, "Close"), file);
        CHECK_MSG (find (*w.editor, "Close") == nullptr, file);
    }
    CHECK (app.session.loadPreset (app.session.presets().front().id).isEmpty());
    w.frames (12);
    CHECK (press (*w.editor, "Preset: Warm Clean"));
    w.save ("panel_presets");
}

TEST (preset_list_follows_the_folder)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    CHECK (app.session.loadPreset (app.session.presets().front().id).isEmpty());
    w.frames (2);

    juce::File opened;
    ui::Context context { app.session, *w.editor->art };
    context.openFolder = [&] (const juce::File& f) { opened = f; return true; };
    CHECK (Session::presetFolder().getChildFile ("CLAUDE.md").existsAsFile()); // the first window has made the folder
    CHECK (Session::presetFolder().deleteRecursively());
    ui::openPresetFolder (context);
    CHECK (opened == Session::presetFolder() && opened.isDirectory());

    const auto put = [] (const char* name) { Session::presetFolder().getChildFile (juce::String (name) + ".nyzyna").replaceWithText (juce::String (R"({"format":1,"name":")") + name + R"(","params":{}})"); };
    put ("Before");
    CHECK (press (*w.editor, "Preset: Warm Clean"));
    auto* panel = find (*w.editor, "Presets");
    auto* list = panel != nullptr ? dynamic_cast<juce::ListBox*> (find (*panel, "Presets")) : nullptr;
    CHECK (list != nullptr);
    if (list == nullptr)
        return;
    CHECK (list->getListBoxModel()->getNumRows() == 9);
    put ("While open");
    App::pump (1300);
    CHECK (list->getListBoxModel()->getNumRows() == 10);
}

TEST (tuner_shows_the_strings_of_the_tuning)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    CHECK (press (*w.editor, "Tuner"));
    auto* list = dynamic_cast<ui::Chooser*> (find (*w.editor, "Tuning"));
    CHECK (list != nullptr);
    if (list == nullptr)
        return;
    {
        const auto at = [&] (const char* name) { auto* c = find (*w.editor, name); return c != nullptr ? c->getBounds() : juce::Rectangle<int>(); };
        const auto minus = at ("Lower reference pitch"), plus = at ("Higher reference pitch"), units = at ("Hertz"), live = at ("Live tuner");
        const int middle = list->getParentComponent()->getWidth() / 2;
        CHECK (list->getBounds().getCentreX() == middle && minus.getUnion (plus).getCentreX() == middle);
        CHECK (minus.getCentreY() == units.getCentreY() && std::abs (live.getCentreY() - units.getCentreY()) <= 1);
    }
    CHECK (list->getSelected() == 0 && list->secondColumn == 14 && list->headings.size() == 4);
    for (int i = 0; i < (int) Tuner::kTunings.size(); ++i)
    {
        list->onChange (i);
        CHECK_MSG (app.session.tuning == i, i);
        const juce::String name = juce::CharPointer_UTF8 (Tuner::kTunings[(size_t) i].name);
        if (i == 0 || i == 6 || i == 17 || i == 21 || i == 26)
        {
            list->setSelected (i);
            // the lowest string, 12 cents flat
            const int note = i == 26 ? 30 : Tuner::kTunings[(size_t) i].strings[0];
            const auto x = sig::sine (440.0 * std::pow (2.0, (note - 69 - 0.12) / 12.0), 0.2, 0.6, 48000.0);
            app.session.chain.tuner.prepare (48000.0);
            app.session.chain.tuner.analyse();
            app.session.chain.tuner.push (x.data(), (int) x.size());
            w.frames (2);
            w.save (("tuner_" + juce::String (i)).toRawUTF8());
        }
    }
    CHECK (press (*w.editor, "Close") && press (*w.editor, "Tuner"));
    CHECK (dynamic_cast<ui::Chooser*> (find (*w.editor, "Tuning"))->getSelected() == 26);
}

TEST (window_sizes)
{
    App app;
    Window w (app);
    const int widths[] { 840, 1020, 1200, 1500, 1800 }, heights[] { 560, 680, 800, 1000, 1200 };
    for (int i = 0; i < 5; ++i)
    {
        w.editor->setWindowSize (i);
        w.frames (2);
        CHECK (w.editor->getWidth() == widths[i] && w.editor->getHeight() == heights[i]);
        CHECK (app.session.windowScale == ui::kSizes[(size_t) i]);
        w.save ("size_" + juce::String (i));
    }
}

TEST (any_window_size)
{
    App app;
    Window w (app);
    const auto shown = [&] { App::pump (30); return dynamic_cast<juce::Button*> (find (*w.editor, "Window size"))->getButtonText(); };
    const std::tuple<float, int, int, const char*> list[] { { 0.30f, 360, 240, "30 %" }, { 0.55f, 660, 440, "55 %" }, { 1.0f, 1200, 800, "100 %" }, { 1.37f, 1644, 1096, "137 %" },
                                                            { 1.8f, 2160, 1440, "180 %" }, { 2.5f, 3000, 2000, "250 %" }, { 1.0044f, 1200, 800, "100 %" }, { 0.01f, 360, 240, "30 %" } };
    for (auto& [scale, width, height, text] : list)
    {
        w.editor->setScale (scale);
        CHECK_MSG (w.editor->getWidth() == width && w.editor->getHeight() == height, scale << ": " << w.editor->getWidth() << " x " << w.editor->getHeight());
        CHECK_MSG (shown() == text, scale << ": " << shown());
        CHECK_NEAR (app.session.windowScale.load(), w.editor->getWidth() / 1200.0, 1e-6);
    }
    for (int percent : { 45, 62, 137, 210 })
    {
        w.editor->setScale ((float) percent / 100.0f);
        w.frames (2);
        w.save ("scale_" + juce::String (percent));
    }
    for (int k = 120; k <= 1000; ++k) // no size leaves a gap beside the picture
    {
        w.editor->setScale ((float) k / 400.0f, false); // on the way
        CHECK_MSG (w.editor->getWidth() == 3 * k && w.editor->getHeight() == 2 * k, k);
    }
    for (int percent = 30; percent <= 250; ++percent) // whole pixels on screens of 125, 150 and 175 % too
    {
        w.editor->setScale ((float) percent / 100.0f);
        CHECK_MSG (w.editor->getWidth() == 12 * percent && w.editor->getHeight() == 8 * percent, percent);
    }
}

TEST (window_size_is_kept)
{
    App app;
    auto& file = app.session.settings->file;
    {
        Window w (app);
        w.editor->setScale (0.62f);
    }
    CHECK_NEAR (file.getDoubleValue ("windowScale"), 0.62, 1e-6);
    app.session.windowScale = 0.0f; // another project that has never been open
    CHECK (Window (app).editor->getWidth() == 744);

    file.removeValue ("windowScale"); // the settings of 1.4.1 know a number of the list
    file.setValue ("windowSize", 1);
    app.session.windowScale = 0.0f;
    CHECK (Window (app).editor->getWidth() == 1020);

    app.session.windowScale = 9.0f; // the project comes from a much bigger screen
    {
        Window w (app);
        const auto screen = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds;
        CHECK_MSG (w.editor->getWidth() <= screen.getWidth() && w.editor->getHeight() <= screen.getHeight(), w.editor->getWidth());
        CHECK (w.editor->getWidth() > screen.getWidth() * 3 / 4 || w.editor->getHeight() > screen.getHeight() * 3 / 4);
    }
}

TEST (pictures_stay_while_the_window_grows)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    w.save ("grow_before");
    const auto picture = [&] { return w.editor->createComponentSnapshot (w.editor->getLocalBounds(), true, 1.0f); };
    const auto perPixel = [] (const juce::Image& a, const juce::Image& b) { return (double) difference (a, b) / (a.getWidth() * a.getHeight()); };
    for (const float scale : { 1.17f, 0.83f })
    {
        w.editor->art->hold (true); // the corner is in the hand
        w.editor->setScale (scale);
        const auto during = picture();
        w.editor->art->finish();
        CHECK_MSG (perPixel (during, picture()) < 0.5, "nothing is made while it moves");
        w.editor->art->hold (false);
        picture();
        w.editor->art->finish();
        const auto after = picture();
        juce::Image empty (juce::Image::ARGB, after.getWidth(), after.getHeight(), true);
        empty.clear (empty.getBounds(), ui::colour::ground);
        const double change = perPixel (during, after), all = perPixel (empty, after);
        INFO ("at " << scale << ": " << change << " while it moves, " << all << " without pictures");
        CHECK_MSG (change > 0.0 && change < 0.15 * all, "the pictures are there, only less sharp");
    }
}

TEST (tubes_of_a_running_amp_are_lit_at_once)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    w.save ("tubes_first");
    const auto light = [&] // of the tubes, 0..255
    {
        const auto image = w.editor->createComponentSnapshot ({ 110, 250, 980, 220 }, true, 1.0f);
        double sum = 0.0;
        for (int y = 0; y < image.getHeight(); ++y)
            for (int x = 0; x < image.getWidth(); ++x)
                sum += image.getPixelAt (x, y).getRed();
        return sum / (image.getWidth() * image.getHeight());
    };
    const auto comeBack = [&] { w.editor->showSection (0); w.frames (3); w.editor->showSection (1); };

    w.frames (200);
    const double hot = light();
    comeBack();
    const double back = light(); // the very first picture
    w.frames (20);
    const double later = light();

    app.session.set (Pid::a300Power, 0.0f);
    w.frames (200);
    const double cold = light();
    comeBack();
    const double stillCold = light();
    app.session.set (Pid::a300Power, 1.0f); // the switch itself still heats them slowly
    w.frames (5);
    const double heating = light();
    w.frames (200);
    const double hotAgain = light();
    INFO ("on " << hot << ", back " << back << ", later " << later << "; off " << cold << ", back " << stillCold << "; switched on " << heating << ", at the end " << hotAgain);

    const double all = hot - cold;
    CHECK_MSG (all > 3.0, "the light can be measured");
    CHECK_MSG (std::abs (back - hot) < 0.03 * all, "lit at once");
    CHECK_MSG (std::abs (later - hot) < 0.03 * all, "and it stays so");
    CHECK_MSG (std::abs (stillCold - cold) < 0.03 * all, "an amp that is off stays dark");
    CHECK_MSG (heating - cold < 0.5 * all, "slowly after the switch");
    CHECK_MSG (std::abs (hotAgain - hot) < 0.03 * all, "as bright as before");
}

TEST (equaliser_line_meets_every_fader)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    w.editor->showSection (3);
    const float setting[] { 12.0f, -11.1f, 12.0f, -11.7f, 12.0f, -10.8f, 7.0f, -4.0f, 9.0f }; // the first six from a screenshot of a player
    for (int i = 0; i < 9; ++i)
        app.session.set (Pid::eq9b1 + i, setting[i]);
    juce::Image before;
    for (const auto& [hpf, lpf] : { std::pair { 20.0f, 20000.0f }, { 34.0f, 20000.0f }, { 120.0f, 3000.0f } })
    {
        app.session.set (Pid::eqHpf, hpf);
        app.session.set (Pid::eqLpf, lpf);
        w.frames (3);
        w.save ("eq_cuts_" + juce::String (juce::roundToInt (hpf)));
        std::vector<juce::Component*> caps; // they hide the line
        std::function<void (juce::Component&)> look = [&] (juce::Component& c)
        {
            if (auto* k = dynamic_cast<ui::Control*> (&c); k != nullptr && k->pid() >= Pid::eq9b1 && k->pid() < Pid::eq9b1 + 9)
                caps.push_back (&c);
            for (auto* child : c.getChildren())
                look (*child);
        };
        look (*w.editor);
        CHECK (caps.size() == 9);
        for (auto* c : caps)
            c->setVisible (false);
        const auto image = w.editor->createComponentSnapshot (w.editor->getLocalBounds(), true, 1.0f);
        for (auto* c : caps)
            c->setVisible (true);
        for (int i = 0; i < 9; ++i)
        {
            const int x = 172 + 107 * i;
            double sum = 0.0, weight = 0.0;
            int others = 0; // light pixels without the colour of the lamp
            for (int y = ui::kStageTop + 70; y < ui::kStageTop + 420; ++y)
            {
                const auto p = image.getPixelAt (x, y);
                if (const int colour = p.getRed() - p.getBlue(); colour > 30) // the line may be dark, the area under it has less than 20
                {
                    sum += colour * (y + 0.5);
                    weight += colour;
                }
                else if (p.getGreen() > 90)
                    ++others;
            }
            CHECK_MSG (others == 0, "HPF " << hpf << ", band " << i + 1 << ": there is a second line");
            const double there = weight > 0.0 ? sum / weight - ui::kStageTop : 0.0, fader = 246.0 - 128.0 * setting[i] / 12.0;
            CHECK_MSG (std::abs (there - fader) < 2.0, "HPF " << hpf << ", band " << i + 1 << ": line at " << there << ", fader at " << fader);
        }
        if (before.isValid())
            CHECK_MSG (difference (before, image) > 20000, "the cuts are still to be seen");
        before = image;
    }
}

TEST (every_control_has_a_name)
{
    App app;
    Window w (app);
    std::function<void (juce::Component&)> check = [&] (juce::Component& c)
    {
        for (auto* k : c.getChildren())
        {
            if (! k->isVisible())
                continue;
            if (k->getWantsKeyboardFocus() && dynamic_cast<ui::Editor*> (k) == nullptr)
            {
                auto* b = dynamic_cast<juce::Button*> (k);
                const bool named = k->getTitle().isNotEmpty() || (b != nullptr && b->getButtonText().isNotEmpty());
                if (! named)
                    CHECK_MSG (false, typeid (*k).name() << " in " << typeid (c).name() << " at " << k->getBounds().toString());
                CHECK_MSG (k->getWidth() >= 24 && k->getHeight() >= 24, k->getTitle() << " " << k->getBounds().toString());
            }
            check (*k);
        }
    };
    for (int amp = 0; amp < Chain::kAmps; ++amp)
        for (int i = 0; i < 5; ++i)
        {
            app.session.setAmp (amp);
            w.editor->showSection (i);
            w.frames (2);
            check (*w.editor);
        }
}

namespace
{
    /** Sound cards of a computer that has none. */
    struct NoCards final : public juce::AudioIODeviceType
    {
        NoCards() : AudioIODeviceType ("Test") {}
        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool) const override { return {}; }
        int getDefaultDeviceIndex (bool) const override { return -1; }
        int getIndexOfDevice (juce::AudioIODevice*, bool) const override { return -1; }
        bool hasSeparateInputsAndOutputs() const override { return false; }
        juce::AudioIODevice* createDevice (const juce::String&, const juce::String&) override { return nullptr; }
    };

    double driveIn (const char* file) { return juce::JSON::parse (Session::presetFolder().getChildFile (file).loadFileAsString())["params"]["overdrive.drive"]; }
}

TEST (save_writes_the_preset_that_is_open)
{
    App app;
    Window w (app);
    auto& s = app.session;
    s.set (Pid::odDrive, 11.0f);
    CHECK (s.savePreset ("My Rock", {}).isEmpty());
    const auto file = Settings::folder().getChildFile ("from a friend.nyzyna"); // the same name inside
    CHECK (s.exportPreset (file).isEmpty() && s.importPreset (file).isEmpty());
    s.set (Pid::odDrive, 88.0f);
    CHECK (press (*w.editor, "Save"));
    CHECK_NEAR (driveIn ("My Rock.nyzyna"), 11.0, 1e-4);
    CHECK_NEAR (driveIn ("from a friend.nyzyna"), 88.0, 1e-4);
    CHECK (s.presets().size() == 10 && ! s.presetModified());
}

TEST (save_as_asks_before_it_replaces)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    auto& s = app.session;
    s.set (Pid::odDrive, 11.0f);
    CHECK (s.savePreset ("Rock #1", {}).isEmpty());
    s.set (Pid::odDrive, 88.0f);
    CHECK (press (*w.editor, "Save As"));
    auto* panel = find (*w.editor, "Save Preset");
    CHECK (panel != nullptr);
    if (panel == nullptr)
        return;
    auto* name = dynamic_cast<juce::TextEditor*> (find (*panel, "Name"));
    name->setText ("rock 1"); // another spelling of the same file
    CHECK (press (*panel, "Save"));
    CHECK_NEAR (driveIn ("Rock 1.nyzyna"), 11.0, 1e-4);
    CHECK (find (*panel, "Replace") != nullptr);
    w.frames (3);
    w.save ("panel_save_replace");
    name->setText ("rock 2"); // a free name needs no question
    App::pump (30);
    CHECK (find (*panel, "Replace") == nullptr && find (*panel, "Save") != nullptr);
    name->setText ("rock 1");
    App::pump (30);
    CHECK (press (*panel, "Save") && press (*panel, "Replace"));
    CHECK_NEAR (driveIn ("Rock 1.nyzyna"), 88.0, 1e-4);
    CHECK (s.presets().size() == 9 && s.currentPreset() != nullptr && s.currentPreset()->name == "rock 1");
    CHECK (find (*w.editor, "Save Preset") == nullptr);
}

TEST (audio_problem_opens_the_settings)
{
    App app;
    AudioHost host (app.processor);
    host.addType (std::make_unique<NoCards>());
    app.session.audio = &host;
    struct Silent final : Updater::Source
    {
        explicit Silent (int& n) : asked (n) {}
        bool read (const juce::String&, juce::int64, juce::MemoryBlock&, const std::function<bool (juce::int64)>&) override { ++asked; return false; }
        void cancel() override {}
        int& asked;
    };
    int asked = 0;
    Updater updater ("1.0.0", Settings::folder().getChildFile ("Nyzyna.exe"), std::make_unique<Silent> (asked));
    app.session.updater = &updater;
    {
        Window w (app);
        w.editor->setWindowSize (2);
        const auto open = [&] { App::pump (50); return find (*w.editor, "Audio Settings") != nullptr; };
        CHECK (! open());
        host.open ({ "Test", "No Such Device" });
        CHECK (open());
        w.frames (3);
        w.save ("panel_audio_problem");
        CHECK (press (*w.editor, "Close"));
        host.open ({ "Test", "No Such Device" }); // the user knows this one already
        CHECK (! open());
        host.open ({ "Test", "Another Device" });
        CHECK (open());
        host.open ({ "Test", "A Third Device" }); // the panel shows it, it must not close
        CHECK (open());
    }
    {
        Window w (app); // at the start of the program the problem is there before the window
        App::pump (50);
        CHECK (find (*w.editor, "Audio Settings") != nullptr);
    }
    CHECK (asked == 1); // two windows, one question
    app.session.audio = nullptr;
    app.session.updater = nullptr;
}

TEST (doubler_is_off_in_stereo)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    app.session.set (Pid::doublerOn, 1.0f);
    w.frames (2);
    CHECK (find (*w.editor, "Doubler")->isEnabled() && find (*w.editor, "Doubler Spread")->isEnabled());
    app.session.set (Pid::inputStereo, 1.0f);
    w.frames (2);
    CHECK (! find (*w.editor, "Doubler")->isEnabled() && ! find (*w.editor, "Doubler Spread")->isEnabled());
    w.save ("header_stereo");
    app.session.set (Pid::inputStereo, 0.0f);
    w.frames (2);
    CHECK (find (*w.editor, "Doubler")->isEnabled());
}

// A picture of the whole window is drawn anew and hides a missing repaint(), so the knob keeps its own picture here.
TEST (a_control_that_goes_off_is_drawn_again)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    for (const auto [on, name] : { std::pair { Pid::doublerOn, "Doubler Spread" }, { Pid::gateOn, "Gate Threshold" } })
    {
        app.session.set (on, 1.0f);
        w.frames (2);
        auto* knob = find (*w.editor, name);
        CHECK_MSG (knob != nullptr, name);
        if (knob == nullptr)
            continue;
        const auto picture = [&] { return knob->getParentComponent()->createComponentSnapshot (knob->getBounds()); };
        knob->setBufferedToImage (true);
        const auto lit = picture();
        app.session.set (on, 0.0f);
        w.frames (2);
        CHECK (! knob->isEnabled());
        const auto kept = picture();
        knob->setBufferedToImage (false);
        knob->setBufferedToImage (true); // forgets the picture
        const auto fresh = picture();
        CHECK_MSG (difference (lit, fresh) > 1000, name << " off looks different");
        CHECK_MSG (difference (kept, fresh) == 0, name << " shows its old look");
    }
}

// The lock mark and the ring of the keyboard focus lie around a control and must fit into it.
TEST (marks_are_not_cut_off)
{
    App app;
    Window w (app);
    for (int pid = 0; pid < Pid::count; ++pid)
        app.session.setLocked (pid, true);
    juce::StringArray cut;
    std::function<void (juce::Component&)> check = [&] (juce::Component& c)
    {
        for (auto* k : c.getChildren())
        {
            if (! k->isVisible())
                continue;
            const bool pill = dynamic_cast<ui::PillSwitch*> (k) != nullptr || dynamic_cast<ui::Toggle*> (k) != nullptr;
            if (pill)
            {
                constexpr int kEdge = 20;
                juce::Image image (juce::Image::ARGB, k->getWidth() + 2 * kEdge, k->getHeight() + 2 * kEdge, true);
                {
                    juce::Graphics g (image);
                    g.setOrigin (kEdge, kEdge);
                    k->paint (g);
                    ui::drawFocusRing (g, ui::pillOf (k->getLocalBounds().toFloat()));
                }
                const auto inside = k->getLocalBounds().translated (kEdge, kEdge);
                int lost = 0;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        lost += ! inside.contains (x, y) && image.getPixelAt (x, y).getAlpha() > 8;
                if (lost > 0)
                    cut.addIfNotAlreadyThere ((k->getTitle().isNotEmpty() ? k->getTitle() : k->getName()) + " " + k->getBounds().toString() + ": " + juce::String (lost));
            }
            check (*k);
        }
    };
    for (int amp = 0; amp < Chain::kAmps; ++amp)
        for (int i = 0; i < 5; ++i)
        {
            app.session.setAmp (amp);
            w.editor->showSection (i);
            w.frames (2);
            check (*w.editor);
        }
    for (const char* panel : { "Tuner", "Settings" })
    {
        CHECK (press (*w.editor, panel));
        check (*w.editor);
    }
    CHECK_MSG (cut.isEmpty(), cut.joinIntoString ("; "));
}

TEST (mute_from_the_foot_is_visible)
{
    App app;
    Window w (app);
    w.editor->setWindowSize (2);
    app.session.setMidiRules ({ { 0, Session::MidiRule::controller, 20, "action.tuner", Session::MidiRule::press } });
    const auto step = [&]
    {
        juce::MidiBuffer b;
        b.addEvent (juce::MidiMessage::controllerEvent (1, 20, 127), 0);
        b.addEvent (juce::MidiMessage::controllerEvent (1, 20, 0), 1);
        app.play (0.01, b);
        App::pump (100);
        w.frames (2);
    };
    const auto lit = [&] (const char* name) { return dynamic_cast<juce::Button*> (find (*w.editor, name))->getToggleState(); };
    step();
    CHECK (app.session.tunerMute && lit ("Tuner"));
    w.save ("bar_muted");
    CHECK (press (*w.editor, "Tuner"));
    CHECK (lit ("Mute"));
    step();
    CHECK (! app.session.tunerMute && ! lit ("Mute"));
    step();
    CHECK (app.session.tunerMute && press (*w.editor, "Close"));
    w.frames (2);
    CHECK (! app.session.tunerMute && ! lit ("Tuner"));
}

TEST (tags_ignore_case)
{
    App app;
    Window w (app);
    CHECK (app.session.savePreset ("Mine", { "Rock" }).isEmpty());
    w.frames (12);
    CHECK (press (*w.editor, "Preset: Mine"));
    auto* panel = find (*w.editor, "Presets");
    CHECK (panel != nullptr && press (*panel, "rock"));
    auto* list = panel != nullptr ? dynamic_cast<juce::ListBox*> (find (*panel, "Presets")) : nullptr;
    CHECK (list != nullptr && list->getListBoxModel()->getNumRows() == 2); // Growling Rock and Mine
}
