#pragma once
#include "core/Common.h"
#include "core/Smooth.h"
#include <optional>

namespace nyz
{

/** Metronome click. Always counts quarter notes, so in 6/8 at 120 BPM an eighth lasts 250 ms.
    All sounds are computed, clear of the bass range and equally loud. */
class Metronome
{
public:
    struct Params
    {
        bool running = false;
        double bpm = 120;     // 40..240
        int signature = 0;    // index in kSignatures
        float volumeDb = -12; // peak of the accented click; plain beats are 5 dB lower
        int sound = 0;        // index in kSounds
    };

    struct Signature
    {
        const char* name;
        int beats;             // clicks per bar
        bool eighths = false;  // a click is an eighth, else a quarter note
        unsigned groups = 0;   // bit n: a new group starts with click n
        constexpr bool startsGroup (int beat) const noexcept { return beat == 0 || (groups >> beat & 1u) != 0; }
    };

    /** Saved states hold the index, so new ones go to the end. */
    static constexpr std::array<Signature, 21> kSignatures { {
        { "4/4", 4 }, { "3/4", 3 }, { "6/8", 6, true, 1 << 3 }, { "2/4", 2 },
        { "5/4", 5 }, { "6/4", 6 }, { "7/4", 7 }, { "8/4", 8 }, { "9/4", 9 }, { "10/4", 10 }, { "11/4", 11 }, { "12/4", 12 }, { "13/4", 13 },
        { "3/8", 3, true }, { "9/8", 9, true, 1 << 3 | 1 << 6 }, { "12/8", 12, true, 1 << 3 | 1 << 6 | 1 << 9 },
        { "5/8 (3+2)", 5, true, 1 << 3 }, { "5/8 (2+3)", 5, true, 1 << 2 },
        { "7/8 (3+2+2)", 7, true, 1 << 3 | 1 << 5 }, { "7/8 (2+3+2)", 7, true, 1 << 2 | 1 << 5 }, { "7/8 (2+2+3)", 7, true, 1 << 2 | 1 << 4 },
    } };
    static constexpr std::array<const char*, 5> kSounds { "Click", "Wood Block", "Cowbell", "Hi-Hat", "Beep" };

    static constexpr const Signature& signature (int index) noexcept
    {
        return kSignatures[index < 0 || index >= (int) kSignatures.size() ? 0 : (size_t) index];
    }
    static constexpr int beatsPerBar (int index) noexcept { return signature (index).beats; }

    /** Not real-time safe: renders the sounds for this sample rate. */
    void prepare (const Spec&);
    /** Silences the ringing click; if running, starts again from beat one. */
    void reset() noexcept;
    /** Switching `running` on starts at beat one with the next sample. Tempo and signature changes keep the beat. */
    void setParams (const Params&) noexcept;
    /** Adds the click to the audio. */
    void process (Audio) noexcept;

    /** Beat that sounds now, 0..beatsPerBar - 1, or -1 when stopped. Any thread. */
    int currentBeat() const noexcept { return beat.load (std::memory_order_relaxed); }

private:
    struct Voice { const std::vector<float>* sound = nullptr; int pos = 0; float gain = 0; };

    void rewind() noexcept;
    void strike() noexcept;
    bool ringing() const noexcept { return voices[0].sound != nullptr || voices[1].sound != nullptr; }

    Params params;
    double sampleRate = 48000.0;
    double position = 0.0; // quarter notes since the bar line
    int nextBeat = 0;      // beatsPerBar means the next bar line
    std::array<std::array<std::vector<float>, 2>, kSounds.size()> sounds; // beat, accent
    std::array<Voice, 2> voices;
    int nextVoice = 0;
    Smoothed volume; // moves slowly only while a click rings
    std::atomic<int> beat { -1 };
};

/** Tempo from taps: a straight line through the numbered taps, robust against a missed, stray or doubled tap. */
class TapTempo
{
public:
    /** Time of the tap in seconds, from any steady clock. Returns the tempo in BPM (40..240) from the second tap on.
        A pause of more than 2.5 s starts over. */
    std::optional<double> tap (double seconds) noexcept;
    void reset() noexcept { count = 0; }

private:
    std::optional<double> estimate() const noexcept;

    static constexpr int kMax = 12;
    std::array<double, kMax> times {};
    int count = 0;
};

} // namespace nyz
