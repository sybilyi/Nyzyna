// Mouse and keyboard as Windows delivers them, on a window outside the visible screen.
#include "App.h"
#include <set>

using namespace nyz;

namespace
{
    struct Hand
    {
        /** Windows gives a click to the topmost window, so every test that may run at the same time has a place of its own. */
        Hand (App& a, int place) : editor (static_cast<ui::Editor*> (a.processor.createEditorAndMakeActive()))
        {
            editor->setWindowSize (2);
            editor->setTopLeftPosition (-6000, -1500 - 1500 * place);
            editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
            editor->setVisible (true);
            frames (*editor, 5);
        }
        ~Hand() { App::pump (30); editor = nullptr; App::pump (30); }

        /** Position in design units of the 1200 x 800 window. */
        void send (float x, float y, juce::ModifierKeys mods)
        {
            const juce::Point<float> p { x * (float) editor->getWidth() / 1200.0f, y * (float) editor->getHeight() / 800.0f };
            editor->getPeer()->handleMouseEvent (juce::MouseInputSource::mouse, p, mods, 0.5f, 0.0f, time += 20);
            App::pump (4);
        }
        void click (float x, float y)
        {
            time += 1000; // never a double click by accident
            send (x, y, {});
            send (x, y, juce::ModifierKeys::leftButtonModifier);
            send (x, y, {});
            frames (*editor, 3);
        }
        void drag (float x, float y, float dy, int extra = 0)
        {
            time += 1000;
            send (x, y, extra);
            for (int i = 0; i <= 10; ++i)
                send (x, y + dy * (float) i / 10.0f, juce::ModifierKeys::leftButtonModifier | extra);
            send (x, y + dy, extra);
            frames (*editor, 3);
        }
        void wheel (float x, float y, float delta)
        {
            juce::MouseWheelDetails w;
            w.deltaX = 0.0f; w.deltaY = delta; w.isReversed = false; w.isSmooth = false; w.isInertial = false;
            const juce::Point<float> p { x * (float) editor->getWidth() / 1200.0f, y * (float) editor->getHeight() / 800.0f };
            time += 1000;
            send (x, y, {});
            editor->getPeer()->handleMouseWheel (juce::MouseInputSource::mouse, p, time += 20, w);
            frames (*editor, 3);
        }

        std::unique_ptr<ui::Editor> editor;
        juce::int64 time = juce::Time::currentTimeMillis();
    };
}

TEST (mouse_on_the_amp)
{
    App app;
    Hand hand (app, 0);
    auto& s = app.session;
    for (const int size : { 2, 0, 4 }) // positions must fit in every window size
    {
        hand.editor->setWindowSize (size);
        hand.editor->showSection (1);
        frames (*hand.editor, 3);
        s.set (Pid::a300Gain, 4.0f);
        const auto steps = s.history().size();
        hand.drag (430.0f, 540.0f, -40.0f); // Gain, upwards
        CHECK_MSG (s.get (Pid::a300Gain) > 4.5f, size << ": " << s.get (Pid::a300Gain));
        CHECK (s.history().size() == steps + 1);
        const float after = s.get (Pid::a300Gain);
        hand.wheel (430.0f, 540.0f, -0.3f);
        CHECK_MSG (s.get (Pid::a300Gain) < after, size);
        hand.click (1024.0f, 540.0f); // Power
        CHECK_MSG (! s.on (Pid::a300Power), size);
        hand.click (1024.0f, 540.0f);
        CHECK_MSG (s.on (Pid::a300Power), size);
        const float tiles[] { 487.0f, 562.0f, 637.0f, 712.0f };
        for (const int amp : { 1, 3, 2, 0 })
        {
            hand.click (tiles[amp], 712.0f);
            CHECK_MSG (s.amp() == amp, size << ": " << amp);
        }
        hand.wheel (tiles[2], 712.0f, 0.3f);
        CHECK_MSG (s.amp() == 1, size);
        hand.wheel (tiles[2], 712.0f, -0.3f);
        CHECK_MSG (s.amp() == 0, size);
    }
}

