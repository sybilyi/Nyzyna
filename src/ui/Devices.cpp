#include "Screens.h"

namespace nyz::ui
{

// --- One device ------------------------------------------------------------------------------------------------------

DeviceView::DeviceView (Context& c, const juce::String& id, juce::Point<float> at)
    : ctx (c), device (c.art.device (id) != nullptr ? *c.art.device (id) : Art::Device())
{
    const auto area = (device.picture + at).getSmallestIntegerContainer();
    setBounds (area);
    origin = at - area.getPosition().toFloat();
    setInterceptsMouseClicks (true, true);

    pidOf = [prefix = id + "."] (const juce::String& param) { return findParam ((prefix + param).toRawUTF8()); };

    for (auto& k : device.controls)
    {
        if (k.type == "lamp")
        {
            lamps.push_back ({ k });
            continue;
        }
        const int pid = pidOf (k.param);
        const auto where = origin + k.pos;
        if (k.type == "knob" && pid >= 0)
        {
            auto p = std::make_unique<SpriteKnob> (ctx, pid, k);
            p->place (where);
            parts.push_back ({ k.param, std::move (p) });
        }
        else if (k.type == "fader" && pid >= 0)
        {
            auto p = std::make_unique<SpriteFader> (ctx, pid, k);
            p->place (where);
            parts.push_back ({ k.param, std::move (p) });
        }
        else if (k.type.startsWith ("toggle") || k.type == "foot")
        {
            auto p = std::make_unique<SpriteSwitch> (ctx, pid, k);
            p->place (where);
            if (pid < 0 && k.param == "tap")
                p->onPress = [this] { ctx.session.tapDelay(); };
            parts.push_back ({ k.param, std::move (p) });
        }
        else
            continue;
        addAndMakeVisible (*parts.back().control);
    }
    ctx.live.add (this);
}

DeviceView::~DeviceView() { ctx.live.remove (this); }

bool DeviceView::hitTest (int x, int y) { return body().contains ((float) x, (float) y); }

bool DeviceView::lampLit (const juce::String& param) const
{
    if (param.startsWith ("runStep"))
        return ctx.session.on (Pid::dwahOn) && ctx.session.chain.digitalWah.currentStep() == param.getTrailingIntValue() - 1;
    if (param == "tap")
    {
        if (! ctx.session.on (Pid::delayOn))
            return false;
        const double beat = juce::jmax (120.0, Chain::delayMs (ctx.session.values(), ctx.session.bpm()));
        return std::fmod (juce::Time::getMillisecondCounterHiRes(), beat) < juce::jmin (90.0, 0.4 * beat);
    }
    const int pid = pidOf (param);
    return pid >= 0 && ctx.session.on (pid);
}

float DeviceView::glowNow() const { return glow ? juce::jlimit (0.0f, 1.0f, glow()) : 0.0f; }

void DeviceView::tick()
{
    for (auto& p : parts)
        if (const int pid = pidOf (p.param); pid >= 0 && pid != p.control->pid())
            p.control->setPid (pid);

    for (auto& l : lamps)
        if (const bool lit = lampLit (l.spec.param); lit != l.lit)
        {
            l.lit = lit;
            const float reach = l.spec.size * 5.0f;
            repaint (juce::Rectangle<float> (2.0f * reach, 2.0f * reach).withCentre (origin + l.spec.pos).getSmallestIntegerContainer());
        }

    light = glowNow();
    if (std::abs (light - shownLight) > 0.012f && device.glow.isNotEmpty())
    {
        shownLight = light;
        repaint();
    }
}

void DeviceView::paint (juce::Graphics& g)
{
    const auto area = device.picture + origin;
    if (device.image.isNotEmpty())
    {
        ctx.art.drawPicture (g, device.shadow, area);
        ctx.art.drawPicture (g, device.image, area);
        if (light > 0.004f)
            ctx.art.drawPicture (g, device.glow, area, light);
        return;
    }

    // Stand-in until the picture is rendered.
    const auto b = body();
    const auto enamel = device.raw.hasProperty ("enamel") ? juce::Colour::fromString ("ff" + device.raw["enamel"].toString().substring (1)) : colour::field;
    const auto print = device.raw.hasProperty ("ink") ? juce::Colour::fromString ("ff" + device.raw["ink"].toString().substring (1)) : colour::ink;
    g.setGradientFill (juce::ColourGradient (enamel.brighter (0.12f), b.getX(), b.getY(), enamel.darker (0.35f), b.getX(), b.getBottom(), false));
    g.fillRoundedRectangle (b, 12.0f);
    g.setColour (print);
    if (const auto& name = device.raw["name"]; name.isObject())
    {
        g.setFont (font (name["size"], Weight::semibold));
        g.drawText (device.title, juce::Rectangle<float> (b.getWidth(), 34.0f).withCentre (origin + juce::Point<float> (name["x"], name["y"])), juce::Justification::centred);
    }
    g.setFont (font (9.5f, Weight::medium));
    for (auto& k : device.controls)
        if (k.label.isNotEmpty())
            g.drawText (k.label.toUpperCase(), juce::Rectangle<float> (90.0f, 14.0f).withCentre (origin + k.pos.translated (0.0f, k.size * 0.5f + 15.0f)), juce::Justification::centred);
}

void DeviceView::paintOverChildren (juce::Graphics& g)
{
    for (auto& l : lamps)
    {
        const auto at = origin + l.spec.pos;
        const auto* s = ctx.art.sprite (l.spec.sprite);
        if (s == nullptr || s->picture.isEmpty())
        {
            g.setColour (l.lit ? colour::lamp : colour::ground);
            g.fillEllipse (juce::Rectangle<float> (l.spec.size * 0.7f, l.spec.size * 0.7f).withCentre (at));
            continue;
        }
        ctx.art.drawSprite (g, l.spec.sprite, l.lit ? 1 : 0, at);
        if (l.lit && s->glow.isNotEmpty())
            ctx.art.drawSprite (g, s->glow, 0, at);
    }
}

// --- Pedal boards ----------------------------------------------------------------------------------------------------

namespace
{

class BoardScreen final : public juce::Component
{
public:
    BoardScreen (Context& c, const juce::String& name, const juce::StringArray& devices)
    {
        setInterceptsMouseClicks (false, true);
        for (auto& id : devices)
        {
            auto& pedal = *pedals.emplace_back (std::make_unique<DeviceView> (c, id, c.art.place (name, id).translated (0.0f, (float) -kStageTop)));
            if (id == "delay") // with Sync on the Time knob chooses note values
                pedal.pidOf = [&c] (const juce::String& p)
                {
                    if (p == "time" && c.session.on (Pid::delaySync))
                        return (int) Pid::delayDivision;
                    return findParam (("delay." + p).toRawUTF8());
                };
            addAndMakeVisible (pedal);
        }
    }

private:
    std::vector<std::unique_ptr<DeviceView>> pedals;
};

// --- Amps ------------------------------------------------------------------------------------------------------------

/** Text tile of the rig strip. The heads are the entries of one list, although Nyzyna Capture has a parameter of its own. */
class Tile final : public Control
{
public:
    enum class Shape { head, cabinet };

