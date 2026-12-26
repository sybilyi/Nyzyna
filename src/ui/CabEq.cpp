#include "Screens.h"
#include "../dsp/CabModel.h"

namespace nyz::ui
{

namespace
{

CabType currentCab (const Session& s)
{
    return s.amp() == 2 ? CabType::splitFourTen : s.index (Pid::cabType) == 1 ? CabType::eightTen : CabType::twoTen;
}

struct SlotPids { int on, source, position, distance, level, pan, phase; };
constexpr SlotPids kSlots[] {
    { Pid::micAOn, Pid::micASource, Pid::micAPosition, Pid::micADistance, Pid::micALevel, Pid::micAPan, Pid::micAPhase },
    { Pid::micBOn, Pid::micBSource, Pid::micBPosition, Pid::micBDistance, Pid::micBLevel, Pid::micBPan, Pid::micBPhase }
};

/** Microphone of a slot, -1 for the user's IR. */
int micOf (const Session& s, int slot)
{
    const int source = s.index (kSlots[slot].source);
    return source >= kIrSource ? -1 : juce::jmin (source, micCount (currentCab (s)) - 1);
}

juce::String spriteOf (CabType cab, int mic) { return mic < 0 ? juce::String() : "mic_" + juce::String (micId (cab, mic)); }

// --- One microphone slot ---------------------------------------------------------------------------------------------

class SlotPanel final : public juce::Component, public Live
{
public:
    SlotPanel (Context& c, int index)
        : ctx (c), slot (index), pids (kSlots[index]), on (c, pids.on), position (c, pids.position), distance (c, pids.distance),
          level (c, pids.level), pan (c, pids.pan), phase (c, pids.phase, u8 ("Phase 180°"))
    {
        setSize (330, 484);
        on.setBounds (switchAt (276, 18, 32, 24));
        source.setBounds (20, 56, 290, 32);
        source.setTitle ("Source");
        source.onChange = [this] (int i)
        {
            const bool ir = i == sourceCount - 1;
            ctx.session.set (pids.source, (float) (ir ? kIrSource : i));
            if (ir && ctx.session.ir (slot).stored.isEmpty())
                choose();
        };
        openFile.setBounds (20, 196, 140, 30);
        openFile.onClick = [this] { choose(); };
        clear.setBounds (168, 196, 96, 30);
        clear.onClick = [this] { ctx.session.clearIr (slot); };
        position.setBounds (18, 340, 72, 92);
        distance.setBounds (92, 340, 72, 92);
        level.setBounds (166, 340, 72, 92);
        pan.setBounds (240, 340, 72, 92);
        phase.setBounds (switchAt (20, 444, 150, 24));
        for (juce::Component* k : std::initializer_list<juce::Component*> { &on, &source, &position, &distance, &level, &pan, &phase })
            addAndMakeVisible (k);
        addChildComponent (openFile);
        addChildComponent (clear);
        ctx.live.add (this);
        tick();
    }

    ~SlotPanel() override { ctx.live.remove (this); }

