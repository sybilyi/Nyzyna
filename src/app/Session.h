#pragma once
#include "../engine/Chain.h"
#include "Names.h"
#include "Parameter.h"
#include "Settings.h"
#include "Tone3000.h"
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <bitset>
#include <optional>

namespace nyz
{

class AudioHost;
class Updater;

/** Everything about one instance except the sound itself: edits with undo, presets, locks, IR files, MIDI control,
    tempo, tuner and metronome settings, saving and loading. The interface talks to this class only.

    Message thread unless noted. `changes` fires when anything but a plain parameter value changed; parameter values are
    meant to be polled by the interface once per frame.
*/
class Session : private juce::Timer
{
public:
    Session (Chain&, std::array<Parameter*, Pid::count>);
    ~Session() override;

    juce::ChangeBroadcaster changes;
    Chain& chain;
    AudioHost* audio = nullptr;         // these two only in the standalone program
    Updater* updater = nullptr;
    bool standalone() const noexcept { return audio != nullptr; }
    juce::SharedResourcePointer<Settings> settings;

    // --- Parameters --------------------------------------------------------------------------------------------------
    float get (int pid) const noexcept { return params[(size_t) pid]->plain(); }     // any thread
    bool on (int pid) const noexcept { return get (pid) >= 0.5f; }
    int index (int pid) const noexcept { return (int) std::lround (get (pid)); }
    double knob (int pid) const noexcept { return kParams[(size_t) pid].toKnob (get (pid)); }
    Values values() const noexcept;                                                  // any thread

    /** One gesture = one step of the history, also when it moves several parameters. */
    void begin (int pid) { begin (std::vector<int> { pid }); }
    void begin (std::vector<int> pids);
    void drag (int pid, float value);
    void end (int pid);
    /** Ends whatever is open. Without a text the step names the parameters that changed. */
    void end (const juce::String& text = {});
    /** begin, drag, end. */
    void set (int pid, float value);
    void set (const std::vector<std::pair<int, float>>& all, const juce::String& text);
    void toggle (int pid) { set (pid, on (pid) ? 0.0f : 1.0f); }

    bool locked (int pid) const noexcept { return locks[(size_t) pid]; }
    void setLocked (int pid, bool);

    // --- History -----------------------------------------------------------------------------------------------------
    /** A file of the player that belongs to the sound; our own copy of it is used. */
    struct UserFile
    {
        juce::String name;    // shown to the user; empty = no file
        juce::String stored;  // file name inside irFolder() or captureFolder()
        juce::String error;
        juce::String origin;  // where the player chose it, for the buttons < and >; never in presets
        Tone3000::Tone tone;  // the set at TONE3000 it was downloaded from; presets name it instead of carrying the file
        juce::int64 model = 0;
        bool operator== (const UserFile& o) const { return name == o.name && stored == o.stored && error == o.error; }
    };
    static constexpr int kCaptureFile = 2;
    using UserFiles = std::array<UserFile, 3>; // IR of mic A, IR of mic B, model of Nyzyna Capture
    struct Step { juce::String text; juce::Time time; Values values; UserFiles files; juce::String presetId; };

    const std::vector<Step>& history() const noexcept { return steps; } // the first one is the starting point
    int historyIndex() const noexcept { return current; }
    bool canUndo() const noexcept { return current > 0; }
    bool canRedo() const noexcept { return current + 1 < (int) steps.size(); }
    void undo() { goTo (current - 1); }
    void redo() { goTo (current + 1); }
    void goTo (int step);

    // --- Presets -----------------------------------------------------------------------------------------------------
    struct Preset
    {
        juce::String id, name;
        juce::StringArray tags;
        bool factory = false;
        juce::File file;       // own presets only
    };
    static juce::File standardPresetFolder() { return Settings::folder().getChildFile ("Presets"); }
    /** The folder the player chose. While it is missing, on a disk that is not connected for example, the standard one. */
    static juce::File presetFolder();
    /** Makes the folder, with the instruction for Claude in it. False when that is not possible. */
    static bool preparePresetFolder();
    /** Copies the own presets that the new folder does not have yet; the old files stay. Returns an error text for the user. */
    juce::String usePresetFolder (const juce::File&);
    const std::vector<Preset>& presets() const noexcept { return presetList; }
    const Preset* currentPreset() const;
    bool presetModified() const;
    bool favourite (const juce::String& id) const { return favourites().contains (id); }
    void setFavourite (const juce::String& id, bool);
    juce::StringArray allTags() const;
    /** These return an error text for the user, empty when all went well. */
    juce::String loadPreset (const juce::String& id);
    /** Where savePreset() puts this name; several spellings can share one file. No file: the name cannot be used. */
    static juce::File presetFile (const juce::String& name);
    /** Replaces the preset that is already in presetFile (name): ask the user first. */
    juce::String savePreset (const juce::String& name, const juce::StringArray& tags);
    /** Writes the open own preset to the file it came from. */
    juce::String savePreset();
    juce::String deletePreset (const juce::String& id);
    juce::String importPreset (const juce::File&);
    juce::String exportPreset (const juce::File&);
    void stepPreset (int direction);
    void rescanPresets();
    /** Looks for files that were put into the folder, changed or taken away by hand. True when there were any. */
    bool rescanIfChanged();

