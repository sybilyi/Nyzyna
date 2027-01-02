#include "Controls.h"

namespace nyz::ui
{

namespace
{
    constexpr float kFirst = -0.75f * juce::MathConstants<float>::pi, kLast = 0.75f * juce::MathConstants<float>::pi;

    class ValueHandler final : public juce::AccessibilityHandler
    {
    public:
        struct Value final : juce::AccessibilityValueInterface
        {
            Value (Control& c, Session& s) : control (c), session (s) {}
            bool isReadOnly() const override { return false; }
            double getCurrentValue() const override { return session.get (control.pid()); }
            juce::String getCurrentValueAsString() const override { return names::value (control.pid(), session.get (control.pid())); }
            void setValueAsString (const juce::String& t) override { if (const auto v = names::parse (control.pid(), t)) session.set (control.pid(), *v); }
            void setValue (double v) override { session.set (control.pid(), kParams[(size_t) control.pid()].legal ((float) v)); }
            AccessibleValueRange getRange() const override
            {
                const auto& p = kParams[(size_t) control.pid()];
                return { { p.min, p.max }, p.isStepped() ? 1.0 : (p.max - p.min) / 100.0 };
            }
            Control& control;
            Session& session;
        };

        ValueHandler (Control& c, Session& s)
            : AccessibilityHandler (c, kParams[(size_t) c.pid()].isSwitch() ? juce::AccessibilityRole::toggleButton : juce::AccessibilityRole::slider,
                                    juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [&c, &s] { if (kParams[(size_t) c.pid()].isSwitch()) s.toggle (c.pid()); }),
                                    Interfaces { std::make_unique<Value> (c, s) }) {}
    };
}

// --- Control ---------------------------------------------------------------------------------------------------------

Control::Control (Context& c, int pid) : ctx (c), id (0)
{
    setPid (pid);
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (false);
    ctx.live.add (this);
}

Control::~Control() { ctx.live.remove (this); }

void Control::setPid (int p)
{
    p = juce::jmax (0, p);
    if (p == id && getTitle().isNotEmpty())
        return;
    id = p;
    setTitle (names::full (id));
    shown = -1.0e9f;
    repaint();
}

void Control::tick()
{
    const float v = value();
    const bool l = ctx.session.locked (id);
    if (v != shown || l != shownLock)
    {
        shown = v;
        shownLock = l;
        repaint();
    }
}

void Control::mouseDown (const juce::MouseEvent& e)
{
    ctx.endTyping(); // before a gesture begins
    if (e.mods.isPopupMenu())
        showMenu();
}

void Control::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (w.isInertial || w.deltaY == 0.0f || ! isEnabled())
        return;
    nudge (w.deltaY > 0.0f ? 1 : -1, e.mods.isShiftDown());
    showValue();
}

void Control::nudge (int steps, bool fine)
{
    const auto& p = info();
    ctx.session.set (id, p.isStepped() ? p.legal (value() + (float) steps) : p.fromKnob (knob() + steps * (fine ? 0.002 : 0.02)));
}

bool Control::keyPressed (const juce::KeyPress& k)
{
    const bool fine = k.getModifiers().isShiftDown();
    if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::rightKey))        nudge (1, fine);
    else if (k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::leftKey))  nudge (-1, fine);
    else if (k.isKeyCode (juce::KeyPress::pageUpKey))                                         nudge (5, false);
    else if (k.isKeyCode (juce::KeyPress::pageDownKey))                                       nudge (-5, false);
    else if (k.isKeyCode (juce::KeyPress::homeKey))                                           ctx.session.set (id, info().min);
    else if (k.isKeyCode (juce::KeyPress::endKey))                                            ctx.session.set (id, info().max);
    else if (k.isKeyCode (juce::KeyPress::deleteKey))                                         ctx.session.set (id, info().def);
    else if (k.isKeyCode (juce::KeyPress::returnKey))                                         { if (info().isSwitch()) ctx.session.toggle (id); else typeValue(); }
    else if (k.isKeyCode (juce::KeyPress::spaceKey) && info().isSwitch())                     ctx.session.toggle (id);
    else return false;
    showValue();
    return true;
}

void Control::showMenu()
{
    auto& s = ctx.session;
    const juce::String target (info().id);
    bool mapped = false;
    for (auto& r : s.midiRules())
        mapped = mapped || r.target == target;

    juce::PopupMenu m;
    m.addSectionHeader (names::full (id));
    if (! info().isSwitch())
        m.addItem (1, u8 ("Enter value…"));
    m.addItem (2, juce::String ("Reset to ") + names::value (id, info().def));
    m.addItem (3, u8 (s.locked (id) ? "Unlock" : "Lock"));
    m.addSeparator();
    m.addItem (4, u8 (s.learning() == target ? "Waiting for MIDI… (cancel)" : "MIDI Learn"));
    if (mapped)
        m.addItem (5, "Remove MIDI");

    m.setLookAndFeel (&getLookAndFeel());
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe = SafePointer<Control> (this), target] (int choice)
    {
        if (safe == nullptr)
            return;
        auto& session = safe->ctx.session;
        switch (choice)
        {
            case 1: safe->typeValue(); break;
            case 2: session.set (safe->id, safe->info().def); break;
            case 3: session.setLocked (safe->id, ! session.locked (safe->id)); break;
            case 4:
                session.learn (session.learning() == target ? juce::String() : target);
                if (session.learning().isNotEmpty() && safe->ctx.notice)
                    safe->ctx.notice ("Press a pedal or turn a knob on your controller: " + names::full (safe->id));
                break;
            case 5: session.removeMidi (target); break;
            default: break;
        }
    });
}