    void tick() override
    {
        const auto cab = currentCab (ctx.session);
        const int mic = micOf (ctx.session, slot);
        const bool active = ctx.session.on (pids.on);
        const auto file = ctx.session.ir (slot);
        if (cab == shownCab && mic == shownMic && active == shownOn && file == shownFile && sourceCount > 0)
            return;
        shownCab = cab;
        shownMic = mic;
        shownOn = active;
        shownFile = file;

        juce::StringArray names;
        for (int i = 0; i < micCount (cab); ++i)
            names.add (u8 (micName (cab, i)));
        names.add ("User IR (WAV)");
        sourceCount = names.size();
        source.setItems (names, mic < 0 ? sourceCount - 1 : mic);

        const bool ir = mic < 0;
        openFile.setVisible (ir);
        clear.setVisible (ir && (file.stored.isNotEmpty() || file.error.isNotEmpty()));
        position.setEnabled (active && ! ir);
        distance.setEnabled (active && ! ir);
        for (juce::Component* k : std::initializer_list<juce::Component*> { &level, &pan, &phase, &source })
            k->setEnabled (active);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawCard (g, r, colour::panel, 12.0f);
        g.setColour (colour::ink);
        g.setFont (font (17.0f, Weight::semibold));
        g.drawText (u8 (slot == 0 ? "Mic A" : "Mic B"), 20, 16, 200, 28, juce::Justification::centredLeft);

        const float alpha = shownOn ? 1.0f : 0.35f;
        if (shownMic >= 0)
        {
            const auto id = spriteOf (shownCab, shownMic);
            if (const auto* s = ctx.art.sprite (id); s != nullptr && s->picture.isNotEmpty())
            {
                const juce::Graphics::ScopedSaveState save (g);
                g.addTransform (juce::AffineTransform::scale (1.2f).translated (165.0f, 146.0f));
                ctx.art.drawSprite (g, id, 0, {}, alpha);
            }
            return;
        }
        const auto field = juce::Rectangle<float> (20.0f, 104.0f, 290.0f, 80.0f);
        g.setColour (colour::ground);
        g.fillRoundedRectangle (field, 8.0f);
        const bool bad = shownFile.error.isNotEmpty();
        g.setColour (bad ? colour::clip : shownFile.stored.isNotEmpty() ? colour::ink : colour::dim);
        g.setFont (font (13.0f, Weight::medium));
        g.drawFittedText (bad ? shownFile.error : shownFile.stored.isNotEmpty() ? shownFile.name : juce::String ("No file yet. Any WAV with a cabinet response up to 2 seconds will do."),
                          field.toNearestInt().reduced (14, 8), juce::Justification::centred, 4);
    }

private:
    void choose()
    {
        chooser = std::make_unique<juce::FileChooser> ("Open IR", juce::File(), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe = SafePointer<SlotPanel> (this)] (const juce::FileChooser& f)
        {
            if (safe == nullptr || f.getResult() == juce::File())
                return;
            if (const auto error = safe->ctx.session.loadIr (safe->slot, f.getResult()); error.isNotEmpty())
                safe->ctx.notice (error);
        });
    }

    Context& ctx;
    int slot;
    SlotPids pids;
    PillSwitch on;
    Chooser source;
    Button openFile { "Open WAV", Icon::folder }, clear { "Remove", {}, Button::Look::outline };
    FlatKnob position, distance, level, pan;
    PillSwitch phase;
    std::unique_ptr<juce::FileChooser> chooser;
    CabType shownCab = CabType::twoTen;
    int shownMic = -2, sourceCount = 0;
    bool shownOn = false;
    Session::UserFile shownFile;
};

// --- Cabinet with its microphones ------------------------------------------------------------------------------------

/** Microphone that can be dragged: sideways along the cone, up and down closer or farther. */
class MicOnCab final : public juce::Component, public Live
{
public:
    MicOnCab (Context& c, int index) : ctx (c), slot (index), pids (kSlots[index])
    {
        setTitle (u8 (slot == 0 ? "Microphone A" : "Microphone B")); // "Mic A" is its switch
        ctx.live.add (this);
    }
    ~MicOnCab() override { ctx.live.remove (this); }

    /** speaker: centre in the parent. */
    void setSpeaker (juce::Point<float> centre, float reach, float s) { speaker = centre; radius = reach; scale = s; stale = true; }

    void tick() override
    {
        const int mic = micOf (ctx.session, slot);
        const bool here = mic >= 0 && ctx.session.on (pids.on) && ctx.session.on (Pid::cabOn);
        setVisible (here);
        const auto now = spriteOf (currentCab (ctx.session), mic);
        const float p = ctx.session.get (pids.position), d = ctx.session.get (pids.distance);
        if (! here || (now == id && p == shownP && d == shownD && ! stale))
            return;
        id = now;
        shownP = p;
        shownD = d;
        stale = false;
        const auto* s = ctx.art.sprite (id);
        const auto frame = s != nullptr ? s->frame : juce::Rectangle<float> (60.0f, 60.0f);
        const auto anchor = s != nullptr ? s->anchor : juce::Point<float> (30.0f, 30.0f);
        const juce::Point<float> at (speaker.x + radius * p * 0.01f, speaker.y + 0.9f * radius * d * 0.01f);
        const auto corner = (at - anchor * scale).toInt();
        inside = at - corner.toFloat();
        setBounds (corner.x, corner.y, (int) std::ceil (frame.getWidth() * scale) + 1, (int) std::ceil (frame.getHeight() * scale) + 1);
        repaint();
    }

    bool hitTest (int x, int y) override { return juce::Rectangle<float> (46.0f * scale, 130.0f * scale).withCentre (inside.translated (0.0f, 38.0f * scale)).contains ((float) x, (float) y); }