    Tile (Context& c, int pid, int index, const juce::String& name, juce::String t, Shape s)
        : Control (c, pid), choice (index), text (std::move (t)), shape (s) { setTitle (name); }

    void paint (juce::Graphics& g) override
    {
        const bool active = chosen() == choice;
        const auto tint = active ? colour::ink : isMouseOver() ? colour::ink.withAlpha (0.75f) : colour::dim;
        auto r = getLocalBounds().toFloat();
        if (shape == Shape::head)
        {
            const auto handle = r.removeFromTop (kHandle).withSizeKeepingCentre (30.0f, 0.0f).withHeight (kHandle + 3.0f).withY (0.0f);
            g.setColour (tint);
            juce::Path p;
            p.addRoundedRectangle (handle.reduced (0.7f), 3.0f);
            const juce::Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (getLocalBounds().removeFromTop ((int) kHandle));
            g.strokePath (p, juce::PathStrokeType (1.4f));
        }
        paintBox (g, r, active, tint);
        g.setColour (active ? colour::ground : tint);
        g.setFont (font (12.5f, Weight::medium));
        g.drawText (text, r, juce::Justification::centred);
        if (hasKeyboardFocus (false))
            paintMarks (g, r.reduced (1.0f), 4.0f);
    }

    static void paintBox (juce::Graphics& g, juce::Rectangle<float> r, bool active, juce::Colour tint)
    {
        g.setColour (active ? tint : colour::panel);
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (tint);
        g.drawRoundedRectangle (r.reduced (0.7f), 4.5f, 1.4f);
    }