void Control::typeValue()
{
    if (ctx.root == nullptr || info().isSwitch())
        return;
    editor = std::make_unique<juce::TextEditor>();
    auto& e = *editor;
    e.setFont (font (13.0f));
    e.setJustification (juce::Justification::centred);
    e.setText (names::value (id, value()), false);
    const auto at = ctx.root->getLocalArea (this, getLocalBounds()).getCentre();
    e.setBounds (juce::Rectangle<int> (92, 28).withCentre (at).constrainedWithin (ctx.root->getLocalBounds()));
    ctx.root->addAndMakeVisible (e);
    e.selectAll();
    e.grabKeyboardFocus();
    const auto finish = [safe = SafePointer<Control> (this)] (bool accept)
    {
        if (safe == nullptr || safe->editor == nullptr)
            return;
        const auto text = safe->editor->getText();
        safe->editor = nullptr;
        if (accept)
            if (const auto v = names::parse (safe->id, text))
                safe->ctx.session.set (safe->id, *v);
    };
    const auto later = [finish] (bool accept) { juce::MessageManager::callAsync ([finish, accept] { finish (accept); }); }; // the box calls this itself
    e.onReturnKey = [later] { later (true); };
    e.onEscapeKey = [later] { later (false); };
    e.onFocusLost = [later] { later (true); };
    ctx.typing = [finish] { finish (true); };
}

void Control::paintMarks (juce::Graphics& g, juce::Rectangle<float> shape, float corner)
{
    if (hasKeyboardFocus (false))
    {
        g.setColour (colour::lamp);
        g.drawRoundedRectangle (shape, corner, 1.6f);
    }
    if (ctx.session.locked (id))
    {
        const auto r = juce::Rectangle<float> (16.0f, 16.0f).withCentre ({ shape.getRight() - 6.0f, shape.getY() + 6.0f });
        g.setColour (colour::ground);
        g.fillEllipse (r);
        drawIcon (g, Icon::lock, r.reduced (3.0f), colour::lamp, 2.4f);
    }
}

std::unique_ptr<juce::AccessibilityHandler> Control::createAccessibilityHandler() { return std::make_unique<ValueHandler> (*this, ctx.session); }

// --- Knob ------------------------------------------------------------------------------------------------------------

void Knob::mouseDown (const juce::MouseEvent& e)
{
    Control::mouseDown (e);
    dragging = e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu() && isEnabled();
    if (! dragging)
        return;
    position = knob();
    last = e.position;
    ctx.session.begin (pid());
    showValue();
}

void Knob::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;
    const double way = horizontal ? e.position.x - last.x : last.y - e.position.y;
    last = e.position;
    position = juce::jlimit (0.0, 1.0, position + way / (travel * (e.mods.isShiftDown() ? 10.0 : 1.0)));
    ctx.session.drag (pid(), info().fromKnob (position));
    showValue();
}

void Knob::mouseUp (const juce::MouseEvent&)
{
    if (! dragging)
        return;
    dragging = false;
    ctx.session.end (pid());
    if (ctx.hideBubble)
        ctx.hideBubble();
}

void Knob::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isLeftButtonDown())
    {
        dragging = false;
        ctx.session.set (pid(), info().def);
        showValue();
    }
}

// --- Rendered controls -----------------------------------------------------------------------------------------------

namespace
{
    /** Size and anchor of a sprite, or of a stand-in while its picture does not exist yet. */
    std::pair<juce::Rectangle<float>, juce::Point<float>> frameOf (Art& art, const Art::Control& c)
    {
        if (const auto* s = art.sprite (c.sprite); s != nullptr && s->picture.isNotEmpty())
            return { s->frame, s->anchor };
        const float side = c.size * 1.2f;
        return { { side, side }, { side * 0.5f, side * 0.5f } };
    }

    juce::Rectangle<int> boundsAt (Art& art, const Art::Control& c, juce::Point<float> at, juce::Point<float>& anchor)
    {
        const auto [frame, a] = frameOf (art, c);
        const juce::Point<int> corner ((int) std::floor (at.x - a.x), (int) std::floor (at.y - a.y));
        anchor = at - corner.toFloat();
        return { corner.x, corner.y, (int) std::ceil (frame.getWidth()) + 1, (int) std::ceil (frame.getHeight()) + 1 };
    }

    bool hasPicture (Art& art, const Art::Control& c)
    {
        const auto* s = art.sprite (c.sprite);
        return s != nullptr && s->picture.isNotEmpty();
    }
}