    void paint (juce::Graphics& g) override
    {
        {
            const juce::Graphics::ScopedSaveState save (g);
            g.addTransform (juce::AffineTransform::scale (scale).translated (inside));
            if (const auto* s = ctx.art.sprite (id); s != nullptr && s->picture.isNotEmpty())
                ctx.art.drawSprite (g, id, 0, {});
            else
            {
                g.setColour (colour::dim);
                g.fillEllipse (juce::Rectangle<float> (34.0f, 34.0f).withCentre ({}));
            }
        }
        const auto badge = juce::Rectangle<float> (18.0f, 18.0f).withCentre (inside);
        g.setColour (isMouseOverOrDragging() ? colour::lamp : colour::ink);
        g.fillEllipse (badge);
        g.setColour (colour::ground);
        g.setFont (font (11.5f, Weight::semibold));
        g.drawText (slot == 0 ? "A" : "B", badge, juce::Justification::centred);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDown (const juce::MouseEvent&) override
    {
        startP = ctx.session.get (pids.position);
        startD = ctx.session.get (pids.distance);
        toFront (false);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto e2 = e.getEventRelativeTo (getParentComponent());
        const float dx = (float) e2.getDistanceFromDragStartX(), dy = (float) e2.getDistanceFromDragStartY();
        if (! dragging)
        {
            if (juce::jmax (std::abs (dx), std::abs (dy)) <= 3.0f)
                return; // a click with an unsteady hand
            dragging = true;
            ctx.session.begin ({ pids.position, pids.distance });
        }
        ctx.session.drag (pids.position, startP + 100.0f * dx / radius);
        ctx.session.drag (pids.distance, startD + 100.0f * dy / (0.9f * radius));
        const auto text = [this] (int pid) { return names::shortName (pid) + " " + names::value (pid, ctx.session.get (pid)); };
        ctx.bubble (*this, text (pids.position) + "   " + text (pids.distance));
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (std::exchange (dragging, false))
            ctx.session.end();
        ctx.hideBubble();
        repaint();
    }

private:
    Context& ctx;
    int slot;
    SlotPids pids;
    juce::String id;
    juce::Point<float> speaker, inside;
    float radius = 60.0f, scale = 1.0f, shownP = -1.0f, shownD = -1.0f, startP = 0.0f, startD = 0.0f;
    bool stale = true, dragging = false;
};

class CabScreen final : public juce::Component, public Live
{
public:
    explicit CabScreen (Context& c)
        : ctx (c), a (c, 0), b (c, 1), on (c, Pid::cabOn, "Cabinet on"), tweeter (c, Pid::cabTweeter), reflex (c, Pid::cabReflex, "Bass Reflex"),
          type (c, Pid::cabType, { u8 ("2×10"), u8 ("8×10") }), micA (c, 0), micB (c, 1)
    {
        setInterceptsMouseClicks (false, true);
        a.setTopLeftPosition (24, 16);
        b.setTopLeftPosition (kWidth - 24 - 330, 16);
        on.setBounds (switchAt (44, 520, 200, 26));
        type.setBounds (390, 506, 150, 34);
        tweeter.setBounds (562, 476, 76, 94);
        reflex.setBounds (switchAt (662, 510, 140, 26));
        for (juce::Component* k : std::initializer_list<juce::Component*> { &a, &b, &on })
            addAndMakeVisible (k);
        for (juce::Component* k : std::initializer_list<juce::Component*> { &type, &tweeter, &reflex, &micA, &micB })
            addChildComponent (k);
        ctx.live.add (this);
        tick();
    }

    ~CabScreen() override { ctx.live.remove (this); }

