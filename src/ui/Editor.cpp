#include "Editor.h"
#include "../app/AudioHost.h"
#include "../app/Updater.h"

namespace nyz::ui
{

namespace
{

constexpr const char* kSections[] { "Pre Effects", "Amp", "Cabinet", "Equalizer", "Post Effects" };

// --- Navigation ------------------------------------------------------------------------------------------------------

class Navigation final : public juce::Component, public Live, private juce::ChangeListener
{
public:
    Navigation (Context& c, std::function<void (int)> show) : ctx (c)
    {
        undo.setTitle ("Undo");
        undo.setTooltip ("Undo (Ctrl+Z)");
        redo.setTitle ("Redo");
        redo.setTooltip ("Redo (Ctrl+Y)");
        history.setTitle ("History");
        history.setTooltip ("History");
        undo.onClick = [this] { ctx.session.undo(); };
        redo.onClick = [this] { ctx.session.redo(); };
        history.onClick = [this] { ctx.open (makeHistoryPanel (ctx)); };
        undo.setBounds (18, 11, 36, 34);
        history.setBounds (54, 11, 36, 34);
        redo.setBounds (90, 11, 36, 34);
        for (auto* b : { &undo, &history, &redo })
            addAndMakeVisible (b);

        const Icon icons[] { Icon::pedalsPre, Icon::amp, Icon::cabinet, Icon::equaliser, Icon::pedalsPost };
        for (int i = 0; i < 5; ++i)
        {
            auto& t = tabs.emplace_back (std::make_unique<Tab> (icons[i]));
            t->setTitle (u8 (kSections[i]));
            t->setTooltip (u8 (kSections[i]));
            t->setBounds (600 - 5 * 32 + i * 64, 4, 64, 48);
            t->onClick = [show, i] { show (i); };
            addAndMakeVisible (*t);
        }

        about.setTitle ("About");
        about.setBounds (kWidth - 148, 8, 132, 40);
        about.onClick = [this] { ctx.open (makeAboutPanel (ctx)); };
        addAndMakeVisible (about);

        ctx.live.add (this);
        ctx.session.changes.addChangeListener (this);
        changeListenerCallback (nullptr);
    }

    ~Navigation() override
    {
        ctx.session.changes.removeChangeListener (this);
        ctx.live.remove (this);
    }

    void select (int index)
    {
        for (int i = 0; i < 5; ++i)
            tabs[(size_t) i]->setToggleState (i == index, juce::dontSendNotification);
    }

    void tick() override
    {
        const auto& s = ctx.session;
        constexpr int power[] { Pid::a300Power, Pid::drvPower, Pid::splPower, Pid::capPower };
        const bool off[] { false, ! s.on (power[s.amp()]), ! s.on (Pid::cabOn), ! s.on (Pid::eqOn), false };
        for (int i = 0; i < 5; ++i)
            tabs[(size_t) i]->setOff (off[i]);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (colour::panel);
        g.fillRoundedRectangle (18.0f, 11.0f, 108.0f, 34.0f, 8.0f);
    }

private:
    struct Tab final : juce::Button
    {
        explicit Tab (Icon i) : juce::Button ({}), icon (i) { setMouseClickGrabsKeyboardFocus (false); }
        void setOff (bool o) { if (std::exchange (off, o) != o) repaint(); }

        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            const auto r = getLocalBounds().toFloat();
            const bool active = getToggleState();
            const auto frame = r.reduced (6.0f, 2.0f);
            if (hasKeyboardFocus (false)) // not a second frame: that one marks the open section
            {
                g.setColour (colour::field.brighter (0.15f));
                g.fillRoundedRectangle (frame, 7.0f);
            }
            const auto box = juce::Rectangle<float> (28.0f, 28.0f).withCentre (r.getCentre());
            const auto c = active ? colour::ink : over ? colour::ink.withAlpha (0.85f) : colour::dim;
            drawIcon (g, icon, box, off ? c.withMultipliedAlpha (0.55f) : c, 1.6f);
            if (off)
            {
                g.setColour (c);
                g.drawLine (box.getX() + 2.0f, box.getBottom() - 2.0f, box.getRight() - 2.0f, box.getY() + 2.0f, 1.8f);
            }
            if (active)
            {
                g.setColour (colour::lamp);
                g.drawRoundedRectangle (frame, 7.0f, 1.6f);
            }
        }

        Icon icon;
        bool off = false;
    };

    struct About final : juce::Button
    {
        About() : juce::Button ({}) { setMouseClickGrabsKeyboardFocus (false); }
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            auto r = getLocalBounds().toFloat();
            drawMark (g, r.removeFromLeft (36.0f).reduced (3.0f), over ? colour::lamp : colour::ink);
            g.setColour (colour::ink);
            g.setFont (font (19.0f, Weight::semibold));
            g.drawText ("Nyzyna", r.withTrimmedLeft (8.0f), juce::Justification::centredLeft);
        }
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        undo.setEnabled (ctx.session.canUndo());
        redo.setEnabled (ctx.session.canRedo());
    }

