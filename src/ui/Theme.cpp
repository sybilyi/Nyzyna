#include "Theme.h"
#include <Assets.h>

namespace nyz::ui
{

namespace
{
    juce::Typeface::Ptr typeface (Weight w)
    {
        static const auto load = [] (const char* name)
        {
            int size = 0;
            const auto* data = assets::getNamedResource (name, size);
            return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);
        };
        static const juce::Typeface::Ptr faces[] { load ("NyzynaUIRegular_ttf"), load ("NyzynaUIMedium_ttf"), load ("NyzynaUISemiBold_ttf") };
        return faces[(int) w];
    }
}

juce::Font font (float size, Weight w) { return juce::Font (juce::FontOptions (typeface (w)).withPointHeight (size)); }
juce::Font captionFont() { return font (10.5f, Weight::medium).withExtraKerningFactor (0.05f); }
float textWidth (const juce::Font& f, const juce::String& s) { return juce::GlyphArrangement::getStringWidth (f, s); }

void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour c, float stroke)
{
    juce::Path line, solid;
    const auto poly = [] (juce::Path& p, std::initializer_list<juce::Point<float>> pts, bool closed = false)
    {
        bool first = true;
        for (auto q : pts)
        {
            if (first) p.startNewSubPath (q); else p.lineTo (q);
            first = false;
        }
        if (closed)
            p.closeSubPath();
    };

    switch (icon)
    {
        case Icon::undo:
        case Icon::redo:
            line.startNewSubPath (4.5f, 9.0f);
            line.lineTo (14.5f, 9.0f);
            line.addCentredArc (14.5f, 13.5f, 4.5f, 4.5f, 0.0f, 0.0f, juce::MathConstants<float>::pi);
            line.lineTo (9.0f, 18.0f);
            poly (line, { { 8.5f, 4.8f }, { 4.3f, 9.0f }, { 8.5f, 13.2f } });
            if (icon == Icon::redo)
                line.applyTransform (juce::AffineTransform::scale (-1.0f, 1.0f, 12.0f, 12.0f));
            break;
        case Icon::history:
            line.addEllipse (4.0f, 4.0f, 16.0f, 16.0f);
            poly (line, { { 12.0f, 7.8f }, { 12.0f, 12.2f }, { 15.2f, 14.2f } });
            break;
        case Icon::pedalsPre:
        case Icon::pedalsPost:
        {
            line.addRoundedRectangle (5.5f, 3.0f, 13.0f, 18.0f, 2.4f);
            if (icon == Icon::pedalsPre) // two knobs and a switch
            {
                line.addEllipse (8.1f, 6.0f, 3.0f, 3.0f);
                line.addEllipse (12.9f, 6.0f, 3.0f, 3.0f);
                line.addEllipse (10.0f, 14.2f, 4.0f, 4.0f);
            }
            else // waves: what comes after the amp
            {
                for (float y : { 7.2f, 10.4f })
                {
                    line.startNewSubPath (8.2f, y);
                    line.quadraticTo (10.1f, y - 2.2f, 12.0f, y);
                    line.quadraticTo (13.9f, y + 2.2f, 15.8f, y);
                }
                line.addEllipse (10.0f, 14.2f, 4.0f, 4.0f);
            }
            break;
        }
        case Icon::amp:
            line.addRoundedRectangle (2.5f, 6.0f, 19.0f, 12.0f, 2.0f);
            poly (line, { { 2.5f, 13.2f }, { 21.5f, 13.2f } });
            for (float x : { 6.4f, 10.1f, 13.8f, 17.5f })
                solid.addEllipse (x - 0.95f, 14.65f, 1.9f, 1.9f);
            break;
        case Icon::cabinet:
            line.addRoundedRectangle (4.0f, 3.0f, 16.0f, 18.0f, 2.0f);
            for (auto p : { juce::Point<float> (8.4f, 7.9f), { 15.6f, 7.9f }, { 8.4f, 16.1f }, { 15.6f, 16.1f } })
                line.addEllipse (p.x - 2.35f, p.y - 2.35f, 4.7f, 4.7f);
            break;
        case Icon::equaliser:
        {
            const float ys[] { 14.5f, 8.0f, 11.5f };
            for (int i = 0; i < 3; ++i)
            {
                const float x = 6.0f + 6.0f * (float) i;
                poly (line, { { x, 3.5f }, { x, ys[i] - 2.0f } });
                poly (line, { { x, ys[i] + 2.0f }, { x, 20.5f } });
                line.addEllipse (x - 2.0f, ys[i] - 2.0f, 4.0f, 4.0f);
            }
            break;
        }
        case Icon::heart:
        case Icon::heartFull:
        {
            auto& p = icon == Icon::heart ? line : solid;
            p.startNewSubPath (12.0f, 19.5f);
            p.cubicTo (4.0f, 14.0f, 3.2f, 10.6f, 3.9f, 8.3f);
            p.cubicTo (5.0f, 4.7f, 10.0f, 4.4f, 12.0f, 8.0f);
            p.cubicTo (14.0f, 4.4f, 19.0f, 4.7f, 20.1f, 8.3f);
            p.cubicTo (20.8f, 10.6f, 20.0f, 14.0f, 12.0f, 19.5f);
            p.closeSubPath();
            break;
        }
        case Icon::previous: poly (line, { { 20.0f, 12.0f }, { 4.0f, 12.0f } }); poly (line, { { 9.5f, 6.5f }, { 4.0f, 12.0f }, { 9.5f, 17.5f } }); break;
        case Icon::next:     poly (line, { { 4.0f, 12.0f }, { 20.0f, 12.0f } }); poly (line, { { 14.5f, 6.5f }, { 20.0f, 12.0f }, { 14.5f, 17.5f } }); break;
        case Icon::more:     for (float y : { 5.0f, 12.0f, 19.0f }) solid.addEllipse (10.3f, y - 1.7f, 3.4f, 3.4f); break;
        case Icon::chevron:  poly (line, { { 6.5f, 9.5f }, { 12.0f, 15.0f }, { 17.5f, 9.5f } }); break;
        case Icon::close:    poly (line, { { 6.0f, 6.0f }, { 18.0f, 18.0f } }); poly (line, { { 18.0f, 6.0f }, { 6.0f, 18.0f } }); break;
        case Icon::play:     poly (solid, { { 7.5f, 5.0f }, { 19.0f, 12.0f }, { 7.5f, 19.0f } }, true); break;
        case Icon::stop:     solid.addRoundedRectangle (6.5f, 6.5f, 11.0f, 11.0f, 1.5f); break;
        case Icon::search:   line.addEllipse (4.5f, 4.5f, 11.0f, 11.0f); poly (line, { { 14.0f, 14.0f }, { 19.5f, 19.5f } }); break;
        case Icon::lock:
            solid.addRoundedRectangle (5.0f, 10.5f, 14.0f, 9.5f, 2.0f);
            line.startNewSubPath (8.0f, 10.5f);
            line.lineTo (8.0f, 8.0f);
            line.addCentredArc (12.0f, 8.0f, 4.0f, 4.0f, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi);
            line.lineTo (16.0f, 10.5f);
            break;
        case Icon::trash:
            poly (line, { { 4.5f, 6.5f }, { 19.5f, 6.5f } });
            poly (line, { { 6.5f, 6.5f }, { 7.4f, 20.0f }, { 16.6f, 20.0f }, { 17.5f, 6.5f } });
            poly (line, { { 9.5f, 6.5f }, { 9.5f, 4.0f }, { 14.5f, 4.0f }, { 14.5f, 6.5f } });
            break;
        case Icon::plus:  poly (line, { { 12.0f, 5.0f }, { 12.0f, 19.0f } }); [[fallthrough]];
        case Icon::minus: poly (line, { { 5.0f, 12.0f }, { 19.0f, 12.0f } }); break;
        case Icon::folder:
            poly (line, { { 3.5f, 18.5f }, { 3.5f, 5.5f }, { 9.5f, 5.5f }, { 11.5f, 8.0f }, { 20.5f, 8.0f }, { 20.5f, 18.5f } }, true);
            break;
        case Icon::power:
            line.addCentredArc (12.0f, 13.0f, 7.0f, 7.0f, 0.0f, 0.62f, juce::MathConstants<float>::twoPi - 0.62f, true);
            poly (line, { { 12.0f, 3.5f }, { 12.0f, 11.5f } });
            break;
        case Icon::check: poly (line, { { 5.0f, 12.5f }, { 10.0f, 17.5f }, { 19.5f, 7.0f } }); break;
    }

    const float s = juce::jmin (area.getWidth(), area.getHeight()) / 24.0f;
    const auto t = juce::AffineTransform::scale (s).translated (area.getCentreX() - 12.0f * s, area.getCentreY() - 12.0f * s);
    g.setColour (c);
    if (! line.isEmpty())
        g.strokePath (line, juce::PathStrokeType (stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), t);
    if (! solid.isEmpty())
        g.fillPath (solid, t);
}

