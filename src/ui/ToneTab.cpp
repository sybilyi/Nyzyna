#include "Screens.h"

namespace nyz::ui
{

namespace
{

using State = Tone3000::State;

juce::String count (int n)
{
    if (n < 1000)
        return juce::String (n);
    return n < 1000000 ? juce::String (n / 1000.0, n < 100000 ? 1 : 0) + "K" : juce::String (n / 1000000.0, 1) + "M";
}

juce::String plural (int n, const char* what) { return juce::String (n) + " " + what + (n == 1 ? "" : "s"); }

/** A word that can be clicked. The chosen one of several is underlined. */
class Link final : public juce::Button
{
public:
    explicit Link (const juce::String& text, float size = 13.5f) : juce::Button (text), height (size)
    {
        setMouseClickGrabsKeyboardFocus (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }
    int width() const { return juce::roundToInt (textWidth (font (height, Weight::medium), getButtonText())) + 12; }
    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (getToggleState() || over ? colour::lamp : quiet ? colour::dim : colour::ink);
        g.setFont (font (height, Weight::medium));
        g.drawText (getButtonText(), r, juce::Justification::centred);
        if (getToggleState())
            g.fillRoundedRectangle (r.withTop (r.getBottom() - 2.0f).reduced (6.0f, 0.0f), 1.0f);
        if (hasKeyboardFocus (false))
        {
            g.setColour (colour::lamp);
            g.drawRoundedRectangle (r.reduced (0.8f), 5.0f, 1.6f);
        }
    }
    bool quiet = false;
private:
    float height;
};

/** The second half of the Presets window: the player's account, the search, and the models of one set. */
class ToneTab final : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    ToneTab (Context& c, bool fetchMissing) : ctx (c), tones (c.session.tones()), missing (fetchMissing && c.session.captureMissing())
    {
        setTitle ("TONE3000 tab");
        setSize (kToneTabWidth, kToneTabHeight);

        // no account yet
        key.setTitle ("Key of TONE3000");
        key.setTextToShowWhenEmpty (u8 ("t3k_pub_…"), colour::dim);
        key.onReturnKey = [this] { saveKey(); };
        search.setTitle ("Search TONE3000");
        search.setTextToShowWhenEmpty ("Search by amp, maker or player", colour::dim);
        search.onTextChange = [this] { startTimer (700); }; // the site counts every question: not one for each letter
        search.onReturnKey = [this] { ask (1); };
        for (auto* e : { &key, &search })
        {
            e->setFont (font (13.5f));
            e->setIndents (12, 9);
            e->onEscapeKey = [this] { ctx.closePanel(); };
        }
        keyPage.onClick = [] { juce::URL (Tone3000::kSite + "/settings").launchInDefaultBrowser(); };
        keySave.onClick = [this] { saveKey(); };
        otherKey.onClick = [this] { tones.setKey ({}); };
        signIn.onClick = [this] { tones.signIn(); };
        pageAgain.onClick = [this] { tones.openPageAgain(); };
        cancel.onClick = [this] { tones.cancelSignIn(); };
        signOut.onClick = [this] { tones.signOut(); };
        otherKey.quiet = pageAgain.quiet = signOut.quiet = site.quiet = true;

        // lists
        for (int i = 0; i < (int) shelves.size(); ++i)
        {
            shelves[(size_t) i].onClick = [this, i] { shelf = (Tone3000::Shelf) i; page = {}; layOut(); ask (1); };
            addChildComponent (shelves[(size_t) i]);
        }
        for (int i = 0; i < (int) gears.size(); ++i)
        {
            gears[(size_t) i].onClick = [this, i] { gear = i; ask (1); };
            addChildComponent (gears[(size_t) i]);
        }
        before.setTitle ("Previous page");
        after.setTitle ("Next page");
        before.onClick = [this] { ask (page.page - 1); };
        after.onClick = [this] { ask (page.page + 1); };
        again.onClick = [this] { if (set) open (set->tone); else ask (asked); };
        list.setTitle ("Sets on TONE3000");
        list.count = [this] { return (int) page.tones.size(); };
        list.name = [this] (int row) { return known (row) ? page.tones[(size_t) row].title : juce::String(); };
        list.click = [this] (int row, juce::Point<int>, int) { if (known (row)) open (page.tones[(size_t) row]); };
        list.draw = [this] (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over) { drawTone (g, page.tones[(size_t) row], r, over); };