    static constexpr float kHandle = 5.0f; // above a head

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() && contains (e.getPosition()))
            choose (choice);
    }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        if (! w.isInertial && w.deltaY != 0.0f)
            choose (juce::jlimit (0, shape == Shape::head ? Chain::kAmps - 1 : 1, chosen() + (w.deltaY > 0.0f ? 1 : -1)));
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (! k.isKeyCode (juce::KeyPress::returnKey) && ! k.isKeyCode (juce::KeyPress::spaceKey))
            return false;
        choose (choice);
        return true;
    }
    void tick() override
    {
        Control::tick();
        if (const int now = chosen(); std::exchange (shown, now) != now)
            repaint();
    }

private:
    int chosen() const { return shape == Shape::head ? ctx.session.amp() : ctx.session.index (pid()); }
    void choose (int i) { if (shape == Shape::head) ctx.session.setAmp (i); else ctx.session.set (pid(), (float) i); }

    int choice, shown = -1;
    juce::String text;
    Shape shape;
};

/** The screen of Nyzyna Capture: which file plays, and the buttons that choose it. */
class CaptureDisplay final : public juce::Component, public Live
{
public:
    explicit CaptureDisplay (Context& c) : ctx (c)
    {
        setTitle ("Capture display");
        previous.setTitle ("Previous Capture");
        next.setTitle ("Next Capture");
        remove.setTitle ("Remove Capture");
        remove.setTooltip ("Play without a file");
        load.onClick = [this] { choose(); };
        previous.onClick = [this] { step (-1); };
        next.onClick = [this] { step (1); };
        remove.onClick = [this] { ctx.session.clearCapture(); };
        get.onClick = [this] { ctx.open (makePresetPanel (ctx, PresetTab::missingTone)); };
        for (auto* b : { &previous, &next, &load, &remove, &get })
            addAndMakeVisible (b);
        ctx.live.add (this);
    }
    ~CaptureDisplay() override { ctx.live.remove (this); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (18, 0).withSizeKeepingCentre (getWidth() - 36, 34);
        remove.setBounds (r.removeFromRight (34));
        r.removeFromRight (6);
        load.setBounds (r.removeFromRight (74));
        r.removeFromRight (10);
        next.setBounds (r.removeFromRight (34));
        previous.setBounds (r.removeFromRight (34));
        get.setBounds (load.getBounds().withLeft (load.getRight() - 170));
    }

