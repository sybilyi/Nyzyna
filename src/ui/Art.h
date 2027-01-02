#pragma once
#include "Theme.h"

namespace nyz::ui
{

/** The rendered pictures of assets/img, described by assets/layout.json.

    Pictures are stored at 3 pixels per design unit. They are decoded and scaled once per window size on worker threads,
    then drawn pixel for pixel; the large originals are not kept. Until a size is ready the nearest one stands in.
    Message thread only.
*/
class Art final : private juce::AsyncUpdater
{
public:
    Art();
    ~Art() override;

    struct Control
    {
        juce::String param, type, sprite, label;
        juce::Point<float> pos;
        float size = 0.0f, travel = 0.0f, labelDy = 45.0f; // labelDy: how far below a toggle its name is printed
        std::vector<int> states;
        juce::StringArray marks;              // texts printed beside a toggle, one per position, the first one below
    };
    struct Speaker { juce::Point<float> centre; float radius; };
    struct Device
    {
        juce::String id, title;
        juce::Rectangle<float> size;          // body, from 0, 0
        juce::Rectangle<float> picture;       // body and its margins
        juce::String image, shadow, glow;     // names of pictures; empty = none
        std::vector<Control> controls;
        std::vector<Speaker> speakers;
        juce::var raw;
    };
    struct Sprite
    {
        juce::String picture, glow;
        juce::Point<float> anchor;            // in units from the frame's corner
        juce::Rectangle<float> frame;         // in units
        int frames = 1, columns = 1;
    };

    const Device* device (const juce::String& id) const;
    const Sprite* sprite (const juce::String& id) const;
    /** Position of a device in the 1200 x 800 window. */
    juce::Point<float> place (const juce::String& screen, const juce::String& device) const;

    /** Both return false while the first picture is still being prepared or does not exist. */
    bool drawPicture (juce::Graphics&, const juce::String& name, juce::Rectangle<float> area, float opacity = 1.0f);
    bool drawSprite (juce::Graphics&, const juce::String& id, int frame, juce::Point<float> anchor, float opacity = 1.0f);

    /** While the player drags the window to another size no pictures are made, afterwards those of the last size. */
    void hold (bool);

    /** Waits until everything asked for so far is ready. */
    void finish();

    /** Fires when new pictures have become ready. */
    juce::ChangeBroadcaster ready;

private:
    struct Scaled { juce::Image image; int cellW = 0, cellH = 0; juce::uint32 used = 0; };
    struct Entry { std::map<int, Scaled> sizes; std::set<int> requested; int columns = 1, rows = 1; juce::Point<float> cell; };
    struct Job;

    /** scale: pixels per unit that are wanted, then those of the picture that was found. */
    const Scaled* find (const juce::String& name, float& scale);
    void handleAsyncUpdate() override;

    std::map<juce::String, Device> devices;
    std::map<juce::String, Sprite> sprites;
    juce::var layout;
    std::map<juce::String, Entry> entries;

    struct Done { juce::String name; int key; Scaled result; };
    juce::CriticalSection doneLock;
    std::vector<Done> done;
    bool held = false;
    juce::ThreadPool pool;
};

} // namespace nyz::ui
