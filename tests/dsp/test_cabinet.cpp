// SOURCES: Cabinet.cpp CabModel.cpp Convolver.cpp WavIr.cpp
#include "../harness/Check.h"
#include "../harness/Signal.h"
#include "../../src/dsp/Cabinet.h"
#include <chrono>
#include <cstdlib>
#include <functional>
#include <new>
#include <thread>
using namespace nyz;
using P = Cabinet::Params;
using sig::Buffer;
using Bytes = std::vector<std::uint8_t>;

static std::atomic<long long> living { 0 }, onAudioThread { 0 };
static thread_local bool audioThread = false;
void* operator new (std::size_t n)
{
    ++living;
    if (audioThread) ++onAudioThread;
    if (void* p = std::malloc (n > 0 ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept
{
    if (p == nullptr) return;
    --living;
    if (audioThread) ++onAudioThread;
    std::free (p);
}
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }
struct AudioThread { AudioThread() { audioThread = true; } ~AudioThread() { audioThread = false; } };

namespace
{
struct Stereo { Buffer l, r; };
P with (const std::function<void (P&)>& f) { P p; f (p); return p; }

struct Extra
{
    std::vector<int> blocks { 512 };
    const Buffer* right = nullptr;           // second input channel
    const Buffer* low = nullptr;
    std::function<void (size_t)> before;     // called before every block with its position
};

Stereo run (Cabinet& c, const Buffer& x, const Extra& e = {})
{
    Stereo y { Buffer (x.size()), Buffer (x.size()) };
    for (size_t pos = 0, k = 0; pos < x.size();)
    {
        const int n = (int) std::min ((size_t) e.blocks[k++ % e.blocks.size()], x.size() - pos);
        if (e.before) e.before (pos);
        const AudioThread watch;
        const Audio in { { const_cast<float*> (x.data()) + pos, e.right ? const_cast<float*> (e.right->data()) + pos : nullptr }, e.right ? 2 : 1, n };
        const Audio low { { e.low ? const_cast<float*> (e.low->data()) + pos : nullptr, nullptr }, 1, n };
        c.process (in, y.l.data() + pos, y.r.data() + pos, e.low ? &low : nullptr);
        pos += (size_t) n;
    }
    return y;
}

Buffer click (size_t n = 4096, size_t at = 0) { Buffer x (n, 0.0f); x[at] = 1; return x; }

std::unique_ptr<Cabinet> make (const P& p, double sr = 48000)
{
    auto c = std::make_unique<Cabinet>();
    c->setParams (p); c->prepare ({ sr, 512 });
    return c;
}

double dbAt (const Buffer& h, double f, double sr)
{
    std::complex<double> sum = 0.0;
    for (size_t i = 0; i < h.size(); ++i) sum += (double) h[i] * std::polar (1.0, -kTwoPi * f * (double) i / sr);
    return gainToDb (std::abs (sum));
}

double differenceDb (const Buffer& a, const Buffer& b, size_t from = 0)
{
    double d = 0, r = 0;
    for (size_t i = from; i < a.size(); ++i) { d += std::pow ((double) a[i] - b[i], 2); r += std::pow ((double) b[i], 2); }
    return 10 * std::log10 (std::max (d, 1e-30) / std::max (r, 1e-30));
}

/** What the model says for a slot. */
Buffer model (const P& p, int slot = 0, double sr = 48000)
{
    const auto& s = p.slot[slot];
    return makeResponse (p.type, s.source, s.position, s.distance, p.tweeter, p.reflex, sr);
}

// ---- WAV files

struct Wav { int bits = 24, channels = 1; bool isFloat = false, extensible = false; double rate = 48000; };

void put (Bytes& b, std::uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) b.push_back ((std::uint8_t) (v >> (8 * i))); }
void tag (Bytes& b, const char* t) { b.insert (b.end(), t, t + 4); }

/** Interleaves the same samples into every channel; channel c is scaled by 1 / (c + 1). */
Bytes writeWav (const std::vector<double>& x, const Wav& w)
{
    Bytes data;
    for (double v : x)
        for (int c = 0; c < w.channels; ++c)
        {
            const double s = v / (c + 1);
            if (w.isFloat && w.bits == 32) put (data, std::bit_cast<std::uint32_t> ((float) s), 4);
            else if (w.isFloat) put (data, std::bit_cast<std::uint64_t> (s), 8);
            else put (data, (std::uint64_t) std::llround (s * (std::ldexp (1.0, w.bits - 1) - 1)), w.bits / 8);
        }
    Bytes f; tag (f, "RIFF"); put (f, 0, 4); tag (f, "WAVE");
    tag (f, "LIST"); put (f, 3, 4); put (f, 0x414141, 3); f.push_back (0); // odd chunk with its padding byte
    tag (f, "fmt "); put (f, w.extensible ? 40 : 16, 4);
    put (f, w.extensible ? 0xFFFE : w.isFloat ? 3 : 1, 2); put (f, (std::uint64_t) w.channels, 2); put (f, (std::uint64_t) w.rate, 4);
    const int frame = w.channels * w.bits / 8;
    put (f, (std::uint64_t) (w.rate * frame), 4); put (f, (std::uint64_t) frame, 2); put (f, (std::uint64_t) w.bits, 2);
    if (w.extensible)
    {
        put (f, 22, 2); put (f, (std::uint64_t) w.bits, 2); put (f, 3, 4); put (f, w.isFloat ? 3 : 1, 2);
        for (int v : { 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 }) f.push_back ((std::uint8_t) v);
    }
    tag (f, "data"); put (f, data.size(), 4); f.insert (f.end(), data.begin(), data.end());
    const auto size = (std::uint32_t) (f.size() - 8);
    for (int i = 0; i < 4; ++i) f[(size_t) (4 + i)] = (std::uint8_t) (size >> (8 * i));
    return f;
}

bool load (Cabinet& c, int slot, const Bytes& file, std::string& error)
{
    IrData d;
    return parseWav (file.data(), file.size(), d, error) && c.setUserIr (slot, d.left, d.right, d.rate, error);
}

const P kUser = with ([] (P& p) { p.slot[0].source = -1; });
std::vector<double> wide (const Buffer& h, size_t silence = 0) { std::vector<double> x (silence, 0.0); x.insert (x.end(), h.begin(), h.end()); return x; }

/** Two slots, stereo panorama, bright settings: a busy cabinet. */
const P kBusy = with ([] (P& p) { p.type = CabType::eightTen; p.slot[1].on = true; p.slot[0].pan = -60; p.slot[1].pan = 60; p.slot[0].levelDb = -6; p.slot[1].levelDb = -6; });

Buffer bass (double seconds = 1.0, double sr = 48000) { auto x = sig::pluck (55, 0.5, seconds, sr); return x; }
}

// ------------------------------------------------------------------------------------------------------ signal path

TEST (slot_plays_the_response_of_the_model_without_delay)
{
    for (auto type : { CabType::twoTen, CabType::eightTen, CabType::splitFourTen })
    {
        const auto p = with ([&] (P& q) { q.type = type; q.slot[0].source = 2; });
        auto c = make (p);
        const auto y = run (*c, click());
        auto h = model (p); h.resize (4096, 0.0f);
        CHECK (differenceDb (y.l, h) < -110); CHECK (y.r == y.l); CHECK_NEAR (y.l[0], h[0], 1e-7); CHECK (y.l[0] != 0);
    }
}

TEST (two_slots_add_up)
{
    const auto p = with ([] (P& q) { q.slot[1].on = true; q.slot[1].levelDb = -6; q.slot[1].position = 80; });
    const auto a = model (p, 0), b = model (p, 1);
    const auto y = run (*make (p), click (3072));
    Buffer want (3072); for (size_t i = 0; i < 3072; ++i) want[i] = a[i] + (float) dbToGain (-6) * b[i];
    CHECK (differenceDb (y.l, want) < -110);
}

TEST (level_pan_and_phase)
{
    const auto x = click (3072); const auto h = model (P());
    auto gains = [&] (float level, float pan, bool phase, bool stereo)
    {
        const auto y = run (*make (with ([&] (P& p) { p.slot[0].levelDb = level; p.slot[0].pan = pan; p.slot[0].phase = phase; })), x, { { 512 }, stereo ? &x : nullptr });
        return std::pair (y.l[2] / h[2], y.r[2] / h[2]);
    };
    auto [l, r] = gains (0, 0, false, false); CHECK_NEAR (l, 1, 1e-4); CHECK_NEAR (r, 1, 1e-4);
    std::tie (l, r) = gains (0, -100, false, false); CHECK_NEAR (l, std::sqrt (2.0), 1e-4); CHECK_NEAR (r, 0, 1e-4);
    std::tie (l, r) = gains (0, 100, false, false); CHECK_NEAR (r, std::sqrt (2.0), 1e-4); CHECK_NEAR (l, 0, 1e-4);
    std::tie (l, r) = gains (0, 50, false, false); CHECK_NEAR (l * l + r * r, 2, 1e-3);
    std::tie (l, r) = gains (0, -100, false, true); CHECK_NEAR (l, 1, 1e-4); CHECK_NEAR (r, 0, 1e-4); // stereo: balance
    std::tie (l, r) = gains (0, 50, false, true); CHECK_NEAR (l, 0.5, 1e-4); CHECK_NEAR (r, 1, 1e-4);
    std::tie (l, r) = gains (6, 0, true, false); CHECK_NEAR (l, -dbToGain (6), 1e-3);
    std::tie (l, r) = gains (-40, 0, false, false); CHECK (l == 0);
    std::tie (l, r) = gains (90, 0, false, false); CHECK_NEAR (l, dbToGain (12), 1e-3);
    // the same microphone twice, once inverted
    const auto y = run (*make (with ([] (P& p) { p.slot[1] = p.slot[0]; p.slot[1].phase = true; })), bass());
    CHECK (sig::peak (y.l) < 1e-6);
}

TEST (stereo_input_stays_two_channels)
{
    const auto a = sig::noise (0.3, 0.3, 48000, 1), b = sig::noise (0.3, 0.3, 48000, 2);
    auto c = make (P());
    const auto y = run (*c, a, { { 200 }, &b });
    c->reset(); const auto ya = run (*c, a);
    c->reset(); const auto yb = run (*c, b);
    CHECK (differenceDb (y.l, ya.l) < -120); CHECK (differenceDb (y.r, yb.l) < -120);
}

TEST (switched_off_it_passes_the_signal)
{
    const auto x = bass (0.3), r = sig::noise (0.3, 0.3, 48000);
    auto c = make (with ([] (P& p) { p.on = false; }));
    auto y = run (*c, x); CHECK (y.l == x && y.r == x);
    c->reset(); y = run (*c, x, { { 100 }, &r }); CHECK (y.l == x && y.r == r);
    c->reset(); y = run (*c, x, { { 100 }, nullptr, &r }); CHECK (y.l[5000] == x[5000] + r[5000]);
    Cabinet raw; y = run (raw, x); CHECK (y.l == x && y.r == x); // not prepared
}

TEST (low_band_joins_at_unity_gain_without_delay)
{
    const auto x = bass (0.3), low = sig::noise (0.3, 0.3, 48000);
    auto c = make (kBusy);
    const auto without = run (*c, x); c->reset();
    const auto y = run (*c, x, { { 77 }, nullptr, &low });
    double worst = 0;
    for (size_t i = 0; i < x.size(); ++i) worst = std::max ({ worst, (double) std::abs (y.l[i] - without.l[i] - low[i]), (double) std::abs (y.r[i] - without.r[i] - low[i]) });
    CHECK_MSG (worst < 1e-6, worst);
    // all channel combinations, output in the place of the input
    Buffer a = x, b = low, lowL = low, lowR = x; c->reset();
    const Audio in { { a.data(), b.data() }, 2, 512 }, under { { lowL.data(), lowR.data() }, 2, 512 };
    c->process (in, a.data(), b.data(), &under);
    c->reset(); const auto ref = run (*c, Buffer (x.begin(), x.begin() + 512), { { 512 }, &low });
    CHECK_NEAR (a[300], ref.l[300] + low[300], 1e-6); CHECK_NEAR (b[300], ref.r[300] + x[300], 1e-6);
}

TEST (C23_the_block_size_does_not_matter)
{
    const auto x = bass (0.5);
    auto c = make (kBusy); const auto one = run (*c, x);
    for (auto& blocks : std::vector<std::vector<int>> { { 1 }, { 64 }, { 8192 }, { 13, 480, 7, 1000 } })
    {
        c->reset(); const auto y = run (*c, x, { blocks });
        CHECK_MSG (y.l == one.l && y.r == one.r, blocks[0]);
    }
    c->reset(); // offline: responses are built between the blocks
    const auto y = run (*c, x, { { 512 }, nullptr, nullptr, [&] (size_t) { c->setParams (kBusy); c->buildNow(); } });
    CHECK (y.l == one.l);
}

TEST (same_sound_at_every_sample_rate)
{
    std::vector<double> first;
    double worst = 0;
    for (double sr : { 48000.0, 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        const auto y = run (*make (kBusy, sr), click ((size_t) (0.1 * sr)));
        std::vector<double> db;
        for (double f : { 40.0, 80.0, 200.0, 640.0, 1500.0, 2700.0, 5000.0, 9000.0 }) db.push_back (dbAt (y.l, f, sr));
        if (first.empty()) first = db;
        for (size_t i = 0; i < db.size(); ++i) worst = std::max (worst, std::abs (db[i] - first[i]));
    }
    INFO ("largest difference " << worst << " dB"); CHECK (worst < 0.1);
}

TEST (broken_samples_leave_no_trace)
{
    auto x = bass (0.6), low = x; for (auto& v : low) v *= 0.1f;
    auto c = make (kBusy); const auto clean = run (*c, x, { { 512 }, nullptr, &low });
    auto bad = x, badLow = low;
    for (size_t i = 2000; i < 2100; ++i) { bad[i] = i % 3 ? std::nanf ("") : INFINITY; badLow[i + 50] = -INFINITY; }
    bad[2200] = 1e30f;
    c->reset(); const auto y = run (*c, bad, { { 512 }, nullptr, &badLow });
    CHECK (sig::allFinite (y.l) && sig::allFinite (y.r)); CHECK (sig::peak (y.l) < 200);
    size_t last = 0; for (size_t i = 0; i < x.size(); ++i) if (y.l[i] != clean.l[i]) last = i;
    CHECK_MSG (last < 2200 + 3072 + 128, last); // after the length of the response not one bit differs
    // broken controls
    const float nan = std::nanf ("");
    P p; p.tweeter = nan; for (auto& s : p.slot) s = { true, 77, nan, INFINITY, nan, nan, false };
    c->setParams (p); c->buildNow(); CHECK (sig::allFinite (run (*c, x).l));
    p.type = (CabType) 9; p.slot[0].source = -9; c->setParams (p); c->buildNow(); CHECK (sig::allFinite (run (*c, x).l));
    c->setParams (P()); c->buildNow(); run (*c, x); c->reset(); CHECK (differenceDb (run (*c, x).l, run (*make (P()), x).l) < -100);
}

// ---------------------------------------------------------------------------------------------------------- hand-over

TEST (only_what_needs_a_new_response_builds_one)
{
    auto c = make (P());
    CHECK (! c->buildPending());
    auto changed = [&] (const std::function<void (P&)>& f)
    {
        c->setParams (P()); while (c->buildPending() || (run (*c, Buffer (4096, 0.0f)), c->buildPending())) {}
        c->setParams (with (f)); return c->buildPending();
    };
    CHECK (! changed ([] (P& p) { p.slot[0].levelDb = -3; })); CHECK (! changed ([] (P& p) { p.slot[0].pan = 30; }));
    CHECK (! changed ([] (P& p) { p.slot[0].phase = true; })); CHECK (! changed ([] (P& p) { p.on = false; }));
    CHECK (! changed ([] (P& p) { p.reflex = true; }));         // the 2x10 has no such switch
    CHECK (changed ([] (P& p) { p.slot[0].position = 36; })); CHECK (changed ([] (P& p) { p.slot[1].distance = 34; }));
    CHECK (changed ([] (P& p) { p.tweeter = 51; }));           CHECK (changed ([] (P& p) { p.type = CabType::eightTen; }));
    c->setParams (P()); c->prepare ({ 48000, 512 }); CHECK (! c->buildPending());
}

TEST (parameters_before_and_after_prepare)
{
    const auto p = with ([] (P& q) { q.type = CabType::eightTen; q.slot[0].source = 7; });
    auto h = model (p); h.resize (4096, 0.0f);
    CHECK (differenceDb (run (*make (p), click()).l, h) < -110);           // before
    auto c = make (P()); c->setParams (p); c->buildNow(); c->reset();      // after, then a clean start
    CHECK (differenceDb (run (*c, click()).l, h) < -110);
    c->setParams (P()); c->prepare ({ 96000, 64 }); c->prepare ({ 48000, 64 }); // again
    auto h0 = model (P()); h0.resize (4096, 0.0f);
    CHECK (differenceDb (run (*c, click()).l, h0) < -110);
}

TEST (a_change_reaches_both_slots_at_the_same_sample)
{
    // both slots hold the same microphone, one inverted: silence, as long as they never differ
    auto twin = [] (float pos, CabType type) { return with ([=] (P& p) { p.type = type; p.slot[0].position = pos; p.slot[1] = p.slot[0]; p.slot[1].phase = true; }); };
    auto c = make (twin (0, CabType::twoTen));
    int k = 0;
    const auto y = run (*c, bass(), { { 100 }, nullptr, nullptr, [&] (size_t) { if (++k % 7 == 0) { c->setParams (twin ((float) (k % 100), k % 2 ? CabType::twoTen : CabType::eightTen)); c->buildPending(); } } });
    CHECK_MSG (sig::peak (y.l) < 1e-6, sig::peak (y.l));
}

TEST (nothing_clicks)
{
    // A clean low sine has almost no second difference, so any corner in the output stands out. A hard switch reads -30 dB.
    const auto x = sig::sine (55, 0.5, 1.0, 48000), other = sig::sine (55, 0.5, 1.0, 48000, 1.5);
    std::string e;
    struct Case { const char* what; P from, to; bool stereoAfter = false; std::function<void (Cabinet&)> act = {}; };
    const P base = kBusy;
    auto change = [&] (const std::function<void (P&)>& f) { P p = base; f (p); return p; };
    const std::vector<Case> cases {
        { "level", base, change ([] (P& p) { p.slot[0].levelDb = 12; }) }, { "level to silence", base, change ([] (P& p) { p.slot[0].levelDb = -40; }) },
        { "pan", base, change ([] (P& p) { p.slot[0].pan = 100; }) }, { "phase", base, change ([] (P& p) { p.slot[0].phase = true; }) },
        { "slot off", base, change ([] (P& p) { p.slot[0].on = false; }) }, { "slot on", change ([] (P& p) { p.slot[1].on = false; }), base },
        { "cabinet off", base, change ([] (P& p) { p.on = false; }) }, { "cabinet on", change ([] (P& p) { p.on = false; }), base },
        { "position", base, change ([] (P& p) { p.slot[0].position = 100; }) }, { "distance", base, change ([] (P& p) { p.slot[0].distance = 100; }) },
        { "microphone", base, change ([] (P& p) { p.slot[0].source = 2; }) }, { "tweeter", base, change ([] (P& p) { p.tweeter = 100; }) },
        { "reflex", base, change ([] (P& p) { p.reflex = true; }) }, { "cabinet type", base, change ([] (P& p) { p.type = CabType::splitFourTen; }) },
        { "to user IR", base, change ([] (P& p) { p.slot[0].source = -1; }) }, { "from user IR", change ([] (P& p) { p.slot[0].source = -1; }), base },
        { "another user IR", change ([] (P& p) { p.slot[0].source = -1; }), change ([] (P& p) { p.slot[0].source = -1; }), false, [&] (Cabinet& c) { c.setUserIr (0, model (P()), {}, 44100, e); } },
        { "user IR removed", change ([] (P& p) { p.slot[0].source = -1; }), change ([] (P& p) { p.slot[0].source = -1; }), false, [] (Cabinet& c) { c.clearUserIr (0); } },
        { "mono to stereo", base, base, true } };
    const auto l = model (base, 0, 48000), r = model (base, 1, 48000);
    double worst = -200;
    for (auto& k : cases)
    {
        auto c = make (k.from); CHECK (c->setUserIr (0, l, r, 48000, e)); c->buildNow(); c->reset();
        Stereo y { Buffer (x.size()), Buffer (x.size()) };
        for (size_t pos = 0; pos + 100 <= x.size(); pos += 100)
        {
            const bool later = pos >= 24000 && pos < 36000; // there and back
            if (pos % 500 == 0) c->buildPending();
            if (pos == 24000 && k.act) k.act (*c);
            c->setParams (later ? k.to : k.from);
            const bool two = later && k.stereoAfter;
            c->process ({ { const_cast<float*> (x.data()) + pos, two ? const_cast<float*> (other.data()) + pos : nullptr }, two ? 2 : 1, 100 }, y.l.data() + pos, y.r.data() + pos, nullptr);
        }
        const double at = std::max (sig::clickDb (y.l, 48000, 12000, 47900), sig::clickDb (y.r, 48000, 12000, 47900));
        const double steady = std::max (sig::clickDb (y.l, 48000, 12000, 23000), sig::clickDb (y.r, 48000, 12000, 23000));
        worst = std::max (worst, at);
        INFO (k.what << ": " << at << " dB, steady " << steady);
        CHECK_MSG (at < -70, k.what << " " << at);
    }
    INFO ("worst " << worst << " dB");
}

TEST (C22_moving_a_microphone_sounds_smooth)
{
    // Against the same sweep made of 200 exact responses per second, faded one into the next.
    const auto x = bass (1.2);
    for (bool distance : { false, true })
    {
        auto at = [&] (double t) { P p; (distance ? p.slot[0].distance : p.slot[0].position) = (float) (100 * clamp ((t - 0.1), 0.0, 1.0)); return p; };
        auto c = make (at (0));
        const auto y = run (*c, x, { { 64 }, nullptr, nullptr, [&] (size_t pos) { c->setParams (at ((double) pos / 48000)); if (pos % 512 == 0) c->buildPending(); } });
        Buffer ideal (x.size(), 0.0f);
        constexpr size_t step = 240;
        for (size_t s = 0; s < x.size(); s += step)
        {
            const auto h = model (at ((double) s / 48000));
            for (size_t i = s < step ? 0 : s - step; i < std::min (x.size(), s + step); ++i)
            {
                const double g = 1.0 - std::abs ((double) i - (double) s) / step;
                float sum = 0; const size_t n = std::min (h.size(), i + 1);
                for (size_t k = 0; k < n; ++k) sum += h[k] * x[i - k];
                ideal[i] += (float) (g * sum);
            }
        }
        auto rough = [] (const Buffer& b) { double e = 0; for (size_t i = 4804; i < b.size() - 240; ++i) { const double d = b[i] - 4.0 * b[i - 1] + 6.0 * b[i - 2] - 4.0 * b[i - 3] + b[i - 4]; e += d * d; } return 10 * std::log10 (e); };
        INFO ((distance ? "distance" : "position") << ": high-frequency residue " << rough (y.l) - rough (ideal) << " dB above the ideal sweep");
        CHECK (rough (y.l) - rough (ideal) < 1);
    }
}

TEST (C16_every_control_changes_the_sound)
{
    const auto x = bass (0.5);
    auto level = [&] (const P& a, const P& b) { return differenceDb (run (*make (a), x).r, run (*make (b), x).r); };
    P base = with ([] (P& p) { p.type = CabType::eightTen; });
    struct { const char* what; std::function<void (P&)> lo, hi; } moves[] {
        { "position", [] (P& p) { p.slot[0].position = 0; }, [] (P& p) { p.slot[0].position = 100; } },
        { "distance", [] (P& p) { p.slot[0].distance = 0; }, [] (P& p) { p.slot[0].distance = 100; } },
        { "level", [] (P& p) { p.slot[0].levelDb = -24; }, [] (P& p) { p.slot[0].levelDb = 12; } },
        { "pan", [] (P& p) { p.slot[0].pan = -100; }, [] (P& p) { p.slot[0].pan = 100; } },
        { "phase", [] (P&) {}, [] (P& p) { p.slot[0].phase = true; } },
        { "tweeter", [] (P& p) { p.tweeter = 0; }, [] (P& p) { p.tweeter = 100; } },
        { "reflex", [] (P&) {}, [] (P& p) { p.reflex = true; } },
        { "slot B", [] (P&) {}, [] (P& p) { p.slot[1].on = true; } },
        { "on", [] (P&) {}, [] (P& p) { p.on = false; } } };
    for (auto& m : moves)
    {
        P a = base, b = base; m.lo (a); m.hi (b);
        const double d = level (b, a);
        INFO (m.what << ": " << d << " dB"); CHECK_MSG (d > -50, m.what);
    }
    for (int mic = 1; mic < 9; ++mic) { P b = base; b.slot[0].source = mic; CHECK (level (b, base) > -50); }
}

// ---------------------------------------------------------------------------------------------------------- Split amp

TEST (C18_split_bands_never_cancel)
{
    // Bands of the amp. The low band goes around the cabinet.
    using C = std::complex<double>;
    std::vector<double> freqs; for (int i = 0; i < 110; ++i) freqs.push_back (expMap (i / 109.0, 30, 10000));
    auto lp1 = [] (double f, double f0) { return 1.0 / C (1.0, f / f0); };
    auto butter = [] (double f, double f0) { const double x = f / f0; return C (1.0 - x * x, std::numbers::sqrt2 * x); };
    auto ap2 = [&] (double f, double f0) { const C d = butter (f, f0); return std::conj (d) / d; };
    auto sq = [] (C v) { return v * v; };
    double worst = 0; int settings = 0, bad = 0;
    for (int mic = 0; mic < 6; ++mic)
        for (float place : { 0.0f, 50.0f, 100.0f })
        {
            const auto h = makeResponse (CabType::splitFourTen, mic, place, place, 0, false, 48000);
            std::vector<C> cab;
            for (double f : freqs) { C s = 0; for (size_t i = 0; i < h.size(); ++i) s += (double) h[i] * std::polar (1.0, -kTwoPi * f * (double) i / 48000); cab.push_back (s); }
            for (int a = 0; a < 7; ++a)
                for (int b = 0; b < 9; ++b)
                {
                    const double L = expMap (a / 6.0, 70, 400), H = expMap (b / 8.0, 100, 2000);
                    std::vector<std::array<C, 3>> band;
                    for (size_t i = 0; i < freqs.size(); ++i)
                    {
                        const double f = freqs[i], m1 = 400 / 1.5, m2 = 600;
                        const C shared = (2.0 * lp1 (f, m1) - 1.0) * (2.0 * lp1 (f, m2) - 1.0);
                        band.push_back ({ sq (1.0 / butter (f, L)) * ap2 (f, H) * shared,
                                          -std::pow (3.25 / 2.25, 2) * sq ((1.0 - lp1 (f, m1)) * lp1 (f, m2)) * ap2 (f, L) * ap2 (f, H) * cab[i],
                                          sq (f / H * f / H / butter (f, H)) * ap2 (f, L) * shared * cab[i] });
                    }
                    for (int k = 0; k < 27; ++k)
                    {
                        const double g[] { dbToGain (6 * (k % 3 - 1)), dbToGain (6 * (k / 3 % 3 - 1)), dbToGain (6 * (k / 9 - 1)) };
                        double dip = 0;
                        for (auto& v : band)
                        {
                            const double loudest = std::max ({ g[0] * std::abs (v[0]), g[1] * std::abs (v[1]), g[2] * std::abs (v[2]) });
                            dip = std::min (dip, gainToDb (std::abs (g[0] * v[0] + g[1] * v[1] + g[2] * v[2]) / loudest));
                        }
                        worst = std::min (worst, dip); bad += dip < -3; ++settings;
                    }
                }
        }
    INFO (settings << " settings, deepest dip " << worst << " dB");
    CHECK (settings == 1701 * 18); CHECK (bad == 0);

    // The test must be able to fail. Two ways to spoil the sum: an inverted slot (22.9 dB at 200 / 800 Hz
    // and equal levels) and a response that comes 1 ms late (44 dB at the worst of all settings).
    const auto h = makeResponse (CabType::splitFourTen, 0, 35, 33, 0, false, 48000);
    auto spoiled = [&] (double L, double H, double sign, double late)
    {
        double dip = 0;
        for (double f : freqs)
        {
            C cab = 0; for (size_t i = 0; i < h.size(); ++i) cab += (double) h[i] * std::polar (1.0, -kTwoPi * f * (double) i / 48000);
            cab *= std::polar (sign, -kTwoPi * f * late);
            const double m1 = 400 / 1.5, m2 = 600;
            const C shared = (2.0 * lp1 (f, m1) - 1.0) * (2.0 * lp1 (f, m2) - 1.0);
            const C v[] { sq (1.0 / butter (f, L)) * ap2 (f, H) * shared, -std::pow (3.25 / 2.25, 2) * sq ((1.0 - lp1 (f, m1)) * lp1 (f, m2)) * ap2 (f, L) * ap2 (f, H) * cab, sq (f / H * f / H / butter (f, H)) * ap2 (f, L) * shared * cab };
            dip = std::min (dip, gainToDb (std::abs (v[0] + v[1] + v[2]) / std::max ({ std::abs (v[0]), std::abs (v[1]), std::abs (v[2]) })));
        }
        return dip;
    };
    double late = 0;
    for (int a = 0; a < 7; ++a) for (int b = 0; b < 9; ++b) late = std::min (late, spoiled (expMap (a / 6.0, 70, 400), expMap (b / 8.0, 100, 2000), 1, 0.001));
    const double normal = spoiled (200, 800, 1, 0), inverted = spoiled (200, 800, -1, 0);
    INFO ("at 200 / 800 Hz: normal " << normal << " dB, inverted slot " << inverted << " dB; 1 ms late, worst of all crossovers " << late << " dB");
    CHECK (normal > -3); CHECK (inverted < -10); CHECK (late < -10);
}

// ------------------------------------------------------------------------------------------------------------ user IR

TEST (C19_own_response_through_a_file)
{
    const P p = with ([] (P& q) { q.type = CabType::eightTen; });
    const auto original = model (p);
    double worst10 = 0, worst16 = 0;
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        auto c = make (kUser); std::string error;
        CHECK_MSG (load (*c, 0, writeWav (wide (model (p, 0, rate), (size_t) (0.005 * rate)), { 32, 1, true, false, rate }), error), error);
        c->buildNow(); c->reset();
        const auto y = run (*c, click (16384));
        CHECK (std::abs (y.l[0]) > 0); // the silence is gone
        const double offset = dbAt (y.l, 200, 48000) - dbAt (original, 200, 48000); // both are levelled, one by another formula
        CHECK_NEAR (offset, 0, 0.2);
        for (int i = 0; i <= 90; ++i)
        {
            const double f = expMap (i / 90.0, 30, 16000), e = std::abs (dbAt (y.l, f, 48000) - dbAt (original, f, 48000));
            (f <= 10000 ? worst10 : worst16) = std::max (f <= 10000 ? worst10 : worst16, e);
        }
    }
    INFO ("largest error " << worst10 << " dB up to 10 kHz, " << worst16 << " dB up to 16 kHz");
    CHECK (worst10 < 0.3); CHECK (worst16 < 1.2);
}

TEST (wav_formats)
{
    std::vector<double> x { 0.0, 0.5, -0.25, 0.125 }; x.resize (64, 0.03125);
    for (bool extensible : { false, true })
        for (int channels : { 1, 2, 6 })
            for (auto [bits, isFloat] : { std::pair (16, false), { 24, false }, { 32, false }, { 32, true }, { 64, true } })
            {
                IrData d; std::string e;
                const auto f = writeWav (x, { bits, channels, isFloat, extensible, 44100 });
                CHECK_MSG (parseWav (f.data(), f.size(), d, e), bits << " bit, " << channels << " ch: " << e);
                CHECK (d.rate == 44100 && d.left.size() == 64 && d.right.size() == (channels > 1 ? 64u : 0u));
                if (d.left.size() == 64) { CHECK_NEAR (d.left[1], 0.5, 1e-4); CHECK_NEAR (d.left[2], -0.25, 1e-4); }
                if (d.right.size() == 64) CHECK_NEAR (d.right[1], 0.25, 1e-4);
            }
}

TEST (C20_bad_files_give_a_message_and_change_nothing)
{
    auto c = make (kUser); std::string error;
    const auto good = model (P());
    CHECK (load (*c, 0, writeWav (wide (good), {}), error)); c->buildNow(); c->reset();
    const auto before = run (*c, click());
    CHECK (sig::peak (before.l) > 0.01);

    auto text = Bytes (2000, 'a');
    auto nan = wide (good); nan[100] = std::nan ("");
    auto tooFar = wide (good); tooFar[100] = 1e300;
    auto pcm8 = writeWav (wide (good), { 16 }); pcm8[12 + 12 + 8 + 14] = 8;
    auto adpcm = writeWav (wide (good), { 16 }); adpcm[12 + 12 + 8] = 2;
    auto noChannels = writeWav (wide (good), { 16 }); noChannels[12 + 12 + 8 + 2] = 0;
    auto noRate = writeWav (wide (good), { 16 }); for (int i = 0; i < 4; ++i) noRate[(size_t) (12 + 12 + 8 + 4 + i)] = 0;
    auto header = writeWav (wide (good), { 16 }); header.resize (44);
    struct { const char* what; Bytes file; } bad[] { { "empty", {} }, { "text", text }, { "one sample", writeWav ({ 0.5 }, {}) }, { "no samples", writeWav ({}, {}) },
        { "silence", writeWav (std::vector<double> (5000, 0.0), {}) }, { "NaN", writeWav (nan, { 32, 1, true }) }, { "beyond float", writeWav (tooFar, { 64, 1, true }) },
        { "8 bit", pcm8 }, { "compressed", adpcm }, { "no channels", noChannels }, { "no rate", noRate }, { "header only", header },
        { "10 minutes", writeWav (std::vector<double> (600 * 8000, 0.1), { 16, 1, false, false, 8000 }) } };
    for (auto& b : bad)
    {
        error.clear();
        CHECK_MSG (! load (*c, 0, b.file, error), b.what);
        CHECK_MSG (error.size() > 10 && std::isupper ((unsigned char) error[0]) && error.back() == '.' && std::all_of (error.begin(), error.end(), [] (char ch) { return ch >= ' ' && ch <= '~'; }), b.what << ": " << error);
        INFO (b.what << ": " << error);
        c->buildNow(); c->reset();
        CHECK_MSG (run (*c, click()).l == before.l, b.what);
    }
    // six channels: the first two
    const auto six = writeWav (wide (good), { 24, 6 });
    CHECK (load (*c, 0, six, error)); c->buildNow(); c->reset();
    const auto y = run (*c, click()); CHECK_NEAR (y.r[2] / y.l[2], 0.5, 1e-3);
}

TEST (damaged_files_never_crash)
{
    std::vector<double> x (300); for (size_t i = 0; i < x.size(); ++i) x[i] = std::exp (-0.02 * (double) i);
    std::uint32_t seed = 11;
    auto random = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    int accepted = 0;
    for (auto& w : { Wav { 24, 2 }, Wav { 64, 1, true, true }, Wav { 16, 3, false, true } })
    {
        const auto file = writeWav (x, w);
        for (size_t n = 0; n <= file.size(); n += n < 120 ? 1 : 97)
        {
            const Bytes part (file.begin(), file.begin() + (std::ptrdiff_t) n); // exact size, so a tool can see a read past the end
            IrData d; std::string e; accepted += parseWav (part.data(), part.size(), d, e);
        }
        for (int i = 0; i < 20000; ++i)
        {
            auto f = file;
            for (int k = 0; k < 1 + i % 4; ++k) f[random() % 110] = i % 2 ? (std::uint8_t) random() : (std::uint8_t) (random() % 2 ? 0xFF : 0);
            IrData d; std::string e;
            if (parseWav (f.data(), f.size(), d, e)) { ++accepted; CHECK (d.left.size() <= f.size() && d.rate > 0); if (trimIr (d, e)) CHECK (sig::allFinite (d.left)); }
        }
    }
    INFO (accepted << " of the damaged files still made sense"); CHECK (accepted > 0);
    // a file that ends too early gives what is there
    auto cut = writeWav (x, { 16 }); cut.resize (cut.size() - 100);
    IrData d; std::string e; CHECK (parseWav (cut.data(), cut.size(), d, e)); CHECK (d.left.size() == 250);
}

TEST (user_ir_in_the_slot)
{
    const auto x = click (12000); std::string e;
    auto c = make (kUser);
    CHECK (sig::peak (run (*c, x).l) == 0); // chosen, but no file yet
    CHECK (! c->setUserIr (0, {}, {}, 48000, e) && ! e.empty()); CHECK (! c->setUserIr (5, model (P()), {}, 48000, e)); CHECK (! c->setUserIr (0, model (P()), {}, -1, e));

    // stereo: each side its own response, pan is balance
    Buffer l (400, 0.0f), r (400, 0.0f); l[0] = 1; r[0] = 0.5f; r[100] = 0.25f;
    CHECK (c->setUserIr (0, l, r, 48000, e)); CHECK (c->buildPending()); CHECK (! c->buildPending()); c->reset();
    auto y = run (*c, x);
    CHECK (y.l[0] > 0.1); CHECK_NEAR (y.r[0] / y.l[0], 0.5, 1e-4); CHECK_NEAR (y.r[100] / y.l[0], 0.25, 1e-4); CHECK_NEAR (y.l[100], 0, 1e-6);

    // position, distance, tweeter, cabinet: no effect
    auto p = kUser; p.slot[0].position = 90; p.slot[0].distance = 90; p.tweeter = 100; p.type = CabType::splitFourTen;
    c->setParams (p); c->buildPending(); c->reset(); CHECK_NEAR (run (*c, x).l[0], y.l[0], 1e-7);

    // survives a change of the rate and comes back unchanged
    c->setParams (kUser); c->prepare ({ 96000, 512 }); CHECK (sig::peak (run (*c, x).l) > 0.05);
    c->prepare ({ 48000, 512 }); CHECK (run (*c, x).l == y.l);

    // 200 ms at most, no matter how long the file is
    CHECK (c->setUserIr (0, Buffer (48000, 0.1f), {}, 48000, e)); c->buildNow(); c->reset();
    y = run (*c, x); CHECK (y.l[9000] != 0); CHECK (std::abs (y.l[9601]) < 1e-6);
    c->clearUserIr (0); c->buildNow(); c->reset(); CHECK (sig::peak (run (*c, x).l) == 0);
}

TEST (user_ir_has_the_same_response_at_every_rate)
{
    // Files that start at once are the hard case. A single 1 is the hardest:
    // no response without a lead-in can be flat up to the top of the file and empty above it, so it gets a wider limit.
    Buffer spike (300, 0.0f); spike[0] = 1;
    struct { const char* what; double rate; Buffer h; } files[] {
        { "8x10 at 44.1 kHz", 44100, model (with ([] (P& p) { p.type = CabType::eightTen; }), 0, 44100) },
        { "2x10, centre, at 44.1 kHz", 44100, model (with ([] (P& p) { p.slot[0] = { true, 6, 0, 100 }; p.tweeter = 80; }), 0, 44100) },
        { "4x10 at 96 kHz", 96000, model (with ([] (P& p) { p.type = CabType::splitFourTen; }), 0, 96000) },
        { "8x10 at 22.05 kHz", 22050, resampleIr (model (with ([] (P& p) { p.type = CabType::eightTen; }), 0, 44100), 44100, 22050) },
        { "single sample at 44.1 kHz", 44100, spike }, { "single sample at 8 kHz", 8000, spike } };
    std::string e;
    for (auto& file : files)
    {
        double worst = 0, worstLevel = 0, above = -200, slowest = 0;
        const double top = std::min (16000.0, 0.4 * file.rate);
        for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        {
            auto c = make (kUser, sr); CHECK (c->setUserIr (0, file.h, {}, file.rate, e));
            const auto start = std::chrono::steady_clock::now(); c->buildNow(); slowest = std::max (slowest, 1000 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            c->reset();
            const auto y = run (*c, click ((size_t) (0.25 * sr)));
            const double level = dbAt (y.l, 200, sr) - dbAt (file.h, 200, file.rate);
            worstLevel = std::max (worstLevel, std::abs (level));
            for (int i = 0; i <= 60; ++i) { const double f = expMap (i / 60.0, 30, top); if (dbAt (file.h, f, file.rate) < dbAt (file.h, 200, file.rate) - 50) break; worst = std::max (worst, std::abs (dbAt (y.l, f, sr) - level - dbAt (file.h, f, file.rate))); }
            for (double f = 0.55 * file.rate; f < 0.5 * sr; f += 500) above = std::max (above, dbAt (y.l, f, sr) - dbAt (y.l, 200, sr));
        }
        INFO (file.what << ": largest difference " << worst << " dB up to " << top << " Hz, level moved by " << worstLevel << " dB, new content above the file's top " << above << " dB, slowest build " << slowest << " ms");
        const bool spiky = file.h.size() == spike.size();
        CHECK (worst < (spiky ? 2 : 0.8)); CHECK (worstLevel < 0.1); CHECK (above < (spiky ? 3 : -10));
    }
}

// ------------------------------------------------------------------------------------------------- threads and cost

/** Tables that are made at their first use and kept for good: the model's and the resampler's. They are no leak. */
static void makeTables() { std::string e; auto c = make (kUser); c->setUserIr (0, model (P()), {}, 44100, e); c->buildNow(); }

TEST (C21_a_thousand_random_swaps)
{
    std::string e; makeTables();
    const auto x = bass (0.5);
    const auto livingBefore = living.load(), audioBefore = onAudioThread.load();
    bool finite = true;
    {
        auto c = make (kBusy); std::uint32_t seed = 3;
        auto random = [&] (int n) { seed = seed * 1664525u + 1013904223u; return (int) ((seed >> 8) % (std::uint32_t) n); };
        c->setUserIr (0, model (P()), {}, 44100, e); c->setUserIr (1, model (P()), model (kBusy), 96000, e);
        Buffer l (1600), r (1600);
        for (int i = 0; i < 1000; ++i)
        {
            P p; p.type = (CabType) random (3); p.reflex = random (2); p.tweeter = (float) random (101); p.on = random (10) > 0;
            for (auto& s : p.slot) s = { random (4) > 0, random (11) - 1, (float) random (101), (float) random (101), (float) (random (53) - 40), (float) (random (201) - 100), random (2) > 0 };
            { const AudioThread watch; c->setParams (p); }
            c->buildPending();
            const AudioThread watch;
            for (int b = 0; b < 1600; b += 160) c->process ({ { const_cast<float*> (x.data()) + (i * 1600) % 20800 + b, nullptr }, 1, 160 }, l.data() + b, r.data() + b, nullptr);
            for (size_t k = 0; k < 1600; k += 7) finite = finite && isFinite (l[k]) && isFinite (r[k]);
        }
    }
    const auto leaked = living.load() - livingBefore, touched = onAudioThread.load() - audioBefore; // first: CHECK_MSG itself allocates
    CHECK (finite); CHECK_MSG (touched == 0, touched); CHECK_MSG (leaked == 0, leaked << " blocks leaked");
}

TEST (three_threads_at_once)
{
    makeTables(); const auto x = bass (0.5); const auto ir = model (P());
    const auto livingBefore = living.load(), audioBefore = onAudioThread.load();
    std::atomic<bool> stop { false }; std::atomic<int> blocks { 0 }, builds { 0 }, loads { 0 }; std::atomic<bool> finite { true };
    {
        auto c = make (kBusy);
        std::thread audio ([&] {
            ScopedFlushDenormals flush; Buffer l (64), r (64); int k = 0;
            const AudioThread watch;
            while (! stop)
            {
                P p = kBusy; ++k; p.slot[0].position = (float) (k / 16 % 100); p.slot[1].source = k / 600 % 10 - 1; p.type = (CabType) (k / 1500 % 3);
                c->setParams (p);
                c->process ({ { const_cast<float*> (x.data()) + (k * 64) % 20000, nullptr }, 1, 64 }, l.data(), r.data(), nullptr);
                for (float v : l) if (! isFinite (v)) finite = false;
                if (k % 2000 == 0) c->reset();
                ++blocks;
                for (int spin = 0; spin < 200; ++spin) _mm_pause();
            }
        });
        std::thread builder ([&] { while (! stop) { builds += c->buildPending(); std::this_thread::sleep_for (std::chrono::milliseconds (1)); } });
        std::thread ui ([&] { std::string e; int k = 0; while (! stop) { if (++k % 5) c->setUserIr (1, ir, k % 2 ? ir : Buffer(), k % 3 ? 48000 : 44100, e); else c->clearUserIr (1); ++loads; std::this_thread::sleep_for (std::chrono::milliseconds (3)); } });
        std::this_thread::sleep_for (std::chrono::milliseconds (1500));
        stop = true; audio.join(); builder.join(); ui.join();
    }
    const auto leaked = living.load() - livingBefore, touched = onAudioThread.load() - audioBefore;
    INFO (blocks << " blocks, " << builds << " builds, " << loads << " user files");
    CHECK (finite); CHECK (builds > 50); CHECK_MSG (touched == 0, touched); CHECK_MSG (leaked == 0, leaked << " blocks leaked");
}

TEST (cpu_load)
{
    using Clock = std::chrono::steady_clock;
    auto measure = [] (double sr, bool moving, bool stereo, bool userIr)
    {
        const auto l0 = bass (1.0, sr), r0 = sig::noise (0.2, 1.0, sr); std::string e;
        auto c = make (kBusy, sr);
        if (userIr) { for (int s : { 0, 1 }) c->setUserIr (s, Buffer (9600, 0.1f), Buffer (9600, 0.2f), 48000, e); }
        P p = kBusy; if (userIr) p.slot[0].source = p.slot[1].source = -1;
        c->setParams (p); c->buildNow(); c->reset();
        double best = 1e9; Buffer yl (64), yr (64);
        for (int pass = 0; pass < 4; ++pass)
        {
            double busy = 0;
            for (size_t i = 0, k = 0; i + 64 <= l0.size(); i += 64, ++k)
            {
                if (moving) { p.slot[0].position = (float) (k % 100); p.slot[1].distance = (float) (k % 90); p.slot[0].pan = (float) (k % 50); if (k % 8 == 0) c->buildPending(); }
                const auto start = Clock::now();
                c->setParams (p);
                c->process ({ { const_cast<float*> (l0.data()) + i, const_cast<float*> (r0.data()) + i }, stereo ? 2 : 1, 64 }, yl.data(), yr.data(), nullptr);
                busy += std::chrono::duration<double> (Clock::now() - start).count();
            }
            best = std::min (best, 100 * busy);
        }
        return best;
    };
    const double mono = measure (48000, false, false, false), stereo = measure (48000, false, true, false), moving = measure (48000, true, true, false);
    INFO ("48 kHz, 64 samples, two slots: mono " << mono << " %, stereo " << stereo << " %, stereo with both microphones moving " << moving << " % of real time");
    INFO ("192 kHz: stereo " << measure (192000, false, true, false) << " %, two stereo user IRs of 200 ms " << measure (192000, false, true, true) << " %");
    CHECK (stereo < 4); CHECK (moving < 4);
}