// The toggles of Nyzyna Drive: every click moves the lever, a click on a text sets what it says, and the lever can be pulled.
TEST (toggles_are_easy_to_switch)
{
    App app;
    Hand hand (app, 8);
    auto& s = app.session;
    s.setAmp (1);
    for (const int size : { 2, 0, 4 })
    {
        hand.editor->setWindowSize (size);
        hand.editor->showSection (1);
        frames (*hand.editor, 3);

        struct Toggle { int pid; float x, y; };
        for (const auto& t : { Toggle { Pid::drvAttack, 786.0f, 296.0f }, { Pid::drvGrunt, 888.0f, 296.0f }, { Pid::drvLoMidsFreq, 786.0f, 454.0f }, { Pid::drvHiMidsFreq, 888.0f, 454.0f } })
        {
            if (size != 2 && t.pid != Pid::drvAttack)
                continue;
            const auto where = [&] { return std::string (kParams[(size_t) t.pid].id) + ", size " + std::to_string (size); };
            // Anywhere on the metal and close to it: three clicks at one spot go through all three positions.
            for (const auto& [dx, dy] : std::initializer_list<std::pair<float, float>> { { -21.0f, -24.0f }, { 14.0f, -24.0f }, { 0.0f, -12.0f }, { 0.0f, 3.0f }, { -21.0f, 24.0f }, { 14.0f, 24.0f } })
            {
                std::set<int> seen;
                for (int i = 0; i < 3; ++i)
                {
                    hand.click (t.x + dx, t.y + dy);
                    seen.insert (s.index (t.pid));
                }
                CHECK_MSG (seen.size() == 3, where() << ", at " << dx << " " << dy << ": " << seen.size() << " positions");
            }
            for (const int wanted : { 2, 0, 1, 0, 2, 1 }) // the texts, top one = 2
            {
                hand.click (t.x + 32.0f, t.y + 13.0f - 15.0f * (float) wanted);
                CHECK_MSG (s.index (t.pid) == wanted, where() << ", text " << wanted << ": " << s.index (t.pid));
            }
            const int old = s.index (t.pid);
            hand.click (t.x, t.y + 45.0f); // its name
            CHECK_MSG (s.index (t.pid) != old, where() << ", name");

            s.set (t.pid, 0.0f);
            hand.drag (t.x, t.y, -12.0f);
            CHECK_MSG (s.index (t.pid) == 1, where() << ", pulled up a little: " << s.index (t.pid));
            hand.drag (t.x, t.y, 60.0f);
            CHECK_MSG (s.index (t.pid) == 0, where() << ", pulled down: " << s.index (t.pid));
            hand.drag (t.x, t.y, -60.0f); // ends far away from the toggle
            CHECK_MSG (s.index (t.pid) == 2, where() << ", pulled up: " << s.index (t.pid));
            for (const int before : { 0, 1, 0 })
            {
                s.undo();
                CHECK_MSG (s.index (t.pid) == before, where() << ", one pull is one step to undo, " << before << ": " << s.index (t.pid));
            }
        }

        constexpr float x = 740.0f, y = 574.0f; // Character
        for (const float dy : { -24.0f, 0.0f, 24.0f })
            for (int i = 0; i < 2; ++i)
            {
                const bool old = s.on (Pid::drvCharacter);
                hand.click (x, y + dy);
                CHECK_MSG (s.on (Pid::drvCharacter) != old, size << ", Character at " << dy);
            }
        for (const bool modern : { false, false, true, true })
        {
            hand.click (x + 40.0f, modern ? y - 14.5f : y + 10.5f);
            CHECK_MSG (s.on (Pid::drvCharacter) == modern, size << ", Character, text " << modern);
        }
        hand.drag (x, y, 30.0f);
        CHECK_MSG (! s.on (Pid::drvCharacter), size);
        hand.drag (x, y, -30.0f);
        CHECK_MSG (s.on (Pid::drvCharacter), size);
        hand.time += 1000;
        hand.send (x, y, juce::ModifierKeys::leftButtonModifier); // a flick so fast that only its end is reported
        hand.send (x, y + 30.0f, {});
        CHECK_MSG (! s.on (Pid::drvCharacter), size);
    }
}

