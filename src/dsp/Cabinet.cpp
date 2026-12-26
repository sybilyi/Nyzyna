#include "Cabinet.h"

namespace nyz
{
namespace
{
constexpr int kSlots = 2;
constexpr int kBlock = Convolver::kBlock;
constexpr double kRampMs = 20.0;
constexpr double kSilentDb = -40.0;

/** Everything a response depends on. Controls that do nothing in the given case are left at zero, so moving them does
    not build anything. */
struct Recipe
{
    int type = 0, source = 0;
    float position = 0.0f, distance = 0.0f, tweeter = 0.0f;
    bool reflex = false;
    unsigned file = 0; // which user IR, filled in by the builder

    bool operator== (const Recipe&) const = default;
};
using Recipes = std::array<Recipe, kSlots>;

float percent (float v) noexcept { return isFinite (v) ? clamp (v, 0.0f, 100.0f) : 0.0f; }

Recipes recipesFor (const Cabinet::Params& p) noexcept
{
    const auto type = (CabType) clamp ((int) p.type, 0, 2);
    Recipes all;
    for (int s = 0; s < kSlots; ++s)
    {
        const auto& slot = p.slot[s];
        auto& r = all[(size_t) s];
        if (slot.source < 0)
        {
            r.source = -1;
            continue;
        }
        r.type = (int) type;
        r.source = std::min (slot.source, micCount (type) - 1);
        r.position = percent (slot.position);
        r.distance = percent (slot.distance);
        r.tweeter = hasTweeter (type) ? percent (p.tweeter) : 0.0f;
        r.reflex = hasReflex (type) && p.reflex;
    }
    return all;
}

/** Hands the recipes from the audio thread to the builder. The writer never waits; a reader that comes at the wrong moment
    gets nothing and tries again later. */
class Request
{
public:
    void write (const Recipes& all) noexcept
    {
        const auto v = version.load (std::memory_order_relaxed);
        version.store (v + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        for (size_t s = 0; s < all.size(); ++s)
        {
            const auto& r = all[s];
            auto& c = cells[s];
            c.kind.store (r.type * 64 + r.reflex * 32 + (r.source + 1), std::memory_order_relaxed);
            c.position.store (r.position, std::memory_order_relaxed);
            c.distance.store (r.distance, std::memory_order_relaxed);
            c.tweeter.store (r.tweeter, std::memory_order_relaxed);
        }
        version.store (v + 2, std::memory_order_release);
    }

    bool read (Recipes& all) const noexcept
    {
        const auto v = version.load (std::memory_order_acquire);
        if ((v & 1) != 0)
            return false;
        for (size_t s = 0; s < all.size(); ++s)
        {
            auto& r = all[s];
            const auto& c = cells[s];
            const int kind = c.kind.load (std::memory_order_relaxed);
            r.type = kind / 64;
            r.reflex = (kind & 32) != 0;
            r.source = kind % 32 - 1;
            r.position = c.position.load (std::memory_order_relaxed);
            r.distance = c.distance.load (std::memory_order_relaxed);
            r.tweeter = c.tweeter.load (std::memory_order_relaxed);
        }
        std::atomic_thread_fence (std::memory_order_acquire);
        return version.load (std::memory_order_relaxed) == v;
    }

private:
    struct Cell { std::atomic<int> kind { 0 }; std::atomic<float> position { 0 }, distance { 0 }, tweeter { 0 }; };
    std::array<Cell, kSlots> cells;
    std::atomic<unsigned> version { 0 };
};

/** Responses of both slots, so that a change reaches them at the same sample. The audio thread only reads the plain
    pointers; copying, counting and freeing happen on the builder's side. */
struct KernelSet
{
    using Pointer = std::shared_ptr<const ConvKernel>;
    std::array<std::array<Pointer, 2>, kSlots> kernel; // left, right; the same one twice for a mono response

    bool isStereo (size_t slot) const noexcept { return kernel[slot][0] != kernel[slot][1]; }
    Convolver::Kernels plain() const noexcept
    {
        return { kernel[0][0].get(), kernel[0][1].get(), kernel[1][0].get(), kernel[1][1].get() };
    }
};

/** Sets the audio thread is done with. One writer, one reader. */
class Retired
{
public:
    bool full() const noexcept { return written.load (std::memory_order_relaxed) - taken.load (std::memory_order_acquire) == ring.size(); }