SpriteKnob::SpriteKnob (Context& c, int pid, const Art::Control& s) : Knob (c, pid), spec (s) {}
void SpriteKnob::place (juce::Point<float> at) { setBounds (boundsAt (ctx.art, spec, at, anchor)); }
bool SpriteKnob::hitTest (int x, int y) { return anchor.getDistanceFrom ({ (float) x, (float) y }) < 0.6f * spec.size; }

void SpriteKnob::paint (juce::Graphics& g)
{
    if (hasPicture (ctx.art, spec))
        ctx.art.drawSprite (g, spec.sprite, juce::roundToInt (knob() * 100.0), anchor);
    else
    {
        const auto r = juce::Rectangle<float> (spec.size * 0.86f, spec.size * 0.86f).withCentre (anchor);
        g.setColour (colour::ground);
        g.fillEllipse (r);
        const float a = kFirst + (float) knob() * (kLast - kFirst);
        g.setColour (colour::ink);
        g.drawLine (juce::Line<float> (anchor.getPointOnCircumference (spec.size * 0.18f, a), anchor.getPointOnCircumference (spec.size * 0.38f, a)), 3.0f);
    }
    paintMarks (g, juce::Rectangle<float> (spec.size * 1.08f, spec.size * 1.08f).withCentre (anchor), spec.size * 0.54f);
}

SpriteFader::SpriteFader (Context& c, int pid, const Art::Control& s) : Knob (c, pid), spec (s) { travel = s.travel; }

void SpriteFader::place (juce::Point<float> at)
{
    const float w = juce::jmax (24.0f, spec.size + 6.0f);
    setBounds (juce::Rectangle<float> (w, spec.travel + 34.0f).withCentre (at).toNearestInt());
}

void SpriteFader::paint (juce::Graphics& g)
{
    const auto centre = getLocalBounds().toFloat().getCentre();
    const juce::Point<float> cap (centre.x, centre.y + spec.travel * (0.5f - (float) knob()));
    if (hasPicture (ctx.art, spec))
        ctx.art.drawSprite (g, spec.sprite, 0, cap);
    else
    {
        g.setColour (colour::ground);
        g.fillRoundedRectangle (juce::Rectangle<float> (4.0f, spec.travel + 8.0f).withCentre (centre), 2.0f);
        g.setColour (colour::ink);
        g.fillRoundedRectangle (juce::Rectangle<float> (spec.size, spec.size * 0.6f).withCentre (cap), 2.0f);
    }
    paintMarks (g, juce::Rectangle<float> (spec.size + 6.0f, spec.size + 2.0f).withCentre (cap), 4.0f);
}

SpriteSwitch::SpriteSwitch (Context& c, int pid, const Art::Control& s)
    : Control (c, pid), spec (s), button (pid < 0), toggle (pid >= 0 && s.type != "foot")
{
    if (button)
        setTitle (s.label);
}

void SpriteSwitch::place (juce::Point<float> at)
{
    auto area = boundsAt (ctx.art, spec, at, anchor);
    if (toggle)
    {
        metal = { -24.0f, -27.0f, 48.0f, 54.0f };
        if (! spec.marks.isEmpty()) // printed 22 units right of the centre
        {
            float width = 0.0f;
            for (auto& m : spec.marks)
                width = juce::jmax (width, textWidth (font (12.0f, Weight::semibold), m));
            marks = metal.withX (19.0f).withWidth (width + 3.0f); // no further: the foot switch of the Digital Wah is near
            metal.setRight (marks.getX());
        }
        if (spec.label.isNotEmpty())
            name = juce::Rectangle<float> (textWidth (font (13.5f, Weight::semibold), spec.label.toUpperCase()) + 8.0f, spec.labelDy + 10.0f - metal.getBottom())
                       .withCentre ({ 0.0f, 0.5f * (metal.getBottom() + spec.labelDy + 10.0f) });
        area = area.getUnion ((metal.getUnion (marks).getUnion (name) + at).getSmallestIntegerContainer());
        anchor = at - area.getPosition().toFloat();
    }
    setBounds (area);
}

bool SpriteSwitch::hitTest (int x, int y)
{
    const auto p = juce::Point<int> (x, y).toFloat() - anchor;
    return toggle ? metal.contains (p) || marks.contains (p) || name.contains (p) : p.getDistanceFromOrigin() < 0.72f * spec.size;
}

void SpriteSwitch::tick()
{
    if (! button)
        Control::tick();
}

void SpriteSwitch::step()
{
    if (button)
    {
        if (onPress)
            onPress();
        return;
    }
    if (info().isSwitch())
        ctx.session.toggle (pid());
    else
        ctx.session.set (pid(), value() < info().max ? info().legal (value() + 1.0f) : info().min);
}

void SpriteSwitch::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (! button)
            Control::mouseDown (e);
        return;
    }
    down = true;
    pulled = false;
    repaint();
    if (! toggle)
        step(); // on press, as with a real pedal
}

