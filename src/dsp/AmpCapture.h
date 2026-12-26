#pragma once
#include "core/Common.h"
#include <string>

namespace nyz
{

/** Nyzyna Capture: plays the neural model of a real amp from a .nam file of the player.

    Threads. The audio thread calls setParams(), process(), sleep(), reset() and latencySamples(); they never lock or
    allocate. A background thread calls buildPending() every 10 ms or so: it builds the wanted model, warms it up and hands it
    over, and it cleans models that have been used. All other methods belong to any thread except the audio thread.
    prepare() additionally needs the audio to be stopped.
*/
class AmpCapture
{
public:
    struct Params { bool power = true; float input = 0, output = 0; bool normalize = true; }; // dB

    struct Info
    {
        double sampleRate = 48000.0; // the model's own
        bool knowsLevel = false;     // the file says which input level it was made with
        bool hasCabinet = false;     // made of an amp together with its cabinet
        double level = 0.0;          // dBu at full scale
    };

    /** A file that has been read and checked. */
    struct Model;
    using ModelPointer = std::shared_ptr<const Model>;

    static constexpr size_t kMaxBytes = 10 * 1024 * 1024;
    /** Full scale of the program in dBu, as for the other amps. */
    static constexpr double kFullScaleDbu = 12.2;
    /** Normalize brings a bass line played through any model to this level, dB RMS: as loud as the factory sound Warm Clean.
        Measured here with a bass line of our own, because many files say nothing about it and the others mean a guitar. */
    static constexpr double kLoudness = -21.0;

    /** Takes some 20 ms. nullptr if the file can not be used; `error` then holds a sentence for the player. */
    static ModelPointer read (const void* data, size_t size, std::string& error);
    static const Info& info (const Model&) noexcept;

    AmpCapture();
    ~AmpCapture();

    /** nullptr: none, the signal passes. The model before it plays until the new one is ready. */
    void setModel (ModelPointer);

    /** Builds the last model at once, so the first block already sounds right. */
    void prepare (const Spec&);
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;
    /** Instead of process() while the amp is not heard. */
    void sleep() noexcept;
    void reset() noexcept;

    /** Delay in samples: 0 while the model runs at the sample rate of the project. The same with the power off. */
    int latencySamples() const noexcept;
    /** The longest one that any model can cause. Valid after prepare(). */
    int maxLatencySamples() const noexcept;

    /** Part of one processor core that one channel takes, 0 without a model. Any thread. */
    float load() const noexcept;

    /** Returns true if there was something to do. */
    bool buildPending();
    /** The same, but surely finished on return. For offline rendering call it before process(). */
    void buildNow();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace nyz
