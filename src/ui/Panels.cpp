#include "Screens.h"
#include "../app/AudioHost.h"
#include "../app/Updater.h"
#include <numeric>

namespace nyz::ui
{

namespace
{

void caption (juce::Graphics& g, const char* text, juce::Rectangle<int> r, juce::Justification j = juce::Justification::centredLeft)
{
    g.setColour (colour::dim);
    g.setFont (font (12.5f));
    g.drawText (u8 (text), r, j);
}

/** Panel that follows the session. */
class SessionPanel : public Panel, private juce::ChangeListener
{
public:
    SessionPanel (Context& c, const char* title, int w, int h) : Panel (c, u8 (title), w, h) { ctx.session.changes.addChangeListener (this); }
    ~SessionPanel() override { ctx.session.changes.removeChangeListener (this); }
protected:
    virtual void refresh() = 0;
private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
};

// --- Tuner -----------------------------------------------------------------------------------------------------------

class TunerPanel final : public Panel, public Live
{
public:
    explicit TunerPanel (Context& c) : Panel (c, "Tuner", 560, 470)
    {
        // Two rows with the centre lines 398 and 432; the reference stands under the scale, between the other two groups.
        mute.setBounds (switchAt (24, 385, 150, 26));
        live.setBounds (switchAt (24, 419, 150, 26));
        cents.setBounds (400, 418, 66, 28);
        hertz.setBounds (470, 418, 66, 28);
        lower.setBounds (212, 418, 30, 28);
        higher.setBounds (318, 418, 30, 28);
        lower.setTitle ("Lower reference pitch");
        higher.setTitle ("Higher reference pitch");
        juce::StringArray items;
        const auto& all = Tuner::kTunings;
        for (int i = 0; i < (int) all.size(); ++i)
        {
            const auto& tuning = all[(size_t) i];
            juce::String strings;
            for (int k = 0; k < tuning.count; ++k)
                strings << (k == 0 ? ": " : " ") << noteName (tuning.strings[(size_t) k]);
            items.add (u8 (tuning.name) + strings);
            if (i == 0 || tuning.count != all[(size_t) i - 1].count)
                tunings.headings[i] = tuning.count > 0 ? juce::String (tuning.count) + " strings" : juce::String ("Any note");
            if (tunings.secondColumn == 0 && tuning.count == 5)
                tunings.secondColumn = i;
        }
        tunings.setItems (items, ctx.session.tuning);
        tunings.setTitle ("Tuning");
        tunings.setBounds (150, 18, 260, 32);
        tunings.onChange = [this] (int i) { ctx.session.setTuning (i); repaint(); };
        for (juce::Component* k : std::initializer_list<juce::Component*> { &tunings, &mute, &live, &cents, &hertz, &lower, &higher })
            addAndMakeVisible (k);

        auto& s = ctx.session;
        mute.setToggleState (s.tunerMute, juce::dontSendNotification);
        live.setToggleState (s.liveTuner, juce::dontSendNotification);
        mute.onClick = [this] { ctx.session.tunerMute = mute.getToggleState(); };
        live.onClick = [this] { ctx.session.liveTuner = live.getToggleState(); ctx.session.notify(); };
        const auto unit = [this] (bool h)
        {
            ctx.session.tunerInHertz = h;
            cents.setToggleState (! h, juce::dontSendNotification);
            hertz.setToggleState (h, juce::dontSendNotification);
        };
        cents.onClick = [unit] { unit (false); };
        hertz.onClick = [unit] { unit (true); };
        unit (s.tunerInHertz);
        lower.onClick = [this] { ctx.session.setTunerReference (ctx.session.tunerReference - 1.0f); repaint(); };
        higher.onClick = [this] { ctx.session.setTunerReference (ctx.session.tunerReference + 1.0f); repaint(); };
        ctx.live.add (this);
    }

    ~TunerPanel() override
    {
        ctx.live.remove (this);
        ctx.session.tunerMute = false; // nobody should wonder later why there is no sound
    }