    Context& ctx;
    Button undo { {}, Icon::undo, Button::Look::plain }, history { {}, Icon::history, Button::Look::plain }, redo { {}, Icon::redo, Button::Look::plain };
    std::vector<std::unique_ptr<Tab>> tabs;
    About about;
};

// --- Header ----------------------------------------------------------------------------------------------------------

/** Name of the current preset; opens the list. */
class PresetField final : public juce::Button
{
public:
    explicit PresetField (Session& s) : juce::Button ({}), session (s) { setMouseClickGrabsKeyboardFocus (false); }

    void refresh()
    {
        const auto* p = session.currentPreset();
        const auto name = p != nullptr ? p->name : juce::String ("Untitled");
        const bool m = session.presetModified();
        if (name != text || m != modified)
        {
            text = name;
            modified = m;
            setTitle ("Preset: " + name);
            repaint();
        }
    }

    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (over ? colour::field.brighter (0.06f) : colour::field);
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (hasKeyboardFocus (false) ? colour::lamp : colour::line);
        g.drawRoundedRectangle (r.reduced (0.5f), 7.0f, 1.0f);
        drawIcon (g, Icon::chevron, r.removeFromRight (30.0f).withSizeKeepingCentre (14.0f, 14.0f), colour::dim, 2.0f);
        r.removeFromLeft (14.0f);
        const auto f = font (17.0f, Weight::medium);
        g.setFont (f);
        g.setColour (colour::ink);
        g.drawText (text, r, juce::Justification::centredLeft);
        if (modified)
        {
            g.setColour (colour::lamp);
            g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ r.getX() + juce::jmin (r.getWidth() - 4.0f, textWidth (f, text) + 11.0f), r.getCentreY() }));
        }
    }

private:
    Session& session;
    juce::String text;
    bool modified = false;
};

class Header final : public juce::Component, public Live, private juce::ChangeListener
{
public:
    explicit Header (Context& c)
        : ctx (c), input (c, Pid::inGain, true, kKnob), gateOn (c, Pid::gateOn), gate (c, Pid::gateThreshold, false, kKnob),
          transpose (c, Pid::transpose, true, kKnob), mode (c, Pid::inputStereo, "Mono", "Stereo"), doubler (c, Pid::doublerOn),
          spread (c, Pid::doublerSpread, false, kKnob), output (c, Pid::outGain, true, kKnob),
          meterIn (c, [&s = c.session.chain] { return s.meterIn.take(); }),
          meterL (c, [&s = c.session.chain] { return s.meterOutL.take(); }),
          meterR (c, [&s = c.session.chain] { return s.meterOutR.take(); }),
          name (c.session)
    {
        const auto knob = [] (int centre, bool ownCaption) { return juce::Rectangle<int> (centre - 42, ownCaption ? 12 : 28, 84, ownCaption ? 100 : 84); };
        meterIn.setBounds (20, 12, 10, 100);
        input.setBounds (knob (84, true));
        gate.setBounds (knob (kGate, false));
        gateOn.setBounds (switchAt (captionLeft ("GATE", kGate) + captionWidth ("GATE") + 8, 8, 32, 24));
        transpose.setBounds (knob (330, true));
        mode.setBounds (402, 30, 104, 62);
        doubler.setBounds (switchAt (captionLeft ("DOUBLER", kDoubler) + captionWidth ("DOUBLER") + 8, 8, 32, 24));
        spread.setBounds (knob (kDoubler, false));
        output.setBounds (knob (1111, true));
        meterL.setBounds (1160, 12, 9, 100);
        meterR.setBounds (1172, 12, 9, 100);
        for (juce::Component* k : std::initializer_list<juce::Component*> { &meterIn, &input, &gate, &gateOn, &transpose, &mode, &doubler, &spread, &output, &meterL, &meterR })
            addAndMakeVisible (k);

        doubler.setTooltip ("Two slightly detuned copies left and right, as if you had recorded the part twice");
        spread.setTooltip ("How far the doubled sound spreads to the sides");

        previous.setTitle ("Previous Preset");
        next.setTitle ("Next Preset");
        more.setTitle ("More");
        previous.setBounds (521, 7, 34, 26);
        next.setBounds (561, 7, 34, 26);
        remove.setBounds (656, 7, 62, 26);
        save.setBounds (722, 7, 48, 26);
        saveAs.setBounds (774, 7, 74, 26);
        more.setBounds (853, 7, 26, 26);
        name.setBounds (521, 37, 358, 48);
        for (auto* b : { &previous, &next, &remove, &save, &saveAs, &more })
            addAndMakeVisible (b);
        addAndMakeVisible (name);

        previous.onClick = [this] { ctx.session.stepPreset (-1); };
        next.onClick = [this] { ctx.session.stepPreset (1); };
        name.onClick = [this] { ctx.open (makePresetPanel (ctx)); };
        save.onClick = [this]
        {
            const auto* p = ctx.session.currentPreset();
            if (p == nullptr || p->factory)
                ctx.open (makeSavePanel (ctx));
            else if (const auto error = ctx.session.savePreset(); ctx.notice)
                ctx.notice (error.isEmpty() ? juce::String ("Saved") : error);
        };
        saveAs.onClick = [this] { ctx.open (makeSavePanel (ctx)); };
        remove.onClick = [this] { askToDelete(); };
        more.onClick = [this] { showMore(); };

        ctx.live.add (this);
        ctx.session.changes.addChangeListener (this);
        changeListenerCallback (nullptr);
    }

