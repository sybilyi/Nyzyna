#pragma once
#include "../app/Session.h"
#include "Art.h"

namespace nyz::ui
{

/** Called once per display frame. */
class Live
{
public:
    virtual ~Live() = default;
    virtual void tick() = 0;
};

class Panel;

/** "F♯" for 42. */
juce::String noteName (int midiNote);

/** What every part of the interface needs. Owned by the editor. */
struct Context
{
    Session& session;
    Art& art;
    juce::ListenerList<Live> live;
    Tuner::Result tuning;                                                     // read once per frame
    juce::Component* root = nullptr;                                          // the 1200 x 800 window in design units
    std::function<void (juce::Component& near, const juce::String&)> bubble;  // value beside a control while it moves
    std::function<void()> hideBubble;
    std::function<void (std::unique_ptr<Panel>)> open;                        // shows a panel over the stage, closes the old one
    std::function<void()> closePanel;
    std::function<void (const juce::String&)> notice;                         // short message to the user
    std::function<bool (const juce::File&)> openFolder = [] (const juce::File& f) { return f.startAsProcess(); }; // in Explorer
    std::function<void()> typing;                                             // takes over the value in the open typing box

    /** A click anywhere else ends typing. Clicks do not move the keyboard focus here, so the box cannot notice it itself. */
    void endTyping() { if (const auto f = std::exchange (typing, nullptr)) f(); }
};

/** Base of everything that belongs to one parameter: follows its value, menu on right click, keyboard, lock mark. */
class Control : public juce::Component, public juce::SettableTooltipClient, public Live
{
public:
    Control (Context&, int pid);
    ~Control() override;

    int pid() const noexcept { return id; }
    void setPid (int);
    void tick() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    void enablementChanged() override { repaint(); }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    /** Opens a small field to type the value. */
    void typeValue();

protected:
    float value() const noexcept { return ctx.session.get (id); }
    double knob() const noexcept { return kParams[(size_t) id].toKnob (value()); }
    const ParamInfo& info() const noexcept { return kParams[(size_t) id]; }
    void nudge (int steps, bool fine);
    void showMenu();
    void showValue() { if (ctx.bubble) ctx.bubble (*this, names::value (id, value())); }
    /** Focus outline and lock mark; call at the end of paint(). */
    void paintMarks (juce::Graphics&, juce::Rectangle<float> shape, float corner);