    void tick() override
    {
        mute.setToggleState (ctx.session.tunerMute, juce::dontSendNotification); // a pedal may switch it too
        repaint (0, 54, getWidth(), 326);
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        const auto& t = ctx.tuning;
        const bool tuned = t.valid && std::abs (t.stringCents) <= 3.0f;
        const auto accent = ! t.valid ? colour::dim : tuned ? colour::reed : colour::lamp;

        const juce::Point<float> c (280.0f, 346.0f);
        const float radius = 232.0f, reach = 0.72f;
        for (int k = -50; k <= 50; k += 5)
        {
            const float a = reach * (float) k / 50.0f;
            const bool big = k % 25 == 0;
            g.setColour (k == 0 ? (tuned ? colour::reed : colour::ink) : big ? colour::dim : colour::line.brighter (0.2f));
            g.drawLine ({ c.getPointOnCircumference (radius, a), c.getPointOnCircumference (radius - (big ? 20.0f : 11.0f), a) }, k == 0 ? 3.0f : 1.6f);
        }
        g.setFont (font (11.0f));
        g.setColour (colour::dim);
        for (int k : { -50, 50 })
            g.drawText ((k > 0 ? "+" : u8 ("−")) + juce::String (std::abs (k)), juce::Rectangle<float> (36.0f, 14.0f).withCentre (c.getPointOnCircumference (radius + 14.0f, reach * (float) k / 50.0f)), juce::Justification::centred);
        if (t.valid)
        {
            const float a = reach * juce::jlimit (-1.0f, 1.0f, t.cents / 50.0f);
            g.setColour (accent);
            g.drawLine ({ c.getPointOnCircumference (radius - 26.0f, a), c.getPointOnCircumference (radius - 112.0f, a) }, 3.4f);
        }

        g.setColour (t.valid ? (tuned ? colour::reed : colour::ink) : colour::dim);
        g.setFont (font (64.0f, Weight::semibold));
        g.drawText (t.valid ? noteName (t.midiNote) : u8 ("–"), juce::Rectangle<float> (180.0f, 76.0f).withCentre ({ 280.0f, 276.0f }), juce::Justification::centred);
        g.setFont (font (14.0f, Weight::medium));
        g.setColour (colour::dim);
        if (t.valid)
            g.drawText (ctx.session.tunerInHertz ? juce::String (t.frequency, 1) + " Hz"
                                                 : (t.cents > 0.0f ? "+" : t.cents < 0.0f ? u8 ("−") : juce::String()) + juce::String (std::abs (t.cents), 1) + " ct",
                        juce::Rectangle<float> (160.0f, 20.0f).withCentre ({ 280.0f, 324.0f }), juce::Justification::centred);
        g.setColour (accent);
        g.drawText (u8 (! t.valid ? "Play a string" : tuned ? "In tune" : t.stringCents < 0.0f ? "Tune up" : "Tune down"),
                    juce::Rectangle<float> (300.0f, 20.0f).withCentre ({ 280.0f, 350.0f }), juce::Justification::centred);

        const auto& strings = Tuner::kTunings[(size_t) ctx.session.tuning];
        for (int i = 0; i < strings.count; ++i)
        {
            const bool on = t.valid && t.string == i && std::abs (t.stringCents) < 350.0f;
            const auto r = juce::Rectangle<float> (34.0f, 34.0f).withCentre ({ 280.0f + 44.0f * ((float) i - 0.5f * (float) (strings.count - 1)), 92.0f });
            g.setColour (on ? (tuned ? colour::reed : colour::lamp) : colour::field);
            g.fillEllipse (r);
            g.setColour (on ? colour::ground : colour::dim);
            g.setFont (font (14.0f, Weight::semibold));
            g.drawText (noteName (strings.strings[(size_t) i]), r, juce::Justification::centred);
        }

        g.setColour (colour::ink);
        g.setFont (font (13.0f, Weight::medium));
        g.drawText (juce::String (juce::roundToInt (ctx.session.tunerReference)) + " Hz", 244, 418, 72, 28, juce::Justification::centred);
        caption (g, "Reference A", { 212, 388, 136, 20 }, juce::Justification::centred);
        caption (g, "Units", { 400, 388, 136, 20 }, juce::Justification::centred);
    }

private:
    Toggle mute { "Mute" }, live { "Live tuner" };
    Chooser tunings;
    Button cents { "Cents", {}, Button::Look::outline }, hertz { "Hertz", {}, Button::Look::outline },
           lower { {}, Icon::minus }, higher { {}, Icon::plus };
};

// --- Metronome -------------------------------------------------------------------------------------------------------

class MetronomePanel final : public SessionPanel, public Live
{
public:
    explicit MetronomePanel (Context& c) : SessionPanel (c, "Metronome", 460, 374), tempo (c)
    {
        play.setBounds (24, 138, 120, 40);
        tempo.setBounds (164, 138, 110, 40);
        tap.setBounds (284, 138, 80, 40);
        tap.setTriggeredOnMouseDown (true);

        // Quarter notes in the first column, eighths in the second, short bars first.
        const auto& all = Metronome::kSignatures;
        std::iota (order.begin(), order.end(), 0);
        std::stable_sort (order.begin(), order.end(), [&all] (int a, int b)
        {
            const auto rank = [&all] (int i) { const auto& s = all[(size_t) i]; return std::make_tuple (s.eighths, s.beats % 3 != 0 && s.eighths, s.beats); };
            return rank (a) < rank (b);
        });
        juce::StringArray names;
        for (int i : order)
            names.add (all[(size_t) i].name);
        signature.setItems (names, -1);
        signature.secondColumn = (int) std::count_if (all.begin(), all.end(), [] (auto& s) { return ! s.eighths; });
        signature.setTitle ("Time signature");
        signature.setBounds (164, 200, 200, 34);
        signature.onChange = [this] (int i) { ctx.session.signature = order[(size_t) i]; };

        sound.setItems (juce::StringArray (Metronome::kSounds.data(), (int) Metronome::kSounds.size()), -1);
        sound.setTitle ("Metronome sound");
        sound.setBounds (164, 250, 200, 34);
        sound.onChange = [this] (int i) { ctx.session.clickSound = i; };

        volume.setBounds (158, 303, 230, 28);
        volume.setValue (ctx.session.clickVolume.load());
        volume.onChange = [this] (float v) { ctx.session.clickVolume = v; repaint(); };
        play.onClick = [this] { ctx.session.metronomeOn = ! ctx.session.metronomeOn; };
        tap.onClick = [this] { ctx.session.tapTempo(); };
        for (juce::Component* k : std::initializer_list<juce::Component*> { &play, &tempo, &tap, &signature, &sound, &volume })
            addAndMakeVisible (k);
        ctx.live.add (this);
        tick();
    }
    ~MetronomePanel() override { ctx.live.remove (this); }