    ~Header() override
    {
        ctx.session.changes.removeChangeListener (this);
        ctx.live.remove (this);
    }

    void tick() override
    {
        gate.setEnabled (ctx.session.on (Pid::gateOn));
        const bool possible = ctx.session.stereoSource, stereo = ctx.session.stereo(); // the doubler works in mono only
        if (mode.isEnabled() != possible || mode.getTooltip().isEmpty())
        {
            mode.setEnabled (possible);
            repaint(); // its caption
            mode.setTooltip (possible ? "Mono: one bass. Stereo: left and right are processed separately, for a stereo track or a stereo pedal"
                                      : "Stereo needs two inputs: choose a stereo pair under Settings, Input channel");
        }
        doubler.setEnabled (! stereo);
        spread.setEnabled (! stereo && ctx.session.on (Pid::doublerOn));
        if (++wait >= 10) // comparing with the stored preset is not needed every frame
        {
            wait = 0;
            name.refresh();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (colour::panel);
        g.fillRect (r);
        g.setColour (colour::line);
        g.fillRect (r.withHeight (1.0f));
        g.fillRect (r.withTop (r.getBottom() - 1.0f));
        for (float x : { 153.0f, 1041.0f })
            g.fillRect (x, 12.0f, 1.0f, 100.0f);
        g.fillRect (557.5f, 9.0f, 1.0f, 22.0f);
        g.setColour (colour::dim);
        g.setFont (captionFont());
        for (auto [text, centre] : { std::pair { "GATE", kGate }, { "DOUBLER", kDoubler } })
            g.drawText (text, captionLeft (text, centre), 12, captionWidth (text), 16, juce::Justification::centredLeft);
        g.setColour (mode.isEnabled() ? colour::dim : colour::dim.withAlpha (0.4f));
        g.drawText ("INPUT MODE", 407, 12, 100, 16, juce::Justification::centredLeft);
    }

private:
    static constexpr float kKnob = 56.0f;
    static constexpr int kGate = 223, kDoubler = 959; // centres of the knobs that share their caption with a switch
    static int captionWidth (const char* text) { return juce::roundToInt (textWidth (captionFont(), text)) + 2; }
    static int captionLeft (const char* text, int centre) { return centre - (captionWidth (text) + 8 + 30) / 2; }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        const auto* p = ctx.session.currentPreset();
        remove.setEnabled (p != nullptr && ! p->factory);
        name.refresh();
        repaint();
    }

    static constexpr int kPlaces = 10; // menu numbers of the folders