    void push (KernelSet* set) noexcept
    {
        const auto w = written.load (std::memory_order_relaxed);
        ring[w % ring.size()] = set;
        written.store (w + 1, std::memory_order_release);
    }

    std::unique_ptr<KernelSet> pop() noexcept
    {
        const auto t = taken.load (std::memory_order_relaxed);
        if (t == written.load (std::memory_order_acquire))
            return nullptr;
        std::unique_ptr<KernelSet> set (ring[t % ring.size()]);
        taken.store (t + 1, std::memory_order_release);
        return set;
    }

private:
    std::array<KernelSet*, 8> ring {};
    std::atomic<unsigned> written { 0 }, taken { 0 };
};
} // namespace

struct Cabinet::Impl
{
    // ---- shared between the threads
    Request request;
    std::atomic<KernelSet*> mailbox { nullptr };
    Retired retired;

    // ---- builder's side, guarded by the mutex; the audio thread never touches it
    std::mutex mutex;
    double rate = 48000.0;
    Recipes built;
    bool anyBuilt = false;
    KernelSet latest;
    struct File { IrData data; unsigned number = 0; };
    std::array<File, kSlots> files;
    unsigned fileCounter = 0;

    // ---- audio thread
    Params params;
    Recipes sent;
    bool anySent = false, ready = false, fresh = true;
    Convolver convolver;
    KernelSet* current = nullptr;
    KernelSet* previous = nullptr;  // fading out
    std::array<std::array<Ramp, 2>, kSlots> gain;
    Ramp wet;                       // 0: cabinet off
    bool stereoIn = false;
    float lastRight = 0.0f, bend = 0.0f; // where the second input was when the number of channels changed
    Ramp bendRamp;

    Impl() { publish(); }
    ~Impl() { freeSets(); }

    void freeSets()
    {
        delete current;
        delete previous;
        current = previous = nullptr;
        delete mailbox.exchange (nullptr);
        while (retired.pop() != nullptr) {}
    }

    // ------------------------------------------------------------------------------------------------------ builder

    KernelSet::Pointer makeKernel (const std::vector<float>& h) const
    {
        return h.empty() ? nullptr : std::make_shared<const ConvKernel> (h);
    }

    /** Makes a set for the wanted recipes. Slots that have not changed keep their responses. */
    std::unique_ptr<KernelSet> makeSet (const Recipes& want)
    {
        auto set = std::make_unique<KernelSet> (latest);
        for (size_t s = 0; s < want.size(); ++s)
        {
            const auto& r = want[s];
            if (anyBuilt && r == built[s])
                continue;
            auto& k = set->kernel[s];
            if (r.source >= 0)
                k[0] = k[1] = makeKernel (makeResponse ((CabType) r.type, r.source, r.position, r.distance, r.tweeter, r.reflex, rate));
            else if (files[s].data.left.empty())
                k[0] = k[1] = nullptr;
            else
            {
                const auto ir = fitIr (files[s].data, rate);
                k[0] = makeKernel (ir.left);
                k[1] = ir.right.empty() ? k[0] : makeKernel (ir.right);
            }
        }
        latest = *set;
        built = want;
        anyBuilt = true;
        return set;
    }

    bool readRequest (Recipes& want) const noexcept
    {
        if (! request.read (want))
            return false;
        for (size_t s = 0; s < want.size(); ++s)
            want[s].file = want[s].source < 0 ? files[s].number : 0;
        return true;
    }

    bool build (bool insist)
    {
        const std::lock_guard lock (mutex);
        bool busy = false;
        while (retired.pop() != nullptr)
            busy = true;

        Recipes want;
        while (! readRequest (want))
            if (! insist)
                return busy;
        if (! anyBuilt || want == built) // before prepare() the sample rate is unknown
            return busy;

        // A set that is still in the mailbox was never seen by the audio thread: the newest one wins.
        const std::unique_ptr<KernelSet> unseen (mailbox.exchange (makeSet (want).release(), std::memory_order_acq_rel));
        return true;
    }

