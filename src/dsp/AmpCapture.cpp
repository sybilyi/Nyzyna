#include "AmpCapture.h"
#include "core/DelayLine.h"
#include "core/RateConverter.h"
#include "core/Smooth.h"
#include <chrono>
#include <mutex>
#include <utility>

#include <NAM/dsp.h>
#include <NAM/get_dsp.h>
#include <NAM/lstm.h>
#include <NAM/wavenet/model.h>

namespace nyz
{
namespace
{
using json = nlohmann::json;
constexpr double kFadeMs = 20.0, kUnknownRate = 48000.0, kSlowestRate = 8000.0, kFastestRate = 192000.0;

struct Refused : std::runtime_error { using std::runtime_error::runtime_error; }; // the text is for the player

[[noreturn]] void damaged() { throw Refused ("The file is damaged: its model does not fit together."); }

const json* find (const json& object, const char* key)
{
    const auto it = object.is_object() ? object.find (key) : object.end();
    return it != object.end() && ! it->is_null() ? &*it : nullptr;
}

std::string text (const json& object, const char* key)
{
    const auto* v = find (object, key);
    return v != nullptr && v->is_string() ? v->get<std::string>() : std::string();
}

/** A whole number from 1 to `most`. */
std::int64_t size (const json& v, std::int64_t most)
{
    if (! v.is_number_integer() || v.get<std::int64_t>() < 1 || v.get<std::int64_t>() > most)
        damaged();
    return v.get<std::int64_t>();
}
std::int64_t size (const json& object, const char* key, std::int64_t most, std::int64_t otherwise = 0)
{
    if (const auto* v = find (object, key))
        return size (*v, most);
    if (otherwise == 0)
        damaged();
    return otherwise;
}

constexpr std::int64_t kWidest = 1024, kLongest = 1 << 17, kLayers = 256;

/** Every size in a configuration, wherever it stands: the library divides by some and takes all as they are. */
void checkSizes (const json& v, int depth = 0)
{
    if (depth > 8)
        damaged();
    if (v.is_object())
        for (const auto& [key, value] : v.items())
        {
            if (key == "weights" || key == "metadata" || value.is_null())
                continue;
            const bool wide = key == "channels" || key == "out_channels" || key == "in_channels" || key == "bottleneck" || key == "head_size"
                           || key == "input_size" || key == "condition_size" || key == "hidden_size" || key.starts_with ("groups");
            const bool longer = key == "kernel_size" || key == "kernel_sizes" || key == "dilations" || key == "head_dilation";
            if (wide && value.is_number())
                size (value, kWidest);
            else if (longer && value.is_number())
                size (value, kLongest);
            else if (longer && value.is_array())
            {
                if (value.size() > kLayers)
                    damaged();
                for (const auto& one : value)
                    size (one, kLongest);
            }
            else if (wide || longer)
                damaged();
            else
                checkSizes (value, depth + 1);
        }
    else if (v.is_array())
        for (const auto& one : v)
            checkSizes (one, depth + 1);
}

/** What the library does not compare itself: the layers have to fit to each other, and their memory has to be bounded. */
void checkWaveNet (const json& config)
{
    const auto* layers = find (config, "layers");
    if (layers == nullptr || ! layers->is_array() || layers->empty() || (std::int64_t) layers->size() > kLayers || find (config, "head_scale") == nullptr)
        damaged();
    std::int64_t before = size (config, "in_channels", kWidest, 1), memory = 0;
    const auto inputs = before;
    for (const auto& layer : *layers)
    {
        const auto channels = size (layer, "channels", kWidest);
        if (size (layer, "input_size", kWidest) != before)
            damaged();
        if (find (config, "condition_dsp") == nullptr && size (layer, "condition_size", kWidest) != inputs)
            damaged();
        const auto *dilations = find (layer, "dilations"), *one = find (layer, "kernel_size"), *many = find (layer, "kernel_sizes");
        if (dilations == nullptr || ! dilations->is_array() || dilations->empty() || (many != nullptr && (! many->is_array() || many->size() != dilations->size())))
            damaged();
        for (size_t i = 0; i < dilations->size(); ++i)
            memory += size ((*dilations)[i], kLongest) * (many != nullptr ? size ((*many)[i], kLongest) : one != nullptr ? size (*one, kLongest) : 1) * channels;
        if (memory > (1 << 25))
            damaged();
        before = channels;
    }
}

void checkLstm (const json& config)
{
    if (size (config, "input_size", kWidest) != size (config, "in_channels", kWidest, 1) || size (config, "num_layers", 64) < 1
        || size (config, "hidden_size", kWidest) < 1)
        damaged();
}

double rateOf (const json& file)
{
    const auto* v = find (file, "sample_rate");
    return v != nullptr && v->is_number() && v->get<double>() > 0.0 ? v->get<double>() : -1.0;
}

/** A model or the small one inside it that prepares its condition. */
void checkModel (const json& file, bool outermost)
{
    const auto *config = find (file, "config"), *weights = find (file, "weights");
    const auto type = text (file, "architecture"), version = text (file, "version");
    if (config == nullptr || ! config->is_object() || weights == nullptr || ! weights->is_array() || type.empty() || version.empty())
        throw Refused (outermost ? "This is not a .nam file." : "The file is damaged: its model does not fit together.");
    if (nam::is_version_supported (version) == nam::Supported::NO)
        throw Refused ("Files of the version " + version.substr (0, 12) + " are not supported.");
    if (type != "WaveNet" && type != "LSTM")
        throw Refused ("Models of the type " + type.substr (0, 24) + " are not supported.");
    for (const auto& w : *weights)
        if (! w.is_number())
            damaged();
    checkSizes (*config);
    if (type == "LSTM")
        return checkLstm (*config);
    checkWaveNet (*config);
    if (const auto* inner = find (*config, "condition_dsp"))
    {
        if (! outermost || find (*config, "condition_dsp") == nullptr)
            damaged();
        checkModel (*inner, false);
    }
}

/** A family of sizes: only the largest one plays. */
const json& largest (const json& file)
{
    const auto* config = find (file, "config");
    const auto* all = config != nullptr ? find (*config, "submodels") : nullptr;
    const auto* model = all != nullptr && all->is_array() && ! all->empty() ? find (all->back(), "model") : nullptr;
    if (model == nullptr)
        damaged();
    return *model;
}

bool number (const json* data, const char* key, double most, double& out)
{
    const auto* v = data != nullptr ? find (*data, key) : nullptr;
    if (v == nullptr || ! v->is_number() || ! isFinite (v->get<double>()) || std::abs (v->get<double>()) > most)
        return false;
    out = v->get<double>();
    return true;
}
} // namespace

struct AmpCapture::Model
{
    Info info;
    bool lstm = false;
    json config;
    std::vector<float> weights;
    double rate = -1.0; // as the file says it, for the library
    mutable std::once_flag measured;
    mutable double loudness = kLoudness; // dB RMS, valid after the first unit has been built