// The larger area of a toggle must not take clicks that are meant for a neighbour.
TEST (areas_of_controls_do_not_overlap)
{
    App app;
    Hand hand (app, 9);
    int toggles = 0;
    std::function<void (juce::Component&)> check = [&] (juce::Component& c)
    {
        for (auto* k : c.getChildren())
            if (k->isVisible())
                check (*k);
        if (dynamic_cast<ui::DeviceView*> (&c) == nullptr)
            return;
        for (auto* a : c.getChildren())
        {
            if (dynamic_cast<ui::SpriteSwitch*> (a) == nullptr || ! a->isVisible())
                continue;
            ++toggles;
            for (auto* b : c.getChildren())
            {
                if (a == b || ! b->isVisible())
                    continue;
                int both = 0;
                const auto shared = a->getBounds().getIntersection (b->getBounds());
                for (int y = shared.getY(); y < shared.getBottom(); ++y)
                    for (int x = shared.getX(); x < shared.getRight(); ++x)
                        both += a->hitTest (x - a->getX(), y - a->getY()) && b->hitTest (x - b->getX(), y - b->getY());
                CHECK_MSG (both == 0, a->getTitle() << " and " << b->getTitle() << ": " << both);
            }
        }
    };
    for (int amp = 0; amp < Chain::kAmps; ++amp)
        for (int i = 0; i < 5; ++i)
        {
            app.session.setAmp (amp);
            hand.editor->showSection (i);
            frames (*hand.editor, 2);
            check (*hand.editor);
        }
    CHECK_MSG (toggles > 20, toggles);
}

TEST (mouse_on_the_pedals)
{
    App app;
    Hand hand (app, 1);
    auto& s = app.session;
    hand.click (472.0f, 26.0f); // first section
    hand.click (100.0f, 546.0f); // foot switch of the Compressor
    CHECK (s.on (Pid::compOn));
    hand.drag (64.0f, 346.0f, -30.0f);
    CHECK_MSG (s.get (Pid::compComp) > 45.0f, s.get (Pid::compComp));
    const float step1 = s.get (Pid::dwahStep1);
    hand.drag (416.0f, 402.0f, -20.0f); // first fader of the Digital Wah
    CHECK_MSG (s.get (Pid::dwahStep1) > step1 + 10.0f, s.get (Pid::dwahStep1));
    hand.click (164.0f, 314.0f); // where a pedal of version 1.1.0 had its minus
    frames (*hand.editor, 3);
    for (const char* pedal : { "Compressor", "Auto Wah", "Digital Wah", "Octaver", "Overdrive", "Fuzz" })
        CHECK_MSG (find (*hand.editor, (juce::String ("Remove ") + pedal).toRawUTF8()) == nullptr, pedal);
    CHECK (s.on (Pid::compOn));
}