    void tick() override
    {
        const auto now = currentCab (ctx.session);
        if (cab == nullptr || now != shown)
        {
            shown = now;
            repaint();
            const char* id = now == CabType::twoTen ? "cab210" : now == CabType::eightTen ? "cab810" : "cabsplit";
            cab = std::make_unique<DeviceView> (ctx, id, ctx.art.place (id, id).translated (0.0f, (float) -kStageTop));
            addAndMakeVisible (*cab, 0);
            const auto& art = cab->art();
            const float scale = (float) (double) art.raw.getProperty ("micScale", 1.0);
            const auto corner = cab->body().getPosition() + cab->getPosition().toFloat();
            const size_t second = now == CabType::twoTen ? 1 : now == CabType::eightTen ? 3 : 1;
            for (int i = 0; i < 2; ++i)
                if (const size_t n = i == 0 ? 0 : second; n < art.speakers.size())
                    (i == 0 ? micA : micB).setSpeaker (corner + art.speakers[n].centre, art.speakers[n].radius, scale);
            type.setVisible (now != CabType::splitFourTen);
            tweeter.setVisible (hasTweeter (now));
            reflex.setVisible (hasReflex (now));
        }
        cab->setAlpha (ctx.session.on (Pid::cabOn) ? 1.0f : 0.4f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto body = cab->body() + cab->getPosition().toFloat();
        drawFloor (g, body.getCentreX(), body.getBottom(), body.getWidth() * 0.9f);
    }

private:
    Context& ctx;
    SlotPanel a, b;
    PillSwitch on;
    FlatKnob tweeter;
    PillSwitch reflex;
    Segments type;
    std::unique_ptr<DeviceView> cab;
    MicOnCab micA, micB;
    CabType shown = CabType::twoTen;
};

// --- Equaliser -------------------------------------------------------------------------------------------------------

class EqScreen final : public juce::Component, public Live
{
public:
    explicit EqScreen (Context& c) : ctx (c), on (c, Pid::eqOn, "Equalizer on")
    {
        on.setBounds (switchAt (44, 20, 220, 26));
        flat.setBounds (kWidth - 44 - 100, 18, 100, 30);
        flat.onClick = [this]
        {
            std::vector<std::pair<int, float>> all;
            for (auto& f : faders)
                all.push_back ({ f->pid(), 0.0f });
            for (auto& k : cuts)
                all.push_back ({ k->pid(), kParams[(size_t) k->pid()].def });
            ctx.session.set (all, "Equalizer reset");
        };
        addAndMakeVisible (on);
        addAndMakeVisible (flat);
        Art::Control k;
        k.type = "fader";
        k.sprite = "fader_cap_l";
        k.size = 34.0f;
        k.travel = kTravel;
        for (int i = 0; i < kBands; ++i)
        {
            auto& f = faders.emplace_back (std::make_unique<SpriteFader> (ctx, Pid::eq9b1 + i, k));
            f->place ({ xOf (Equaliser::kNine[(size_t) i]), kMiddle });
            addAndMakeVisible (*f);
        }
        for (int i = 0; i < 2; ++i)
        {
            auto& q = cuts.emplace_back (std::make_unique<FlatKnob> (ctx, i == 0 ? Pid::eqHpf : Pid::eqLpf, true, 58.0f));
            q->setBounds (i == 0 ? 40 : kWidth - 40 - 96, 474, 96, 100);
            addAndMakeVisible (*q);
        }
        ctx.live.add (this);
        tick();
    }

    ~EqScreen() override { ctx.live.remove (this); }

    void tick() override
    {
        const auto v = ctx.session.values();
        if (! (v == shown))
        {
            shown = v;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto card = juce::Rectangle<float> (24.0f, 62.0f, 1152.0f, 402.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff171c1a), 0.0f, card.getY(), juce::Colour (0xff0d100f), 0.0f, card.getBottom(), false));
        g.fillRoundedRectangle (card, 12.0f);
        g.setColour (colour::line);
        g.drawRoundedRectangle (card.reduced (0.5f), 12.0f, 1.0f);

        g.setFont (font (11.0f));
        for (int db = -12; db <= 12; db += 6)
        {
            g.setColour (colour::line.withAlpha (db == 0 ? 1.0f : 0.5f));
            g.fillRect (72.0f, yOf ((float) db), 1064.0f, 1.0f);
            g.setColour (colour::dim);
            g.drawText ((db > 0 ? "+" : "") + juce::String (db).replace ("-", u8 ("−")), juce::Rectangle<float> (32.0f, yOf ((float) db) - 8.0f, 32.0f, 16.0f), juce::Justification::centredRight);
        }
        for (int i = 0; i < kBands; ++i) // slots of the faders
        {
            const auto slot = juce::Rectangle<float> (5.0f, kTravel + 26.0f).withCentre ({ xOf (Equaliser::kNine[(size_t) i]), kMiddle });
            g.setColour (juce::Colours::black);
            g.fillRoundedRectangle (slot, 2.5f);
            g.setColour (colour::line);
            g.drawRoundedRectangle (slot, 2.5f, 0.8f);
        }