    void tick() override
    {
        const auto& s = ctx.session;
        const auto file = s.capture();
        CaptureText now (file, s.captureInfo(), s.on (Pid::cabOn), s.chain.capture.load() * (s.stereo() ? 2.0f : 1.0f));
        if (s.toneLoading() != 0)
            now.details = u8 ("Loading the model from TONE3000…");
        if (now.title != text.title || now.details != text.details || now.warning != text.warning || getDescription().isEmpty())
        {
            text = now;
            setDescription (juce::StringArray { text.title, text.details, text.warning }.joinIntoString ("\n").trim());
            repaint();
        }
        remove.setVisible (! text.empty);
        const bool missing = s.captureMissing();
        get.setVisible (missing);
        for (auto* b : { &previous, &next, &load })
            b->setVisible (! missing);
        if (file.origin != origin || file.tone.id != tone || ++wait > 60) // looks at the disk
        {
            const bool online = file.tone.id != 0, can = online || s.canStepCapture();
            if (file.tone.id != tone)
                photo = {};
            origin = file.origin;
            tone = file.tone.id;
            wait = 0;
            previous.setEnabled (can);
            next.setEnabled (can);
            previous.setTooltip (online ? "The model before this one in the same set" : "The file before this one in the same folder");
            next.setTooltip (online ? "The model after this one in the same set" : "The file after this one in the same folder");
            if (online && ! photo.isValid())
                if (photo = juce::ImageFileFormat::loadFrom (Tone3000::keptPicture (tone)); photo.isValid())
                    repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().withTrimmedLeft (24.0f).withRight ((float) (get.isVisible() ? get : previous).getX() - 14.0f);
        if (photo.isValid())
            drawPhoto (g, photo, r.removeFromLeft (112.0f).withTrimmedRight (16.0f).withSizeKeepingCentre (96.0f, 88.0f), 6.0f);
        const bool second = text.warning.isNotEmpty();
        r = r.withSizeKeepingCentre (r.getWidth(), second ? 76.0f : 54.0f);
        const auto line = [&] (const juce::String& t, float height, juce::Colour c, juce::Font f)
        {
            g.setColour (c);
            g.setFont (f);
            g.drawFittedText (t, r.removeFromTop (height).toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        };
        line (text.title, 32.0f, text.empty || text.failed ? colour::dim : colour::ink, font (23.0f, Weight::semibold));
        line (text.details, 22.0f, text.failed ? colour::clip : colour::dim, font (13.5f));
        if (second)
            line (text.warning, 22.0f, colour::lamp, font (13.5f, Weight::medium));
    }

private:
    void choose()
    {
        const juce::File last (juce::File::isAbsolutePath (ctx.session.capture().origin) ? juce::File (ctx.session.capture().origin) : juce::File());
        chooser = std::make_unique<juce::FileChooser> ("Load a .nam file", last.getParentDirectory().isDirectory() ? last : juce::File(), "*.nam");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe = SafePointer<CaptureDisplay> (this)] (const juce::FileChooser& f)
        {
            if (safe != nullptr && f.getResult() != juce::File())
                safe->tell (safe->ctx.session.loadCapture (f.getResult()));
        });
    }
    void step (int direction)
    {
        if (ctx.session.capture().tone.id == 0)
            return tell (ctx.session.stepCapture (direction));
        ctx.session.stepTone (direction, [safe = SafePointer<CaptureDisplay> (this)] (const juce::String& error)
        {
            if (safe != nullptr)
                safe->tell (error);
        });
    }
    void tell (const juce::String& error) { if (error.isNotEmpty()) ctx.notice (error); }

    Context& ctx;
    Button previous { {}, Icon::previous, Button::Look::plain }, next { {}, Icon::next, Button::Look::plain },
           load { "Load", Icon::folder }, remove { {}, Icon::trash, Button::Look::plain }, get { "Get it from TONE3000" };
    CaptureText text { {}, {}, false, 0.0f };
    juce::String origin { "?" };
    juce::int64 tone = 0;
    juce::Image photo; // of the set at TONE3000
    int wait = 0;
    std::unique_ptr<juce::FileChooser> chooser;
};

/** Live spectrum of the Split amp with its three bands; the handles change frequency and level. */
class SplitGraph final : public juce::Component, public Live
{
public:
    explicit SplitGraph (Context& c) : ctx (c)
    {
        setTitle ("Spectrum analyzer");
        show.setToggleState (true, juce::dontSendNotification);
        show.onClick = [this] { repaint(); };
        addAndMakeVisible (show);
        ctx.live.add (this);
    }