void drawMark (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour c)
{
    const auto centre = area.getCentre();
    const float r = 0.5f * juce::jmin (area.getWidth(), area.getHeight());
    const auto radius = [] (float a) { return 1.0f + 0.10f * std::cos (2.0f * a + 0.7f) + 0.07f * std::cos (3.0f * a - 0.4f); };

    g.setColour (c);
    for (const float k : { 0.86f, 0.60f, 0.34f })
    {
        juce::Path p;
        for (int i = 0; i <= 72; ++i)
        {
            const float a = juce::MathConstants<float>::twoPi * (float) i / 72.0f, d = r * k * radius (a);
            const juce::Point<float> q (centre.x + 1.08f * d * std::cos (a), centre.y + 0.92f * d * std::sin (a));
            if (i == 0) p.startNewSubPath (q); else p.lineTo (q);
        }
        g.strokePath (p, juce::PathStrokeType (r * 0.075f, juce::PathStrokeType::curved));
        if (k == 0.60f)
            for (int i = 0; i < 9; ++i)
            {
                const float a = juce::MathConstants<float>::twoPi * (float) i / 9.0f, d = r * k * radius (a);
                g.drawLine (centre.x + 1.08f * d * std::cos (a), centre.y + 0.92f * d * std::sin (a),
                            centre.x + 0.90f * d * std::cos (a) * 0.92f, centre.y + 0.77f * d * std::sin (a) * 0.92f, r * 0.075f);
            }
    }
}

