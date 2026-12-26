#pragma once
#include "../app/Names.h"
#include <juce_gui_basics/juce_gui_basics.h>

/** Colours, type and small drawing helpers. All sizes are design units. */
namespace nyz::ui
{

using names::u8;

namespace colour
{
    inline const juce::Colour ground { 0xff0f1211 }, stage { 0xff1d2220 }, panel { 0xff191e1c }, field { 0xff262d2a }, line { 0xff333c38 },
                              ink { 0xffecefe8 }, dim { 0xff98a39c }, lamp { 0xffffb24a }, reed { 0xffa9c46c }, clip { 0xfff0603a };
}

enum class Weight { regular, medium, semibold };
juce::Font font (float size, Weight = Weight::regular);
/** Small capitals for captions: upper case with a little tracking. */
juce::Font captionFont();

float textWidth (const juce::Font&, const juce::String&);

enum class Icon { undo, redo, history, pedalsPre, amp, cabinet, equaliser, pedalsPost, heart, heartFull, previous, next, close, play, stop,
                  search, lock, trash, plus, minus, chevron, more, folder, power, check };
/** Line icons on a 24 x 24 grid, scaled into the area. */
void drawIcon (juce::Graphics&, Icon, juce::Rectangle<float> area, juce::Colour, float stroke = 1.7f);

/** Three nested contour loops, the inner one with ticks that point inwards: low ground on a map. */
void drawMark (juce::Graphics&, juce::Rectangle<float> area, juce::Colour);

/** Rounded card with a hairline. */
/** Light on the floor under a device that stands. base: height of its feet. */
void drawFloor (juce::Graphics&, float centreX, float base, float halfWidth);

void drawCard (juce::Graphics&, juce::Rectangle<float>, juce::Colour fill = colour::panel, float radius = 8.0f);

class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;
    juce::Font getPopupMenuFont() override { return font (13.0f); }
    void drawPopupMenuBackgroundWithOptions (juce::Graphics&, int, int, const juce::PopupMenu::Options&) override;
    void getIdealPopupMenuItemSizeWithOptions (const juce::String&, bool separator, int standard, int& w, int& h, const juce::PopupMenu::Options&) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>&, bool separator, bool active, bool highlighted, bool ticked, bool subMenu,
                            const juce::String&, const juce::String& shortcut, const juce::Drawable*, const juce::Colour*) override;
    int getPopupMenuBorderSizeWithOptions (const juce::PopupMenu::Options&) override { return 6; }
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    void drawTooltip (juce::Graphics&, const juce::String&, int, int) override;
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override;
    void fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int, int, int, int, bool, int, int, bool, bool) override;
    int getDefaultScrollbarWidth() override { return 10; }

    float scale = 1.0f; // window size; menus and tooltips live outside the scaled window
};

} // namespace nyz::ui