    Context& ctx;

private:
    int id;
    float shown = -1.0e9f;
    bool shownLock = false;
    std::unique_ptr<juce::TextEditor> editor;
};

/** Turned by dragging up and down. */
class Knob : public Control
{
public:
    using Control::Control;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

protected:
    double travel = 200.0;      // units for the full range
    bool horizontal = false;

private:
    double position = 0.0;
    juce::Point<float> last;
    bool dragging = false;
};

/** Knob, toggle, footswitch or fader drawn with a rendered sprite. Position it with place(). */
class SpriteKnob final : public Knob
{
public:
    SpriteKnob (Context&, int pid, const Art::Control&);
    /** at: where the control's centre lies in the parent. */
    void place (juce::Point<float> at);
    bool hitTest (int x, int y) override;
    void paint (juce::Graphics&) override;
private:
    Art::Control spec;
    juce::Point<float> anchor;
};

class SpriteFader final : public Knob
{
public:
    SpriteFader (Context&, int pid, const Art::Control&);
    void place (juce::Point<float> at);
    void paint (juce::Graphics&) override;
private:
    Art::Control spec;
};

/** A foot switch acts when it is pressed. A toggle goes to its next position with every click, to the one of a text beside it
    with a click on that, and follows the mouse when it is pulled up or down. */
class SpriteSwitch final : public Control
{
public:
    /** pid -1 is allowed together with onPress, for buttons that are no parameter. */
    SpriteSwitch (Context&, int pid, const Art::Control&);
    void place (juce::Point<float> at);
    bool hitTest (int x, int y) override;
    void paint (juce::Graphics&) override;
    void tick() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void()> onPress;
private:
    void step();
    Art::Control spec;
    juce::Point<float> anchor;
    juce::Rectangle<float> metal, marks, name; // of a toggle, from its anchor: where a click counts
    float start = 0.0f;                        // value before the lever was pulled
    bool down = false, pulled = false, button, toggle;
};

/** Flat knob of the header and side panels: disc, pointer and a ring whose ticks point inwards. Draws its value below. */
class FlatKnob final : public Knob
{
public:
    FlatKnob (Context& c, int pid, bool showCaption = true, float diameter = 46.0f) : Knob (c, pid), caption (showCaption), size (diameter) {}
    void paint (juce::Graphics&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
private:
    juce::Rectangle<float> valueArea() const;
    bool caption;
    float size;
};

/** Bounds for a switch whose sliding part starts at x: with room around it for the focus ring and the lock mark. */
juce::Rectangle<int> switchAt (int x, int y, int width, int height);
/** The sliding part inside these bounds. */
juce::Rectangle<float> pillOf (juce::Rectangle<float> bounds);
void drawFocusRing (juce::Graphics&, juce::Rectangle<float> pill);

/** Small on/off switch with an optional text at its right. */
class PillSwitch final : public Control
{
public:
    PillSwitch (Context& c, int pid, juce::String text = {}) : Control (c, pid), label (std::move (text)) {}
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
private:
    juce::String label;
};

/** Row of texts of which one is active, for a parameter with a few choices. */
class Segments final : public Control
{
public:
    Segments (Context&, int pid, juce::StringArray texts);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
private:
    juce::StringArray texts;
};

/** Upright switch for a parameter with two choices, the first one below. Switched off it shows the first one, which is in
    force then. */
class Lever final : public Control
{
public:
    Lever (Context& c, int pid, juce::String lowerText, juce::String upperText) : Control (c, pid), texts { std::move (lowerText), std::move (upperText) } {}
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
private:
    juce::Rectangle<float> slot() const { return getLocalBounds().toFloat().reduced (5.0f).withWidth (21.0f); }
    std::array<juce::String, 2> texts;
};

// --- Controls without a parameter ------------------------------------------------------------------------------------

/** Text, icon or both. */
class Button final : public juce::Button
{
public:
    enum class Look { plain, filled, outline, danger, caption }; // caption: nothing but capitals
    explicit Button (const juce::String& text, std::optional<Icon> = {}, Look = Look::filled);
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void setIcon (std::optional<Icon> i) { if (icon != i) { icon = i; repaint(); } }
    juce::Colour iconColour = colour::ink;
private:
    std::optional<Icon> icon;
    Look look;
};

/** The same switch as PillSwitch for things that are no parameter. */
class Toggle final : public juce::Button
{
public:
    explicit Toggle (const juce::String& text) : juce::Button (text) { setClickingTogglesState (true); setMouseClickGrabsKeyboardFocus (false); }
    void paintButton (juce::Graphics&, bool, bool) override;
};

void drawPill (juce::Graphics&, juce::Rectangle<float>, bool on, bool enabled);

/** Field that opens a menu. */
class Chooser final : public juce::Component
{
public:
    void setItems (juce::StringArray items, int selected);
    void setSelected (int index) { selected = index; repaint(); }
    int getSelected() const noexcept { return selected; }
    std::function<void (int)> onChange;
    juce::String placeholder;
    int secondColumn = 0; // the item that starts a second column of the list; 0: one column
    std::map<int, juce::String> headings; // above the item with this index
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    void enablementChanged() override { repaint(); }
private:
    void openMenu();
    juce::StringArray items;
    int selected = -1;
};

/** Level from -60 to 0 dB with peak hold; the cap turns red on overload until it is clicked. */
class Meter final : public juce::Component, public Live
{
public:
    Meter (Context&, std::function<float()> takePeak);
    ~Meter() override;
    void tick() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { over = false; repaint(); }
private:
    Context& ctx;
    std::function<float()> take;
    float level = -60.0f, hold = -60.0f;
    int holdFrames = 0;
    bool over = false;
};

/** Tempo: drag, wheel or click to type. */
class TempoField final : public juce::Component, public juce::SettableTooltipClient, public Live
{
public:
    explicit TempoField (Context&);
    ~TempoField() override;
    void tick() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { start = shown; }
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
private:
    void type();
    Context& ctx;
    double shown = 0.0, start = 0.0;
    bool host = false;
    std::unique_ptr<juce::TextEditor> editor;
};

/** Horizontal slider for a value that is no parameter. */
class Slide final : public juce::Component
{
public:
    Slide (const juce::String& name, float min, float max, float step);
    void setValue (float v) { value = juce::jlimit (min, max, v); repaint(); }
    std::function<void (float)> onChange;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent& e) override { mouseDrag (e); }
    void mouseDrag (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
private:
    void change (float v);
    float min, max, step, value = 0.0f;
};

/** Scrolling list of rows drawn by a function. */
class List final : public juce::ListBox, private juce::ListBoxModel
{
public:
    explicit List (int rowHeight);
    ~List() override { setModel (nullptr); }
    std::function<int()> count;
    std::function<void (juce::Graphics&, int row, juce::Rectangle<float>, bool over)> draw;
    std::function<void (int row, juce::Point<int>, int width)> click;
    std::function<juce::String (int row)> name;
private:
    int getNumRows() override { return count ? count() : 0; }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow (int row, bool, juce::Component*) override;
    void returnKeyPressed (int row) override { if (click) click (row, {}, getWidth()); }
    juce::String getNameForRow (int row) override { return name ? name (row) : juce::String(); }
    struct Row;
};

/** Card over the stage. Subclasses fill content(). */
class Panel : public juce::Component
{
public:
    Panel (Context&, const juce::String& title, int width, int height);
    void paint (juce::Graphics&) override;
    void resized() override;
    juce::Rectangle<int> content() const { return getLocalBounds().reduced (24, 20).withTrimmedTop (40); }
protected:
    Context& ctx;
private:
    juce::String title;
    Button closeButton { {}, Icon::close, Button::Look::plain };
};

} // namespace nyz::ui