    // --- User IR -----------------------------------------------------------------------------------------------------
    static juce::File irFolder() { return Settings::folder().getChildFile ("IR"); }
    UserFile ir (int slot) const { const juce::ScopedLock sl (lock); return userFiles[(size_t) slot]; }
    juce::String loadIr (int slot, const juce::File&);
    void clearIr (int slot);

    // --- Nyzyna Capture ------------------------------------------------------------------------------------------------
    static juce::File captureFolder() { return Settings::folder().getChildFile ("NAM"); }
    UserFile capture() const { return ir (kCaptureFile); }
    /** Nothing while no model is loaded. */
    std::optional<AmpCapture::Info> captureInfo() const;
    /** The model comes from TONE3000 and is not on this computer yet. */
    bool captureMissing() const { const auto f = capture(); return f.tone.id != 0 && f.error.isNotEmpty(); }
    /** Also switches to the amp. When the file cannot be used the old model stays; returns the reason for the user. */
    juce::String loadCapture (const juce::File&);
    void clearCapture();
    /** The next file (1) or the one before (-1) in the folder the model came from; those that cannot be used are passed over. */
    juce::String stepCapture (int direction);
    bool canStepCapture() const { return juce::File::isAbsolutePath (capture().origin) && juce::File (capture().origin).getParentDirectory().isDirectory(); }
    // --- TONE3000 --------------------------------------------------------------------------------------------------------
    using Told = std::function<void (const juce::String& error)>;
    /** Made when somebody asks for it: before that nothing can go online. */
    Tone3000& tones();
    void setTones (std::unique_ptr<Tone3000> t) { online = std::move (t); }
    /** Downloads a model of the set and plays it. The first one of another set also switches our cabinet, off when the models
        have one of their own. missing: brings back the file of the sound that is open and changes nothing else.
        When the player chooses something else meanwhile the model comes too late: nothing happens, nobody is told. */
    void playTone (const Tone3000::Set&, int index, bool missing, Told);
    /** The next model of the set that plays (1) or the one before (-1). */
    void stepTone (int direction, Told);
    juce::int64 toneLoading() const { return loading.first == wish ? loading.second : 0; } // id of the model on its way

    /** The amp that is heard, Chain::kCapture included, and the way to choose one: a single step of the history. */
    int amp() const noexcept { return on (Pid::capOn) ? Chain::kCapture : index (Pid::ampSelect); }
    void setAmp (int);

    /** False while the input is a single channel: stereo mode would only play the same thing twice. */
    std::atomic<bool> stereoSource { true };
    bool stereo() const noexcept { return stereoSource.load() && on (Pid::inputStereo); } // any thread

    // --- Tempo, metronome, tuner, test bass (any thread) ----------------------------------------------------------------
    std::atomic<double> tempo { 120.0 };
    std::atomic<double> hostTempo { 0.0 };   // 0 = the host gives none
    std::atomic<bool> testBass { false }, tunerMute { false }, metronomeOn { false };
    std::atomic<int> signature { 0 }, clickSound { 0 }; // indices in Metronome::kSignatures and kSounds
    std::atomic<float> clickVolume { -12.0f };
    double bpm() const noexcept { const double h = hostTempo.load(); return h > 0.0 ? h : tempo.load(); }
    void setTempo (double);
    void tapTempo();
    void tapDelay();
    bool liveTuner = false, tunerInHertz = false;
    float tunerReference = 440.0f;
    void setTunerReference (float hz);
    int tuning = 0;                          // index in Tuner::kTunings
    void setTuning (int index);
    void notify() { changes.sendChangeMessage(); }

    /** Called when the user changed something that belongs to the saved state but is no parameter, so the host has to be
        told: IR files, MIDI rules, locks, tempo, reference and tuning of the tuner. */
    std::function<void()> edited;

