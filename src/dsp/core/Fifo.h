#pragma once
#include "Common.h"

namespace nyz
{

/** Lock-free ring for one writer thread and one reader thread. When full, new samples are dropped. */
class SampleFifo
{
public:
    explicit SampleFifo (int capacity = 1 << 15) : data (std::bit_ceil ((size_t) capacity)), mask (data.size() - 1) {}

    void push (const float* x, int n) noexcept
    {
        const auto w = writePos.load (std::memory_order_relaxed);
        const auto space = data.size() - (w - readPos.load (std::memory_order_acquire));
        const auto count = std::min ((size_t) n, space);
        for (size_t i = 0; i < count; ++i)
            data[(w + i) & mask] = x[i];
        writePos.store (w + count, std::memory_order_release);
    }

    int pull (float* x, int n) noexcept
    {
        const auto r = readPos.load (std::memory_order_relaxed);
        const auto count = std::min ((size_t) n, writePos.load (std::memory_order_acquire) - r);
        for (size_t i = 0; i < count; ++i)
            x[i] = data[(r + i) & mask];
        readPos.store (r + count, std::memory_order_release);
        return (int) count;
    }

    int available() const noexcept
    {
        return (int) (writePos.load (std::memory_order_acquire) - readPos.load (std::memory_order_acquire));
    }

private:
    std::vector<float> data;
    size_t mask;
    std::atomic<size_t> writePos { 0 }, readPos { 0 };
};

} // namespace nyz