        // one set
        back.onClick = [this] { set.reset(); missing = false; ++question; error = {}; busy = false; if (! everAsked) ask (1); layOut(); };
        site.onClick = [this] { if (set && set->tone.page.startsWith (Tone3000::kSite + "/")) juce::URL::createWithoutParsing (set->tone.page).launchInDefaultBrowser(); };
        save.onClick = [this]
        {
            juce::MessageManager::callAsync ([safe = SafePointer<ToneTab> (this)] // the panel around this button closes
            {
                if (safe != nullptr)
                    safe->ctx.open (makeSavePanel (safe->ctx, safe->set ? safe->set->tone.title : juce::String()));
            });
        };
        models.setTitle ("Models of this set");
        models.count = [this] { return set ? (int) set->models.size() : 0; };
        models.name = [this] (int row) { return set && juce::isPositiveAndBelow (row, (int) set->models.size()) ? set->models[(size_t) row].name : juce::String(); };
        models.click = [this] (int row, juce::Point<int>, int) { play (row, false); };
        models.draw = [this] (juce::Graphics& g, int row, juce::Rectangle<float> r, bool over) { drawModel (g, set->models[(size_t) row], r, over); };

        for (juce::Component* k : std::initializer_list<juce::Component*> { &key, &keyPage, &keySave, &otherKey, &signIn, &pageAgain, &cancel, &signOut, &search, &list, &before, &after, &again, &back, &site, &save, &models })
            addChildComponent (k);
        tones.changes.addChangeListener (this);
        tones.pictures.addChangeListener (this);
        ctx.session.changes.addChangeListener (this);
        tones.look();
        start();
    }

