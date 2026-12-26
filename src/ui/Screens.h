#pragma once
#include "Controls.h"

namespace nyz::ui
{

inline constexpr int kWidth = 1200, kHeight = 800, kNavHeight = 56, kStageTop = 180, kStageHeight = 580, kBarTop = 760;

/** Screens fill the stage: 1200 x 580, their own origin at (0, 180) of the window. */
std::unique_ptr<juce::Component> makeBoardScreen (Context&, const juce::String& name, juce::StringArray devices);
std::unique_ptr<juce::Component> makeAmpScreen (Context&);
std::unique_ptr<juce::Component> makeCabScreen (Context&);
std::unique_ptr<juce::Component> makeEqScreen (Context&);

/** Panels over the stage. */
std::unique_ptr<Panel> makeTunerPanel (Context&);
std::unique_ptr<Panel> makeMidiPanel (Context&);
std::unique_ptr<Panel> makeMetronomePanel (Context&);
std::unique_ptr<Panel> makeSettingsPanel (Context&); // audio in the standalone, general things in the plugin
std::unique_ptr<Panel> makeHistoryPanel (Context&);
enum class PresetTab { mine, tones, missingTone }; // missingTone: TONE3000 with the model that the open sound lacks
std::unique_ptr<Panel> makePresetPanel (Context&, PresetTab = PresetTab::mine);
inline constexpr int kToneTabWidth = 980, kToneTabHeight = 628;
std::unique_ptr<juce::Component> makeToneTab (Context&, bool fetchMissing);
void drawPhoto (juce::Graphics&, const juce::Image&, juce::Rectangle<float>, float corner); // without an image: an amp
void openPresetFolder (Context&); // makes it when there is none yet
std::unique_ptr<Panel> makeSavePanel (Context&, const juce::String& suggestion = {});
std::unique_ptr<Panel> makeAboutPanel (Context&);

/** What the display of Nyzyna Capture says. load: part of one processor core that the model takes. */
struct CaptureText
{
    CaptureText (const Session::UserFile&, const std::optional<AmpCapture::Info>&, bool cabinetOn, float load);
    juce::String title, details, warning;
    bool empty = false, failed = false; // no file yet; the file can not be used
};

/** One rendered device with its controls, lamps and light. */
class DeviceView : public juce::Component, public Live
{
public:
    /** at: position of the device's body in the parent. */
    DeviceView (Context&, const juce::String& id, juce::Point<float> at);
    ~DeviceView() override;

    void tick() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    bool hitTest (int x, int y) override;

    /** Parameter of a control; -1 for none. Replace it when a control depends on the state. */
    std::function<int (const juce::String& param)> pidOf;
    /** 0..1, for tubes and engraved lines. */
    std::function<float()> glow;

    juce::Rectangle<float> body() const noexcept { return device.size + origin; }
    const Art::Device& art() const noexcept { return device; }

private:
    bool lampLit (const juce::String& param) const;
    float glowNow() const;

    Context& ctx;
    const Art::Device device;
    juce::Point<float> origin;             // of the body inside this component
    struct Lamp { Art::Control spec; bool lit = false; };
    std::vector<Lamp> lamps;
    struct Part { juce::String param; std::unique_ptr<Control> control; };
    std::vector<Part> parts;
    float light = 0.0f, shownLight = -1.0f;
};

} // namespace nyz::ui