void SpriteSwitch::mouseDrag (const juce::MouseEvent& e)
{
    if (! down || ! toggle)
        return;
    const float up = e.mouseDownPosition.y - e.position.y;
    const float steps = std::floor ((std::abs (up) + 6.0f) / 16.0f); // the first one after 10 units
    if (steps == 0.0f && ! pulled)
        return;
    if (! std::exchange (pulled, true))
    {
        start = value();
        ctx.session.begin (pid());
    }
    ctx.session.drag (pid(), info().legal (start + (up > 0.0f ? steps : -steps)));
}

void SpriteSwitch::mouseUp (const juce::MouseEvent& e)
{
    mouseDrag (e); // where the button is let go counts, however fast the move was
    if (! std::exchange (down, false))
        return;
    repaint();
    if (pulled)
        ctx.session.end (pid());
    else if (toggle && contains (e.getPosition()))
    {
        const auto p = e.position - anchor;
        const int last = spec.marks.size() - 1;
        if (marks.contains (p)) // lines of text around y = -2, 15 units apart or 25 if there are two
            ctx.session.set (pid(), (float) juce::jlimit (0, last, juce::roundToInt (0.5f * (float) last - (p.y + 2.0f) / (last > 1 ? 15.0f : 25.0f))));
        else
            step();
    }
}

bool SpriteSwitch::keyPressed (const juce::KeyPress& k)
{
    if (button && (k.isKeyCode (juce::KeyPress::returnKey) || k.isKeyCode (juce::KeyPress::spaceKey)))
    {
        step();
        return true;
    }
    return ! button && Control::keyPressed (k);
}

void SpriteSwitch::paint (juce::Graphics& g)
{
    const bool foot = spec.type == "foot";
    const int position = button || foot ? (down ? 1 : 0) : ctx.session.index (pid());
    const int frame = juce::isPositiveAndBelow (position, (int) spec.states.size()) ? spec.states[(size_t) position] : position;
    if (hasPicture (ctx.art, spec))
        ctx.art.drawSprite (g, spec.sprite, frame, anchor);
    else
    {
        const auto r = juce::Rectangle<float> (spec.size * 0.8f, spec.size * 0.8f).withCentre (anchor);
        g.setColour (colour::dim);
        g.fillEllipse (r);
        if (! foot)
        {
            const float up = info().isSwitch() ? (position != 0 ? -1.0f : 1.0f) : 1.0f - (float) position;
            g.setColour (colour::ink);
            g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (anchor.translated (0.0f, up * spec.size * 0.42f)));
        }
    }
    paintMarks (g, juce::Rectangle<float> (spec.size * 1.1f, spec.size * 1.1f).withCentre (anchor), spec.size * 0.55f);
}

// --- Flat controls ---------------------------------------------------------------------------------------------------

juce::Rectangle<float> FlatKnob::valueArea() const { return getLocalBounds().toFloat().removeFromBottom (18.0f); }

void FlatKnob::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    const float alpha = isEnabled() ? 1.0f : 0.4f;
    if (caption)
    {
        g.setColour (colour::dim.withMultipliedAlpha (alpha));
        g.setFont (captionFont());
        g.drawText (names::shortName (pid()).toUpperCase(), r.removeFromTop (16.0f), juce::Justification::centred);
    }
    r.removeFromBottom (18.0f);

    const auto c = r.getCentre();
    const float radius = 0.5f * size, at = kFirst + (float) knob() * (kLast - kFirst);
    const auto& p = info();
    const float from = kFirst + (float) (p.min < 0.0f && p.max > 0.0f ? p.toKnob (0.0f) : 0.0) * (kLast - kFirst);

    juce::Path ring, live;
    ring.addCentredArc (c.x, c.y, radius, radius, 0.0f, kFirst, kLast, true);
    g.setColour (colour::line.withMultipliedAlpha (alpha));
    g.strokePath (ring, juce::PathStrokeType (2.0f));
    for (int i = 0; i <= 10; ++i)
    {
        const float a = kFirst + (float) i * 0.1f * (kLast - kFirst);
        g.drawLine ({ c.getPointOnCircumference (radius, a), c.getPointOnCircumference (radius - 4.0f, a) }, 1.2f);
    }
    if (std::abs (at - from) > 0.01f)
    {
        live.addCentredArc (c.x, c.y, radius, radius, 0.0f, juce::jmin (from, at), juce::jmax (from, at), true);
        g.setColour (colour::lamp.withMultipliedAlpha (alpha));
        g.strokePath (live, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    const auto disc = juce::Rectangle<float> (2.0f * radius - 14.0f, 2.0f * radius - 14.0f).withCentre (c);
    g.setColour (colour::field.withMultipliedAlpha (alpha));
    g.fillEllipse (disc);
    g.setColour (colour::line.brighter (0.12f).withMultipliedAlpha (alpha));
    g.drawEllipse (disc.reduced (0.5f), 1.0f);
    g.setColour (colour::ink.withMultipliedAlpha (alpha));
    g.drawLine ({ c.getPointOnCircumference (radius * 0.24f, at), c.getPointOnCircumference (radius - 9.5f, at) }, 2.4f);

    g.setFont (font (12.0f, Weight::medium));
    g.drawText (names::value (pid(), value()), valueArea(), juce::Justification::centred);
    paintMarks (g, disc.expanded (2.0f), radius);
}

void FlatKnob::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (valueArea().contains (e.position))
        typeValue();
    else
        Knob::mouseDoubleClick (e);
}