    void prepare (const Spec& spec)
    {
        const std::lock_guard lock (mutex);
        freeSets();
        rate = spec.sampleRate;
        anyBuilt = false;
        latest = {};
        convolver.prepare (rate, std::max (longestIr (rate), (int) std::ceil (0.064 * rate) + kBlock));
        Recipes want;
        while (! readRequest (want)) {}
        current = makeSet (want).release();
        convolver.swap (current->plain(), false);
        for (auto& slot : gain)
            for (auto& g : slot)
                g.prepare (rate, kRampMs);
        wet.prepare (rate, kRampMs);
        bendRamp.prepare (rate, kRampMs);
        ready = true;
        fresh = true;
    }

    // -------------------------------------------------------------------------------------------------- audio thread

    void publish() noexcept
    {
        const auto want = recipesFor (params);
        if (anySent && want == sent)
            return;
        sent = want;
        anySent = true;
        request.write (want);
    }

    /** Level, polarity and panorama of both slots. */
    void aim() noexcept
    {
        wet.target (params.on ? 1.0 : 0.0);
        for (size_t s = 0; s < gain.size(); ++s)
        {
            const auto& slot = params.slot[s];
            const double db = isFinite (slot.levelDb) ? std::min ((double) slot.levelDb, 12.0) : kSilentDb;
            const double level = ! slot.on || db <= kSilentDb ? 0.0 : dbToGain (db) * (slot.phase ? -1.0 : 1.0);
            const double pan = isFinite (slot.pan) ? clamp (0.01 * slot.pan, -1.0, 1.0) : 0.0;
            double left, right;
            if (stereoIn || (current != nullptr && current->isStereo (s))) // two different sides: balance
            {
                left = std::min (1.0, 1.0 - pan);
                right = std::min (1.0, 1.0 + pan);
            }
            else // one source: equal power, 0 dB in the middle
            {
                const double angle = (pan + 1.0) * 0.25 * kPi;
                left = std::numbers::sqrt2 * std::cos (angle);
                right = std::numbers::sqrt2 * std::sin (angle);
            }
            gain[s][0].target (level * left);
            gain[s][1].target (level * right);
        }
    }

    void retirePrevious() noexcept
    {
        if (previous != nullptr)
            retired.push (previous); // there is room, or the swap would not have begun
        previous = nullptr;
    }

    /** Between two blocks of the convolver, while no fade runs. */
    void takeNewSet() noexcept
    {
        retirePrevious();
        if (mailbox.load (std::memory_order_relaxed) == nullptr || retired.full())
            return;
        KernelSet* next = mailbox.exchange (nullptr, std::memory_order_acq_rel);
        if (next == nullptr)
            return;
        previous = current;
        current = next;
        convolver.swap (current->plain(), ! fresh);
        aim();
    }

    void start (bool twoChannels) noexcept
    {
        stereoIn = twoChannels;
        takeNewSet();
        aim();
        for (auto& slot : gain)
            for (auto& g : slot)
                g.snap (g.aim());
        wet.snap (wet.aim());
        bendRamp.snap (0.0);
        fresh = false;
    }

    /** Copies one piece of the input. Returns true if both sides are the same. */
    bool readInput (const Audio& in, int from, int n, float* left, float* right) noexcept
    {
        const bool two = in.numCh > 1;
        for (int i = 0; i < n; ++i)
            left[i] = sanitise (in.ch[0][from + i]);
        if (! two && ! stereoIn && bendRamp.settled())
        {
            lastRight = left[n - 1];
            return true;
        }

        for (int i = 0; i < n; ++i)
            right[i] = two ? sanitise (in.ch[1][from + i]) : left[i];
        if (two != stereoIn)
        {
            stereoIn = two;
            aim();
            bend = lastRight - right[0]; // the second side bends from where it was to its new signal
            bendRamp.snap (1.0);
            bendRamp.target (0.0);
        }
        if (! bendRamp.settled())
            for (int i = 0; i < n; ++i)
                right[i] += bend * (float) bendRamp.next();
        lastRight = right[n - 1];
        return false;
    }

    static void mix (float* sum, const float* x, Ramp& gain, int n) noexcept
    {
        if (gain.settled())
        {
            const auto g = (float) gain.current();
            for (int i = 0; i < n; ++i)
                sum[i] += g * x[i];
        }
        else
            for (int i = 0; i < n; ++i)
                sum[i] += (float) gain.next() * x[i];
    }