TEST (mouse_on_the_header_and_panels)
{
    App app;
    Hand hand (app, 2);
    auto& s = app.session;
    hand.drag (84.0f, 117.0f, -40.0f); // Input
    CHECK_MSG (s.get (Pid::inGain) > 1.0f, s.get (Pid::inGain));
    hand.click (36.0f, 28.0f); // undo
    CHECK_NEAR (s.get (Pid::inGain), 0.0, 1e-4);
    hand.click (240.0f, 76.0f);
    CHECK (s.on (Pid::gateOn));
    hand.click (455.0f, 104.0f); // the text "Stereo"
    CHECK (s.on (Pid::inputStereo));
    hand.click (455.0f, 104.0f);
    CHECK (s.on (Pid::inputStereo));
    hand.click (417.0f, 104.0f); // the switch itself
    CHECK (! s.on (Pid::inputStereo));
    hand.click (578.0f, 76.0f); // next preset
    CHECK (s.currentPreset() != nullptr);
    hand.click (375.0f, 780.0f);
    CHECK (s.testBass);
    hand.click (50.0f, 780.0f);
    CHECK (find (*hand.editor, "Close") != nullptr);
    hand.editor->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
    frames (*hand.editor, 3);
    CHECK (find (*hand.editor, "Close") == nullptr);
}

namespace
{
    /** Gestures as the host sees them. */
    struct Gestures final : public juce::AudioProcessorListener
    {
        explicit Gestures (App& a) : app (a) { app.processor.juce::AudioProcessor::addListener (this); }
        ~Gestures() override { app.processor.juce::AudioProcessor::removeListener (this); }
        void audioProcessorParameterChanged (juce::AudioProcessor*, int pid, float) override { outside += open.count (pid) == 0 ? 1 : 0; }
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int pid) override { ++begun; open.insert (pid); }
        void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int pid) override { open.erase (pid); }
        App& app;
        std::set<int> open;
        int begun = 0, outside = 0;
    };
}

TEST (mouse_on_the_split_handles)
{
    App app;
    auto& s = app.session;
    s.set (Pid::ampSelect, 2.0f);
    Hand hand (app, 3);
    hand.editor->showSection (1);
    frames (*hand.editor, 3);
    const auto* graph = find (*hand.editor, "Spectrum analyzer");
    CHECK (graph != nullptr);
    if (graph == nullptr)
        return;
    const auto plot = hand.editor->getLocalArea (graph, graph->getLocalBounds()).toFloat().withTrimmedLeft (46.0f).withTrimmedRight (18.0f).withTrimmedTop (16.0f).withTrimmedBottom (28.0f);
    const float x = plot.getX() + plot.getWidth() * (float) (std::log (s.get (Pid::splLowPass) / 20.0) / std::log (1000.0));
    const float y = juce::jmap (s.get (Pid::splLowLevel), 18.0f, -42.0f, plot.getY(), plot.getBottom());
    const auto before = s.values();
    const auto steps = s.history().size();

    Gestures host (app);
    hand.send (x, y, {});
    for (int i = 0; i <= 20; ++i) // to the left and down
        hand.send (x - 2.0f * (float) i, y + 2.0f * (float) i, juce::ModifierKeys::leftButtonModifier);
    hand.send (x - 40.0f, y + 40.0f, {});
    CHECK (s.get (Pid::splLowPass) < before[Pid::splLowPass] - 10.0f && s.get (Pid::splLowLevel) < before[Pid::splLowLevel] - 3.0f);
    CHECK_MSG (s.history().size() == steps + 1, s.history().size() - steps << " steps for one drag");
    CHECK_MSG (host.begun == 2 && host.open.empty() && host.outside == 0, host.begun << " gestures, " << host.outside << " changes outside of one");
    INFO (s.history().back().text);
    s.undo();
    CHECK (s.values() == before);
}

