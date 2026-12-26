#pragma once
#include "../app/Processor.h"
#include "Screens.h"

namespace nyz::ui
{

inline constexpr std::array<float, 5> kSizes { 0.70f, 0.85f, 1.00f, 1.25f, 1.50f };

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

    void setWindowSize (int index);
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
    int largestSize() const;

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
    int size = -1;
    double lastFrame = 0.0;
};

} // namespace nyz::ui