    /** Cold: prewarm() is still to come. */
    std::unique_ptr<nam::DSP> create (int maxBlock) const
    {
        const nam::ScopedPrewarmOnResetDefault later (false);
        auto net = (lstm ? nam::lstm::create_config (config, rate) : nam::wavenet::create_config (config, rate))->create (weights, rate);
        net->Reset (info.sampleRate, maxBlock);
        return net;
    }
};

AmpCapture::ModelPointer AmpCapture::read (const void* data, size_t bytes, std::string& error)
{
    error.clear();
    try
    {
        if (bytes > kMaxBytes)
            throw Refused ("The file is larger than 10 MB.");
        const auto* start = static_cast<const char*> (data);
        const auto file = json::parse (start, start + bytes, nullptr, false);
        if (file.is_discarded() || ! file.is_object())
            throw Refused ("This is not a .nam file, or it is damaged.");
        const bool family = text (file, "architecture") == "SlimmableContainer";
        const json& inner = family ? largest (file) : file;
        checkModel (inner, true);

        auto m = std::make_shared<Model>();
        m->lstm = text (inner, "architecture") == "LSTM";
        m->config = *find (inner, "config");
        if (! m->lstm)
            for (auto& layer : m->config["layers"])
                layer.erase ("slimmable"); // its full size is an ordinary model
        m->weights = find (inner, "weights")->get<std::vector<float>>();
        m->rate = rateOf (inner);

        auto& i = m->info;
        i.sampleRate = m->rate > 0.0 ? m->rate : rateOf (file) > 0.0 ? rateOf (file) : kUnknownRate;
        if (i.sampleRate < kSlowestRate || i.sampleRate > kFastestRate)
            throw Refused ("The sample rate of this model is not supported.");
        for (const auto* about : { find (inner, "metadata"), find (file, "metadata") })
        {
            i.knowsLevel = number (about, "input_level_dbu", 60.0, i.level) || i.knowsLevel;
            if (about != nullptr)
                i.hasCabinet = i.hasCabinet || text (*about, "gear_type") == "amp_cab" || text (*about, "gear_type") == "amp_pedal_cab";
        }

        // One try with a short note: shapes that do not fit throw here and not on the audio thread.
        constexpr int kTry = 256;
        const auto net = m->create (kTry);
        if (net->NumInputChannels() != 1 || net->NumOutputChannels() != 1)
            throw Refused ("Only models with one input and one output are supported.");
        std::vector<double> x (kTry), y (kTry);
        for (int k = 0; k < kTry; ++k)
            x[(size_t) k] = 0.3 * std::sin (0.05 * k);
        auto *in = x.data(), *out = y.data();
        net->process (&in, &out, kTry);
        for (const double v : y)
            if (! isFinite (v))
                throw Refused ("The file is damaged: its model gives no usable sound.");
        return m;
    }
    catch (const Refused& e) { error = e.what(); }
    catch (const std::exception&) { error = "The file is damaged: its model does not fit together."; }
    return nullptr;
}

const AmpCapture::Info& AmpCapture::info (const Model& m) noexcept { return m.info; }

namespace
{
/** A model at the sample rate of the project, for two channels. Without a net the signal passes. */
struct Unit
{
    std::array<std::unique_ptr<nam::DSP>, kMaxChannels> net;
    std::array<RateConverter, kMaxChannels> before, after;
    std::vector<double> in, out;       // one block at the model's rate
    std::vector<float> inF, outF;
    bool converts = false;
    int latency = 0;
    double startAfter = 0.0;
    float levelIn = 1.0f, loudness = 1.0f;
    double silence = 0.0;              // what the model gives without any input: rarely exactly zero
    double pole = 0.999;               // of the filter against the direct current that distortion adds, 5 Hz
    float load = 0.0f;