void drawPill (juce::Graphics& g, juce::Rectangle<float> r, bool on, bool enabled)
{
    const float alpha = enabled ? 1.0f : 0.4f;
    g.setColour ((on ? colour::lamp : colour::field).withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (r, 0.5f * r.getHeight());
    if (! on)
    {
        g.setColour (colour::line.brighter (0.2f).withMultipliedAlpha (alpha));
        g.drawRoundedRectangle (r.reduced (0.5f), 0.5f * r.getHeight(), 1.0f);
    }
    const auto dot = juce::Rectangle<float> (r.getHeight() - 6.0f, r.getHeight() - 6.0f)
                         .withCentre ({ on ? r.getRight() - 0.5f * r.getHeight() : r.getX() + 0.5f * r.getHeight(), r.getCentreY() });
    g.setColour ((on ? colour::ground : colour::dim).withMultipliedAlpha (alpha));
    g.fillEllipse (dot);
}

namespace { constexpr int kSwitchEdge = 4; }

juce::Rectangle<int> switchAt (int x, int y, int width, int height)
{
    return juce::Rectangle<int> (x, y, juce::jmax (36, width), height).expanded (0, juce::jmax (0, (27 - height) / 2)).withLeft (x - kSwitchEdge);
}

juce::Rectangle<float> pillOf (juce::Rectangle<float> r) { return r.withTrimmedLeft ((float) kSwitchEdge).withWidth (30.0f).withSizeKeepingCentre (30.0f, 16.0f); }

void drawFocusRing (juce::Graphics& g, juce::Rectangle<float> pill)
{
    g.setColour (colour::lamp);
    g.drawRoundedRectangle (pill.expanded (3.0f), 11.0f, 1.6f);
}

void PillSwitch::paint (juce::Graphics& g)
{
    const auto pill = pillOf (getLocalBounds().toFloat());
    drawPill (g, pill, ctx.session.on (pid()), isEnabled());
    if (label.isNotEmpty())
    {
        g.setColour (isEnabled() ? colour::ink : colour::dim.withAlpha (0.5f));
        g.setFont (font (12.5f));
        g.drawText (label, getLocalBounds().toFloat().withLeft (pill.getRight() + 8.0f), juce::Justification::centredLeft);
    }
    paintMarks (g, pill.expanded (3.0f), 11.0f);
}

void PillSwitch::mouseUp (const juce::MouseEvent& e)
{
    if (isEnabled() && ! e.mods.isPopupMenu() && contains (e.getPosition()))
        ctx.session.toggle (pid());
}

Segments::Segments (Context& c, int pid, juce::StringArray t) : Control (c, pid), texts (std::move (t)) {}

void Segments::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (colour::field);
    g.fillRoundedRectangle (r, 6.0f);
    const float w = r.getWidth() / (float) texts.size();
    g.setFont (font (12.5f, Weight::medium));
    for (int i = 0; i < texts.size(); ++i)
    {
        const auto cell = juce::Rectangle<float> (w * (float) i, 0.0f, w, r.getHeight());
        const bool active = ctx.session.index (pid()) == i;
        if (active)
        {
            g.setColour (colour::ink);
            g.fillRoundedRectangle (cell.reduced (2.0f), 4.5f);
        }
        g.setColour (active ? colour::ground : colour::dim);
        g.drawText (texts[i], cell, juce::Justification::centred);
    }
    paintMarks (g, r.reduced (0.8f), 6.0f);
}

void Segments::mouseUp (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu() && contains (e.getPosition()))
        ctx.session.set (pid(), (float) juce::jlimit (0, texts.size() - 1, e.x * texts.size() / juce::jmax (1, getWidth())));
}