    ~SplitGraph() override { ctx.live.remove (this); }
    void resized() override { show.setBounds (switchAt (getWidth() - 134, 12, 122, 24)); }

    void tick() override
    {
        const auto v = ctx.session.values();
        if (show.getToggleState())
        {
            const auto& s = ctx.session.chain.analyser.update();
            if (s != spectrum)
            {
                spectrum = s;
                repaint();
            }
        }
        if (! (v == shown))
        {
            shown = v;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto all = getLocalBounds().toFloat();
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff141918), 0.0f, 0.0f, juce::Colour (0xff0b0e0d), 0.0f, all.getBottom(), false));
        g.fillRoundedRectangle (all, 10.0f);
        g.setColour (colour::line);
        g.drawRoundedRectangle (all.reduced (0.5f), 10.0f, 1.0f);

        const auto p = plot();
        g.setFont (font (10.5f));
        for (const auto& [hz, text] : std::initializer_list<std::pair<double, const char*>> { { 30, "30" }, { 50, "50" }, { 100, "100" }, { 200, "200" }, { 500, "500" }, { 1000, "1k" }, { 2000, "2k" }, { 5000, "5k" }, { 10000, "10k" } })
        {
            const float x = xOf (hz);
            g.setColour (colour::line.withAlpha (0.55f));
            g.fillRect (x, p.getY(), 1.0f, p.getHeight());
            g.setColour (colour::dim);
            g.drawText (u8 (text), juce::Rectangle<float> (44.0f, 14.0f).withCentre ({ x, p.getBottom() + 11.0f }), juce::Justification::centred);
        }
        for (int db = -30; db <= 10; db += 10)
        {
            g.setColour (colour::line.withAlpha (db == 0 ? 0.9f : 0.4f));
            g.fillRect (p.getX(), yOf ((float) db), p.getWidth(), 1.0f);
            g.setColour (colour::dim);
            g.drawText (juce::String (db > 0 ? "+" : "") + juce::String (db).replace ("-", u8 ("−")), juce::Rectangle<float> (p.getX() - 34.0f, yOf ((float) db) - 7.0f, 28.0f, 14.0f), juce::Justification::centredRight);
        }

        if (show.getToggleState() && ! spectrum.empty())
        {
            juce::Path s;
            s.startNewSubPath (p.getX(), p.getBottom());
            for (int i = 0; i < (int) spectrum.size(); ++i)
                s.lineTo (xOf (Analyser::frequency (i)), juce::jmap (juce::jlimit (-90.0f, 0.0f, spectrum[(size_t) i]), -90.0f, 0.0f, p.getBottom(), p.getY()));
            s.lineTo (p.getRight(), p.getBottom());
            s.closeSubPath();
            g.setGradientFill (juce::ColourGradient (colour::reed.withAlpha (0.42f), 0.0f, p.getY(), colour::reed.withAlpha (0.05f), 0.0f, p.getBottom(), false));
            g.fillPath (s);
        }

        const auto params = Chain::splitParams (shown);
        std::array<juce::Path, 4> curves;
        for (int i = 0; i <= 240; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, i / 240.0);
            const auto r = AmpSplit::response (hz, params);
            const float db[] { r.low, r.mid, r.high, r.sum };
            for (size_t k = 0; k < 4; ++k)
            {
                const juce::Point<float> q (xOf (hz), yOf (juce::jmax (-46.0f, db[k])));
                if (i == 0) curves[k].startNewSubPath (q); else curves[k].lineTo (q);
            }
        }
        const juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (p.getSmallestIntegerContainer());
        for (size_t k = 0; k < 3; ++k)
        {
            g.setColour (tint ((int) k).withAlpha (active ((int) k) ? 0.85f : 0.15f));
            g.strokePath (curves[k], juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
        }
        g.setColour (colour::ink);
        g.strokePath (curves[3], juce::PathStrokeType (2.2f, juce::PathStrokeType::curved));

        for (int k = 0; k < 3; ++k)
        {
            const auto h = juce::Rectangle<float> (26.0f, 26.0f).withCentre (handle (k));
            g.setColour (active (k) ? tint (k) : colour::field);
            g.fillEllipse (h);
            g.setColour (k == held || k == over ? colour::ink : colour::ground);
            g.drawEllipse (h.reduced (1.0f), 2.0f);
            g.setColour (active (k) ? colour::ground : colour::dim);
            g.setFont (font (13.0f, Weight::semibold));
            g.drawText (juce::String::charToString ("LMH"[k]), h, juce::Justification::centred);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int now = nearest (e.position);
        if (now != over)
        {
            over = now;
            setMouseCursor (over >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        ctx.endTyping();
        held = nearest (e.position);
        if (held < 0)
            return;
        offset = handle (held) - e.position;
        if (freqs[held] >= 0)
            ctx.session.begin ({ freqs[held], levels[held] });
        else
            ctx.session.begin (levels[held]);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (held < 0)
            return;
        const auto to = e.position + offset;
        const int level = levels[held], freq = freqs[held];
        const auto change = [this] (int pid, float v) { ctx.session.drag (pid, kParams[(size_t) pid].legal (v)); };
        if (freq >= 0)
            change (freq, (float) (20.0 * std::pow (1000.0, (to.x - plot().getX()) / plot().getWidth())));
        change (level, juce::jmap (to.y, yOf (12.0f), yOf (-24.0f), 12.0f, -24.0f));
        if (ctx.bubble)
            ctx.bubble (*this, (freq >= 0 ? names::value (freq, ctx.session.get (freq)) + "  " : juce::String()) + names::value (level, ctx.session.get (level)));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (held < 0)
            return;
        ctx.session.end (levels[held]);
        held = -1;
        if (ctx.hideBubble)
            ctx.hideBubble();
        repaint();
    }

private:
    static constexpr int levels[] { Pid::splLowLevel, Pid::splMidLevel, Pid::splHighLevel };
    static constexpr int freqs[] { Pid::splLowPass, -1, Pid::splHighPass };
    static constexpr int switches[] { Pid::splLowOn, Pid::splMidOn, Pid::splHighOn };

    bool active (int k) const { return shown.on (switches[k]); }
    static juce::Colour tint (int k) { return k == 0 ? colour::reed : k == 1 ? colour::lamp : juce::Colour (0xff86afc0); }
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedLeft (46.0f).withTrimmedRight (18.0f).withTrimmedTop (16.0f).withTrimmedBottom (28.0f); }
    float xOf (double hz) const { const auto p = plot(); return p.getX() + p.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); }
    float yOf (float db) const { const auto p = plot(); return juce::jmap (db, 18.0f, -42.0f, p.getY(), p.getBottom()); }
    juce::Point<float> handle (int k) const { return { xOf (k == 1 ? 400.0 : shown[freqs[k]]), yOf (shown[levels[k]]) }; }
    int nearest (juce::Point<float> p) const
    {
        int best = -1;
        float distance = 22.0f;
        for (int k = 0; k < 3; ++k)
            if (const float d = handle (k).getDistanceFrom (p); d < distance)
            {
                distance = d;
                best = k;
            }
        return best;
    }

    Context& ctx;
    Toggle show { "Analyzer" };
    std::vector<float> spectrum;
    Values shown;
    juce::Point<float> offset;
    int held = -1, over = -1;
};