TEST (microphones_move_both_ways_at_once)
{
    App app;
    auto& s = app.session;
    Hand hand (app, 6);
    hand.editor->showSection (2);
    frames (*hand.editor, 3);
    auto* mic = find (*hand.editor, "Microphone A");
    CHECK (mic != nullptr);
    if (mic == nullptr)
        return;
    s.set (Pid::micAPosition, 20.0f);
    s.set (Pid::micADistance, 20.0f);
    frames (*hand.editor, 3);
    const auto place = [&] { return hand.editor->getLocalArea (mic, mic->getLocalBounds()).toFloat().getCentre() * (1200.0f / (float) hand.editor->getWidth()); };
    const auto at = place();
    const auto before = s.values();
    const auto steps = s.history().size();

    Gestures host (app);
    hand.send (at.x, at.y, {});
    for (int i = 0; i <= 15; ++i)
        hand.send (at.x + 2.0f * (float) i, at.y + 1.0f * (float) i, juce::ModifierKeys::leftButtonModifier);
    frames (*hand.editor, 3);
    const auto moved = place() - at;
    hand.send (at.x + 30.0f, at.y + 15.0f, {});
    INFO (s.history().back().text << ", moved by " << moved.toString());
    CHECK (s.get (Pid::micAPosition) > 25.0f && s.get (Pid::micADistance) > 25.0f);
    CHECK_MSG (std::abs (moved.x - 30.0f) < 2.5f && std::abs (moved.y - 15.0f) < 2.5f, "the microphone stays under the pointer: " << moved.toString());
    CHECK_MSG (s.history().size() == steps + 1, s.history().size() - steps << " steps for one drag");
    CHECK_MSG (host.begun == 2 && host.open.empty() && host.outside == 0, host.begun << " gestures, " << host.outside << " changes outside of one");
    s.undo();
    CHECK (s.values() == before);
}

TEST (one_click_is_one_step)
{
    App app;
    auto& s = app.session;
    for (int i = 0; i < 9; ++i)
        s.set (Pid::eq9b1 + i, 5.0f);
    s.set (Pid::eqHpf, 60.0f);
    Hand hand (app, 4);
    hand.editor->showSection (3);
    frames (*hand.editor, 3);
    auto before = s.values();
    auto steps = s.history().size();
    CHECK (press (*hand.editor, "Reset"));
    CHECK (s.get (Pid::eq9b1) == 0.0f && s.get (Pid::eq9b9) == 0.0f && s.get (Pid::eqHpf) == kParams[Pid::eqHpf].def);
    CHECK_MSG (s.history().size() == steps + 1, s.history().size() - steps);
    s.undo();
    CHECK (s.values() == before);

    hand.editor->showSection (0);
    frames (*hand.editor, 3);
    before = s.values();
    hand.click (100.0f, 546.0f); // foot switch of the Compressor
    CHECK (s.on (Pid::compOn));
    s.undo();
    CHECK (s.values() == before);
}

TEST (typed_value_and_a_click_elsewhere)
{
    App app;
    auto& s = app.session;
    Hand hand (app, 5);
    const std::function<juce::TextEditor* (juce::Component&)> box = [&] (juce::Component& c) -> juce::TextEditor*
    {
        for (auto* k : c.getChildren())
            if (auto* found = dynamic_cast<juce::TextEditor*> (k) != nullptr ? dynamic_cast<juce::TextEditor*> (k) : box (*k))
                return found;
        return nullptr;
    };
    hand.click (76.0f, 158.0f); // twice on the value below Input
    hand.time -= 900;
    hand.send (76.0f, 158.0f, juce::ModifierKeys::leftButtonModifier);
    hand.send (76.0f, 158.0f, {});
    CHECK (box (*hand.editor) != nullptr);
    if (box (*hand.editor) == nullptr)
        return;
    box (*hand.editor)->setText ("6");
    const auto steps = s.history().size();
    hand.drag (324.0f, 118.0f, -40.0f); // Transpose
    App::pump (50);
    CHECK (box (*hand.editor) == nullptr);
    CHECK_NEAR (s.get (Pid::inGain), 6.0, 1e-4);
    CHECK_MSG (s.get (Pid::transpose) > 1.0f, s.get (Pid::transpose));
    CHECK (s.history().size() == steps + 2); // the typed value and the turned knob
    s.undo();
    CHECK (s.get (Pid::transpose) == 0.0f && s.get (Pid::inGain) == 6.0f);
}