        // One line, which belongs to the faders and meets every one of them. It grows dark where HPF and LPF take the sound away.
        auto bands = Chain::eqParams (shown), cut = bands;
        bands.hpf = Equaliser::Params().hpf;
        bands.lpf = Equaliser::Params().lpf;
        cut.nine = {};
        const Equaliser::Curve curve (bands, 96000.0), left (cut, 96000.0);
        const auto c = ctx.session.on (Pid::eqOn) ? colour::lamp : colour::dim;
        const float from = xOf (20.0), to = xOf (20000.0);
        juce::ColourGradient light, glow;
        for (auto* k : { &light, &glow })
        {
            k->point1 = { from, 0.0f };
            k->point2 = { to, 0.0f };
        }
        juce::Path line;
        for (int i = 0; i <= 400; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, i / 400.0);
            const float x = xOf (hz), y = yOf ((float) juce::jlimit (-60.0, 24.0, curve.db (hz)));
            if (i == 0) line.startNewSubPath (x, y); else line.lineTo (x, y);
            if (i % 5 == 0)
            {
                const double at = juce::jlimit (0.0, 1.0, (double) ((x - from) / (to - from)));
                const float share = (float) juce::jmin (1.0, std::pow (10.0, left.db (hz) / 20.0));
                light.addColour (at, c.withAlpha (juce::jmax (0.25f, share))); // the faders keep their line
                glow.addColour (at, c.withAlpha (0.10f * share));
            }
        }
        {
            const juce::Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (card.reduced (2.0f).getSmallestIntegerContainer());
            juce::Path area (line);
            area.lineTo (to, yOf (0.0f));
            area.lineTo (from, yOf (0.0f));
            area.closeSubPath();
            g.setGradientFill (glow);
            g.fillPath (area);
            g.setGradientFill (light);
            g.strokePath (line, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        for (int i = 0; i < kBands; ++i)
        {
            const int pid = Pid::eq9b1 + i;
            const float x = xOf (Equaliser::kNine[(size_t) i]);
            g.setColour (colour::ink);
            g.setFont (font (13.0f, Weight::medium));
            g.drawText (names::shortName (pid), juce::Rectangle<float> (90.0f, 18.0f).withCentre ({ x, 432.0f }), juce::Justification::centred);
            g.setColour (colour::dim);
            g.setFont (font (11.5f));
            g.drawText (names::value (pid, shown[pid]), juce::Rectangle<float> (90.0f, 16.0f).withCentre ({ x, 450.0f }), juce::Justification::centred);
        }
    }

private:
    static constexpr float kTravel = 256.0f, kMiddle = 246.0f;
    static constexpr int kBands = 9;

    /** The faders stand evenly although their frequencies do not, so the axis bends a little from one to the next. It is
        a monotone cubic (Fritsch and Carlson): no corners in the curve, and every fader exactly on it. */
    static float xOf (double hz)
    {
        constexpr size_t n = kBands + 2;
        struct Axis { std::array<double, n> at, x, slope; };
        static const Axis axis = []
        {
            Axis a {};
            a.at.front() = std::log2 (20.0);
            a.x.front() = 100.0;
            for (size_t i = 0; i < kBands; ++i)
            {
                a.at[i + 1] = std::log2 (Equaliser::kNine[i]);
                a.x[i + 1] = 172.0 + 107.0 * (double) i;
            }
            a.at.back() = std::log2 (20000.0);
            a.x.back() = 1150.0;
            const auto rise = [&a] (size_t i) { return (a.x[i + 1] - a.x[i]) / (a.at[i + 1] - a.at[i]); };
            a.slope.front() = rise (0);
            a.slope.back() = rise (n - 2);
            for (size_t i = 1; i + 1 < n; ++i)
                a.slope[i] = 2.0 / (1.0 / rise (i - 1) + 1.0 / rise (i));
            return a;
        }();
        const double at = std::log2 (hz);
        size_t i = 0;
        while (i + 2 < n && at > axis.at[i + 1])
            ++i;
        const double h = axis.at[i + 1] - axis.at[i], t = (at - axis.at[i]) / h, u = 1.0 - t;
        return (float) (u * u * (1.0 + 2.0 * t) * axis.x[i] + t * t * (3.0 - 2.0 * t) * axis.x[i + 1]
                        + h * t * u * (u * axis.slope[i] - t * axis.slope[i + 1]));
    }
    static float yOf (float db) { return kMiddle - 0.5f * kTravel * db / 12.0f; }

    Context& ctx;
    PillSwitch on;
    Button flat { "Reset", {}, Button::Look::outline };
    std::vector<std::unique_ptr<SpriteFader>> faders;
    std::vector<std::unique_ptr<FlatKnob>> cuts;
    Values shown;
};

} // namespace

std::unique_ptr<juce::Component> makeCabScreen (Context& c) { return std::make_unique<CabScreen> (c); }
std::unique_ptr<juce::Component> makeEqScreen (Context& c) { return std::make_unique<EqScreen> (c); }

} // namespace nyz::ui