    void tick() override
    {
        const bool on = ctx.session.metronomeOn;
        play.setToggleState (on, juce::dontSendNotification);
        play.setButtonText (u8 (on ? "Stop" : "Start"));
        play.setIcon (on ? Icon::stop : Icon::play);
        const int row = (int) (std::find (order.begin(), order.end(), ctx.session.signature.load()) - order.begin());
        if (row != signature.getSelected())
            signature.setSelected (row);
        if (ctx.session.clickSound != sound.getSelected())
            sound.setSelected (ctx.session.clickSound);
        const int now = ctx.session.chain.metronome.currentBeat() + 16 * ctx.session.signature;
        if (now != beat)
        {
            beat = now;
            repaint (0, 60, getWidth(), 70);
        }
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        const auto& bar = Metronome::signature (ctx.session.signature);
        const int n = bar.beats, now = ctx.session.chain.metronome.currentBeat();
        const float pitch = juce::jmin (44.0f, ((float) getWidth() - 48.0f) / (float) n);
        for (int i = 0; i < n; ++i)
        {
            const float x = 0.5f * (float) getWidth() + pitch * ((float) i - 0.5f * (float) (n - 1));
            const float size = i == 0 ? 26.0f : bar.startsGroup (i) || ! bar.eighths ? 20.0f : 13.0f;
            const auto r = juce::Rectangle<float> (size, size).withCentre ({ x, 94.0f });
            g.setColour (i == now ? colour::lamp : colour::field);
            g.fillEllipse (r);
            g.setColour (i == now ? colour::lamp : colour::line.brighter (0.2f));
            g.drawEllipse (r.reduced (0.5f), 1.2f);
        }
        caption (g, "Time signature", { 24, 200, 120, 34 });
        caption (g, "Sound", { 24, 250, 120, 34 });
        caption (g, "Volume", { 24, 303, 120, 28 });
        g.setColour (colour::ink);
        g.drawText (juce::String (juce::roundToInt (ctx.session.clickVolume.load())).replace ("-", u8 ("−")) + " dB", 390, 303, 54, 28, juce::Justification::centredLeft);
    }

private:
    void refresh() override { tick(); }
    Button play { "Start", Icon::play }, tap { "Tap", {}, Button::Look::outline };
    TempoField tempo;
    std::array<int, Metronome::kSignatures.size()> order {}; // rows of the list
    Chooser signature, sound;
    Slide volume { "Metronome volume", -40.0f, 0.0f, 1.0f };
    int beat = -99;
};

// --- History ---------------------------------------------------------------------------------------------------------

class HistoryPanel final : public SessionPanel
{
public:
    explicit HistoryPanel (Context& c) : SessionPanel (c, "History", 480, 470), list (34)
    {
        list.setBounds (16, 62, 448, 390);
        list.setTitle ("History");
        list.count = [this] { return (int) ctx.session.history().size(); };
        list.name = [this] (int row) { return step (row).text; };
        list.click = [this] (int row, juce::Point<int>, int) { ctx.session.goTo ((int) ctx.session.history().size() - 1 - row); };
        list.draw = [this] (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over)
        {
            const int index = (int) ctx.session.history().size() - 1 - row, now = ctx.session.historyIndex();
            if (over || index == now)
            {
                g.setColour (colour::field);
                g.fillRoundedRectangle (r.reduced (2.0f, 1.0f), 6.0f);
            }
            if (index == now)
            {
                g.setColour (colour::lamp);
                g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ r.getX() + 14.0f, r.getCentreY() }));
            }
            g.setColour (index > now ? colour::dim.withAlpha (0.6f) : colour::ink);
            g.setFont (font (13.0f));
            g.drawText (step (row).text, r.withTrimmedLeft (28.0f).withTrimmedRight (72.0f), juce::Justification::centredLeft);
            g.setColour (colour::dim);
            g.setFont (font (11.5f));
            g.drawText (step (row).time.formatted ("%H:%M:%S"), r.withTrimmedRight (12.0f), juce::Justification::centredRight);
        };
        addAndMakeVisible (list);
        refresh();
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        if (ctx.session.history().size() <= 1)
        {
            g.setColour (colour::dim);
            g.setFont (font (14.0f));
            g.drawText ("No changes yet", getLocalBounds(), juce::Justification::centred);
        }
    }

private:
    const Session::Step& step (int row) const { return ctx.session.history()[(size_t) juce::jmax (0, (int) ctx.session.history().size() - 1 - row)]; } // newest on top
    void refresh() override
    {
        list.setVisible (ctx.session.history().size() > 1);
        list.updateContent();
        list.repaint();
        repaint();
    }
    List list;
};

// --- Presets ---------------------------------------------------------------------------------------------------------

class PresetPanel final : public SessionPanel, private juce::Timer
{
public:
    PresetPanel (Context& c, PresetTab first) : SessionPanel (c, "Presets", kWide, kHigh), list (40)
    {
        mine.setBounds (128, 16, 110, 30);
        online.setBounds (244, 16, 100, 30);
        mine.onClick = [this] { show (PresetTab::mine); };
        online.onClick = [this] { show (PresetTab::tones); };
        search.setBounds (24, 62, 380, 32);
        search.setFont (font (13.5f));
        search.setIndents (12, 8);
        search.setTextToShowWhenEmpty ("Search by name or tag", colour::dim);
        search.setTitle ("Search presets");
        search.onTextChange = [this] { filter(); };
        search.onEscapeKey = [this] { ctx.closePanel(); };
        likes.setBounds (416, 62, 120, 32);
        likes.setClickingTogglesState (true);
        likes.onClick = [this] { filter(); };
        exporter.setBounds (546, 62, 90, 32);
        exporter.onClick = [this] { saveFile(); };
        list.setTitle ("Presets");
        list.count = [this] { return (int) rows.size(); };
        list.name = [this] (int row) { return juce::isPositiveAndBelow (row, (int) rows.size()) ? rows[(size_t) row].name : juce::String(); };
        list.click = [this] (int row, juce::Point<int> at, int width)
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;
            const auto p = rows[(size_t) row];
            if (at.x > width - 46)
                ctx.session.setFavourite (p.id, ! ctx.session.favourite (p.id));
            else if (const auto error = ctx.session.loadPreset (p.id); error.isNotEmpty())
                ctx.notice (error);
        };
        list.draw = [this] (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over)
        {
            const auto& p = rows[(size_t) row];
            const auto* now = ctx.session.currentPreset();
            const bool active = now != nullptr && now->id == p.id;
            if (over || active)
            {
                g.setColour (colour::field);
                g.fillRoundedRectangle (r.reduced (2.0f, 1.0f), 6.0f);
            }
            if (active)
            {
                g.setColour (colour::lamp);
                g.fillRoundedRectangle (r.withWidth (3.0f).reduced (0.0f, 9.0f).translated (6.0f, 0.0f), 1.5f);
            }
            const bool liked = ctx.session.favourite (p.id);
            drawIcon (g, liked ? Icon::heartFull : Icon::heart, r.removeFromRight (44.0f).withSizeKeepingCentre (18.0f, 18.0f), liked ? colour::lamp : colour::dim);
            g.setColour (colour::ink);
            g.setFont (font (14.0f, Weight::medium));
            g.drawText (p.name, r.withTrimmedLeft (20.0f).withWidth (300.0f), juce::Justification::centredLeft);
            g.setColour (colour::dim);
            g.setFont (font (12.0f));
            g.drawText ((p.factory ? juce::String ("factory") : juce::String ("user")) + (p.tags.isEmpty() ? juce::String() : u8 ("  ·  ") + p.tags.joinIntoString (", ")),
                        r.withTrimmedLeft (330.0f), juce::Justification::centredLeft);
        };
        for (juce::Component* k : std::initializer_list<juce::Component*> { &mine, &online, &search, &likes, &exporter, &list })
            addAndMakeVisible (k);
        ctx.session.rescanIfChanged();
        refresh();
        show (first);
        startTimer (1000);
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        if (rows.empty() && tones == nullptr)
        {
            g.setColour (colour::dim);
            g.setFont (font (14.0f));
            g.drawText (u8 (likes.getToggleState() && search.isEmpty() ? "No favourites yet: click the heart next to a name" : "Nothing found"),
                        list.getBounds(), juce::Justification::centred);
        }
    }