    /** clean: warmed up and silent. used: belongs to the audio thread. dirty: belongs to the builder until it is clean. */
    enum State { clean, used, dirty };
    std::atomic<int> state { clean };
    bool finished = false;             // builder: the audio thread has given it back

    // audio thread
    std::array<double, kMaxChannels> lastIn {}, lastOut {}; // of that filter
    bool waited = false;               // it was wanted while it was dirty
    bool atOnce = false;               // the first block after prepare(): no fade
    Ramp rise;                         // its input opens softly: it would repeat a jump there for as long as its memory lasts

    /** Builder, only while the state is not `used`. */
    void warmUp()
    {
        for (auto& c : before) if (converts) c.reset (0.0);
        for (auto& c : after)  if (converts) c.reset (startAfter);
        for (auto& n : net)    if (n != nullptr) n->prewarm();
    }

    /** One channel, in place. False if the model has gone wild. */
    bool run (size_t c, float* x, int n) noexcept
    {
        try
        {
            double *i = in.data(), *o = out.data();
            double check = 0.0;
            if (! converts)
            {
                for (int k = 0; k < n; ++k)
                    in[(size_t) k] = x[k];
                net[c]->process (&i, &o, n);
                for (int k = 0; k < n; ++k)
                {
                    check += o[k];
                    x[k] = (float) (o[k] - silence);
                }
                return isFinite ((float) check);
            }
            before[c].push (x, n);
            const int m = before[c].pull (inF.data(), (int) inF.size());
            for (int k = 0; k < m; ++k)
                in[(size_t) k] = inF[(size_t) k];
            if (m > 0)
                net[c]->process (&i, &o, m);
            for (int k = 0; k < m; ++k)
            {
                check += o[k];
                outF[(size_t) k] = (float) (o[k] - silence);
            }
            if (! isFinite ((float) check))
                return false;
            after[c].push (outF.data(), m);
            return after[c].pull (x, n) == n;
        }
        catch (...) { return false; }
    }
};

/** What is left of a voice without its direct current. */
void block (Unit& u, size_t c, float* x, int n) noexcept
{
    double a = u.lastIn[c], y = u.lastOut[c];
    for (int i = 0; i < n; ++i)
    {
        y = x[i] - a + u.pole * y;
        a = x[i];
        x[i] = (float) y;
    }
    u.lastIn[c] = a;
    u.lastOut[c] = isFinite (y) ? y : 0.0;
}

int latencyFor (double project, double model) noexcept
{
    if (std::abs (project - model) < 0.5)
        return 0;
    const double ratio = project / model;
    return (int) std::ceil (RateConverter::reach (project, model) - 1 + ratio * (RateConverter::reach (model, project) + 1)) + 1;
}
} // namespace

struct AmpCapture::Impl
{
    // ---- shared between the threads
    std::atomic<Unit*> mailbox { nullptr };
    std::array<std::atomic<Unit*>, 8> returned {}; // units the audio thread is done with
    std::atomic<int> latency { 0 };
    std::atomic<float> loadNow { 0.0f };