void Lever::paint (juce::Graphics& g)
{
    const int now = isEnabled() ? ctx.session.index (pid()) : 0;
    const float alpha = isEnabled() ? 1.0f : 0.4f;
    const auto r = slot();
    g.setColour (colour::field.withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (r, 0.5f * r.getWidth());
    g.setColour (colour::line.brighter (0.2f).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (r.reduced (0.5f), 0.5f * r.getWidth(), 1.0f);

    const float half = 0.5f * r.getHeight();
    g.setFont (font (12.5f, Weight::medium));
    for (int i = 0; i < 2; ++i)
    {
        const auto cell = r.withTrimmedTop (i == 0 ? half : 0.0f).withHeight (half);
        g.setColour ((i == now ? colour::ink : colour::dim).withMultipliedAlpha (alpha));
        if (i == now)
            g.fillEllipse (juce::Rectangle<float> (15.0f, 15.0f).withCentre ({ r.getCentreX(), i == 0 ? r.getBottom() - 10.5f : r.getY() + 10.5f }));
        g.drawText (texts[(size_t) i], cell.withLeft (r.getRight() + 9.0f).withRight ((float) getWidth()), juce::Justification::centredLeft);
    }
    paintMarks (g, r.expanded (3.0f), 13.0f);
}

void Lever::mouseUp (const juce::MouseEvent& e)
{
    if (! isEnabled() || e.mods.isPopupMenu() || ! contains (e.getPosition()))
        return;
    if (e.position.x < slot().getRight() + 4.0f)
        ctx.session.toggle (pid());
    else // on a text: that one
        ctx.session.set (pid(), e.position.y < 0.5f * (float) getHeight() ? 1.0f : 0.0f);
}

// --- Buttons ---------------------------------------------------------------------------------------------------------

Button::Button (const juce::String& text, std::optional<Icon> i, Look l) : juce::Button (text), icon (i), look (l)
{
    setMouseClickGrabsKeyboardFocus (false);
}

void Button::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto r = getLocalBounds().toFloat();
    const float alpha = isEnabled() ? 1.0f : 0.35f;
    const bool lit = getToggleState();
    if (look == Look::caption)
    {
        g.setColour ((over && isEnabled() ? colour::lamp : colour::ink).withMultipliedAlpha (alpha));
        g.setFont (captionFont().withHeight (12.0f));
        g.drawText (getButtonText().toUpperCase(), r, juce::Justification::centred);
        if (hasKeyboardFocus (false))
        {
            g.setColour (colour::lamp);
            g.drawRoundedRectangle (r.reduced (0.8f), 6.0f, 1.6f);
        }
        return;
    }
    if (look != Look::plain || lit || over)
    {
        auto fill = lit ? colour::ink : look == Look::outline ? colour::ground.withAlpha (0.0f) : colour::field;
        if (look == Look::plain && ! lit)
            fill = colour::field.withAlpha (0.7f);
        if ((over || down) && isEnabled() && ! lit)
            fill = colour::field.brighter (down ? 0.18f : 0.08f);
        g.setColour (fill.withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (r, 6.0f);
    }
    if (look == Look::outline && ! lit)
    {
        g.setColour (colour::line.brighter (0.15f).withMultipliedAlpha (alpha));
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
    }
    if (hasKeyboardFocus (false))
    {
        g.setColour (colour::lamp);
        g.drawRoundedRectangle (r.reduced (0.8f), 6.0f, 1.6f);
    }

    const auto label = getButtonText();
    const auto c = (lit ? colour::ground : look == Look::danger ? colour::clip : colour::ink).withMultipliedAlpha (alpha);
    if (icon)
    {
        const float side = juce::jmin (18.0f, r.getHeight() - 8.0f);
        const auto box = label.isEmpty() ? r.withSizeKeepingCentre (side, side) : r.removeFromLeft (side + 12.0f).withSizeKeepingCentre (side - 2.0f, side - 2.0f).translated (3.0f, 0.0f);
        drawIcon (g, *icon, box, lit ? colour::ground : iconColour.withMultipliedAlpha (alpha), 1.8f);
    }
    if (label.isNotEmpty())
    {
        g.setColour (c);
        g.setFont (font (12.5f, Weight::medium));
        g.drawText (label, icon ? r.withTrimmedRight (8.0f) : r, icon ? juce::Justification::centredLeft : juce::Justification::centred);
    }
}

void Toggle::paintButton (juce::Graphics& g, bool, bool)
{
    const auto r = getLocalBounds().toFloat(), pill = pillOf (r);
    drawPill (g, pill, getToggleState(), isEnabled());
    g.setColour (isEnabled() ? colour::ink : colour::dim.withAlpha (0.5f));
    g.setFont (font (12.5f));
    g.drawText (getButtonText(), r.withLeft (pill.getRight() + 8.0f), juce::Justification::centredLeft);
    if (hasKeyboardFocus (false))
        drawFocusRing (g, pill);
}

void Chooser::setItems (juce::StringArray i, int s)
{
    items = std::move (i);
    selected = s;
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (false);
    repaint();
}

void Chooser::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colour::field);
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (hasKeyboardFocus (false) ? colour::lamp : colour::line);
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
    drawIcon (g, Icon::chevron, r.removeFromRight (28.0f).withSizeKeepingCentre (14.0f, 14.0f), colour::dim, 2.0f);
    const bool some = juce::isPositiveAndBelow (selected, items.size());
    g.setColour ((some ? colour::ink : colour::dim).withMultipliedAlpha (isEnabled() ? 1.0f : 0.45f));
    g.setFont (font (13.0f));
    g.drawText (some ? items[selected] : placeholder, r.withTrimmedLeft (12.0f), juce::Justification::centredLeft);
}