private:
    static constexpr int kWide = 660, kHigh = 550;

    void timerCallback() override { ctx.session.rescanIfChanged(); }

    /** The own presets or TONE3000, which needs more room. */
    void show (PresetTab tab)
    {
        const bool own = tab == PresetTab::mine;
        mine.setToggleState (own, juce::dontSendNotification);
        online.setToggleState (! own, juce::dontSendNotification);
        if (own == (tones == nullptr))
            return;
        tones = own ? nullptr : makeToneTab (ctx, tab == PresetTab::missingTone);
        for (juce::Component* k : std::initializer_list<juce::Component*> { &search, &likes, &exporter, &list })
            k->setVisible (own);
        for (auto& b : chips)
            b->setVisible (own);
        const auto centre = getBounds().getCentre();
        setSize (own ? kWide : kToneTabWidth, own ? kHigh : kToneTabHeight + 56);
        setCentrePosition (centre);
        if (tones != nullptr)
        {
            tones->setTopLeftPosition (0, 56);
            addAndMakeVisible (*tones);
        }
        repaint();
    }

    void refresh() override
    {
        const auto now = ctx.session.allTags();
        if (now != tags)
        {
            tags = now;
            chips.clear();
            int x = 24, y = 104;
            for (auto& t : tags)
            {
                const int w = juce::roundToInt (textWidth (font (12.5f, Weight::medium), t)) + 24;
                if (x + w > 636)
                {
                    if (y > 104)
                        break; // two rows; the search finds the rest
                    x = 24;
                    y += 34;
                }
                auto& b = chips.emplace_back (std::make_unique<Button> (t, std::optional<Icon>(), Button::Look::outline));
                b->setClickingTogglesState (true);
                b->setBounds (x, y, w, 28);
                b->onClick = [this] { filter(); };
                addChildComponent (*b);
                b->setVisible (tones == nullptr);
                x += w + 6;
            }
            list.setBounds (16, y + 40, 628, 390 - y + 104);
        }
        filter();
    }

    void filter()
    {
        const auto wanted = search.getText().trim();
        rows.clear();
        for (auto& p : ctx.session.presets())
        {
            bool fits = wanted.isEmpty() || p.name.containsIgnoreCase (wanted) || p.tags.joinIntoString (" ").containsIgnoreCase (wanted);
            fits = fits && (! likes.getToggleState() || ctx.session.favourite (p.id));
            for (auto& b : chips)
                fits = fits && (! b->getToggleState() || p.tags.contains (b->getButtonText(), true));
            if (fits)
                rows.push_back (p);
        }
        list.updateContent();
        list.repaint();
        repaint();
    }

    void saveFile()
    {
        const auto* p = ctx.session.currentPreset();
        chooser = std::make_unique<juce::FileChooser> ("Export preset", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                      .getChildFile (juce::File::createLegalFileName (p != nullptr ? p->name : juce::String ("Preset")) + ".nyzyna"), "*.nyzyna");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = SafePointer<PresetPanel> (this)] (const juce::FileChooser& f)
        {
            if (safe == nullptr || f.getResult() == juce::File())
                return;
            const auto error = safe->ctx.session.exportPreset (f.getResult());
            safe->ctx.notice (error.isEmpty() ? juce::String ("Preset exported") : error);
        });
    }

    Button mine { "My presets", {}, Button::Look::outline }, online { "TONE3000", {}, Button::Look::outline };
    std::unique_ptr<juce::Component> tones; // while its tab is open
    juce::TextEditor search;
    Button likes { "Favourites", Icon::heart, Button::Look::outline }, exporter { "Export", {}, Button::Look::outline };
    juce::StringArray tags;
    std::vector<std::unique_ptr<Button>> chips;
    std::vector<Session::Preset> rows;
    List list;
    std::unique_ptr<juce::FileChooser> chooser;
};

class SavePanel final : public Panel
{
public:
    SavePanel (Context& c, const juce::String& suggestion) : Panel (c, "Save Preset", 460, 262)
    {
        const auto* p = ctx.session.currentPreset();
        for (auto* e : { &name, &tags })
        {
            e->setFont (font (13.5f));
            e->setIndents (12, 8);
            e->onEscapeKey = [this] { ctx.closePanel(); };
            e->onReturnKey = [this] { store(); };
            addAndMakeVisible (*e);
        }
        name.setTitle ("Name");
        tags.setTitle ("Tags");
        name.setBounds (24, 84, 412, 34);
        tags.setBounds (24, 150, 412, 34);
        tags.setTextToShowWhenEmpty ("for example: rock, pick", colour::dim);
        if (p != nullptr)
        {
            name.setText (p->factory ? p->name + " (mine)" : p->name, false);
            tags.setText (p->tags.joinIntoString (", "), false);
        }
        if (suggestion.isNotEmpty())
        {
            name.setText (suggestion.substring (0, 80).trim(), false);
            tags.clear();
        }
        name.onTextChange = [this] { ask ({}); };
        save.setBounds (316, 208, 120, 34);
        save.onClick = [this] { store(); };
        addAndMakeVisible (save);
    }

    void visibilityChanged() override { focusName(); }
    void parentHierarchyChanged() override { focusName(); }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        caption (g, "Name", { 24, 60, 200, 22 });
        caption (g, "Tags, separated by commas", { 24, 126, 200, 22 });
        g.setColour (colour::lamp);
        g.setFont (font (13.0f));
        g.drawFittedText (question, 24, 204, 280, 42, juce::Justification::centredLeft, 2);
    }