    void showMore()
    {
        const auto* p = ctx.session.currentPreset();
        juce::PopupMenu m;
        m.setLookAndFeel (&getLookAndFeel());
        m.addItem (1, u8 ("Import preset…"));
        m.addItem (3, "Open presets folder");
        // Two places for everybody, the one in use when it is neither, and any other.
        const auto now = Session::presetFolder();
        std::vector<std::pair<juce::String, juce::File>> places { { "Standard", Session::standardPresetFolder() },
            { "Documents", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Nyzyna Presets") } };
        if (now != places[0].second && now != places[1].second)
            places.push_back ({ "Own", now });
        juce::PopupMenu folders;
        for (size_t i = 0; i < places.size(); ++i)
            folders.addItem (kPlaces + (int) i, places[i].first + ":  " + places[i].second.getFullPathName(), true, places[i].second == now);
        folders.addSeparator();
        folders.addItem (4, u8 ("Another folder…"));
        m.addSubMenu ("Choose presets folder", folders);
        m.addItem (2, "Favourite", p != nullptr, p != nullptr && ctx.session.favourite (p->id));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (more), [safe = SafePointer<Header> (this), places, id = p != nullptr ? p->id : juce::String()] (int choice)
        {
            if (safe != nullptr && choice == 1)
                safe->openFile();
            else if (safe != nullptr && choice == 3)
                openPresetFolder (safe->ctx);
            else if (safe != nullptr && choice == 4)
                safe->askForFolder();
            else if (safe != nullptr && choice >= kPlaces)
                safe->useFolder (places[(size_t) (choice - kPlaces)].second);
            else if (safe != nullptr && choice == 2)
                safe->ctx.session.setFavourite (id, ! safe->ctx.session.favourite (id));
        });
    }

    void askForFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Folder for your presets", Session::presetFolder());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [safe = SafePointer<Header> (this)] (const juce::FileChooser& f)
        {
            if (safe != nullptr && f.getResult() != juce::File())
                safe->useFolder (f.getResult());
        });
    }

    void useFolder (const juce::File& folder)
    {
        const auto error = ctx.session.usePresetFolder (folder);
        ctx.notice (error.isEmpty() ? "Your presets are in " + Session::presetFolder().getFullPathName() : error);
    }

    void askToDelete()
    {
        const auto* p = ctx.session.currentPreset();
        if (p == nullptr || p->factory)
            return;
        juce::PopupMenu m;
        m.setLookAndFeel (&getLookAndFeel());
        m.addSectionHeader (p->name);
        m.addItem (juce::PopupMenu::Item ("Delete this preset").setID (1).setColour (colour::clip));
        m.addItem (2, "Keep it");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (remove), [safe = SafePointer<Header> (this), id = p->id] (int choice)
        {
            if (safe == nullptr || choice != 1)
                return;
            const auto error = safe->ctx.session.deletePreset (id);
            safe->ctx.notice (error.isEmpty() ? juce::String ("Preset deleted") : error);
        });
    }

    void openFile()
    {
        chooser = std::make_unique<juce::FileChooser> ("Import preset", juce::File(), "*.nyzyna");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe = SafePointer<Header> (this)] (const juce::FileChooser& f)
        {
            if (safe == nullptr || f.getResult() == juce::File())
                return;
            const auto error = safe->ctx.session.importPreset (f.getResult());
            safe->ctx.notice (error.isEmpty() ? juce::String ("Preset added") : error);
        });
    }

    Context& ctx;
    FlatKnob input;
    PillSwitch gateOn;
    FlatKnob gate, transpose;
    Lever mode;
    PillSwitch doubler;
    FlatKnob spread, output;
    Meter meterIn, meterL, meterR;
    PresetField name;
    Button previous { {}, Icon::previous, Button::Look::plain }, next { {}, Icon::next, Button::Look::plain }, more { {}, Icon::more, Button::Look::plain };
    Button save { "Save", {}, Button::Look::caption }, saveAs { "Save As", {}, Button::Look::caption }, remove { "Delete", {}, Button::Look::caption };
    std::unique_ptr<juce::FileChooser> chooser;
    int wait = 0;
};

// --- Bottom bar ------------------------------------------------------------------------------------------------------

/** Small tuner in the bottom bar. */
class LiveTuner final : public juce::Component, public Live
{
public:
    explicit LiveTuner (Context& c) : ctx (c)
    {
        setInterceptsMouseClicks (false, false);
        ctx.live.add (this);
    }
    ~LiveTuner() override { ctx.live.remove (this); }

    void tick() override
    {
        if (isVisible())
            repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        const auto& result = ctx.tuning;
        const bool tuned = result.valid && std::abs (result.cents) <= 3.0f;
        g.setColour (! result.valid ? colour::dim : tuned ? colour::reed : colour::ink);
        g.setFont (font (14.0f, Weight::semibold));
        g.drawText (result.valid ? noteName (result.midiNote) : u8 ("–"), r.removeFromLeft (28.0f), juce::Justification::centred);
        const auto scale = r.withSizeKeepingCentre (r.getWidth() - 8.0f, 3.0f);
        g.setColour (colour::field);
        g.fillRoundedRectangle (scale, 1.5f);
        g.setColour (colour::dim);
        g.fillRect (juce::Rectangle<float> (1.0f, 11.0f).withCentre (scale.getCentre()));
        if (result.valid)
        {
            g.setColour (tuned ? colour::reed : colour::lamp);
            g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ scale.getCentreX() + 0.5f * scale.getWidth() * juce::jlimit (-1.0f, 1.0f, result.cents / 50.0f), scale.getCentreY() }));
        }
    }

private:
    Context& ctx;
};

/** The grip in the bottom right corner: the window follows the mouse and keeps its shape.
    A window that changes its size sends mouse events by itself. So these only say what is wanted, tick() does it. */
class Corner final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit Corner (Editor& e) : editor (e)
    {
        setTitle ("Window corner");
        setTooltip ("Drag to change the window size");
        setMouseCursor (juce::MouseCursor::BottomRightCornerResizeCursor);
        setRepaintsOnMouseActivity (true);
    }
    ~Corner() override { release(); }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (5.0f);
        g.setColour (isMouseOverOrDragging() ? colour::ink : colour::dim);
        for (const float part : { 1.0f, 0.62f, 0.24f })
            g.drawLine ({ r.getRight() - part * r.getWidth(), r.getBottom(), r.getRight(), r.getBottom() - part * r.getHeight() }, 1.6f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = true;
        wanted = editor.getScale();
        grip = juce::Point<int> (editor.getWidth(), editor.getHeight()).toFloat() - at (e);
        editor.art->hold (true);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto corner = at (e) + grip; // the nearest size on the diagonal of the window
        if (dragging && e.mouseWasDraggedSinceMouseDown())
            wanted = juce::jmin ((corner.x * (float) kWidth + corner.y * (float) kHeight) / (float) (kWidth * kWidth + kHeight * kHeight), editor.largestScale());
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;
        mouseDrag (e);
        release();
        editor.setScale (wanted); // for good
    }
    void tick() { if (dragging) editor.setScale (wanted, false); }

