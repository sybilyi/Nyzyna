#pragma once
#include "../app/Processor.h"
#include "Screens.h"

namespace nyz::ui
{

inline constexpr auto kSizes = Session::kWindowSizes;

/** The whole window. Everything lives in design units inside one component that is scaled as a whole. */
class Editor final : public juce::AudioProcessorEditor, private juce::ChangeListener
{
public:
    explicit Editor (Processor&);
    ~Editor() override;

    void paint (juce::Graphics& g) override { g.fillAll (colour::ground); }
    void resized() override {}
    void parentHierarchyChanged() override;
    bool keyPressed (const juce::KeyPress&) override;

    /** Any size, 1 = 1200 x 800. keep: false while the player still drags, true at the end: remember it for new windows. */
    void setScale (float wanted, bool keep = true);
    float getScale() const noexcept { return scale; }
    /** The biggest that the screen has room for. */
    float largestScale() const;
    void setWindowSize (int index) { setScale (kSizes[(size_t) index]); }
    void showSection (int index);
    /** One step of everything that moves. Called for every display frame. */
    void frame();

    juce::SharedResourcePointer<Art> art;

private:
    class Root;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    /** Opens the settings with the reason why there is no sound, once for each problem. */
    void showAudioProblem();
    void showUpdate();

    Processor& processor;
    LookAndFeel look;
    Context ctx;
    std::unique_ptr<Root> root;
    juce::TooltipWindow tooltips { this, 600 };
    juce::VBlankAttachment vblank;
    AudioHost* const audio = ctx.session.audio; // standalone only
    Updater* const updater = ctx.session.updater; // the same
    bool updateShown = false;
    juce::String problem;                       // the last one that was shown
    float scale = 0.0f;
    double lastFrame = 0.0;
};

} // namespace nyz::ui
