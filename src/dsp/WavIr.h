#pragma once
#include "core/Common.h"
#include <string>

namespace nyz
{

/** An impulse response at its own sample rate. An empty right channel means mono. */
struct IrData
{
    std::vector<float> left, right;
    double rate = 0.0;
};

/** Reads a WAV file: PCM 16, 24, 32 bit or float 32, 64 bit, any rate, the first two channels, 30 s at most. A file that
    ends too early gives what is there. On failure returns false and a sentence for the user; `out` is not touched.
    Not for the audio thread, like everything in this file. */
bool parseWav (const std::uint8_t* data, size_t size, IrData& out, std::string& error);

/** Checks a response and keeps the part that will be heard: 200 ms from the first sample above 1 % of the peak. */
bool trimIr (IrData&, std::string& error);

/** Turns a trimmed response into one for the convolver: sample rate converted, end faded, matched in loudness. */
IrData fitIr (const IrData&, double sampleRate);

/** Longest result of fitIr(). */
int longestIr (double sampleRate) noexcept;

/** Band-limited sample rate conversion of an impulse response; keeps its frequency response. */
std::vector<float> resampleIr (const std::vector<float>&, double from, double to);

} // namespace nyz