    std::mutex wish;                   // for the two below
    ModelPointer wanted;
    unsigned wantedNumber = 0;

    // ---- builder's side
    std::mutex building;
    Spec spec;
    bool prepared = false;
    unsigned builtNumber = 0;
    std::vector<std::unique_ptr<Unit>> units;
    int longest = 0;

    // ---- audio thread
    Params params;
    Unit *current = nullptr, *previous = nullptr;
    Ramp swap, wet, normal;
    Smoothed inGain, outGain;
    std::array<DelayLine, kMaxChannels> dry;
    bool powered = true;
    std::vector<float> gainIn, gainOut, wetNow, swapNow, normalNow, riseNow;
    std::array<std::vector<float>, kMaxChannels> input, voice;

    // ------------------------------------------------------------------------------------------------------ builder

    std::unique_ptr<Unit> make (const ModelPointer& m) const
    {
        auto u = std::make_unique<Unit>();
        u->rise.prepare (spec.sampleRate, kFadeMs);
        if (m == nullptr)
            return u;
        const double rate = m->info.sampleRate;
        u->latency = latencyFor (spec.sampleRate, rate);
        u->converts = u->latency > 0;
        const int block = u->converts ? (int) std::ceil (spec.maxBlock * rate / spec.sampleRate) + 2 : spec.maxBlock;
        u->in.assign ((size_t) block, 0.0);
        u->out.assign ((size_t) block, 0.0);
        u->inF.assign ((size_t) block, 0.0f);
        u->outF.assign ((size_t) block, 0.0f);
        if (u->converts)
        {
            u->startAfter = -u->latency * rate / spec.sampleRate;
            const int waiting = (int) std::ceil (-u->startAfter) + 4;
            for (auto& c : u->before) c.prepare (spec.sampleRate, rate, spec.maxBlock, 4);
            for (auto& c : u->after)  c.prepare (rate, spec.sampleRate, block, waiting);
        }
        if (m->info.knowsLevel)
            u->levelIn = (float) dbToGain (kFullScaleDbu - m->info.level);
        for (auto& n : u->net)
            n = m->create (block);
        u->pole = std::exp (-kTwoPi * 5.0 / spec.sampleRate);
        u->net[1]->prewarm();
        u->load = measure (*u->net[1], rate, std::min (64, block), u->silence);
        std::call_once (m->measured, [&] { m->loudness = loudnessOf (*u->net[1], rate, block, u->levelIn, u->silence); });
        u->loudness = (float) dbToGain (clamp (kLoudness - m->loudness, -40.0, 30.0));
        u->warmUp();
        return u;
    }