void drawFloor (juce::Graphics& g, float centreX, float base, float halfWidth)
{
    // A flat pool of light. The floor starts a little behind the feet, above that line there is only the dark room.
    const float depth = 96.0f, back = base - 16.0f;
    const juce::Graphics::ScopedSaveState save (g);
    g.reduceClipRegion (0, juce::roundToInt (back), g.getClipBounds().getRight(), juce::roundToInt (depth + 40.0f));
    g.addTransform (juce::AffineTransform::scale (1.0f, depth / halfWidth).translated (centreX, base + 6.0f));
    juce::ColourGradient pool (juce::Colour (0xff48504b).withAlpha (0.62f), 0.0f, 0.0f, juce::Colour (0x0048504b), halfWidth, 0.0f, true);
    pool.addColour (0.55, juce::Colour (0xff48504b).withAlpha (0.30f));
    g.setGradientFill (pool);
    g.fillEllipse (-halfWidth, -halfWidth, 2.0f * halfWidth, 2.0f * halfWidth);
}

void drawCard (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour fill, float radius)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r, radius);
    g.setColour (colour::line);
    g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
}

// --- Menus, tooltips, text fields ------------------------------------------------------------------------------------

LookAndFeel::LookAndFeel()
{
    setColour (juce::PopupMenu::backgroundColourId, colour::panel);
    setColour (juce::TextEditor::textColourId, colour::ink);
    setColour (juce::TextEditor::highlightColourId, colour::lamp.withAlpha (0.35f));
    setColour (juce::TextEditor::highlightedTextColourId, colour::ink);
    setColour (juce::CaretComponent::caretColourId, colour::lamp);
    setColour (juce::ScrollBar::thumbColourId, colour::line.brighter (0.25f));
}