class AmpScreen final : public juce::Component, public Live
{
public:
    explicit AmpScreen (Context& c) : ctx (c), link (c, Pid::drvLink, "Distortion EQ Link"), splitPower (c, Pid::splPower, "Power")
    {
        setInterceptsMouseClicks (false, true);
        const auto at = [&] (const char* id) { return c.art.place (id, id).translated (0.0f, (float) -kStageTop); };
        for (const char* id : { "amp300", "drive", "split", "capture" })
        {
            devices.push_back (std::make_unique<DeviceView> (c, id, at (id)));
            addChildComponent (*devices.back());
        }

        warm = ctx.session.on (Pid::a300Power) ? 1.0f : 0.0f; // the screen is made anew each time it opens, the amp was on before
        devices[0]->glow = [this]
        {
            const bool on = ctx.session.on (Pid::a300Power);
            warm += ((on ? 1.0f : 0.0f) - warm) * (on ? 0.035f : 0.06f); // tubes heat up slowly
            return warm * (0.32f + 0.065f * ctx.session.get (Pid::a300Gain) + 0.2f * (on ? ctx.session.chain.amp300.glow() : 0.0f));
        };
        devices[1]->glow = [this]
        {
            if (! ctx.session.on (Pid::drvPower) || ! ctx.session.on (Pid::drvDist))
                return 0.0f;
            return 0.25f + 0.045f * ctx.session.get (Pid::drvDrive) + 0.3f * ctx.session.chain.ampDrive.glow();
        };
        devices[1]->pidOf = [this] (const juce::String& p)
        {
            const bool second = ! ctx.session.on (Pid::drvLink) && path.getToggleState();
            if (second && (p == "bass" || p == "loMids" || p == "hiMids" || p == "treble" || p == "loMidsFreq" || p == "hiMidsFreq"))
                return findParam (("drive.dist" + p.substring (0, 1).toUpperCase() + p.substring (1)).toRawUTF8());
            return findParam (("drive." + p).toRawUTF8());
        };

        for (int i = 0; i < Chain::kAmps; ++i)
        {
            const juce::String name = juce::StringArray { "300", "Drive", "Split", "Capture" }[i];
            ampTiles.push_back (std::make_unique<Tile> (c, i == Chain::kCapture ? Pid::capOn : Pid::ampSelect, i, "Nyzyna " + name, name, Tile::Shape::head));
        }
        for (int i = 0; i < 2; ++i)
            cabTiles.push_back (std::make_unique<Tile> (c, Pid::cabType, i, u8 (i == 0 ? "2×10" : "8×10"), u8 (i == 0 ? "2×10" : "8×10"), Tile::Shape::cabinet));
        for (int i = 0; i < Chain::kAmps; ++i)
        {
            ampTiles[(size_t) i]->setBounds (kRig.getX() + i * 75, kRig.getY(), 69, 33);
            addAndMakeVisible (*ampTiles[(size_t) i]);
        }
        for (int i = 0; i < 2; ++i)
        {
            cabTiles[(size_t) i]->setBounds (kRig.getX() + i * 150, kRig.getBottom() - 25, 144, 25);
            addChildComponent (*cabTiles[(size_t) i]);
        }

        const auto& screen = devices[Chain::kCapture]->art().raw["display"];
        display.setBounds (screen["x"], screen["y"], screen["w"], screen["h"]);
        display.setBounds (display.getBounds() + (devices[Chain::kCapture]->getPosition().toFloat() + devices[Chain::kCapture]->body().getPosition()).toInt());
        addChildComponent (display);
        graph.setBounds (24, 12, 1152, 308);
        addChildComponent (graph);
        splitPower.setBounds (switchAt (kRig.getRight() + 28, kRig.getY() + 6, 110, 26));
        addChildComponent (splitPower);
        link.setBounds (switchAt (1002, 210, 180, 26));
        addChildComponent (link);
        clean.setBounds (1002, 246, 78, 30);
        path.setBounds (1084, 246, 92, 30);
        clean.onClick = [this] { path.setToggleState (false, juce::dontSendNotification); clean.setToggleState (true, juce::dontSendNotification); };
        path.onClick = [this] { path.setToggleState (true, juce::dontSendNotification); clean.setToggleState (false, juce::dontSendNotification); };
        clean.setToggleState (true, juce::dontSendNotification);
        addChildComponent (clean);
        addChildComponent (path);
        for (auto& d : devices)
            d->tick(); // the first picture has the light already
        ctx.live.add (this);
        tick();
    }