private:
    void focusName()
    {
        juce::MessageManager::callAsync ([safe = SafePointer<SavePanel> (this)]
        {
            if (safe != nullptr && safe->isShowing())
            {
                safe->name.grabKeyboardFocus();
                safe->name.selectAll();
            }
        });
    }

    /** The next press replaces this file. No file: nothing to ask. */
    void ask (const juce::File& file)
    {
        taken = file;
        question = {};
        if (file != juce::File())
        {
            question = file.getFileNameWithoutExtension();
            for (auto& p : ctx.session.presets())
                if (p.file == file)
                    question = p.name; // may be spelled differently
            question = "The preset \"" + question + "\" already exists.";
        }
        save.setButtonText (question.isEmpty() ? "Save" : "Replace");
        repaint();
    }

    void store()
    {
        if (const auto file = Session::presetFile (name.getText()); file.existsAsFile() && file != taken)
        {
            ask (file);
            return;
        }
        juce::StringArray list;
        list.addTokens (tags.getText(), ",;", {});
        list.trim();
        list.removeEmptyStrings();
        list.removeDuplicates (true);
        const auto error = ctx.session.savePreset (name.getText().trim(), list);
        ctx.notice (error.isEmpty() ? juce::String ("Saved") : error);
        if (error.isEmpty())
            ctx.closePanel();
    }

    juce::TextEditor name, tags;
    Button save { "Save", Icon::check };
    juce::File taken;
    juce::String question;
};

// --- MIDI ------------------------------------------------------------------------------------------------------------

class MidiPanel final : public SessionPanel, public Live
{
public:
    explicit MidiPanel (Context& c) : SessionPanel (c, "MIDI", 720, 480), list (38)
    {
        juce::StringArray names;
        for (auto& a : Session::kActions)
        {
            targets.add (a.id);
            names.add (u8 (a.name));
        }
        for (int i = 0; i < Pid::count; ++i)
            if (const juce::String id (kParams[(size_t) i].id); id.endsWith (".on") || id == "drive.distortion")
            {
                targets.add (id);
                names.add (names::full (i));
            }
        what.setBounds (24, 62, 330, 32);
        what.setTitle ("What to control");
        what.setItems (names, 0);
        learn.setBounds (364, 62, 130, 32);
        learn.onClick = [this]
        {
            auto& s = ctx.session;
            s.learn (s.learning().isEmpty() ? targets[juce::jmax (0, what.getSelected())] : juce::String());
        };
        list.setBounds (16, 134, 688, 300);
        list.setTitle ("MIDI assignments");
        list.count = [this] { return (int) ctx.session.midiRules().size(); };
        list.name = [this] (int row) { return Session::targetName (ctx.session.midiRules()[(size_t) row].target); };
        list.draw = [this] (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over) { drawRule (g, row, r, over); };
        list.click = [this] (int row, juce::Point<int> at, int width) { clickRule (row, at.x, width); };
        for (juce::Component* k : std::initializer_list<juce::Component*> { &what, &learn, &list })
            addAndMakeVisible (k);
        ctx.live.add (this);
        refresh();
    }

    ~MidiPanel() override
    {
        ctx.live.remove (this);
        ctx.session.learn ({});
    }

    void tick() override
    {
        if (++wait < 6)
            return;
        wait = 0;
        if (const auto now = ctx.session.lastMidiText(); now != last)
        {
            last = now;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        const bool learning = ctx.session.learning().isNotEmpty();
        g.setFont (font (12.5f));
        g.setColour (learning ? colour::lamp : colour::dim);
        g.drawText (learning ? juce::String ("Waiting for a pedal or knob: ") + Session::targetName (ctx.session.learning())
                             : last.isEmpty() ? juce::String ("No MIDI messages yet") : juce::String ("Last message: ") + last,
                    24, 104, 670, 22, juce::Justification::centredLeft);
        if (ctx.session.midiRules().empty())
        {
            g.setColour (colour::dim);
            g.setFont (font (14.0f));
            g.drawFittedText (u8 ("No assignments yet.\nChoose what to control, press Learn and step on a pedal of your controller.\n"
                                  "Right-click any knob to assign it."),
                              list.getBounds().reduced (60, 40), juce::Justification::centred, 5);
        }
        caption (g, "An unassigned Program Change selects the preset with that number.", { 24, 444, 600, 22 });
    }

private:
    void drawRule (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over) const
    {
        const auto& rule = ctx.session.midiRules()[(size_t) row];
        if (over)
        {
            g.setColour (colour::field);
            g.fillRoundedRectangle (r.reduced (2.0f, 1.0f), 6.0f);
        }
        g.setFont (font (13.5f, Weight::medium));
        g.setColour (colour::ink);
        g.drawText (Session::targetName (rule.target), r.withTrimmedLeft (12.0f).withWidth (240.0f), juce::Justification::centredLeft);
        g.setFont (font (13.0f));
        g.drawText (Session::messageName (rule.type, rule.number), r.withTrimmedLeft (260.0f).withWidth (90.0f), juce::Justification::centredLeft);
        g.setColour (colour::dim);
        g.drawText (rule.channel == 0 ? juce::String ("all channels") : juce::String ("channel ") + juce::String (rule.channel), r.withTrimmedLeft (356.0f).withWidth (100.0f), juce::Justification::centredLeft);
        g.drawText (u8 (rule.mode == Session::MidiRule::press ? "every press toggles" : "follows the control"), r.withTrimmedLeft (466.0f).withWidth (150.0f), juce::Justification::centredLeft);
        drawIcon (g, Icon::trash, r.removeFromRight (42.0f).withSizeKeepingCentre (17.0f, 17.0f), over ? colour::clip : colour::dim);
    }

    void clickRule (int row, int x, int width)
    {
        auto rules = ctx.session.midiRules();
        if (! juce::isPositiveAndBelow (row, (int) rules.size()))
            return;
        if (x > width - 46)
        {
            rules.erase (rules.begin() + row);
            ctx.session.setMidiRules (std::move (rules));
        }
        else if (x >= 456)
        {
            auto& m = rules[(size_t) row].mode;
            m = m == Session::MidiRule::press ? Session::MidiRule::follow : Session::MidiRule::press;
            ctx.session.setMidiRules (std::move (rules));
        }
        else if (x >= 350)
        {
            juce::PopupMenu menu;
            menu.setLookAndFeel (&getLookAndFeel());
            for (int i = 0; i <= 16; ++i)
                menu.addItem (i + 1, i == 0 ? juce::String ("All channels") : juce::String (i), true, i == rules[(size_t) row].channel);
            menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe = SafePointer<MidiPanel> (this), row] (int choice)
            {
                if (safe == nullptr || choice == 0)
                    return;
                auto list = safe->ctx.session.midiRules();
                if (row < (int) list.size())
                {
                    list[(size_t) row].channel = choice - 1;
                    safe->ctx.session.setMidiRules (std::move (list));
                }
            });
        }
    }

    void refresh() override
    {
        const bool learning = ctx.session.learning().isNotEmpty();
        learn.setToggleState (learning, juce::dontSendNotification);
        learn.setButtonText (u8 (learning ? "Cancel" : "Learn"));
        list.setVisible (! ctx.session.midiRules().empty());
        list.updateContent();
        list.repaint();
        repaint();
    }

    juce::StringArray targets;
    Chooser what;
    Button learn { "Learn" };
    List list;
    juce::String last;
    int wait = 0;
};

