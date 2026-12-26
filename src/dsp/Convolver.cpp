#include "Convolver.h"

namespace nyz
{
namespace
{
void split (const std::complex<float>* bins, int count, float* re, float* im) noexcept
{
    for (int b = 0; b < count; ++b)
    {
        re[b] = bins[b].real();
        im[b] = bins[b].imag();
    }
}

/** sum += x * h for one frame of complex numbers. This is where the time goes. */
void accumulate (float* re, float* im, const float* xr, const float* hr, int bands) noexcept
{
    const float *xi = xr + bands, *hi = hr + bands;
   #if NYZ_X64
    for (int b = 0; b < bands; b += 4)
    {
        const __m128 a = _mm_loadu_ps (xr + b), c = _mm_loadu_ps (xi + b), d = _mm_loadu_ps (hr + b), e = _mm_loadu_ps (hi + b);
        _mm_store_ps (re + b, _mm_add_ps (_mm_load_ps (re + b), _mm_sub_ps (_mm_mul_ps (a, d), _mm_mul_ps (c, e))));
        _mm_store_ps (im + b, _mm_add_ps (_mm_load_ps (im + b), _mm_add_ps (_mm_mul_ps (a, e), _mm_mul_ps (c, d))));
    }
   #else
    for (int b = 0; b < bands; ++b)
    {
        re[b] += xr[b] * hr[b] - xi[b] * hi[b];
        im[b] += xr[b] * hi[b] + xi[b] * hr[b];
    }
   #endif
}
}

ConvKernel::ConvKernel (const std::vector<float>& response)
{
    const size_t length = response.size(), block = kBlock;
    std::copy_n (response.begin(), std::min (length, block), head.begin());
    parts = length > block ? (int) ((length - 1) / block) : 0;
    spectra.assign ((size_t) parts * kFrame, 0.0f);

    RealFft fft (2 * kBlock);
    std::array<std::complex<float>, kBlock + 1> bins;
    for (int p = 0; p < parts; ++p)
    {
        std::array<float, 2 * kBlock> piece {};
        const size_t from = (size_t) (p + 1) * block;
        std::copy_n (response.begin() + (std::ptrdiff_t) from, std::min (length - from, block), piece.begin());
        fft.forward (piece.data(), bins.data());
        float* frame = spectra.data() + (size_t) p * kFrame;
        split (bins.data(), kBlock + 1, frame, frame + kPadded);
    }
}

void Convolver::prepare (double sampleRate, int longest)
{
    ringSize = std::max (1, (longest + kBlock - 1) / kBlock);
    for (auto& in : inputs)
        in.spectra.assign ((size_t) ringSize * ConvKernel::kFrame, 0.0f);
    fadeLength = kBlock * std::max (1, (int) std::lround (1024.0 * sampleRate / 48000.0 / kBlock));
    voices = {};
    fading = false;
    reset();
}

void Convolver::reset() noexcept
{
    for (auto& in : inputs)
    {
        in.history.fill (0.0f);
        std::fill (in.spectra.begin(), in.spectra.end(), 0.0f);
    }
    for (auto& v : voices)
    {
        v.before = nullptr;
        v.tailOf = -1;
    }
    writePos = filled = step = 0;
    equalFor = (ringSize + 2) * kBlock;
    fadePos = 0;
    fading = false;
    block = 0;
}

void Convolver::swap (const Kernels& next, bool withFade) noexcept
{
    for (size_t i = 0; i < voices.size(); ++i)
    {
        auto& v = voices[i];
        v.before = v.now;
        v.now = next[i];
        v.tailOf = -1;
    }
    fading = withFade;
    fadePos = 0;
}

void Convolver::write (const float* first, const float* second, int n) noexcept
{
    step = n;
    const size_t at = (size_t) (kBlock + filled), bytes = sizeof (float) * (size_t) n;
    std::memcpy (inputs[0].history.data() + at, first, bytes);
    std::memcpy (inputs[1].history.data() + at, second != nullptr ? second : first, bytes);
    equalFor = second != nullptr ? 0 : std::min (equalFor + n, (ringSize + 2) * kBlock);
}

/** y[j] = sum of head[i] * x[j - i]. Every output adds up in the same order, so its bits do not depend on n. */
void Convolver::direct (const ConvKernel* k, const Input& in, float* out) const noexcept
{
    const float* x = in.history.data() + kBlock + filled;
    alignas (16) float sum[kBlock] {};
    const int n = step;
    for (int i = 0; i < kBlock; ++i)
    {
        const float h = k->head[(size_t) i];
        const float* from = x - i;
        for (int j = 0; j < n; ++j)
            sum[j] += h * from[j];
    }
    std::memcpy (out, sum, sizeof (float) * (size_t) n);
}

/** Contribution of all completed blocks to the current one. */
void Convolver::makeTail (const ConvKernel* k, const Input& in, float* out) noexcept
{
    constexpr int bands = ConvKernel::kPadded, frame = ConvKernel::kFrame;
    if (k == nullptr || k->parts == 0)
    {
        std::fill_n (out, kBlock, 0.0f);
        return;
    }

    alignas (16) float re[bands] {}, im[bands] {};
    const int parts = std::min (k->parts, ringSize);
    for (int p = 0; p < parts; ++p)
    {
        const int from = writePos - 1 - p;
        const float* xr = in.spectra.data() + (size_t) (from < 0 ? from + ringSize : from) * frame;
        const float* hr = k->spectra.data() + (size_t) p * frame;
        accumulate (re, im, xr, hr, bands);
    }

    for (size_t b = 0; b < bins.size(); ++b)
        bins[b] = { re[b], im[b] };
    alignas (16) float time[2 * kBlock];
    fft.inverse (bins.data(), time);
    std::memcpy (out, time + kBlock, sizeof (float) * kBlock);
}

void Convolver::render (int voice, int input, float* out) noexcept
{
    auto& v = voices[(size_t) voice];
    const auto& in = inputs[(size_t) input];
    const bool both = fading && v.before != v.now;

    if (const std::int64_t wanted = 2 * block + input; v.tailOf != wanted)
    {
        v.tailOf = wanted;
        makeTail (v.now, in, v.tail.data());
        if (both)
            makeTail (v.before, in, v.tailBefore.data());
    }

    auto sound = [&] (const ConvKernel* k, const std::array<float, kBlock>& tail, float* y)
    {
        if (k == nullptr)
        {
            std::fill_n (y, step, 0.0f);
            return;
        }
        direct (k, in, y);
        for (int j = 0; j < step; ++j)
            y[j] += tail[(size_t) (filled + j)];
    };

    sound (v.now, v.tail, out);
    if (both)
    {
        float old[kBlock];
        sound (v.before, v.tailBefore, old);
        const float perSample = 1.0f / (float) fadeLength;
        for (int j = 0; j < step; ++j)
        {
            const float g = std::min (1.0f, (float) (fadePos + j + 1) * perSample);
            out[j] = g * out[j] + (1.0f - g) * old[j];
        }
    }
}

void Convolver::advance() noexcept
{
    filled += step;
    fadePos += fading ? step : 0;
    step = 0;
    if (filled < kBlock)
        return;

    constexpr size_t frame = ConvKernel::kFrame;
    const size_t at = (size_t) writePos * frame;
    for (size_t i = 0; i < inputs.size(); ++i)
    {
        auto& in = inputs[i];
        if (i == 1 && equalFor >= 2 * kBlock)
            std::copy_n (inputs[0].spectra.begin() + (std::ptrdiff_t) at, frame, in.spectra.begin() + (std::ptrdiff_t) at);
        else
        {
            fft.forward (in.history.data(), bins.data());
            split (bins.data(), kBlock + 1, in.spectra.data() + at, in.spectra.data() + at + ConvKernel::kPadded);
        }
        std::memcpy (in.history.data(), in.history.data() + kBlock, sizeof (float) * kBlock);
    }
    writePos = (writePos + 1) % ringSize;
    filled = 0;
    ++block;

    if (fading && fadePos >= fadeLength)
    {
        fading = false;
        for (auto& v : voices)
            v.before = nullptr;
    }
}

} // namespace nyz