    ~AmpScreen() override { ctx.live.remove (this); }

    void tick() override
    {
        const int amp = ctx.session.amp();
        if (amp != shown)
        {
            shown = amp;
            repaint();
        }
        const bool two = amp == 1 && ! ctx.session.on (Pid::drvLink);
        for (int i = 0; i < Chain::kAmps; ++i)
            devices[(size_t) i]->setVisible (i == amp);
        display.setVisible (amp == Chain::kCapture);
        for (auto& t : cabTiles)
            t->setVisible (amp != 2);
        graph.setVisible (amp == 2);
        splitPower.setVisible (amp == 2);
        link.setVisible (amp == 1);
        clean.setVisible (two);
        path.setVisible (two);
    }

    void paint (juce::Graphics& g) override
    {
        if (shown == 0 || shown == Chain::kCapture)
            drawFloor (g, 600.0f, (devices[(size_t) shown]->body() + devices[(size_t) shown]->getPosition().toFloat()).getBottom(), 680.0f);
        if (shown == 2) // Split has a cabinet of its own
        {
            const auto r = kRig.withTop (kRig.getBottom() - 25).toFloat();
            Tile::paintBox (g, r, true, colour::ink);
            g.setColour (colour::ground);
            g.setFont (font (12.5f, Weight::medium));
            g.drawText (u8 ("4×10"), r, juce::Justification::centred);
        }
    }

private:
    /** The rig as it would stand on a stage: four heads to choose from, the cabinets under them. */
    static inline const juce::Rectangle<int> kRig { (kWidth - 294) / 2, kStageHeight - 67, 294, 61 };

