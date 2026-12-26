#pragma once
#include "core/Common.h"

namespace nyz
{

/** Synthetic speaker cabinets and microphones: driver, box, cone, radiation at the microphone, microphone.
    No recordings are involved.

    All functions below work on their own memory, so any thread except the audio thread may call them.
    Controls are 0..100. Values outside the range are limited, NaN counts as 0.
*/
enum class CabType { twoTen, eightTen, splitFourTen };

int micCount (CabType) noexcept;                    // 7, 9, 6
const char* micId (CabType, int mic) noexcept;      // ASCII, for example "stage_dyn"
const char* micName (CabType, int mic) noexcept;    // for the interface
bool hasTweeter (CabType) noexcept;
bool hasReflex (CabType) noexcept;

/** The Distance control in centimetres, 1.5..60. */
double micDistanceCm (float distance) noexcept;

/** Impulse response of 64 ms: minimum phase, no delay, matched in loudness. The microphone of either slot gives the same
    response, because the cabinets are symmetric. Tweeter and reflex are ignored where the cabinet has none. */
std::vector<float> makeResponse (CabType, int mic, float position, float distance, float tweeter, bool reflex, double sampleRate);

/** The same response in dB at the given frequencies in Hz, for the graph. The same at every sample rate. */
std::vector<float> responseDb (CabType, int mic, float position, float distance, float tweeter, bool reflex,
                               const std::vector<float>& frequencies);

/** Average spectrum of a bass guitar times the K weighting of the ear. Every response is levelled against it. */
double loudnessWeight (double frequency) noexcept;

/** The model in physical units, for the tests and for tuning by ear. */
namespace cabmodel
{
    struct Setting
    {
        CabType type = CabType::twoTen;
        const char* mic = "stage_dyn";  // any id, also "flat_omni" that is in no cabinet
        double position = 0.35;         // 0 centre of the cone, 1 edge
        double metres = 0.05;
        double tweeter = 0.5;           // linear gain
        bool reflex = false;
    };

    /** Sound pressure in dB before smoothing and levelling. */
    std::vector<double> pressureDb (const Setting&, const std::vector<double>& frequencies);
    std::vector<float> impulse (const Setting&, double sampleRate);
    std::vector<double> targetDb (const Setting&, const std::vector<double>& frequencies); // what impulse() aims at

    /** Cones and box alone, 4 m in front of the middle, no floor, no microphone. */
    std::vector<double> farFieldDb (CabType, bool reflex, const std::vector<double>& frequencies);
}

} // namespace nyz