private:
    /** The top left corner of the window stays where it is, the component under the mouse does not. */
    juce::Point<float> at (const juce::MouseEvent& e) const { return editor.getLocalPoint (this, e.position); }
    void release() { if (std::exchange (dragging, false)) editor.art->hold (false); }

    Editor& editor;
    juce::Point<float> grip;
    float wanted = 1.0f;
    bool dragging = false;
};

class BottomBar final : public juce::Component, public Live, private juce::ChangeListener
{
public:
    BottomBar (Context& c, Editor& e) : ctx (c), editor (e), tempo (c), live (c), corner (e)
    {
        tuner.onClick = [this] { ctx.open (makeTunerPanel (ctx)); };
        midi.onClick = [this] { ctx.open (makeMidiPanel (ctx)); };
        tap.onClick = [this] { ctx.session.tapTempo(); };
        tap.setTriggeredOnMouseDown (true);
        metronome.onClick = [this] { ctx.open (makeMetronomePanel (ctx)); };
        metronomePlay.setTitle ("Start metronome");
        metronomePlay.onClick = [this] { ctx.session.metronomeOn = ! ctx.session.metronomeOn; };
        bass.setTooltip ("A bass performance instead of your input: try sounds without an instrument");
        bass.onClick = [this] { ctx.session.testBass = ! ctx.session.testBass; };
        settings.onClick = [this] { ctx.open (makeSettingsPanel (ctx)); };
        size.setTitle ("Window size");
        size.onClick = [this] { sizeMenu(); };
        for (juce::Component* k : std::initializer_list<juce::Component*> { &tuner, &live, &midi, &tap, &tempo, &bass, &settings, &size, &corner })
            addAndMakeVisible (k);
        if (ctx.session.standalone())
        {
            addAndMakeVisible (metronome);
            addAndMakeVisible (metronomePlay);
        }
        ctx.live.add (this);
        ctx.session.changes.addChangeListener (this);
        changeListenerCallback (nullptr);
    }

    ~BottomBar() override
    {
        ctx.session.changes.removeChangeListener (this);
        ctx.live.remove (this);
    }

    void tick() override
    {
        const bool on = ctx.session.testBass, click = ctx.session.metronomeOn;
        bass.setIcon (on ? Icon::stop : Icon::play);
        bass.setToggleState (on, juce::dontSendNotification);
        metronomePlay.setIcon (click ? Icon::stop : Icon::play);
        metronomePlay.setToggleState (click, juce::dontSendNotification);
        tuner.setToggleState (ctx.session.tunerMute, juce::dontSendNotification); // no sound: show why
        corner.tick();

        if (auto* a = ctx.session.audio; a != nullptr && ++wait >= 20)
        {
            wait = 0;
            const int now = juce::roundToInt (a->load() * 100.0f);
            const auto text = a->running() ? "CPU " + juce::String (now) + " %" : juce::String ("No audio");
            if (text != load || (a->dropouts() != drops))
            {
                load = text;
                drops = a->dropouts();
                warn = ! a->running() || now > 80;
                repaint();
            }
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (colour::panel);
        g.fillRect (r);
        g.setColour (colour::line);
        g.fillRect (r.withHeight (1.0f));
        g.setColour (warn ? colour::clip : colour::dim);
        g.setFont (font (12.0f));
        g.drawText (load, juce::Rectangle<int> (getWidth() - 212, 0, 100, getHeight()), juce::Justification::centredRight);
    }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        const int h = 28, y = 6;
        int x = 14;
        const auto put = [&] (juce::Component& k, int w, int gap = 8) { k.setBounds (x, y, w, h); x += w + gap; };
        live.setVisible (ctx.session.liveTuner);
        put (tuner, 74, ctx.session.liveTuner ? 2 : 8);
        if (ctx.session.liveTuner)
            put (live, 150);
        put (midi, 60);
        put (tap, 48, 4);
        put (tempo, 84);
        if (ctx.session.standalone())
        {
            put (metronome, 90, 2);
            put (metronomePlay, 30);
        }
        put (bass, 134);
        put (settings, 118);
        size.setBounds (getWidth() - 98, y, 72, h);
        size.setButtonText (percent (editor.getScale()));
        const int grip = juce::jlimit (24, 40, juce::roundToInt (14.0f / editor.getScale())); // easy to catch in a small window too
        corner.setBounds (getWidth() - grip, getHeight() - grip, grip, grip);
        midi.setToggleState (ctx.session.learning().isNotEmpty(), juce::dontSendNotification);
    }

    static juce::String percent (float scale) { return juce::String (juce::roundToInt (100.0f * scale)) + " %"; }