    /** The fastest of a few blocks counts: anything slower was the fault of other programs. */
    static float measure (nam::DSP& net, double rate, int n, double& silence)
    {
        std::vector<double> x ((size_t) n), y ((size_t) n);
        auto *in = x.data(), *out = y.data();
        double best = 1.0e9;
        for (int k = 0; k < 24; ++k)
        {
            const auto start = std::chrono::steady_clock::now();
            net.process (&in, &out, n);
            best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
        }
        silence = isFinite (y.back()) ? y.back() : 0.0;
        return (float) (best * rate / n);
    }

    /** Four notes in one second, as strong as a passive bass, -32.6 dB RMS. */
    static double loudnessOf (nam::DSP& net, double rate, int block, double level, double silence)
    {
        const int note = (int) (0.25 * rate), all = 4 * note;
        std::vector<double> x ((size_t) all), y ((size_t) all);
        constexpr double notes[] { 41.2, 55.0, 73.4, 98.0 };
        double sum = 0.0;
        for (int i = 0; i < all; ++i)
        {
            const double t = (i % note) / rate, w = kTwoPi * notes[i / note] * t;
            for (int h = 1; h <= 16; ++h)
                x[(size_t) i] += std::sin (h * w) * std::exp (-t * (6.0 + 1.5 * h)) * std::pow (h, -1.2);
            x[(size_t) i] *= 1.0 - std::exp (-t * 500.0);
            sum += x[(size_t) i] * x[(size_t) i];
        }
        const double g = level * dbToGain (-32.6) / std::sqrt (sum / all);
        for (auto& v : x)
            v *= g;
        for (int at = 0; at < all; at += block)
        {
            auto *in = x.data() + at, *out = y.data() + at;
            net.process (&in, &out, std::min (block, all - at));
        }
        sum = 0.0;
        for (const double v : y)
            sum += (v - silence) * (v - silence);
        return isFinite (sum) ? 10.0 * std::log10 (sum / all + 1.0e-12) : kLoudness;
    }

    std::unique_ptr<Unit> makeSafely (const ModelPointer& m) const
    {
        try { return make (m); }
        catch (const std::exception&) { return make (nullptr); } // out of memory
    }

    bool build()
    {
        const std::lock_guard one (building);
        const ScopedFlushDenormals flush;
        if (! prepared) // the sample rate is unknown
            return false;
        bool busy = false;
        for (auto& r : returned)
            if (auto* u = r.exchange (nullptr, std::memory_order_acq_rel))
            {
                std::erase_if (units, [u] (const auto& x) { return x.get() == u; });
                busy = true;
            }
        for (auto& u : units)
            if (u->state.load (std::memory_order_acquire) == Unit::dirty)
            {
                u->warmUp();
                u->state.store (Unit::clean, std::memory_order_release);
                busy = true;
            }

        ModelPointer m;
        {
            const std::lock_guard lock (wish);
            if (wantedNumber == builtNumber)
                return busy;
            m = wanted;
            builtNumber = wantedNumber;
        }
        units.push_back (makeSafely (m));
        loadNow.store (units.back()->load, std::memory_order_relaxed);
        // One that is still in the mailbox was never seen by the audio thread: the newest one wins.
        if (auto* unseen = mailbox.exchange (units.back().get(), std::memory_order_acq_rel))
            std::erase_if (units, [unseen] (const auto& x) { return x.get() == unseen; });
        return true;
    }