void Chooser::openMenu()
{
    juce::PopupMenu m;
    for (int i = 0; i < items.size(); ++i)
    {
        if (i > 0 && i == secondColumn)
            m.addColumnBreak();
        if (const auto h = headings.find (i); h != headings.end())
            m.addSectionHeader (h->second);
        m.addItem (i + 1, items[i], true, i == selected);
    }
    m.setLookAndFeel (&getLookAndFeel());
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe = SafePointer<Chooser> (this)] (int choice)
    {
        if (safe == nullptr || choice == 0)
            return;
        safe->setSelected (choice - 1);
        if (safe->onChange)
            safe->onChange (choice - 1);
    });
}

void Chooser::mouseUp (const juce::MouseEvent& e)
{
    if (isEnabled() && contains (e.getPosition()) && ! items.isEmpty())
        openMenu();
}

bool Chooser::keyPressed (const juce::KeyPress& k)
{
    if (! k.isKeyCode (juce::KeyPress::returnKey) && ! k.isKeyCode (juce::KeyPress::spaceKey) && ! k.isKeyCode (juce::KeyPress::downKey))
        return false;
    openMenu();
    return true;
}

// --- Meter -----------------------------------------------------------------------------------------------------------

Meter::Meter (Context& c, std::function<float()> t) : ctx (c), take (std::move (t)) { ctx.live.add (this); }
Meter::~Meter() { ctx.live.remove (this); }

void Meter::tick()
{
    const float peak = take(), db = (float) gainToDb (peak, -60.0);
    const float next = juce::jmax (db, level - 0.45f); // about 27 dB per second
    if (peak > 1.0f && ! over)
    {
        over = true;
        repaint();
    }
    if (next >= hold)
    {
        hold = next;
        holdFrames = 75;
    }
    else if (--holdFrames < 0)
        hold = juce::jmax (-60.0f, hold - 0.45f);
    if (std::abs (next - level) > 0.02f || holdFrames < 0)
        repaint();
    level = juce::jmax (-60.0f, next);
}

void Meter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    const auto cap = r.removeFromTop (4.0f);
    r.removeFromTop (2.0f);
    g.setColour (over ? colour::clip : colour::field);
    g.fillRoundedRectangle (cap, 1.5f);
    g.setColour (colour::field);
    g.fillRoundedRectangle (r, 2.0f);
    const auto y = [r] (float db) { return r.getBottom() - r.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
    if (level > -59.5f)
    {
        g.setGradientFill (juce::ColourGradient (colour::lamp, 0.0f, y (-3.0f), colour::reed, 0.0f, y (-14.0f), false));
        g.fillRoundedRectangle (r.withTop (y (level)), 2.0f);
    }
    if (hold > -59.0f)
    {
        g.setColour (colour::ink);
        g.fillRect (r.withTop (y (hold)).withHeight (1.5f));
    }
}

// --- Tempo, slider, list ---------------------------------------------------------------------------------------------

juce::String noteName (int note)
{
    static const char* const names[] { "C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B" };
    return u8 (names[(note % 12 + 12) % 12]);
}

TempoField::TempoField (Context& c) : ctx (c)
{
    setTitle ("Tempo");
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (false);
    ctx.live.add (this);
}

TempoField::~TempoField() { ctx.live.remove (this); }

void TempoField::tick()
{
    const double now = ctx.session.bpm();
    const bool h = ctx.session.hostTempo.load() > 0.0;
    if (std::abs (now - shown) < 0.004 && h == host)
        return;
    shown = now;
    host = h;
    setTooltip (host ? juce::String ("The tempo comes from the host") : juce::String ("Tempo: drag up or down, or click to type"));
    repaint();
}

void TempoField::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (host ? colour::panel : colour::field);
    g.fillRoundedRectangle (r, 5.0f);
    if (hasKeyboardFocus (false))
    {
        g.setColour (colour::lamp);
        g.drawRoundedRectangle (r.reduced (0.8f), 5.0f, 1.6f);
    }
    g.setColour (host ? colour::dim : colour::ink);
    g.setFont (font (12.5f, Weight::medium));
    const bool whole = std::abs (shown - std::round (shown)) < 0.05;
    g.drawText ((whole ? juce::String (juce::roundToInt (shown)) : juce::String (shown, 1)) + " BPM", r, juce::Justification::centred);
}

void TempoField::mouseDrag (const juce::MouseEvent& e)
{
    if (! host && e.mouseWasDraggedSinceMouseDown())
        ctx.session.setTempo (std::round (start - e.getDistanceFromDragStartY() * (e.mods.isShiftDown() ? 0.05 : 0.5)));
}

void TempoField::mouseUp (const juce::MouseEvent& e)
{
    if (! host && ! e.mouseWasDraggedSinceMouseDown())
        type();
}

void TempoField::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    if (! host && w.deltaY != 0.0f)
        ctx.session.setTempo (std::round (shown) + (w.deltaY > 0.0f ? 1.0 : -1.0));
}

bool TempoField::keyPressed (const juce::KeyPress& k)
{
    if (host)
        return false;
    if (k.isKeyCode (juce::KeyPress::upKey))          ctx.session.setTempo (std::round (shown) + 1.0);
    else if (k.isKeyCode (juce::KeyPress::downKey))   ctx.session.setTempo (std::round (shown) - 1.0);
    else if (k.isKeyCode (juce::KeyPress::returnKey)) type();
    else return false;
    return true;
}

