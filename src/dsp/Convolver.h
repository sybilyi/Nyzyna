#pragma once
#include "core/Fft.h"

namespace nyz
{

/** Spectra of one impulse response, cut into partitions of 64 samples. Never changes after construction, so threads may
    share it. Building one allocates. */
class ConvKernel
{
public:
    explicit ConvKernel (const std::vector<float>& response);

private:
    friend class Convolver;
    static constexpr int kBlock = 64;
    static constexpr int kPadded = 68; // 65 bins, rounded up to whole SIMD registers
    static constexpr int kFrame = 2 * kPadded; // real parts, then imaginary parts

    std::array<float, kBlock> head {};
    int parts = 0;               // partitions behind the head
    std::vector<float> spectra;  // parts * kFrame
};

/** Convolution without delay: the first 64 taps directly, the rest with FFTs over completed blocks only. The result does
    not depend on how the caller cuts the signal.

    Two inputs share their spectra among several voices. A voice is one response on one input. New responses fade in over
    21 ms while the old ones still run on the same input history.

        for each piece of n <= room() samples:
            if (canSwap() && there is something new) swap (kernels);
            write (x0, x1, n);
            render (voice, input, y);   // for every voice that is needed, others cost nothing
            advance();
*/
class Convolver
{
public:
    static constexpr int kBlock = ConvKernel::kBlock;
    static constexpr int kVoices = 4;
    using Kernels = std::array<const ConvKernel*, kVoices>; // nullptr is silence

    /** Not real-time safe. Forgets the kernels. `longest`: samples of the longest response that will ever be used. */
    void prepare (double sampleRate, int longest);

    /** Clears the sound and ends a running fade. The kernels stay. */
    void reset() noexcept;

    /** True between two blocks while no fade runs. */
    bool canSwap() const noexcept { return filled == 0 && ! fading; }

    /** Only when canSwap(). The previous kernels must live until isFading() is false again. */
    void swap (const Kernels& next, bool withFade = true) noexcept;
    bool isFading() const noexcept { return fading; }

    int room() const noexcept { return kBlock - filled; }

    /** Second input nullptr: the same signal as the first. */
    void write (const float* first, const float* second, int n) noexcept;

    /** Output of a voice for the samples of the last write(). */
    void render (int voice, int input, float* out) noexcept;
    void advance() noexcept;

    /** Both inputs have been the same for so long that they give the same output. */
    bool inputsEqual() const noexcept { return equalFor >= (ringSize + 2) * kBlock; }

private:
    struct Input
    {
        std::array<float, 2 * kBlock> history {}; // previous block, current block
        std::vector<float> spectra;               // ring of completed blocks
    };

    struct Voice
    {
        const ConvKernel* now = nullptr;
        const ConvKernel* before = nullptr;
        std::array<float, kBlock> tail {}, tailBefore {};
        std::int64_t tailOf = -1; // block and input the tails belong to
    };

    void makeTail (const ConvKernel*, const Input&, float* out) noexcept;
    void direct (const ConvKernel*, const Input&, float* out) const noexcept;

    std::array<Input, 2> inputs;
    std::array<Voice, kVoices> voices;
    RealFft fft { 2 * kBlock };
    std::array<std::complex<float>, kBlock + 1> bins {};
    int ringSize = 1, writePos = 0;
    int filled = 0, step = 0;     // samples of the current block that are done; samples of the current piece
    int equalFor = 0;
    int fadePos = 0, fadeLength = 1024;
    bool fading = false;
    std::int64_t block = 0;
};

} // namespace nyz