TEST (the_corner_changes_the_window_size)
{
    App app;
    Hand hand (app, 7);
    auto& e = *hand.editor;
    const auto kept = [&] { return app.session.settings->file.getDoubleValue ("windowScale"); };
    const auto mouse = [&] (float x, float y, bool down) // in points of the screen from the top left corner of the window
    {
        e.getPeer()->handleMouseEvent (juce::MouseInputSource::mouse, { x, y }, down ? juce::ModifierKeys::leftButtonModifier : 0, 0.5f, 0.0f, hand.time += 20);
        App::pump (4);
    };
    const auto place = e.getScreenPosition();
    const auto screen = juce::Desktop::getInstance().getDisplays().getDisplayForRect (e.getScreenBounds())->userBounds.toFloat();
    const float room = std::floor (100.0f * juce::jmin (screen.getWidth() / 1200.0f, (screen.getHeight() - 34.0f) / 800.0f)) / 100.0f;

    const std::tuple<float, float, float> list[] { { 120.0f, 80.0f, 1.10f }, { -600.0f, -400.0f, 0.50f }, { 37.5f, 25.0f, 1.0325f }, // along the diagonal the corner stays in the hand
                                                   { 130.0f, 0.0f, 1.075f }, { 0.0f, -130.0f, 0.95f },                             // to one side only
                                                   { -5000.0f, -5000.0f, 0.30f }, { 20000.0f, 20000.0f, room } };                  // as far as it goes
    for (auto& [dx, dy, wanted] : list)
    {
        e.setWindowSize (2);
        frames (e, 2);
        hand.time += 1000;
        mouse (1192.0f, 792.0f, false);
        mouse (1192.0f, 792.0f, true);
        CHECK_MSG (e.getWidth() == 1200, "a click alone changes nothing");
        for (int i = 1; i <= 10; ++i)
        {
            mouse (1192.0f + dx * (float) i / 10.0f, 792.0f + dy * (float) i / 10.0f, true);
            frames (e, 1);
            CHECK_MSG (std::abs (e.getWidth() * 2 - e.getHeight() * 3) <= 4, e.getWidth() << " x " << e.getHeight()); // half pixels of a 150 % screen
        }
        const int width = juce::roundToInt (1200.0f * wanted);
        CHECK_MSG (std::abs (e.getWidth() - width) <= 3, dx << ", " << dy << ": " << e.getWidth() << " instead of " << width);
        CHECK_MSG (kept() == 1.0, "the disk is left alone while it moves: " << kept());
        mouse (1192.0f + dx, 792.0f + dy, false);
        CHECK_NEAR (kept(), e.getWidth() / 1200.0, 1e-6);
        CHECK_MSG (e.getWidth() % 12 == 0 && e.getWidth() * 2 == e.getHeight() * 3 && std::abs (e.getWidth() - width) <= 9, "whole percent at the end: " << e.getWidth());
        CHECK (e.getScreenPosition() == place);
    }
    hand.time += 1000;
    e.setWindowSize (2);
    mouse (1192.0f, 792.0f, false);
    CHECK (e.getComponentAt (1192, 792)->getMouseCursor() == juce::MouseCursor::BottomRightCornerResizeCursor);
    e.setScale (0.3f); // 360 x 240: the corner is still big enough for a hand
    App::pump (30);
    CHECK (e.getComponentAt (350, 230)->getMouseCursor() == juce::MouseCursor::BottomRightCornerResizeCursor);
    CHECK (e.getComponentAt (342, 234)->getTitle() == "Window size");

    e.setWindowSize (2);
    frames (e, 5);
    e.art->hold (true);
    const auto start = juce::Time::getMillisecondCounterHiRes();
    for (int i = 1; i <= 60; ++i)
    {
        e.setScale (1.0f + (float) i / 120.0f, false);
        e.getPeer()->performAnyPendingRepaintsNow();
    }
    INFO ("one step of the size with its picture: " << (juce::Time::getMillisecondCounterHiRes() - start) / 60.0 << " ms");
    e.art->hold (false);
}