// --- Settings --------------------------------------------------------------------------------------------------------

/** Drawing through the processor for machines whose graphics driver misbehaves. */
class RenderSwitch final : public juce::Component
{
public:
    explicit RenderSwitch (Context& c) : ctx (c)
    {
        fast.setToggleState (! ctx.session.settings->file.getBoolValue ("softwareRendering"), juce::dontSendNotification);
        fast.onClick = [this]
        {
            const bool on = fast.getToggleState();
            ctx.session.settings->file.setValue ("softwareRendering", ! on);
            if (auto* peer = getPeer())
                for (int i = 0; i < peer->getAvailableRenderingEngines().size(); ++i)
                    if ((peer->getAvailableRenderingEngines()[i] == "Software Renderer") != on)
                        peer->setCurrentRenderingEngine (i);
        };
        addAndMakeVisible (fast);
    }
    void resized() override { fast.setBounds (getLocalBounds()); }
private:
    Context& ctx;
    Toggle fast { "Hardware graphics (turn off if the window stays empty or flickers)" };
};

/** Version of the program and the way to the next one. */
class UpdateRow final : public juce::Component, public Live, private juce::ChangeListener
{
public:
    UpdateRow (Context& c, Updater& u) : ctx (c), updater (u)
    {
        main.onClick = [this]
        {
            pressed = true;
            if (updater.state() == Updater::State::ready)
            {
                updater.restartWanted = true;
                juce::JUCEApplicationBase::quit();
            }
            else if (updater.state() == Updater::State::available && updater.canInstall())
                updater.install();
            else
                updater.check();
        };
        page.onClick = [] { juce::URL (Updater::kPage).launchInDefaultBrowser(); };
        addAndMakeVisible (main);
        addChildComponent (page);
        ctx.live.add (this);
        updater.changes.addChangeListener (this);
        changeListenerCallback (nullptr);
    }
    ~UpdateRow() override
    {
        updater.changes.removeChangeListener (this);
        ctx.live.remove (this);
    }

    void resized() override
    {
        auto r = getLocalBounds().withSizeKeepingCentre (getWidth(), 32);
        main.setBounds (r.removeFromRight (150));
        r.removeFromRight (8);
        page.setBounds (r.removeFromRight (124));
    }

    void tick() override
    {
        if (updater.state() == Updater::State::downloading)
            repaint();
    }

    void paint (juce::Graphics& g) override
    {
        using S = Updater::State;
        const auto s = updater.state();
        const juce::String mine = "Version " + updater.current();
        juce::String title = mine, more;
        switch (s)
        {
            case S::idle:        more = "Press the button to ask GitHub for a new version."; break;
            case S::checking:    more = u8 ("Asking GitHub…"); break;
            case S::latest:      more = "You have the latest version."; break;
            case S::available:   title = "Version " + updater.version() + " is available"; more = "VST3 plug-in: in the ZIP on the download page."; break;
            case S::downloading: title = "Downloading version " + updater.version(); more = juce::String (juce::roundToInt (100.0f * updater.progress())) + " %"; break;
            case S::ready:       title = "Version " + updater.version() + " is installed"; more = "Restart Nyzyna to use it."; break;
            case S::failed:      more = updater.problem(); break;
        }
        auto r = getLocalBounds().withRight ((page.isVisible() ? page.getX() : main.getX()) - 12).withSizeKeepingCentre ((page.isVisible() ? page.getX() : main.getX()) - 12, more.containsChar ('\n') ? 54 : 38);
        g.setColour (colour::ink);
        g.setFont (font (14.0f, Weight::medium));
        g.drawText (title, r.removeFromTop (20), juce::Justification::centredLeft);
        g.setColour (s == S::failed && pressed ? colour::clip : s == S::latest || s == S::ready ? colour::reed : colour::dim);
        g.setFont (font (12.5f));
        g.drawFittedText (more, r, juce::Justification::topLeft, 2);
    }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        using S = Updater::State;
        const auto s = updater.state();
        const bool fits = s == S::available && updater.canInstall();
        main.setButtonText (s == S::ready ? "Restart" : fits ? "Update" : "Check for updates");
        main.setEnabled (! updater.busy());
        page.setVisible (s == S::available || (s == S::failed && Updater::newer (updater.version(), updater.current())));
        repaint();
    }

    Context& ctx;
    Updater& updater;
    bool pressed = false; // a player without the internet, who only opened the settings, gets no alarm
    Button main { "Check for updates" }, page { "Download page", {}, Button::Look::outline };
};

/** The account at TONE3000. */
class ToneRow final : public juce::Component, private juce::ChangeListener
{
public:
    explicit ToneRow (Context& c) : ctx (c), tones (c.session.tones())
    {
        button.setTitle ("TONE3000 account");
        button.onClick = [this]
        {
            if (tones.state() == Tone3000::State::signedIn)
                return tones.signOut();
            juce::MessageManager::callAsync ([safe = SafePointer<ToneRow> (this)] // the panel around this button closes
            {
                if (safe != nullptr)
                    safe->ctx.open (makePresetPanel (safe->ctx, PresetTab::tones));
            });
        };
        addAndMakeVisible (button);
        tones.changes.addChangeListener (this);
        tones.look();
        changeListenerCallback (nullptr);
    }
    ~ToneRow() override { tones.changes.removeChangeListener (this); }

    void resized() override { button.setBounds (getLocalBounds().removeFromRight (150).withSizeKeepingCentre (150, 32)); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().withRight (button.getX() - 12).withSizeKeepingCentre (button.getX() - 12, 38);
        const bool in = tones.state() == Tone3000::State::signedIn;
        g.setColour (colour::ink);
        g.setFont (font (14.0f, Weight::medium));
        g.drawText ("TONE3000", r.removeFromTop (20), juce::Justification::centredLeft);
        g.setColour (in ? colour::reed : colour::dim);
        g.setFont (font (12.5f));
        g.drawText (! in ? juce::String ("Models of real amps, found and loaded in Presets.") : tones.user().isEmpty() ? juce::String ("You are signed in.") : "Signed in as @" + tones.user() + ".",
                    r, juce::Justification::centredLeft);
    }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        button.setButtonText (tones.state() == Tone3000::State::signedIn ? juce::String ("Sign out") : u8 ("Sign in…"));
        repaint();
    }

    Context& ctx;
    Tone3000& tones;
    Button button { "Sign in", {}, Button::Look::outline };
};

