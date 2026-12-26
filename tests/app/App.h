#pragma once
#include "../../src/app/Processor.h"
#include "../../src/ui/Editor.h"
#include "../harness/Check.h"
#include <windows.h>
#undef small

/** One plugin instance without a host. Its files live in build/test-home, which starts empty. */
struct App
{
    App() { processor.setPlayConfigDetails (2, 2, 48000.0, 256); processor.prepareToPlay (48000.0, 256); }
    nyz::Processor processor;
    nyz::Session& session = processor.session();

    /** Runs waiting messages, timers included. */
    static void pump (int ms)
    {
        const auto end = GetTickCount64() + (ULONGLONG) ms;
        do
        {
            MSG m;
            while (PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage (&m);
                DispatchMessageW (&m);
            }
            Sleep (1);
        }
        while (GetTickCount64() < end);
    }

    /** Lets sound run and returns the peak of the output. */
    float play (double seconds, juce::MidiBuffer midi = {}, float level = 0.0f)
    {
        juce::AudioBuffer<float> b (2, 256);
        float peak = 0.0f;
        double phase = 0.0;
        for (int n = (int) (seconds * 48000.0 / 256.0); n > 0; --n)
        {
            for (int i = 0; i < 256; ++i, phase += 6.283185307 * 55.0 / 48000.0)
                for (int c = 0; c < 2; ++c)
                    b.setSample (c, i, level * (float) std::sin (phase));
            processor.processBlock (b, midi);
            midi.clear();
            peak = juce::jmax (peak, b.getMagnitude (0, 256));
        }
        return peak;
    }
};

/** First component below `in` with this title or button text. */
inline juce::Component* find (juce::Component& in, const juce::String& title, bool visibleOnly = true)
{
    for (auto* c : in.getChildren())
    {
        if (visibleOnly && ! c->isVisible())
            continue;
        auto* b = dynamic_cast<juce::Button*> (c);
        if (c->getTitle() == title || (b != nullptr && b->getButtonText() == title))
            return c;
        if (auto* found = find (*c, title, visibleOnly))
            return found;
    }
    return nullptr;
}

inline juce::Component* find (juce::Component& in, const char* title) { return find (in, nyz::names::u8 (title)); }

inline bool press (juce::Component& in, const char* title)
{
    auto* b = dynamic_cast<juce::Button*> (find (in, title));
    if (b == nullptr || ! b->isEnabled())
        return false;
    b->triggerClick();
    App::pump (30);
    return true;
}

inline void frames (nyz::ui::Editor& e, int n)
{
    for (int i = 0; i < n; ++i)
    {
        App::pump (15);
        e.frame();
    }
}

/** Picture of the window in build/shots. The first pass asks for the artwork, the next ones have it. */
inline void savePicture (nyz::ui::Editor& e, const juce::String& name)
{
    juce::Image image;
    for (int i = 0; i < 3; ++i)
    {
        image = e.createComponentSnapshot (e.getLocalBounds(), true, 1.0f);
        e.art->finish();
        frames (e, 3);
    }
    const auto file = juce::File (juce::SystemStats::getEnvironmentVariable ("NYZ_SHOTS", "build/shots")).getChildFile (name + ".png");
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat().writeImageToStream (image, out);
}