void TempoField::type()
{
    editor = std::make_unique<juce::TextEditor>();
    editor->setFont (font (12.5f));
    editor->setJustification (juce::Justification::centred);
    editor->setText (juce::String (shown, 1), false);
    editor->setBounds (getLocalBounds());
    addAndMakeVisible (*editor);
    editor->selectAll();
    editor->grabKeyboardFocus();
    const auto finish = [safe = SafePointer<TempoField> (this)] (bool accept)
    {
        if (safe == nullptr || safe->editor == nullptr)
            return;
        const double v = safe->editor->getText().replaceCharacter (',', '.').getDoubleValue();
        safe->editor = nullptr;
        if (accept && v > 0.0)
            safe->ctx.session.setTempo (v);
    };
    const auto later = [finish] (bool accept) { juce::MessageManager::callAsync ([finish, accept] { finish (accept); }); };
    editor->onReturnKey = [later] { later (true); };
    editor->onFocusLost = [later] { later (true); };
    editor->onEscapeKey = [later] { later (false); };
    ctx.typing = [finish] { finish (true); };
}

Slide::Slide (const juce::String& name, float lo, float hi, float s) : min (lo), max (hi), step (s)
{
    setTitle (name);
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (false);
}

void Slide::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    const auto track = r.reduced (9.0f, 0.0f).withSizeKeepingCentre (r.getWidth() - 18.0f, 4.0f);
    const float x = track.getX() + track.getWidth() * (value - min) / (max - min);
    g.setColour (colour::field);
    g.fillRoundedRectangle (track, 2.0f);
    g.setColour (colour::lamp);
    g.fillRoundedRectangle (track.withRight (x), 2.0f);
    g.setColour (colour::ink);
    g.fillEllipse (juce::Rectangle<float> (15.0f, 15.0f).withCentre ({ x, r.getCentreY() }));
    if (hasKeyboardFocus (false))
    {
        g.setColour (colour::lamp);
        g.drawRoundedRectangle (r.reduced (0.8f), 6.0f, 1.6f);
    }
}

void Slide::change (float v)
{
    v = juce::jlimit (min, max, min + step * std::round ((v - min) / step));
    if (v == value)
        return;
    setValue (v);
    if (onChange)
        onChange (value);
}

void Slide::mouseDrag (const juce::MouseEvent& e) { change (min + (max - min) * (e.position.x - 9.0f) / ((float) getWidth() - 18.0f)); }

bool Slide::keyPressed (const juce::KeyPress& k)
{
    if (k.isKeyCode (juce::KeyPress::rightKey) || k.isKeyCode (juce::KeyPress::upKey))        change (value + step);
    else if (k.isKeyCode (juce::KeyPress::leftKey) || k.isKeyCode (juce::KeyPress::downKey))  change (value - step);
    else return false;
    return true;
}

struct List::Row final : juce::Component
{
    explicit Row (List& l) : list (l) {}
    void paint (juce::Graphics& g) override
    {
        if (index < list.getNumRows() && list.draw)
            list.draw (g, index, getLocalBounds().toFloat(), isMouseOver());
        if (list.hasKeyboardFocus (false) && list.getSelectedRow() == index)
        {
            g.setColour (colour::lamp);
            g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f, 1.6f);
        }
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! e.mouseWasDraggedSinceMouseDown() && list.click)
            list.click (index, e.getPosition(), getWidth());
    }
    List& list;
    int index = 0;
};

List::List (int rowHeight) : ListBox ({}, nullptr)
{
    setModel (this);
    setRowHeight (rowHeight);
    setColour (backgroundColourId, juce::Colours::transparentBlack);
    setMouseClickGrabsKeyboardFocus (false);
}

juce::Component* List::refreshComponentForRow (int row, bool, juce::Component* existing)
{
    auto* r = existing != nullptr ? static_cast<Row*> (existing) : new Row (*this);
    r->index = row;
    r->repaint();
    return r;
}

// --- Panel -----------------------------------------------------------------------------------------------------------

Panel::Panel (Context& c, const juce::String& t, int w, int h) : ctx (c), title (t)
{
    setSize (w, h);
    setTitle (t);
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    closeButton.setTitle ("Close");
    closeButton.iconColour = colour::dim;
    closeButton.onClick = [this] { ctx.closePanel(); };
    addAndMakeVisible (closeButton);
    resized();
}

void Panel::resized() { closeButton.setBounds (getWidth() - 48, 16, 30, 30); }

void Panel::paint (juce::Graphics& g)
{
    drawCard (g, getLocalBounds().toFloat(), colour::panel, 12.0f);
    g.setColour (colour::ink);
    g.setFont (font (19.0f, Weight::semibold));
    g.drawText (title, juce::Rectangle<int> (24, 16, getWidth() - 90, 30), juce::Justification::centredLeft);
}

} // namespace nyz::ui