    void renderSlots (float* left, float* right, int n) noexcept
    {
        std::fill_n (left, n, 0.0f);
        std::fill_n (right, n, 0.0f);
        for (size_t s = 0; s < gain.size(); ++s)
        {
            auto& g = gain[s];
            if (g[0].settled() && g[1].settled() && g[0].current() == 0.0 && g[1].current() == 0.0)
                continue;
            float a[kBlock], b[kBlock];
            const int voice = 2 * (int) s;
            convolver.render (voice, 0, a);
            const bool oneSide = convolver.inputsEqual() && ! current->isStereo (s) && (previous == nullptr || ! previous->isStereo (s));
            if (! oneSide)
                convolver.render (voice + 1, 1, b);
            mix (left, a, g[0], n);
            mix (right, oneSide ? a : b, g[1], n);
        }
    }

    void process (const Audio& in, float* outL, float* outR, const Audio* low) noexcept
    {
        if (fresh)
            start (in.numCh > 1);

        for (int pos = 0; pos < in.n;)
        {
            if (convolver.canSwap())
                takeNewSet();
            const int n = std::min (convolver.room(), in.n - pos);

            // Everything is read before anything is written: the outputs may be the buffers of the inputs.
            float dryL[kBlock], dryR[kBlock], lowL[kBlock], lowR[kBlock], l[kBlock], r[kBlock];
            const bool same = readInput (in, pos, n, dryL, dryR);
            if (low != nullptr)
                for (int i = 0; i < n; ++i)
                {
                    lowL[i] = sanitise (low->ch[0][pos + i]);
                    lowR[i] = low->numCh > 1 ? sanitise (low->ch[1][pos + i]) : lowL[i];
                }

            convolver.write (dryL, same ? nullptr : dryR, n);
            const bool on = ! wet.settled() || wet.current() > 0.0;
            if (on)
                renderSlots (l, r, n);
            convolver.advance();

            const float* right = same ? dryL : dryR;
            float *yl = outL + pos, *yr = outR + pos;
            if (! wet.settled())
                for (int i = 0; i < n; ++i)
                {
                    const auto w = (float) wet.next(), d = 1.0f - w;
                    yl[i] = w * l[i] + d * dryL[i];
                    yr[i] = w * r[i] + d * right[i];
                }
            else
            {
                std::memcpy (yl, on ? l : dryL, sizeof (float) * (size_t) n);
                std::memcpy (yr, on ? r : right, sizeof (float) * (size_t) n);
            }
            if (low != nullptr)
                for (int i = 0; i < n; ++i)
                {
                    yl[i] += lowL[i];
                    yr[i] += lowR[i];
                }
            pos += n;
        }
    }
};

Cabinet::Cabinet() : impl (std::make_unique<Impl>()) {}
Cabinet::~Cabinet() = default;
void Cabinet::prepare (const Spec& s) { impl->prepare (s); }
bool Cabinet::buildPending() { return impl->build (false); }
void Cabinet::buildNow() { impl->build (true); }

void Cabinet::reset() noexcept
{
    impl->convolver.reset();
    impl->fresh = true;
}

void Cabinet::setParams (const Params& p) noexcept
{
    impl->params = p;
    impl->publish();
    impl->aim();
}

void Cabinet::process (const Audio& in, float* outL, float* outR, const Audio* low) noexcept
{
    if (impl->ready)
    {
        impl->process (in, outL, outR, low);
        return;
    }
    for (int i = 0; i < in.n; ++i)
    {
        const float l = in.ch[0][i], r = in.ch[in.numCh > 1 ? 1 : 0][i];
        const float a = low != nullptr ? low->ch[0][i] : 0.0f, b = low != nullptr ? low->ch[low->numCh > 1 ? 1 : 0][i] : 0.0f;
        outL[i] = l + a;
        outR[i] = r + b;
    }
}

bool Cabinet::setUserIr (int slot, std::vector<float> left, std::vector<float> right, double rate, std::string& error)
{
    if (slot < 0 || slot >= kSlots)
    {
        error = "There is no such microphone slot.";
        return false;
    }
    IrData d { std::move (left), std::move (right), rate };
    if (! trimIr (d, error))
        return false;
    const std::lock_guard lock (impl->mutex);
    impl->files[(size_t) slot] = { std::move (d), ++impl->fileCounter };
    return true;
}

void Cabinet::clearUserIr (int slot)
{
    if (slot < 0 || slot >= kSlots)
        return;
    const std::lock_guard lock (impl->mutex);
    impl->files[(size_t) slot] = { {}, ++impl->fileCounter };
}

} // namespace nyz