    // --- MIDI ----------------------------------------------------------------------------------------------------------
    struct MidiRule
    {
        enum Type { controller, note, program };
        enum Mode { follow, press };         // value follows the pedal; every press flips the switch
        int channel = 0;                     // 1..16, 0 = any
        int type = controller, number = 0;
        juce::String target;                 // parameter id or one of kActions
        int mode = follow;
        bool operator== (const MidiRule&) const = default;
    };
    struct Action { const char* id; const char* name; };
    static const std::array<Action, 4> kActions;
    static juce::String targetName (const juce::String& target);
    /** "CC 20", "Note 36", "Program 1": programs count from 1 as on the pedals. */
    static juce::String messageName (int type, int number);
    static constexpr int kMaxRules = 64;

    const std::vector<MidiRule>& midiRules() const noexcept { return rules; }
    void setMidiRules (std::vector<MidiRule>);
    /** Waits for the next message and assigns it to the target. Empty target stops waiting. */
    void learn (const juce::String& target);
    const juce::String& learning() const noexcept { return learnTarget; }
    void removeMidi (const juce::String& target);
    juce::String lastMidiText() const;
    /** Audio thread. */
    void midi (const juce::MidiMessage&) noexcept;

    // --- State ---------------------------------------------------------------------------------------------------------
    /** Both may come from any thread. */
    juce::String saveState() const;
    bool restoreState (const juce::String& json);

    static constexpr std::array<float, 5> kWindowSizes { 0.70f, 0.85f, 1.00f, 1.25f, 1.50f }; // the list; the player may drag to any other
    std::atomic<float> windowScale { 0.0f }; // 0 = not chosen yet

private:
    void timerCallback() override;
    void push (const juce::String& text);
    void apply (const Values&, const UserFiles&, bool respectLocks);
    void setFile (int slot, const UserFile&);
    static juce::String storeCapture (const juce::MemoryBlock&, juce::String& stored);
    static juce::File folderOf (int slot) { return slot == kCaptureFile ? captureFolder() : irFolder(); }
    void changed() { changes.sendChangeMessage(); }
    void tellHost() { if (edited) edited(); }
    void publishRules();
    static juce::var toVar (const Values&);
    static void fromVar (const juce::var&, Values&);
    juce::String readPreset (const juce::String& json, Values&, UserFiles&, juce::String& name, juce::StringArray& tags) const;
    juce::String presetJson (const juce::String& name, const juce::StringArray& tags) const;
    juce::String writePreset (const juce::File&, const juce::String& name, const juce::StringArray& tags);
    juce::String textOf (const Preset&) const;
    void readCurrentPreset();
    static juce::String folderState();
    juce::StringArray favourites() const { return juce::StringArray::fromLines (settings->file.getValue ("favourites")); }

    std::array<Parameter*, Pid::count> params;
    std::bitset<Pid::count> locks;
    juce::CriticalSection lock;           // everything below that saveState() reads

    std::vector<Step> steps;
    int current = 0;
    Values before;                        // at begin()
    std::vector<int> gesture;             // parameters between begin() and end()

    std::vector<Preset> presetList;
    juce::String scanned;                 // folderState() at the last scan
    juce::String presetId;
    Values presetValues;                  // what presetModified() compares with, presetFiles too
    UserFiles userFiles, presetFiles;
    AmpCapture::ModelPointer captureModel;
    std::unique_ptr<Tone3000> online;
    Tone3000::Set toneSet;                            // the last one that was played from
    std::map<juce::int64, juce::String> toneFiles;    // model and its copy, for the way back without another download
    std::atomic<int> wish { 0 };                      // counts what the player chooses for the amp
    std::pair<int, juce::int64> loading { -1, 0 };    // the wish it belongs to, model

    std::vector<MidiRule> rules;
    juce::String learnTarget;
    std::array<std::atomic<std::uint32_t>, kMaxRules> liveRules {};   // packed rules for the audio thread
    std::array<std::atomic<bool>, Pid::count> touched {};              // changed by MIDI, the host does not know yet
    std::array<bool, kMaxRules> pressed {};
    std::atomic<std::uint32_t> lastMidi { 0 }, midiCount { 0 };
    std::uint32_t seenMidi = 0;
    std::array<std::atomic<int>, 4> actions {};
    std::atomic<int> programWanted { -1 };
    TapTempo tap, tapForDelay;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Session)
    JUCE_DECLARE_NON_COPYABLE (Session)
};

} // namespace nyz