    ~ToneTab() override
    {
        ctx.session.changes.removeChangeListener (this);
        tones.pictures.removeChangeListener (this);
        tones.changes.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override
    {
        const auto words = [&g] (const juce::String& t, juce::Rectangle<int> r, juce::Colour c, float size, Weight w = Weight::regular, juce::Justification j = juce::Justification::centredLeft, int lines = 1)
        {
            g.setColour (c);
            g.setFont (font (size, w));
            g.drawFittedText (t, r, j, lines, 0.9f);
        };
        if (state != State::signedIn)
        {
            words ("TONE3000", { 0, 120, getWidth(), 44 }, colour::ink, 32.0f, Weight::semibold, juce::Justification::centred);
            words ("Find captures of real amps on TONE3000, made by musicians around the world.", { 0, 168, getWidth(), 24 }, colour::dim, 14.0f, Weight::regular, juce::Justification::centred);
            if (state == State::noKey)
            {
                words ("1", { 250, 226, 20, 36 }, colour::lamp, 15.0f, Weight::semibold);
                words ("Create an API key in the settings of your account.", { 274, 226, 330, 36 }, colour::ink, 13.5f);
                words ("2", { 250, 274, 20, 36 }, colour::lamp, 15.0f, Weight::semibold);
                words ("Paste the one that starts with t3k_pub_ here. It stays on this computer.", { 274, 274, 480, 36 }, colour::ink, 13.5f);
            }
            else if (state == State::signedOut)
                words ("Your browser opens once: e-mail and the code from the e-mail. After that everything happens here.", { 0, 268, getWidth(), 24 }, colour::dim, 13.0f, Weight::regular, juce::Justification::centred);
            else
                words ("Sign in in your browser, then come back to this window.", { 0, 216, getWidth(), 24 }, colour::ink, 14.0f, Weight::medium, juce::Justification::centred);
            words (trouble.isNotEmpty() ? trouble : tones.problem(), { 140, 372, getWidth() - 280, 44 }, colour::clip, 13.5f, Weight::medium, juce::Justification::centredTop, 2);
            return;
        }
        words (tones.user().isNotEmpty() ? "@" + tones.user() : juce::String ("Signed in"), { 600, 10, signOut.getX() - 606, 30 }, colour::dim, 13.0f, Weight::regular, juce::Justification::centredRight);
        words ("Powered by TONE3000", { 24, kFoot, 300, 30 }, colour::dim, 12.5f);
        const auto area = set ? models.getBounds() : list.getBounds();
        if (busy)
            words (u8 ("Loading…"), area, colour::dim, 14.0f, Weight::regular, juce::Justification::centred);
        else if (error.isNotEmpty())
            words (error, area.withTrimmedBottom (area.getHeight() / 2 + 6), colour::clip, 14.0f, Weight::medium, juce::Justification::centredBottom, 2);
        else if (! set && page.tones.empty())
            words (shelf == Tone3000::Shelf::search ? "Nothing found" : "Nothing here yet", area, colour::dim, 14.0f, Weight::regular, juce::Justification::centred);
        if (! set)
        {
            if (paged())
                words ("Page " + juce::String (page.page) + " of " + juce::String (page.pages), { before.getRight(), kFoot, after.getX() - before.getRight(), 30 }, colour::ink, 13.0f, Weight::regular, juce::Justification::centred);
            return;
        }
        const auto& t = set->tone;
        drawPhoto (g, tones.picture (t), { 24.0f, 56.0f, 300.0f, 300.0f }, 10.0f);
        words ("by " + (t.creator.isNotEmpty() ? t.creator : juce::String ("unknown")), { 24, 368, 300, 22 }, colour::ink, 13.5f, Weight::medium);
        words ("Licence " + Tone3000::licenseName (t.license) + u8 ("  ·  from TONE3000"), { 24, 390, 300, 22 }, colour::dim, 12.5f);
        words (t.title, { 352, 52, getWidth() - 376, 30 }, colour::ink, 20.0f, Weight::semibold);
        juce::StringArray facts { Tone3000::gearName (t.gear) };
        if (! set->models.empty())
            facts.add (plural ((int) set->models.size(), "model"));
        facts.add (ctx.session.on (Pid::cabOn) ? "Nyzyna cabinet is on" : "Nyzyna cabinet is off");
        words (facts.joinIntoString (u8 ("  ·  ")), { 352, 82, getWidth() - 376, 22 }, colour::dim, 13.0f);
    }

private:
    static constexpr int kFoot = kToneTabHeight - 46;

    bool paged() const { return page.pages > 1 && (busy || ! page.tones.empty()); }
    bool known (int row) const { return juce::isPositiveAndBelow (row, (int) page.tones.size()); }

    void drawTone (juce::Graphics& g, const Tone3000::Tone& t, juce::Rectangle<float> r, bool over)
    {
        const bool active = ctx.session.amp() == Chain::kCapture && ctx.session.capture().tone.id == t.id;
        if (over || active)
        {
            g.setColour (colour::field);
            g.fillRoundedRectangle (r.reduced (2.0f, 1.0f), 8.0f);
        }
        if (active)
        {
            g.setColour (colour::lamp);
            g.fillRoundedRectangle (r.withWidth (3.0f).reduced (0.0f, 14.0f).translated (4.0f, 0.0f), 1.5f);
        }
        drawPhoto (g, tones.picture (t), { r.getX() + 16.0f, r.getY() + 9.0f, 78.0f, 60.0f }, 6.0f);
        drawIcon (g, Icon::next, r.removeFromRight (46.0f).withSizeKeepingCentre (16.0f, 16.0f), colour::dim);
        r.removeFromLeft (110.0f);
        g.setColour (colour::ink);
        g.setFont (font (15.0f, Weight::semibold));
        g.drawText (t.title, r.withHeight (22.0f).translated (0.0f, 16.0f), juce::Justification::centredLeft);
        g.setColour (colour::dim);
        g.setFont (font (12.5f));
        g.drawText (juce::StringArray { Tone3000::gearName (t.gear), "by " + t.creator, plural (juce::jmax (t.models, *std::max_element (t.kinds.begin(), t.kinds.end())), "model"), count (t.downloads) + " downloads" }.joinIntoString (u8 ("  ·  ")),
                    r.withHeight (20.0f).translated (0.0f, 40.0f), juce::Justification::centredLeft);
    }

    void drawModel (juce::Graphics& g, const Tone3000::Model& m, juce::Rectangle<float> r, bool over)
    {
        const bool coming = ctx.session.toneLoading() == m.id;
        const bool plays = ! coming && ctx.session.amp() == Chain::kCapture && ctx.session.capture().model == m.id && ctx.session.capture().error.isEmpty();
        if (over || plays)
        {
            g.setColour (colour::field);
            g.fillRoundedRectangle (r.reduced (0.0f, 1.0f), 6.0f);
        }
        if (plays)
        {
            g.setColour (colour::lamp);
            g.fillRoundedRectangle (r.withWidth (3.0f).reduced (0.0f, 8.0f), 1.5f);
        }
        const auto right = r.removeFromRight (90.0f).withTrimmedRight (14.0f);
        g.setColour (colour::ink);
        g.setFont (font (13.5f, Weight::medium));
        g.drawText (m.name, r.withTrimmedLeft (16.0f), juce::Justification::centredLeft);
        g.setColour (coming ? colour::dim : colour::lamp);
        g.setFont (font (12.5f, Weight::medium));
        if (coming || plays)
            g.drawText (coming ? u8 ("loading…") : juce::String ("playing"), right, juce::Justification::centredRight);
    }

    /** Shows what belongs to the present state and puts it in its place. */
    void layOut()
    {
        const bool in = state == State::signedIn, lists = in && ! set, searching = lists && shelf == Tone3000::Shelf::search;
        const int middle = getWidth() / 2;
        const auto show = [] (juce::Component& c, bool yes, juce::Rectangle<int> r) { c.setBounds (r); c.setVisible (yes); };
        show (keyPage, state == State::noKey, { 612, 230, 120, 30 });
        show (key, state == State::noKey, { 274, 318, 352, 36 });
        show (keySave, state == State::noKey, { 636, 318, 96, 36 });
        show (signIn, state == State::signedOut, { middle - 80, 216, 160, 42 });
        show (otherKey, state == State::signedOut, { middle - otherKey.width() / 2, 306, otherKey.width(), 26 });
        show (cancel, state == State::waiting, { middle - 60, 254, 120, 36 });
        show (pageAgain, state == State::waiting, { middle - pageAgain.width() / 2, 304, pageAgain.width(), 26 });

        show (signOut, in, { getWidth() - 18 - signOut.width(), 12, signOut.width(), 26 });
        int x = 18;
        for (int i = 0; i < (int) shelves.size(); ++i)
        {
            auto& b = shelves[(size_t) i];
            show (b, lists, { x, 10, b.width(), 30 });
            b.setToggleState (i == (int) shelf, juce::dontSendNotification);
            x += b.width() + 10;
        }
        show (search, searching, { 24, 50, getWidth() - 48, 36 });
        x = 24;
        for (int i = 0; i < (int) gears.size(); ++i)
        {
            auto& b = gears[(size_t) i];
            const int w = juce::roundToInt (textWidth (font (12.5f, Weight::medium), b.getButtonText())) + 26;
            show (b, searching, { x, 96, w, 30 });
            b.setToggleState (i == gear, juce::dontSendNotification);
            x += w + 6;
        }
        const int top = searching ? 136 : 50;
        show (list, lists, { 14, top, getWidth() - 28, kFoot - 8 - top });
        show (before, lists && paged(), { getWidth() - 210, kFoot, 30, 30 });
        show (after, lists && paged(), { getWidth() - 54, kFoot, 30, 30 });
        before.setEnabled (page.page > 1 && ! busy);
        after.setEnabled (page.page < page.pages && ! busy);

        back.setButtonText (u8 ("‹ Back to ") + shelves[(size_t) shelf].getButtonText());
        show (back, in && set, { 18, 10, back.width(), 30 });
        show (site, in && set, { 18, 414, site.width(), 24 });
        show (models, in && set, { 352, 114, getWidth() - 376, kFoot - 14 - 114 });
        show (save, in && set, { getWidth() - 24 - 130, kFoot - 2, 130, 34 });
        save.setEnabled (set && ctx.session.capture().tone.id == set->tone.id && ctx.session.capture().error.isEmpty() && ctx.session.amp() == Chain::kCapture);
        const auto area = set ? models.getBounds() : list.getBounds();
        show (again, in && ! busy && error.isNotEmpty(), juce::Rectangle<int> (110, 32).withCentre ({ area.getCentreX(), area.getCentreY() + 26 }));
        list.updateContent();
        models.updateContent();
        list.repaint();
        models.repaint();
        repaint();
    }

    void saveKey()
    {
        trouble = tones.setKey (key.getText());
        key.setText ({}, false); // also a wrong one, it may be the secret key
        layOut();
    }

    /** After every change of the account. */
    void start()
    {
        const auto now = tones.state();
        if (now != state)
            trouble = {};
        const bool arrived = now == State::signedIn && state != State::signedIn;
        state = now;
        if (now != State::signedIn)
        {
            page = {};
            set.reset();
            error = {};
            busy = everAsked = false;
            ++question;
        }
        layOut();
        if (! arrived)
            return;
        if (missing)
            open (ctx.session.capture().tone);
        else
            ask (1);
    }

    void changeListenerCallback (juce::ChangeBroadcaster* who) override
    {
        if (who == &tones.changes)
            start();
        else if (who == &tones.pictures)
        {
            list.repaint();
            repaint();
        }
        else
            layOut();
    }

    void timerCallback() override { ask (1); }

    void ask (int wanted)
    {
        stopTimer();
        if (state != State::signedIn)
            return;
        constexpr const char* kinds[] { "", "amp", "amp-cab", "pedal", "outboard" };
        const Tone3000::Query q { shelf, search.getText(), kinds[gear], juce::jmax (1, wanted), wanted > 1 ? page.kind : -1 };
        asked = q.page;
        everAsked = busy = true;
        error = {};
        page.tones.clear();
        layOut();
        tones.find (q, [safe = SafePointer<ToneTab> (this), n = ++question] (const Tone3000::Result<Tone3000::Page>& r)
        {
            if (safe == nullptr || n != safe->question)
                return; // the player wants something else now
            safe->busy = false;
            safe->error = r.error;
            if (r.error.isEmpty())
                safe->page = r.value;
            safe->list.getViewport()->setViewPosition (0, 0);
            safe->layOut();
        });
    }

    void open (const Tone3000::Tone& t)
    {
        stopTimer();
        set = Tone3000::Set { t, {} };
        busy = true;
        error = {};
        layOut();
        tones.open (t, [safe = SafePointer<ToneTab> (this), n = ++question] (const Tone3000::Result<Tone3000::Set>& r)
        {
            if (safe == nullptr || n != safe->question)
                return;
            safe->busy = false;
            safe->error = r.error;
            if (r.error.isEmpty())
            {
                safe->set = r.value;
                safe->begin();
            }
            safe->layOut();
        });
    }

    /** The first model plays at once, unless one of this set plays already or a preset waits for a certain one. */
    void begin()
    {
        const auto now = ctx.session.capture();
        const auto& all = set->models;
        const auto it = std::find_if (all.begin(), all.end(), [&] (auto& m) { return m.id == now.model; });
        const bool wanted = std::exchange (missing, false);
        if (now.tone.id != set->tone.id || ctx.session.amp() != Chain::kCapture)
            play (0, false);
        else if (it != all.end() && ctx.session.captureMissing())
            play ((int) (it - all.begin()), true);
        else if (it == all.end() && wanted)
            ctx.notice ("The model of this sound is no longer in the set. Choose another one.");
    }

    void play (int row, bool restore)
    {
        if (! set || ! juce::isPositiveAndBelow (row, (int) set->models.size()))
            return;
        ctx.session.playTone (*set, row, restore, [safe = SafePointer<ToneTab> (this)] (const juce::String& problem)
        {
            if (safe != nullptr && problem.isNotEmpty())
                safe->ctx.notice (problem);
        });
    }

    Context& ctx;
    Tone3000& tones;
    bool missing;
    State state = State::noKey;
    Tone3000::Shelf shelf = Tone3000::Shelf::search;
    int gear = 0, asked = 1, question = 0; // question: only the answer to the last one counts
    bool busy = false, everAsked = false;
    Tone3000::Page page;
    std::optional<Tone3000::Set> set;
    juce::String error, trouble;

    juce::TextEditor key, search;
    Button keyPage { "Open settings", {}, Button::Look::outline }, keySave { "Save" }, signIn { "Sign in" }, cancel { "Cancel", {}, Button::Look::outline },
           before { {}, Icon::previous, Button::Look::plain }, after { {}, Icon::next, Button::Look::plain }, again { "Try again", {}, Button::Look::outline },
           save { "Save as preset", {}, Button::Look::outline };
    Link otherKey { "Use another key", 12.5f }, pageAgain { "Open the page again", 12.5f }, signOut { "Sign out", 13.0f }, back { "Back" }, site { "Open on tone3000.com", 12.5f };
    std::array<Link, 4> shelves { Link { "Search" }, Link { "Favorites" }, Link { "Downloaded" }, Link { "Created" } };
    std::array<Button, 5> gears { Button { "All", {}, Button::Look::outline }, Button { "Amp Head", {}, Button::Look::outline }, Button { "Amp + Cab", {}, Button::Look::outline },
                                  Button { "Pedal", {}, Button::Look::outline }, Button { "Outboard", {}, Button::Look::outline } };
    List list { 78 }, models { 38 };
};

} // namespace

/** Fills the area like a photo in a frame; without a photo there is an amp. */
void drawPhoto (juce::Graphics& g, const juce::Image& image, juce::Rectangle<float> r, float corner)
{
    const juce::Graphics::ScopedSaveState save (g);
    juce::Path p;
    p.addRoundedRectangle (r, corner);
    g.setColour (colour::field);
    g.fillPath (p);
    if (image.isValid())
    {
        g.reduceClipRegion (p);
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (image, r, juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
    }
    else
        drawIcon (g, Icon::amp, r.withSizeKeepingCentre (r.getHeight() * 0.45f, r.getHeight() * 0.45f), colour::dim.withAlpha (0.6f));
}

std::unique_ptr<juce::Component> makeToneTab (Context& c, bool fetchMissing) { return std::make_unique<ToneTab> (c, fetchMissing); }

} // namespace nyz::ui