class AudioPanel final : public Panel, public Live, private juce::ChangeListener
{
public:
    AudioPanel (Context& c, AudioHost& a)
        : Panel (c, "Audio Settings", 640, c.session.updater != nullptr ? 676 : 602), host (a), level (c, [&a] { return a.inputPeak(); }), render (c)
    {
        Chooser* const all[] { &type, &output, &outputPair, &input, &channel, &rate, &buffer };
        for (int i = 0; i < kRows; ++i)
        {
            all[i]->setBounds (190, rowY (i), 330, 32);
            all[i]->setTitle (kNames[i]);
            all[i]->placeholder = juce::String ("None");
            addAndMakeVisible (*all[i]);
        }
        type.onChange = [this] (int i)
        {
            auto w = host.choice();
            w.type = types[i];
            const auto outs = host.outputs (w.type), ins = host.inputs (w.type);
            w.output = w.type == "ASIO" ? juce::String() : outs[0]; // an ASIO driver is opened only when the user names it
            if (w.type == "ASIO" || ! ins.contains (w.input)) // never a microphone that nobody chose
                w.input = juce::String();
            w.channel = 0;
            w.pair = false;
            w.rate = 0.0;
            w.buffer = 0;
            w.outputChannel = 0;
            if (w.type == "ASIO")
            {
                pending = w;
                refresh();
                ctx.notice ("Choose the ASIO device in the Output field");
                return;
            }
            use (w);
        };
        output.onChange = [this] (int i)
        {
            auto w = current();
            w.output = outputs[i];
            if (w.type == "ASIO")
                w.input = w.output;
            w.rate = 0.0;
            w.buffer = 0;
            w.outputChannel = 0;
            use (w);
        };
        outputPair.onChange = [this] (int i) { auto w = current(); w.outputChannel = 2 * i; use (w); };
        input.onChange = [this] (int i)
        {
            auto w = current();
            w.input = i == 0 ? juce::String() : (w.type == "ASIO" ? w.output : inputs[i - 1]);
            w.channel = 0;
            w.pair = false;
            use (w);
        };
        channel.onChange = [this] (int i)
        {
            auto w = current();
            const int n = host.inputChannels().size();
            w.pair = i >= n;
            w.channel = w.pair ? 2 * (i - n) : i;
            use (w);
        };
        rate.onChange = [this] (int i) { auto w = current(); w.rate = host.rates()[i]; use (w); };
        buffer.onChange = [this] (int i) { auto w = current(); w.buffer = host.buffers()[i]; use (w); };
        panel.setBounds (530, rowY (1), 86, 32);
        panel.onClick = [this] { host.showDriverPanel(); };
        addChildComponent (panel);
        level.setBounds (586, 160, 12, 160);
        addAndMakeVisible (level);
        render.setBounds (switchAt (24, 496, 560, 26));
        addAndMakeVisible (render);
        account.setBounds (24, 538, 592, 56);
        addAndMakeVisible (account);
        if (ctx.session.updater != nullptr)
        {
            update = std::make_unique<UpdateRow> (c, *ctx.session.updater);
            update->setBounds (24, 604, 592, 56);
            addAndMakeVisible (*update);
        }
        ctx.live.add (this);
        host.changes.addChangeListener (this);
        refresh();
    }

    ~AudioPanel() override
    {
        host.changes.removeChangeListener (this);
        ctx.live.remove (this);
    }

    void tick() override
    {
        if (++wait >= 30)
        {
            wait = 0;
            repaint (0, 330, getWidth(), 160);
        }
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        for (int i = 0; i < kRows; ++i)
            caption (g, kNames[i], { 24, rowY (i), 160, 32 });

        const auto box = juce::Rectangle<float> (24.0f, 338.0f, 592.0f, 142.0f);
        g.setColour (colour::ground);
        g.fillRoundedRectangle (box, 8.0f);
        auto r = box.toNearestInt().reduced (16, 12);
        const auto problem = host.problem();
        const bool ok = host.running() && problem.isEmpty();
        g.setFont (font (14.0f, Weight::medium));
        g.setColour (ok ? colour::reed : colour::clip);
        g.drawFittedText (ok ? juce::String ("Audio is running") : problem.isNotEmpty() ? problem : juce::String ("No audio device is open"), r.removeFromTop (ok ? 22 : 44), juce::Justification::topLeft, 2);
        g.setFont (font (13.0f));
        g.setColour (colour::ink);
        const auto number = [] (double v, int places) { return juce::String (v, places); };
        if (host.running())
        {
            g.drawText ("Latency: " + number (host.latencyMs(), 1) + " ms, buffer " + number (host.bufferMs(), 1) + " ms", r.removeFromTop (22), juce::Justification::centredLeft);
            g.drawText ("CPU load: " + juce::String (juce::roundToInt (host.load() * 100.0f)) + " %, dropouts: " + juce::String (host.dropouts()), r.removeFromTop (22), juce::Justification::centredLeft);
        }
        g.setColour (colour::dim);
        g.drawFittedText (u8 (host.choice().type != "ASIO" ? "To play live, choose the ASIO driver of your audio interface: it has the lowest latency."
                              : host.choice().buffer > 256 ? "This delay can be felt while playing: try a buffer of 64 or 128."
                                                           : "If you hear clicks, increase the buffer."), r, juce::Justification::bottomLeft, 2);
        caption (g, "Level", { 560, 322, 64, 16 }, juce::Justification::centred);
        g.setColour (colour::line);
        g.fillRect (24, 531, 592, 1);
        if (update != nullptr)
            g.fillRect (24, 599, 592, 1);
    }

private:
    static constexpr int kRows = 7;
    static constexpr const char* kNames[kRows] { "Driver", "Output", "Output channels", "Input", "Input channel", "Sample rate", "Buffer" };
    static constexpr int rowY (int i) { return 64 + 38 * i; }