    void sizeMenu()
    {
        juce::PopupMenu m;
        m.setLookAndFeel (&getLookAndFeel());
        const float limit = editor.largestScale();
        for (int i = 0; i < (int) kSizes.size(); ++i)
            m.addItem (i + 1, percent (kSizes[(size_t) i]), kSizes[(size_t) i] <= limit, juce::approximatelyEqual (kSizes[(size_t) i], editor.getScale()));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (size), [safe = SafePointer<BottomBar> (this)] (int choice)
        {
            if (safe != nullptr && choice > 0)
                safe->editor.setWindowSize (choice - 1);
        });
    }

    Context& ctx;
    Editor& editor;
    Button tuner { "Tuner", {}, Button::Look::plain }, midi { "MIDI", {}, Button::Look::plain }, tap { "Tap", {}, Button::Look::outline },
           metronome { "Metronome", {}, Button::Look::plain }, metronomePlay { {}, Icon::play, Button::Look::plain },
           bass { "Test Bass", Icon::play, Button::Look::outline }, settings { "Settings", {}, Button::Look::plain }, size { "100 %", {}, Button::Look::plain };
    TempoField tempo;
    LiveTuner live;
    Corner corner;
    juce::String load;
    int wait = 0, drops = 0;
    bool warn = false;
};

/** Value beside a moving control. */
class Bubble final : public juce::Component
{
public:
    Bubble() { setInterceptsMouseClicks (false, false); }

    void show (juce::Rectangle<int> target, const juce::String& t)
    {
        text = t;
        const int w = juce::roundToInt (textWidth (font (13.0f, Weight::medium), t)) + 22;
        auto r = juce::Rectangle<int> (w, 26).withCentre ({ target.getCentreX(), target.getY() - 10 });
        if (r.getY() < 4)
            r.setY (target.getBottom() + 2);
        setBounds (r.constrainedWithin ({ 0, 0, kWidth, kHeight }));
        setVisible (true);
        toFront (false);
        left = 70;
        repaint();
    }
    void tick() { if (isVisible() && ! held && --left < 0) setVisible (false); }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (colour::ink);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (colour::ground);
        g.setFont (font (13.0f, Weight::medium));
        g.drawText (text, r, juce::Justification::centred);
    }

    bool held = false;

private:
    juce::String text;
    int left = 0;
};

class Notice final : public juce::Component
{
public:
    Notice() { setInterceptsMouseClicks (false, false); }
    void show (const juce::String& t)
    {
        text = t;
        setTitle (t);
        const int w = juce::jmin (760, juce::roundToInt (textWidth (font (13.5f, Weight::medium), t)) + 40);
        setBounds ((kWidth - w) / 2, kBarTop - 54, w, 38);
        setVisible (true);
        toFront (false);
        left = juce::jlimit (150, 420, 90 + 4 * t.length());
        repaint();
    }
    void tick() { if (isVisible() && --left < 0) setVisible (false); }
    void paint (juce::Graphics& g) override
    {
        drawCard (g, getLocalBounds().toFloat(), colour::field, 9.0f);
        g.setColour (colour::ink);
        g.setFont (font (13.5f, Weight::medium));
        g.drawFittedText (text, getLocalBounds().reduced (16, 2), juce::Justification::centred, 2);
    }
private:
    juce::String text;
    int left = 0;
};

/** Dark layer behind a panel. A click beside the panel closes it. */
class Curtain final : public juce::Component
{
public:
    std::function<void()> onClose;
    void paint (juce::Graphics& g) override { g.fillAll (colour::ground.withAlpha (0.62f)); }
    void mouseDown (const juce::MouseEvent& e) override { if (e.originalComponent == this) onClose(); }
};

} // namespace

// --- Window ----------------------------------------------------------------------------------------------------------

class Editor::Root final : public juce::Component, public juce::FileDragAndDropTarget, private juce::ChangeListener
{
public:
    Root (Editor& e, Context& c)
        : ctx (c), editor (e), navigation (c, [&e] (int i) { e.showSection (i); }), header (c),
          bar (c, e)
    {
        setOpaque (true);
        setSize (kWidth, kHeight);
        setTitle ("Nyzyna");
        setWantsKeyboardFocus (true); // takes over from a panel or screen that goes, else the first section would light up
        navigation.setBounds (0, 0, kWidth, kNavHeight);
        header.setBounds (0, kNavHeight, kWidth, kStageTop - kNavHeight);
        bar.setBounds (0, kBarTop, kWidth, kHeight - kBarTop);
        curtain.setBounds (0, kNavHeight, kWidth, kBarTop - kNavHeight);
        curtain.onClose = [this] { ctx.closePanel(); };
        addAndMakeVisible (navigation);
        addAndMakeVisible (header);
        addAndMakeVisible (bar);
        addChildComponent (curtain);
        addChildComponent (bubble);
        addChildComponent (notice);
        addMouseListener (this, true);
        ctx.art.ready.addChangeListener (this);
    }

    ~Root() override { ctx.art.ready.removeChangeListener (this); }

