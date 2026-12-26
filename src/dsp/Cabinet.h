#pragma once
#include "CabModel.h"
#include "Convolver.h"
#include "WavIr.h"
#include "core/Smooth.h"
#include <mutex>

namespace nyz
{

/** Speaker cabinet with two microphone slots. Each slot is a modelled microphone or a user IR.

    Threads. The audio thread calls setParams(), process() and reset(); they never lock or allocate. A background thread
    calls buildPending() every 10 ms or so: it computes the responses whose controls have changed and hands them over.
    The audio thread fades to them within 21 ms. All other methods belong to any thread except the audio thread.
    prepare() additionally needs the audio to be stopped.
*/
class Cabinet
{
public:
    struct Params
    {
        struct Slot
        {
            bool on = true;
            int source = 0;          // microphone of the cabinet; -1: user IR, silent until one is loaded
            float position = 35.0f;  // 0 centre of the cone .. 100 edge
            float distance = 33.0f;  // 0..100, see micDistanceCm()
            float levelDb = 0.0f;    // -40 (silent) .. 12
            float pan = 0.0f;        // -100 left .. 100 right
            bool phase = false;      // true: inverted
        };

        CabType type = CabType::twoTen;
        bool on = true;
        Slot slot[2] { {}, { false, 6 } };
        float tweeter = 50.0f;       // 0..100, ignored where there is none
        bool reflex = false;
    };

    Cabinet();
    ~Cabinet();

    /** Builds the responses for the last parameters, so the first block already sounds right. User IRs are kept. */
    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;

    /** in: one or two channels. outL, outR: always written, may be the buffers of `in`. bypassLow: joins behind the
        cabinet at unity gain, one or two channels, or nullptr. No delay on either path. */
    void process (const Audio& in, float* outL, float* outR, const Audio* bypassLow) noexcept;

    /** Returns true if there was something to do. */
    bool buildPending();

    /** The same, but surely finished on return. For offline rendering call it between setParams() and process(). */
    void buildNow();

    /** right may be empty. On failure the slot keeps its previous IR and `error` holds a sentence for the user. */
    bool setUserIr (int slot, std::vector<float> left, std::vector<float> right, double rate, std::string& error);
    void clearUserIr (int slot);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace nyz
