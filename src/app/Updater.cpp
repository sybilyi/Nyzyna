#include "Updater.h"

namespace nyz
{

namespace
{
constexpr juce::int64 kLargestAnswer = 2 << 20, kLargestProgram = 300 << 20;

class Https final : public Updater::Source
{
public:
    bool read (const juce::String& address, juce::int64 most, juce::MemoryBlock& data, const std::function<bool (juce::int64)>& progress) override
    {
        auto stream = std::make_shared<juce::WebInputStream> (juce::URL (address), false);
        stream->withConnectionTimeout (10000).withExtraHeaders ("Accept: application/vnd.github+json, application/octet-stream");
        {
            const juce::ScopedLock sl (lock);
            open = stream;
        }
        bool good = progress (0) && stream->connect (nullptr) && ! stream->isError() && stream->getStatusCode() == 200;
        juce::HeapBlock<char> part (1 << 16);
        while (good)
        {
            const int n = stream->read (part, 1 << 16);
            if (n <= 0)
                break;
            data.append (part, (size_t) n);
            good = (juce::int64) data.getSize() <= most && progress ((juce::int64) data.getSize());
        }
        const juce::ScopedLock sl (lock);
        open = nullptr;
        return good && ! data.isEmpty();
    }
    void cancel() override
    {
        std::shared_ptr<juce::WebInputStream> s;
        {
            const juce::ScopedLock sl (lock);
            s = open;
        }
        if (s != nullptr)
            s->cancel();
    }

private:
    juce::CriticalSection lock;
    std::shared_ptr<juce::WebInputStream> open;
};
} // namespace

Updater::Updater (juce::String version, juce::File program, std::unique_ptr<Source> s)
    : Thread ("Nyzyna update"), mine (std::move (version)), target (std::move (program)), source (s != nullptr ? std::move (s) : std::make_unique<Https>()) {}

Updater::~Updater()
{
    signalThreadShouldExit();
    source->cancel();
    stopThread (30000);
    cancelPendingUpdate();
}

bool Updater::newer (const juce::String& a, const juce::String& b)
{
    const auto x = juce::StringArray::fromTokens (a, ".", {}), y = juce::StringArray::fromTokens (b, ".", {});
    for (int i = 0; i < juce::jmax (x.size(), y.size()); ++i)
        if (const int p = x[i].getIntValue(), q = y[i].getIntValue(); p != q)
            return p > q;
    return false;
}

void Updater::check()
{
    if (! busy() && now != State::ready)
        start (State::checking);
}

void Updater::install()
{
    if (now == State::available && canInstall())
        start (State::downloading);
}

void Updater::start (State s)
{
    now = s;
    trouble = {};
    loaded = 0;
    nextFound = found;
    changes.sendChangeMessage();
    startThread();
}

void Updater::run()
{
    const auto progress = [this] (juce::int64 n) { loaded = n; return ! threadShouldExit(); };
    juce::MemoryBlock data;
    next = State::failed;
    nextTrouble = {};
    if (now == State::checking)
    {
        if (! source->read (kFeed, kLargestAnswer, data, progress))
            nextTrouble = "No connection to GitHub.";
        else if (const auto r = parse (data); ! r)
            nextTrouble = "The answer of GitHub could not be read.";
        else
        {
            nextFound = *r;
            next = newer (r->version, mine) ? State::available : State::latest;
        }
    }
    else if (! source->read (nextFound.address, nextFound.size, data, progress))
        nextTrouble = "The download did not finish.";
    else if ((juce::int64) data.getSize() != nextFound.size || juce::SHA256 (data).toHexString() != nextFound.sum)
        nextTrouble = "The downloaded file is damaged and was not used.";
    else if (nextTrouble = replace (target, data); nextTrouble.isEmpty())
        next = State::ready;
    if (! threadShouldExit())
        triggerAsyncUpdate();
}

void Updater::handleAsyncUpdate()
{
    stopThread (-1); // it has nothing left to do
    now = next;
    found = nextFound;
    trouble = nextTrouble;
    changes.sendChangeMessage();
}

std::optional<Updater::Release> Updater::parse (const juce::MemoryBlock& data)
{
    const auto root = juce::JSON::parse (data.toString());
    Release r;
    r.version = root["tag_name"].toString().trimCharactersAtStart ("v");
    if (! root["tag_name"].isString() || r.version.isEmpty() || ! r.version.containsOnly ("0123456789."))
        return {};
    if (const auto* files = root["assets"].getArray())
        for (const auto& f : *files)
        {
            const auto address = f["browser_download_url"].toString(), sum = f["digest"].toString();
            const auto size = (juce::int64) f["size"];
            const auto hex = sum.fromFirstOccurrenceOf ("sha256:", false, false).toLowerCase();
            if (f["name"].toString() == "Nyzyna.exe" && address.startsWith (kFiles) && ! address.contains ("..") && size > 0 && size <= kLargestProgram
                && hex.length() == 64 && hex.containsOnly ("0123456789abcdef"))
            {
                r.address = address;
                r.sum = hex;
                r.size = size;
            }
        }
    return r;
}

juce::File Updater::aside (const juce::File& p) { return p.getSiblingFile (p.getFileNameWithoutExtension() + ".before-update.exe"); }
juce::File Updater::fresh (const juce::File& p) { return p.getSiblingFile (p.getFileNameWithoutExtension() + ".download.exe"); }

void Updater::tidyUp (const juce::File& program)
{
    for (const auto& f : { aside (program), fresh (program) })
        if (f.existsAsFile())
            f.deleteFile();
}

/** Windows does not let anybody write into a running program, but it may be renamed. */
juce::String Updater::replace (const juce::File& program, const juce::MemoryBlock& data)
{
    const auto file = fresh (program), old = aside (program);
    const auto undo = [&] { file.deleteFile(); return "Nyzyna can not write into its folder:\n" + program.getParentDirectory().getFullPathName(); };
    tidyUp (program);
    if (old.exists())
        return undo();
    {
        juce::FileOutputStream out (file);
        if (! out.openedOk() || ! out.write (data.getData(), data.getSize()))
            return undo();
        out.flush();
        if (out.getStatus().failed())
            return undo();
    }
    if (file.getSize() != (juce::int64) data.getSize() || ! program.moveFileTo (old))
        return undo();
    if (! file.moveFileTo (program))
    {
        old.moveFileTo (program);
        return undo();
    }
    return {};
}

} // namespace nyz