    AudioHost::Choice current() const { return pending ? *pending : host.choice(); }

    void use (const AudioHost::Choice& w)
    {
        pending.reset();
        host.open (w); // the error shows up through host.problem()
        refresh();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }

    void refresh()
    {
        const auto w = current();
        types = host.types();
        outputs = host.outputs (w.type);
        inputs = host.inputs (w.type);
        const bool asio = w.type == "ASIO", open = ! pending && host.running();

        juce::StringArray typeNames;
        for (auto& t : types)
            typeNames.add (t == "Windows Audio" ? juce::String ("Windows Audio (shared)") : t.contains ("Exclusive") ? juce::String ("Windows Audio (exclusive)")
                           : t.contains ("Low Latency") ? juce::String ("Windows Audio (low latency)") : t);
        type.setItems (typeNames, types.indexOf (w.type));
        output.placeholder = juce::String ("Choose a device");
        output.setItems (outputs, outputs.indexOf (w.output));

        const auto pairs = open ? host.outputPairs() : juce::StringArray();
        outputPair.setItems (pairs, w.outputChannel / 2);
        outputPair.setEnabled (! pairs.isEmpty());

        juce::StringArray in { "No input (test bass only)" };
        if (asio)
            in.add ("Same device");
        else
            in.addArray (inputs);
        input.setItems (in, w.input.isEmpty() ? 0 : asio ? 1 : 1 + inputs.indexOf (w.input));

        juce::StringArray ch;
        if (open && w.input.isNotEmpty())
        {
            ch = host.inputChannels();
            const int n = ch.size();
            for (int i = 0; i + 1 < n; i += 2)
                ch.add ("Stereo pair " + juce::String (i + 1) + "/" + juce::String (i + 2));
        }
        channel.setItems (ch, w.pair ? host.inputChannels().size() + w.channel / 2 : w.channel);
        channel.setEnabled (! ch.isEmpty());

        juce::StringArray r, b;
        int rateNow = -1, bufferNow = -1;
        if (open)
        {
            for (const double x : host.rates())
            {
                if (std::abs (x - w.rate) < 1.0)
                    rateNow = r.size();
                r.add (juce::String (x / 1000.0, std::fmod (x, 1000.0) == 0.0 ? 0 : 1) + " kHz");
            }
            for (const int x : host.buffers())
            {
                if (x == w.buffer)
                    bufferNow = b.size();
                b.add (juce::String (x) + " (" + juce::String (1000.0 * x / juce::jmax (1.0, w.rate), 1) + " ms)");
            }
        }
        rate.setItems (r, rateNow);
        buffer.setItems (b, bufferNow);
        rate.setEnabled (! r.isEmpty());
        buffer.setEnabled (! b.isEmpty());
        panel.setVisible (open && asio && host.hasDriverPanel());
        repaint();
    }

    AudioHost& host;
    std::optional<AudioHost::Choice> pending;
    juce::StringArray types, outputs, inputs;
    Chooser type, output, outputPair, input, channel, rate, buffer;
    Button panel { "Driver", {}, Button::Look::outline };
    Meter level;
    RenderSwitch render;
    ToneRow account { ctx };
    std::unique_ptr<UpdateRow> update;
    int wait = 0;
};

class PluginSettingsPanel final : public Panel
{
public:
    explicit PluginSettingsPanel (Context& c) : Panel (c, "Settings", 600, 190), render (c)
    {
        render.setBounds (switchAt (24, 78, 552, 26));
        addAndMakeVisible (render);
    }
    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        caption (g, "Audio device, buffer and tempo are set by the host.", { 24, 122, 552, 24 });
    }
private:
    RenderSwitch render;
};

// --- About -----------------------------------------------------------------------------------------------------------

class AboutPanel final : public Panel
{
public:
    explicit AboutPanel (Context& c) : Panel (c, "About", 520, 340) {}
    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        drawMark (g, { 28.0f, 72.0f, 96.0f, 96.0f }, colour::ink);
        g.setColour (colour::ink);
        g.setFont (font (28.0f, Weight::semibold));
        g.drawText ("Nyzyna", 146, 78, 300, 40, juce::Justification::centredLeft);
        g.setFont (font (13.5f));
        g.setColour (colour::dim);
        g.drawText ("Bass guitar processor, version " JucePlugin_VersionString, 146, 122, 340, 22, juce::Justification::centredLeft);
        g.setColour (colour::ink);
        g.drawFittedText (u8 ("Free software under the GNU AGPLv3. No registration, no ads. It goes online only to look for updates when you open Settings, and for TONE3000.\n\n"
                              "All amps, cabinets and pedals are original models. No recordings of other devices were used.\n\n"
                              "Built with JUCE 9. Typeface: Geologica (SIL OFL 1.1). VST is a trademark of Steinberg Media Technologies GmbH."),
                          28, 188, 464, 134, juce::Justification::topLeft, 9);
    }
};

} // namespace

std::unique_ptr<Panel> makeTunerPanel (Context& c) { return std::make_unique<TunerPanel> (c); }
std::unique_ptr<Panel> makeMidiPanel (Context& c) { return std::make_unique<MidiPanel> (c); }
std::unique_ptr<Panel> makeMetronomePanel (Context& c) { return std::make_unique<MetronomePanel> (c); }
std::unique_ptr<Panel> makeHistoryPanel (Context& c) { return std::make_unique<HistoryPanel> (c); }
std::unique_ptr<Panel> makePresetPanel (Context& c, PresetTab tab) { return std::make_unique<PresetPanel> (c, tab); }

void openPresetFolder (Context& c)
{
    if (! Session::preparePresetFolder())
        c.notice ("Could not create the preset folder.");
    else if (! c.openFolder (Session::presetFolder()))
        c.notice ("Could not open " + Session::presetFolder().getFullPathName());
}
std::unique_ptr<Panel> makeSavePanel (Context& c, const juce::String& suggestion) { return std::make_unique<SavePanel> (c, suggestion); }
std::unique_ptr<Panel> makeAboutPanel (Context& c) { return std::make_unique<AboutPanel> (c); }
std::unique_ptr<Panel> makeSettingsPanel (Context& c)
{
    if (c.session.audio != nullptr)
        return std::make_unique<AudioPanel> (c, *c.session.audio);
    return std::make_unique<PluginSettingsPanel> (c);
}

} // namespace nyz::ui