    void paint (juce::Graphics& g) override
    {
        painted = true;
        g.fillAll (colour::ground);
        g.setGradientFill (juce::ColourGradient (colour::stage.brighter (0.06f), 600.0f, 420.0f, colour::ground, 600.0f, 1060.0f, true));
        g.fillRect (0, kStageTop, kWidth, kStageHeight);
    }

    /** Every click in the window comes by here. */
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto* c = e.originalComponent;
        if (dynamic_cast<const juce::TextEditor*> (c) == nullptr && c->findParentComponentOfClass<juce::TextEditor>() == nullptr)
            ctx.endTyping();
    }

    // A model for Nyzyna Capture may be dropped anywhere.
    bool isInterestedInFileDrag (const juce::StringArray& files) override { return files.size() == 1 && files[0].endsWithIgnoreCase (".nam"); }
    void fileDragEnter (const juce::StringArray&, int, int) override { notice.show ("Drop the file to play it with Nyzyna Capture"); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        if (const auto error = ctx.session.loadCapture (juce::File (files[0])); error.isNotEmpty())
            return notice.show (error);
        notice.setVisible (false);
        close();
        editor.showSection (1);
    }

    void show (int index)
    {
        if (index == section)
            return;
        section = index;
        screen = nullptr;
        if (index == 0)      screen = makeBoardScreen (ctx, "pre", { "compressor", "autowah", "digitalwah", "octaver", "overdrive", "fuzz" });
        else if (index == 1) screen = makeAmpScreen (ctx);
        else if (index == 2) screen = makeCabScreen (ctx);
        else if (index == 3) screen = makeEqScreen (ctx);
        else                 screen = makeBoardScreen (ctx, "post", { "chorus", "delay", "reverb" });
        screen->setBounds (0, kStageTop, kWidth, kStageHeight);
        addAndMakeVisible (*screen, 3); // below curtain, bubble and notice
        navigation.select (index);
    }

    void open (std::unique_ptr<Panel> p)
    {
        const bool same = panel != nullptr && p != nullptr && panel->getTitle() == p->getTitle();
        close();
        if (same || p == nullptr)
            return; // the button that opened a panel also closes it
        panel = std::move (p);
        panel->setCentrePosition (curtain.getLocalBounds().getCentre());
        curtain.addAndMakeVisible (*panel);
        curtain.setVisible (true);
        panel->grabKeyboardFocus();
    }

    void close()
    {
        curtain.setVisible (false);
        panel = nullptr;
    }

    Context& ctx;
    Editor& editor;
    Navigation navigation;
    Header header;
    BottomBar bar;
    std::unique_ptr<juce::Component> screen;
    Curtain curtain;
    std::unique_ptr<Panel> panel;
    Bubble bubble;
    Notice notice;
    int section = -1;
    bool painted = false;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }
};

/** Smaller cannot be read. Steps: whole points while the corner moves, at the end whole percent, which are whole pixels on every screen. */
static constexpr float kSmallest = 0.3f, kFine = 400.0f, kWhole = 100.0f;

Editor::Editor (Processor& p) : AudioProcessorEditor (p), processor (p), ctx { p.session(), *art }
{
    setLookAndFeel (&look);
    setWantsKeyboardFocus (true);

    ctx.open = [this] (std::unique_ptr<Panel> panel) { root->open (std::move (panel)); };
    ctx.closePanel = [this] { juce::MessageManager::callAsync ([safe = SafePointer<Editor> (this)] { if (safe != nullptr) safe->root->close(); }); };
    ctx.bubble = [this] (juce::Component& c, const juce::String& text) { root->bubble.show (root->getLocalArea (&c, c.getLocalBounds()), text); };
    ctx.hideBubble = [this] { root->bubble.setVisible (false); };
    ctx.notice = [this] (const juce::String& text) { root->notice.show (text); };

    Session::preparePresetFolder(); // here and not in the session: a host that only looks at the plug-in leaves no traces
    root = std::make_unique<Root> (*this, ctx);
    ctx.root = root.get();
    addAndMakeVisible (*root);
    ctx.session.changes.addChangeListener (this);
    if (audio != nullptr)
        audio->changes.addChangeListener (this);

    auto& file = ctx.session.settings->file;
    float first = ctx.session.windowScale;
    if (first <= 0.0f)
        first = (float) file.getDoubleValue ("windowScale");
    if (const int listed = file.getIntValue ("windowSize", -1); first <= 0.0f && listed >= 0) // up to 1.4.1
        first = kSizes[(size_t) juce::jmin (4, listed)];
    if (! (first > 0.0f))
    {
        first = kSizes[0];
        const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        const float room = d != nullptr ? d->userBounds.getHeight() * 0.85f : (float) kHeight;
        for (int i = 0; i < 4; ++i)
            if (kHeight * kSizes[(size_t) i] <= room)
                first = kSizes[(size_t) i];
    }
    setScale (juce::jmin (first, largestScale()));
    showSection (juce::jlimit (0, 4, file.getIntValue ("section", 1)));
    setResizable (false, false);
    setOpaque (true); // root covers everything
    showAudioProblem();
    if (updater != nullptr)
    {
        updater->changes.addChangeListener (this);
        if (updater->state() == Updater::State::idle)
            updater->check(); // once, at the start of the program; the download waits for the button in Settings
    }
    vblank = juce::VBlankAttachment (this, [this] { frame(); });
}