    void prepare (const Spec& s)
    {
        const std::lock_guard one (building);
        const ScopedFlushDenormals flush;
        spec = s;
        prepared = true;
        mailbox.store (nullptr);
        for (auto& r : returned)
            r.store (nullptr);
        current = previous = nullptr;
        units.clear();

        ModelPointer m;
        {
            const std::lock_guard lock (wish);
            m = wanted;
            builtNumber = wantedNumber;
        }
        units.push_back (makeSafely (m));
        current = units.back().get();
        loadNow.store (current->load, std::memory_order_relaxed);
        latency.store (current->latency, std::memory_order_relaxed);
        current->atOnce = true;

        longest = std::max (latencyFor (s.sampleRate, kSlowestRate), latencyFor (s.sampleRate, kFastestRate));
        for (auto& d : dry)
            d.prepare (longest + s.maxBlock);
        for (auto* v : { &gainIn, &gainOut, &wetNow, &swapNow, &normalNow, &riseNow, &input[0], &input[1], &voice[0], &voice[1] })
            v->assign ((size_t) s.maxBlock, 0.0f);
        for (auto* r : { &swap, &wet, &normal })
            r->prepare (s.sampleRate, kFadeMs);
        inGain.prepare (s.sampleRate, 15.0);
        outGain.prepare (s.sampleRate, 15.0);
        snap();
    }

    // -------------------------------------------------------------------------------------------------- audio thread

    void snap() noexcept
    {
        aim();
        swap.snap (1.0);
        for (auto* r : { &wet, &normal })
            r->snap (r->aim());
        inGain.snap (inGain.aim());
        outGain.snap (outGain.aim());
    }

    void aim() noexcept
    {
        const auto db = [] (float v) { return isFinite (v) ? clamp ((double) v, -60.0, 40.0) : 0.0; };
        wet.target (params.power ? 1.0 : 0.0);
        normal.target (params.normalize ? 1.0 : 0.0);
        inGain.target (dbToGain (db (params.input)));
        outGain.target (dbToGain (db (params.output)));
    }

    static void rest (Unit* u) noexcept
    {
        if (u != nullptr && u->state.load (std::memory_order_relaxed) == Unit::used)
            u->state.store (Unit::dirty, std::memory_order_release);
    }

    /** False while the builder has not yet emptied the place: then the unit stays a little longer. */
    bool giveBack (Unit* u) noexcept
    {
        rest (u);
        for (auto& r : returned)
        {
            Unit* none = nullptr;
            if (r.compare_exchange_strong (none, u, std::memory_order_acq_rel))
                return true;
        }
        return false;
    }

    /** Between two fades. */
    void takeNewUnit (bool fade) noexcept
    {
        if (previous != nullptr && (! swap.settled() || ! giveBack (previous)))
            return;
        previous = nullptr;
        if (mailbox.load (std::memory_order_relaxed) == nullptr)
            return;
        auto* next = mailbox.exchange (nullptr, std::memory_order_acq_rel);
        if (next == nullptr)
            return;
        previous = current;
        current = next;
        latency.store (current->latency, std::memory_order_relaxed);
        swap.snap (fade ? 0.0 : 1.0);
        swap.target (1.0);
    }

