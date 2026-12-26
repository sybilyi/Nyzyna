#pragma once
#include "AutoWah.h"

namespace nyz
{

/** Step filter: eight cutoff heights played in tempo. Runs on its own counter until a host timeline is given. */
class DigitalWah
{
public:
    struct Params
    {
        std::array<float, 8> step { 45, 70, 35, 85, 50, 65, 100, 25 }; // 0..100
        int interval = 1;                                              // 0 = 1/4, 1 = 1/8, 2 = 1/16
        double bpm = 120.0;
    };

    void prepare (const Spec&);
    void reset() noexcept;
    void setParams (const Params&) noexcept;
    void process (Audio) noexcept;

    /** Position of the next processed sample on the host's timeline, in quarter notes. While the host stands still
        the pedal goes on counting by itself. */
    void setPosition (double quarterNotes, bool playing) noexcept;

    /** 0..7, from any thread. */
    int currentStep() const noexcept { return shown.load (std::memory_order_relaxed); }

private:
    WahFilter filter;
    std::array<double, 8> pitch {};           // log of the cutoff of each step
    double fs = 48000.0, perSample = 0.0;     // quarter notes
    double stepsPerQuarter = 2.0, clock = 0.0, glide = 0.0, current = 0.0;
    std::atomic<int> shown { 0 };
    bool fresh = true;
};

} // namespace nyz