juce::Typeface::Ptr LookAndFeel::getTypefaceForFont (const juce::Font& f) { return f.isBold() ? typeface (Weight::semibold) : typeface (Weight::regular); }

void LookAndFeel::drawPopupMenuBackgroundWithOptions (juce::Graphics& g, int w, int h, const juce::PopupMenu::Options&)
{
    g.fillAll (colour::panel);
    g.setColour (colour::line);
    g.drawRect (0, 0, w, h, 1);
}

void LookAndFeel::getIdealPopupMenuItemSizeWithOptions (const juce::String& text, bool separator, int, int& w, int& h, const juce::PopupMenu::Options&)
{
    h = juce::roundToInt ((separator ? 9.0f : 28.0f) * scale);
    w = juce::roundToInt ((textWidth (font (13.0f), text) + 62.0f) * scale);
}

void LookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool separator, bool active, bool highlighted, bool ticked,
                                     bool subMenu, const juce::String& text, const juce::String& shortcut, const juce::Drawable*, const juce::Colour* custom)
{
    auto r = area.toFloat();
    if (separator)
    {
        g.setColour (colour::line);
        g.fillRect (r.withSizeKeepingCentre (r.getWidth() - 20.0f * scale, 1.0f));
        return;
    }
    if (highlighted && active)
    {
        g.setColour (colour::field);
        g.fillRoundedRectangle (r.reduced (5.0f * scale, 1.0f), 5.0f * scale);
    }
    if (ticked)
        drawIcon (g, Icon::check, r.withWidth (14.0f * scale).withSizeKeepingCentre (14.0f * scale, 14.0f * scale).translated (12.0f * scale, 0.0f), colour::lamp, 2.4f);
    g.setColour (custom != nullptr ? *custom : active ? colour::ink : colour::dim.withAlpha (0.5f));
    g.setFont (font (13.0f * scale));
    r.removeFromLeft (32.0f * scale);
    r.removeFromRight (14.0f * scale);
    g.drawText (text, r, juce::Justification::centredLeft);
    if (shortcut.isNotEmpty())
        g.drawText (shortcut, r, juce::Justification::centredRight);
    if (subMenu)
        drawIcon (g, Icon::next, r.removeFromRight (12.0f * scale), colour::dim);
}

juce::Rectangle<int> LookAndFeel::getTooltipBounds (const juce::String& text, juce::Point<int> pos, juce::Rectangle<int> parent)
{
    const int w = juce::roundToInt ((textWidth (font (12.0f), text) + 20.0f) * scale), h = juce::roundToInt (26.0f * scale);
    return juce::Rectangle<int> (pos.x > parent.getCentreX() ? pos.x - w - 8 : pos.x + 14, pos.y > parent.getCentreY() ? pos.y - h - 6 : pos.y + 18, w, h)
        .constrainedWithin (parent);
}

void LookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int w, int h)
{
    g.fillAll (colour::field);
    g.setColour (colour::line);
    g.drawRect (0, 0, w, h, 1);
    g.setColour (colour::ink);
    g.setFont (font (12.0f * scale));
    g.drawText (text, 0, 0, w, h, juce::Justification::centred);
}

void LookAndFeel::fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor&)
{
    g.setColour (colour::field);
    g.fillRoundedRectangle (0.0f, 0.0f, (float) w, (float) h, 6.0f);
}

void LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& e)
{
    g.setColour (e.hasKeyboardFocus (true) ? colour::lamp : colour::line);
    g.drawRoundedRectangle (juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f), 6.0f, 1.0f);
}

void LookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int start, int size, bool over, bool down)
{
    auto r = vertical ? juce::Rectangle<int> (x, start, w, size) : juce::Rectangle<int> (start, y, size, h);
    g.setColour (colour::dim.withAlpha (down ? 0.8f : over ? 0.6f : 0.35f));
    g.fillRoundedRectangle (r.toFloat().reduced (3.0f, 2.0f), 2.0f);
}

} // namespace nyz::ui