    /** Adds what one unit makes of the input, `share` is its part in the fade between two. */
    void add (Unit& u, Audio a, const std::vector<float>* share, bool falling) noexcept
    {
        const auto n = (size_t) a.n;
        bool plays = powered && u.net[0] != nullptr;
        if (! powered)
            rest (&u);
        if (plays)
        {
            const int state = u.state.load (std::memory_order_acquire);
            if (state == Unit::dirty)
            {
                u.waited = true;
                plays = false;
            }
            else if (state == Unit::clean)
            {
                u.rise.snap (std::exchange (u.atOnce, false) ? 1.0 : 0.0);
                u.rise.target (1.0);
                u.lastIn = u.lastOut = {};
                u.state.store (Unit::used, std::memory_order_relaxed);
            }
        }
        const bool rises = u.waited;
        if (plays)
        {
            for (size_t i = 0; i < n; ++i)
                riseNow[i] = (float) u.rise.next();
            u.waited = u.waited && ! u.rise.settled();
            for (size_t c = 0; c < (size_t) a.numCh; ++c)
            {
                for (size_t i = 0; i < n; ++i)
                    voice[c][i] = input[c][i] * gainIn[i] * u.levelIn * riseNow[i];
                plays = u.run (c, voice[c].data(), a.n) && plays;
                block (u, c, voice[c].data(), a.n);
            }
            if (! plays) // silence instead of a bang, and a fresh start
            {
                rest (&u);
                u.waited = true;
            }
        }
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
            for (size_t i = 0; i < n; ++i)
            {
                const float m = u.net[0] == nullptr ? 0.0f : wetNow[i];
                float y = plays ? sanitise (voice[c][i]) * (rises ? riseNow[i] : 1.0f) * gainOut[i] * lerp (1.0f, u.loudness, normalNow[i]) * m : 0.0f;
                if (m < 1.0f)
                    y += (1.0f - m) * dry[c].at (u.latency + a.n - 1 - (int) i);
                a.ch[c][i] += share == nullptr ? y : y * (falling ? 1.0f - (*share)[i] : (*share)[i]);
            }
    }

    void process (Audio a) noexcept
    {
        takeNewUnit (true);
        aim();
        powered = ! (wet.settled() && wet.current() == 0.0);
        for (int i = 0; i < a.n; ++i)
        {
            const auto k = (size_t) i;
            gainIn[k] = (float) inGain.next();
            gainOut[k] = (float) outGain.next();
            wetNow[k] = (float) wet.next();
            normalNow[k] = (float) normal.next();
            swapNow[k] = (float) swap.next();
        }
        for (size_t c = 0; c < (size_t) a.numCh; ++c)
            for (int i = 0; i < a.n; ++i)
            {
                dry[c].write (a.ch[c][i]);
                input[c][(size_t) i] = sanitise (a.ch[c][i]);
                a.ch[c][i] = 0.0f;
            }
        if (previous != nullptr)
            add (*previous, a, &swapNow, true);
        add (*current, a, previous != nullptr ? &swapNow : nullptr, false);
    }

    void rest() noexcept
    {
        if (current == nullptr)
            return;
        swap.snap (1.0);
        takeNewUnit (false);
        rest (previous);
        rest (current);
        snap();
    }

    void sleep() noexcept
    {
        rest();
        if (current != nullptr)
            current->atOnce = false; // it comes back in the middle of a note
    }
};

AmpCapture::AmpCapture() : impl (std::make_unique<Impl>()) {}
AmpCapture::~AmpCapture() = default;

void AmpCapture::setModel (ModelPointer m)
{
    const std::lock_guard lock (impl->wish);
    if (m == impl->wanted)
        return;
    impl->wanted = std::move (m);
    ++impl->wantedNumber;
}

void AmpCapture::prepare (const Spec& s) { impl->prepare (s); }
void AmpCapture::setParams (const Params& p) noexcept { impl->params = p; }
void AmpCapture::process (Audio a) noexcept { if (impl->current != nullptr && a.n > 0) impl->process (a); }
void AmpCapture::sleep() noexcept { impl->sleep(); }

void AmpCapture::reset() noexcept
{
    impl->rest();
    for (auto& d : impl->dry)
        d.reset();
}

int AmpCapture::latencySamples() const noexcept { return impl->latency.load (std::memory_order_relaxed); }
int AmpCapture::maxLatencySamples() const noexcept { return impl->longest; }
float AmpCapture::load() const noexcept { return impl->loadNow.load (std::memory_order_relaxed); }
bool AmpCapture::buildPending() { return impl->build(); }
void AmpCapture::buildNow() { impl->build(); }

} // namespace nyz