Editor::~Editor()
{
    vblank = {};
    ctx.session.changes.removeChangeListener (this);
    if (audio != nullptr)
        audio->changes.removeChangeListener (this);
    if (updater != nullptr)
        updater->changes.removeChangeListener (this);
    ctx.session.learn ({});
    root->close();
    root->screen = nullptr;
    root = nullptr;
    setLookAndFeel (nullptr);
}

float Editor::largestScale() const
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* d = getScreenBounds().isEmpty() ? displays.getPrimaryDisplay() : displays.getDisplayForRect (getScreenBounds());
    if (d == nullptr)
        return 1.0f;
    const float room = juce::jmin ((float) d->userBounds.getWidth() / kWidth, ((float) d->userBounds.getHeight() - 34.0f) / kHeight); // 34: title bar
    return juce::jmax (kSmallest, std::floor (room * kWhole) / kWhole);
}

void Editor::setScale (float wanted, bool keep)
{
    const float steps = keep ? kWhole : kFine, now = std::round (juce::jmax (kSmallest, wanted) * steps) / steps;
    ctx.session.windowScale = now;
    if (keep)
        ctx.session.settings->file.setValue ("windowScale", now);
    if (juce::approximatelyEqual (now, scale))
        return;
    scale = now;
    look.scale = scale;
    root->setTransform (juce::AffineTransform::scale (scale));
    setSize (juce::roundToInt (kWidth * scale), juce::roundToInt (kHeight * scale));
    ctx.session.notify();
}

void Editor::showSection (int index)
{
    root->show (index);
    ctx.session.settings->file.setValue ("section", index);
}

void Editor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // The host may restore a project while the window is open.
    if (const float wanted = ctx.session.windowScale; wanted > 0.0f && ! juce::approximatelyEqual (wanted, scale))
        setScale (juce::jmin (wanted, largestScale()));
    showAudioProblem();
    showUpdate();
}

/** Says it once. Settings have a row of their own for it. */
void Editor::showUpdate()
{
    if (updateShown || updater == nullptr || updater->state() != Updater::State::available)
        return;
    updateShown = true;
    if (root->panel == nullptr || root->panel->getTitle() != "Audio Settings")
        root->notice.show ("Version " + updater->version() + " is available. Open Settings to update.");
}

void Editor::showAudioProblem()
{
    const auto now = audio != nullptr ? audio->problem() : juce::String();
    if (std::exchange (problem, now) == now || now.isEmpty())
        return;
    auto panel = makeSettingsPanel (ctx);
    if (root->panel != nullptr && root->panel->getTitle() == panel->getTitle())
        return; // it stands there already
    root->open (std::move (panel));
    root->notice.show (now);
}

void Editor::parentHierarchyChanged()
{
    auto* peer = getPeer();
    if (peer == nullptr)
        return;
    const auto software = [safe = SafePointer<Editor> (this)]
    {
        auto* q = safe != nullptr ? safe->getPeer() : nullptr;
        if (q == nullptr)
            return;
        if (const int i = q->getAvailableRenderingEngines().indexOf ("Software Renderer"); i >= 0 && q->getCurrentRenderingEngine() != i)
            q->setCurrentRenderingEngine (i);
    };
    if (ctx.session.settings->file.getBoolValue ("softwareRendering"))
    {
        juce::MessageManager::callAsync (software);
        return;
    }
    // Some graphics drivers never show the first picture through Direct2D.
    juce::Timer::callAfterDelay (1500, [software, safe = SafePointer<Editor> (this)]
    {
        if (safe == nullptr || safe->root->painted || ! safe->isShowing() || safe->getPeer() == nullptr || safe->getPeer()->isMinimised())
            return;
        safe->ctx.session.settings->file.setValue ("softwareRendering", true);
        software();
    });
}

void Editor::frame()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - lastFrame < 14.0) // 60 pictures per second are enough on faster displays
        return;
    lastFrame = now;
    ctx.tuning = ctx.session.chain.tuner.analyse();
    ctx.live.call ([] (Live& l) { l.tick(); });
    root->bubble.tick();
    root->notice.tick();
}

bool Editor::keyPressed (const juce::KeyPress& k)
{
    const auto is = [&k] (int code, int mods) { return k == juce::KeyPress (code, mods, 0); };
    using M = juce::ModifierKeys;
    if (k.isKeyCode (juce::KeyPress::escapeKey) && root->panel != nullptr) root->close();
    else if (is ('z', M::ctrlModifier))                                    ctx.session.undo();
    else if (is ('y', M::ctrlModifier) || is ('z', M::ctrlModifier | M::shiftModifier)) ctx.session.redo();
    else if (is ('s', M::ctrlModifier))                                    ctx.open (makeSavePanel (ctx));
    else return false;
    return true;
}

} // namespace nyz::ui