    Context& ctx;
    int shown = -1;
    std::vector<std::unique_ptr<DeviceView>> devices;
    std::vector<std::unique_ptr<Tile>> ampTiles, cabTiles;
    SplitGraph graph { ctx };
    CaptureDisplay display { ctx };
    PillSwitch link, splitPower;
    Button clean { "Clean", {}, Button::Look::outline }, path { "Distortion", {}, Button::Look::outline };
    float warm = 0.0f;
};

} // namespace

CaptureText::CaptureText (const Session::UserFile& file, const std::optional<AmpCapture::Info>& info, bool cabinetOn, float load)
{
    title = file.name;
    if (file.stored.isEmpty())
    {
        empty = true;
        title = "Load a .nam file";
        details = "Or drop one into this window. It is the model of a real amp.";
        return;
    }
    if (file.error.isNotEmpty() || ! info)
    {
        failed = true;
        details = file.error;
        return;
    }
    juce::StringArray facts, warnings;
    if (file.tone.id != 0)
        facts = { "TONE3000", "by " + file.tone.creator, file.tone.title };
    else
        facts.add (juce::String (info->sampleRate * 0.001, 1).replace (".0", "") + " kHz");
    if (! info->knowsLevel)
        facts.add ("No input level");
    if (info->hasCabinet && cabinetOn)
        warnings.add ("Cabinet already in capture");
    if (load > 0.5f)
        warnings.add ("Heavy model");
    details = facts.joinIntoString (u8 ("  ·  "));
    warning = warnings.joinIntoString (u8 ("  ·  "));
}

std::unique_ptr<juce::Component> makeBoardScreen (Context& c, const juce::String& name, juce::StringArray devices) { return std::make_unique<BoardScreen> (c, name, devices); }
std::unique_ptr<juce::Component> makeAmpScreen (Context& c) { return std::make_unique<AmpScreen> (c); }

} // namespace nyz::ui
