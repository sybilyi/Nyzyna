#include "Tone3000.h"
#include <list>
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#pragma comment (lib, "bcrypt.lib")
#pragma comment (lib, "crypt32.lib")

namespace nyz
{

namespace
{
constexpr const char* kKinds[] { "2", "1", "custom" };
constexpr int kPageSize = 25; // the most the site allows

class Https final : public Tone3000::Source
{
public:
    Tone3000::Answer send (const Tone3000::Request& r) override
    {
        auto address = juce::URL::createWithoutParsing (r.address);
        juce::String headers = "Accept: */*\r\n";
        if (r.form.isNotEmpty())
        {
            address = address.withPOSTData (r.form);
            headers << "Content-Type: application/x-www-form-urlencoded\r\n";
        }
        if (r.bearer.isNotEmpty())
            headers << "Authorization: Bearer " << r.bearer << "\r\n";
        auto stream = std::make_shared<juce::WebInputStream> (address, false);
        stream->withConnectionTimeout (15000).withNumRedirectsToFollow (0).withExtraHeaders (headers);
        {
            const juce::ScopedLock sl (lock);
            open.push_back (stream);
        }
        auto a = read (*stream, r.most);
        const juce::ScopedLock sl (lock);
        open.remove (stream);
        return a;
    }

    void cancel() override
    {
        std::list<std::shared_ptr<juce::WebInputStream>> all;
        {
            const juce::ScopedLock sl (lock);
            all = open;
        }
        for (auto& s : all)
            s->cancel();
    }

private:
    static Tone3000::Answer read (juce::WebInputStream& s, juce::int64 most)
    {
        Tone3000::Answer a;
        if (! s.connect (nullptr) || s.isError())
            return a;
        juce::HeapBlock<char> part (1 << 16);
        for (int n; (n = s.read (part, 1 << 16)) > 0;)
        {
            a.data.append (part, (size_t) n);
            if ((juce::int64) a.data.getSize() > most)
                return { Tone3000::kTooLarge, {}, {} };
        }
        if (const auto whole = s.getTotalLength(); whole > (juce::int64) a.data.getSize())
            return {}; // the connection broke
        a.status = s.getStatusCode();
        a.location = s.getResponseHeaders()["Location"];
        return a;
    }

    juce::CriticalSection lock;
    std::list<std::shared_ptr<juce::WebInputStream>> open;
};

juce::String base64Url (const void* data, size_t size)
{
    return juce::Base64::toBase64 (data, size).replaceCharacters ("+/", "-_").removeCharacters ("=");
}

juce::String secret()
{
    std::array<unsigned char, 32> b {};
    if (BCryptGenRandom (nullptr, b.data(), (ULONG) b.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return {};
    return base64Url (b.data(), b.size());
}

juce::String form (std::initializer_list<std::pair<const char*, juce::String>> fields)
{
    juce::StringArray all;
    for (auto& [name, value] : fields)
        all.add (name + ("=" + juce::URL::addEscapeChars (value, true)));
    return all.joinIntoString ("&");
}

/** One line of text from the site, not longer than anything we want to show or keep. */
juce::String line (const juce::var& v, int longest = 200)
{
    juce::String s;
    if (v.isString())
        for (const auto c : v.toString().substring (0, longest))
            s << juce::String::charToString (c < 32 ? ' ' : c);
    return s.trim();
}

juce::int64 number (const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble() ? juce::jmax ((juce::int64) 0, (juce::int64) v) : 0; }

Tone3000::Tone readTone (const juce::var& v)
{
    Tone3000::Tone t;
    t.id = number (v["id"]);
    t.title = line (v["title"]);
    t.gear = line (v["gear"], 20);
    t.creator = line (v["user"]["display_name"], 80);
    if (t.creator.isEmpty())
        t.creator = line (v["user"]["username"], 80);
    t.license = line (v["license"], 40);
    t.page = line (v["url"], 1000);
    if (const auto* all = v["images"].getArray(); all != nullptr && ! all->isEmpty())
        t.picture = line (all->getFirst(), 1000);
    t.models = (int) number (v["models_count"]);
    t.downloads = (int) number (v["downloads_count"]);
    t.kinds = { (int) number (v["a2_models_count"]), (int) number (v["a1_models_count"]), (int) number (v["custom_models_count"]) };
    return t;
}

/** Reading, refreshing and writing the account has to be one step for all programs on this computer. */
struct AccountLock
{
    explicit AccountLock (int ms) : mine (mutex.enter (ms)) {}
    ~AccountLock() { if (mine) mutex.exit(); }
    juce::InterProcessLock mutex { "Nyzyna TONE3000 account" };
    const bool mine;
};
} // namespace

std::unique_ptr<Tone3000::Source> Tone3000::network() { return std::make_unique<Https>(); }

// --- Sign-in ---------------------------------------------------------------------------------------------------------

/** Waits on this computer for the answer that the browser brings from the site (RFC 8252), then fetches the token. */
class Tone3000::Door final : public juce::Thread
{
public:
    Door (Tone3000& t, int n) : Thread ("Nyzyna sign-in"), owner (t), number (n) {}
    ~Door() override { stopThread (30000); }

    bool open()
    {
        if (state.isEmpty() || verifier.isEmpty() || ! listener.createListener (0, "127.0.0.1") || listener.getBoundPort() <= 0)
            return false;
        back = "http://127.0.0.1:" + juce::String (listener.getBoundPort()) + "/callback";
        const juce::SHA256 hash (verifier.toRawUTF8(), verifier.getNumBytesAsUTF8());
        const auto raw = hash.getRawData();
        address = kSite + "/api/v1/oauth/authorize?" + form ({ { "client_id", owner.key() }, { "redirect_uri", back }, { "response_type", "code" },
            { "code_challenge", base64Url (raw.getData(), raw.getSize()) }, { "code_challenge_method", "S256" }, { "state", state } });
        return startThread();
    }

    juce::String address;

private:
    void run() override
    {
        const auto started = juce::Time::getMillisecondCounter();
        while (! threadShouldExit())
        {
            if (juce::Time::getMillisecondCounter() - started > 10 * 60 * 1000)
                return finish ("Nobody signed in for ten minutes.");
            if (listener.waitUntilReady (true, 100) != 1)
                continue;
            const std::unique_ptr<juce::StreamingSocket> s (listener.waitForNextConnection());
            if (s == nullptr)
                continue;
            const auto target = read (*s);
            if (! target.startsWith ("/callback?"))
            {
                reply (*s, "404 Not Found", "There is nothing here.");
                continue;
            }
            const juce::URL u ("http://127.0.0.1" + target);
            const auto value = [&] (const char* n) { return u.getParameterValues()[u.getParameterNames().indexOf (n)]; };
            if (value ("state") != state) // some other page tries: the real answer may still come
            {
                reply (*s, "400 Bad Request", "This page does not belong to the sign-in that waits in Nyzyna.");
                continue;
            }
            const auto code = value ("code");
            reply (*s, "200 OK", code.isEmpty() ? "You are not signed in. You can close this page." : "Done. You can close this page and go back to Nyzyna.");
            return finish (code.isEmpty() ? juce::String ("The sign-in was cancelled.") : owner.redeem (code, verifier, back));
        }
    }

    /** The address in the first line of the request. */
    juce::String read (juce::StreamingSocket& s)
    {
        juce::MemoryBlock all;
        char part[1024];
        for (const auto started = juce::Time::getMillisecondCounter(); juce::Time::getMillisecondCounter() - started < 2000 && all.getSize() < 16384 && ! threadShouldExit();)
        {
            if (s.waitUntilReady (true, 100) != 1)
                continue;
            const int n = s.read (part, sizeof (part), false);
            if (n <= 0)
                break;
            all.append (part, (size_t) n);
            if (all.toString().contains ("\r\n\r\n"))
                break;
        }
        const auto words = juce::StringArray::fromTokens (all.toString().upToFirstOccurrenceOf ("\r\n", false, false), " ", {});
        return words.size() == 3 && words[0] == "GET" ? words[1] : juce::String();
    }

    static void reply (juce::StreamingSocket& s, const char* status, const char* text)
    {
        const juce::String page = "<!doctype html><meta charset=utf-8><title>Nyzyna</title><body style=\"background:#0f1211;color:#ecefe8;font:20px sans-serif;"
                                  "display:grid;place-items:center;height:90vh\"><p>" + juce::String (text);
        const auto all = "HTTP/1.1 " + juce::String (status) + "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + juce::String (page.length())
                         + "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n" + page;
        s.write (all.toRawUTF8(), (int) all.getNumBytesAsUTF8());
    }

    void finish (const juce::String& error)
    {
        juce::MessageManager::callAsync ([ref = juce::WeakReference<Tone3000> (&owner), error, n = number]
        {
            auto* t = ref.get();
            if (t == nullptr || t->door == nullptr || t->doors != n)
                return;
            t->door = nullptr;
            t->trouble = error;
            t->settle();
            t->changes.sendChangeMessage();
        });
    }

    Tone3000& owner;
    const int number;
    const juce::String state { secret() }, verifier { secret() };
    juce::String back;
    juce::StreamingSocket listener;
};

Tone3000::Tone3000 (std::unique_ptr<Source> s, Browser b)
    : source (s != nullptr ? std::move (s) : network()),
      browser (b != nullptr ? std::move (b) : [] (const juce::String& a) { return juce::URL::createWithoutParsing (a).launchInDefaultBrowser(); })
{
    client = settings->file.getValue ("tone3000Key");
    settle();
}

Tone3000::~Tone3000()
{
    if (door != nullptr)
        door->signalThreadShouldExit();
    // What has not started yet is dropped, what waits for an answer is interrupted.
    work.removeAllJobs (true, 0);
    gallery.removeAllJobs (true, 0);
    for (int i = 0; i < 300 && (work.getNumJobs() + gallery.getNumJobs() > 0 || (door != nullptr && door->isThreadRunning())); ++i)
    {
        source->cancel();
        juce::Thread::sleep (i == 0 ? 1 : 10);
    }
    door = nullptr;
}

void Tone3000::settle()
{
    const auto account = readAccount();
    now = door != nullptr ? State::waiting : key().isEmpty() ? State::noKey : account ? State::signedIn : State::signedOut;
    name = account ? account->name : juce::String();
}

void Tone3000::look()
{
    const auto before = std::make_pair (now, name);
    const auto stored = settings->file.getValue ("tone3000Key");
    if (stored.isNotEmpty())
    {
        const juce::ScopedLock sl (keyLock);
        client = stored;
    }
    settle();
    if (now == State::signedIn)
        trouble = {};
    if (before != std::make_pair (now, name))
        changes.sendChangeMessage();
}

juce::String Tone3000::setKey (const juce::String& wanted)
{
    const auto k = wanted.trim();
    if (k.startsWith ("t3k_cs_"))
        return "This is the secret key: keep it to yourself. Nyzyna needs the other one, it starts with t3k_pub_.";
    if (k.isNotEmpty() && (! k.startsWith ("t3k_pub_") || k.length() < 12 || k.length() > 200
                           || ! k.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")))
        return "This is not a key of TONE3000. It starts with t3k_pub_.";
    cancelSignIn();
    if (k != key())
        signOut();
    settings->file.setValue ("tone3000Key", k);
    {
        const juce::ScopedLock sl (keyLock);
        client = k;
    }
    trouble = {};
    settle();
    changes.sendChangeMessage();
    return {};
}

void Tone3000::signIn()
{
    if (now != State::signedOut)
        return;
    trouble = {};
    door = std::make_unique<Door> (*this, ++doors);
    if (! door->open())
    {
        door = nullptr;
        trouble = "Nyzyna can not wait for the answer of the browser on this computer.";
    }
    settle();
    openPageAgain();
    changes.sendChangeMessage();
}

void Tone3000::openPageAgain()
{
    if (door != nullptr && ! browser (door->address))
        trouble = "The browser did not open.";
}

void Tone3000::cancelSignIn()
{
    if (door == nullptr)
        return;
    door->signalThreadShouldExit();
    for (int i = 0; i < 300 && door->isThreadRunning(); ++i)
    {
        source->cancel();
        juce::Thread::sleep (10);
    }
    door = nullptr;
    trouble = {};
    settle();
    changes.sendChangeMessage();
}

void Tone3000::signOut()
{
    ++epoch;
    {
        const AccountLock mine (3000); // a refresh that hangs must not keep the player signed in
        folder().deleteRecursively();
    }
    images.clear();
    trouble = {};
    settle();
    changes.sendChangeMessage();
}

std::optional<Tone3000::Account> Tone3000::readAccount()
{
    juce::MemoryBlock b;
    if (! accountFile().loadFileAsData (b) || b.isEmpty())
        return {};
    DATA_BLOB in { (DWORD) b.getSize(), (BYTE*) b.getData() }, out {};
    if (! CryptUnprotectData (&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {}; // of another user or computer
    const auto v = juce::JSON::parse (juce::String::fromUTF8 ((const char*) out.pbData, (int) out.cbData));
    SecureZeroMemory (out.pbData, out.cbData);
    LocalFree (out.pbData);
    Account a { v["access"].toString(), v["refresh"].toString(), v["name"].toString(), (juce::int64) v["expires"] };
    return a.access.isNotEmpty() ? std::optional (a) : std::nullopt;
}

bool Tone3000::writeAccount (const Account& a)
{
    auto* o = new juce::DynamicObject();
    const juce::var v (o);
    o->setProperty ("access", a.access);
    o->setProperty ("refresh", a.refresh);
    o->setProperty ("name", a.name);
    o->setProperty ("expires", a.expires);
    const auto text = juce::JSON::toString (v, true);
    DATA_BLOB in { (DWORD) text.getNumBytesAsUTF8(), (BYTE*) text.toRawUTF8() }, out {};
    if (! CryptProtectData (&in, L"Nyzyna", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return false;
    const bool good = folder().createDirectory() && accountFile().replaceWithData (out.pbData, out.cbData);
    LocalFree (out.pbData);
    return good;
}

// --- On the threads --------------------------------------------------------------------------------------------------

juce::String Tone3000::errorText (int status)
{
    switch (status)
    {
        case 200:       return {};
        case 0:         return "No connection to TONE3000.";
        case 401:       return "Please sign in again.";
        case 403:       return "The author does not share this set any more.";
        case 404:       return "This is not on TONE3000 any more.";
        case 429:       return "TONE3000 is busy, try again in a minute.";
        case kTooLarge: return "The file is larger than 10 MB. This is not a model of an amp.";
        default:        return "TONE3000 answered with error " + juce::String (status) + ".";
    }
}

/** Follows redirects, and takes care that the token does not leave the site. */
Tone3000::Answer Tone3000::fetch (Request r) const
{
    for (int hop = 0; hop < 6; ++hop)
    {
        if (! r.address.startsWith ("https://"))
            break;
        const bool home = r.address.startsWith (kSite + "/");
        if (! home)
            r.bearer = {};
        auto a = source->send (r);
        if (a.status != 301 && a.status != 302 && a.status != 303 && a.status != 307 && a.status != 308)
        {
            if (a.status == 401 && ! home)
                a.status = 403; // says nothing about our account
            return a;
        }
        const auto host = r.address.substring (0, r.address.indexOfChar (8, '/') < 0 ? r.address.length() : r.address.indexOfChar (8, '/'));
        r.address = a.location.startsWith ("//") ? "https:" + a.location : a.location.startsWithChar ('/') ? host + a.location : a.location;
    }
    return { 502, {}, {} };
}

juce::String Tone3000::token (const juce::String& refused, int& problem)
{
    const int before = epoch;
    const AccountLock mine (20000);
    auto a = readAccount();
    problem = 401;
    if (! a || before != epoch)
        return {};
    const auto time = juce::Time::currentTimeMillis();
    if (a->access != refused && time < a->expires - 60000)
        return a->access; // still good, or another program has fetched a new one
    const auto r = source->send ({ kSite + "/api/v1/oauth/token", form ({ { "grant_type", "refresh_token" }, { "refresh_token", a->refresh }, { "client_id", key() } }), {} });
    if (r.status == 400 || r.status == 401) // expired or taken back
    {
        accountFile().deleteFile();
        return {};
    }
    const auto v = juce::JSON::parse (r.data.toString());
    problem = r.status == 200 ? 502 : r.status;
    if (r.status != 200 || v["access_token"].toString().isEmpty())
        return {};
    a->access = v["access_token"].toString();
    if (v["refresh_token"].toString().isNotEmpty())
        a->refresh = v["refresh_token"].toString();
    a->expires = time + 1000 * juce::jmax ((juce::int64) 60, number (v["expires_in"]));
    if (before != epoch)
        return {};
    writeAccount (*a);
    return a->access;
}

Tone3000::Answer Tone3000::get (const juce::String& address, juce::int64 most)
{
    juce::String refused;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        int problem = 0;
        const auto t = token (refused, problem);
        if (t.isEmpty())
            return { problem, {}, {} };
        const auto a = fetch ({ address, {}, t, most });
        if (a.status != 401)
            return a;
        refused = t;
    }
    const AccountLock mine (3000);
    if (const auto a = readAccount(); a && a->access == refused)
        accountFile().deleteFile(); // even a new token is refused
    return { 401, {}, {} };
}

juce::String Tone3000::redeem (const juce::String& code, const juce::String& verifier, const juce::String& back)
{
    const int before = epoch;
    const auto r = source->send ({ kSite + "/api/v1/oauth/token", form ({ { "grant_type", "authorization_code" }, { "code", code }, { "code_verifier", verifier },
                                                                          { "redirect_uri", back }, { "client_id", key() } }), {} });
    const auto v = juce::JSON::parse (r.data.toString());
    Account a { v["access_token"].toString(), v["refresh_token"].toString(), {}, juce::Time::currentTimeMillis() + 1000 * juce::jmax ((juce::int64) 60, number (v["expires_in"])) };
    if (r.status == 400 || r.status == 401)
        return "TONE3000 did not accept the sign-in. Please try again, and check the key.";
    if (r.status != 200 || a.access.isEmpty())
        return errorText (r.status == 200 ? 502 : r.status);
    const auto who = juce::JSON::parse (fetch ({ kSite + "/api/v1/user", {}, a.access }).data.toString());
    a.name = line (who["username"], 80);
    const AccountLock mine (3000);
    if (before != epoch)
        return {};
    return writeAccount (a) ? juce::String() : juce::String ("The sign-in could not be saved on this computer.");
}

template <typename T>
void Tone3000::ask (std::function<Result<T>()> job, Done<T> done)
{
    work.addJob ([job = std::move (job), done = std::move (done), ref = juce::WeakReference<Tone3000> (this)]
    {
        juce::MessageManager::callAsync ([ref, done, r = job()]
        {
            auto* t = ref.get();
            if (t == nullptr)
                return;
            if (t->now == State::signedIn && r.error.isNotEmpty())
            {
                t->settle();
                if (t->now == State::signedOut)
                {
                    t->trouble = errorText (401);
                    t->changes.sendChangeMessage();
                }
            }
            done (r);
        });
    });
}

// --- Catalogue -------------------------------------------------------------------------------------------------------

void Tone3000::find (const Query& q, Done<Page> done)
{
    ask<Page> ([this, q]
    {
        const auto list = [&] (int kind) -> Result<Page>
        {
            constexpr const char* shelves[] { "search", "favorited", "downloaded", "created" };
            auto address = kSite + "/api/v1/tones/" + shelves[(int) q.shelf] + "?page=" + juce::String (juce::jmax (1, q.page)) + "&page_size=" + juce::String (kPageSize);
            if (q.shelf == Shelf::search)
            {
                address << "&format=nam&architecture=" << kKinds[kind];
                if (q.gear.isNotEmpty())
                    address << "&gears=" << juce::URL::addEscapeChars (q.gear, true);
                if (q.text.trim().isNotEmpty())
                    address << "&query=" << juce::URL::addEscapeChars (q.text.trim().substring (0, 200), true);
            }
            const auto a = get (address);
            Result<Page> r { errorText (a.status), {} };
            if (r.error.isNotEmpty())
                return r;
            const auto root = juce::JSON::parse (a.data.toString());
            const auto* all = root["data"].getArray();
            if (all == nullptr)
                return { errorText (502), {} };
            for (const auto& v : *all)
                if (auto t = readTone (v); t.id > 0 && v["format"].toString() == "nam")
                    r.value.tones.push_back (std::move (t));
            r.value.page = juce::jmax (1, (int) number (root["page"]));
            r.value.pages = juce::jmax (1, (int) number (root["total_pages"]));
            r.value.total = (int) number (root["total"]);
            r.value.kind = kind;
            return r;
        };
        auto first = list (juce::jlimit (0, 2, q.kind));
        // Nearly everything exists for the newest kind of player; the older ones are asked for only when nothing was found.
        if (q.shelf == Shelf::search && q.kind < 0)
            for (int kind = 1; kind < 3 && first.error.isEmpty() && first.value.tones.empty(); ++kind)
                if (auto more = list (kind); more.error.isEmpty() && ! more.value.tones.empty())
                    return more;
        return first;
    }, std::move (done));
}

void Tone3000::open (const Tone& wanted, Done<Set> done)
{
    ask<Set> ([this, wanted]() -> Result<Set>
    {
        Set set { wanted, {} };
        if (wanted.models == 0) // out of a preset
        {
            const auto a = get (kSite + "/api/v1/tones/" + juce::String (wanted.id));
            if (a.status != 200)
                return { errorText (a.status), {} };
            set.tone = readTone (juce::JSON::parse (a.data.toString()));
            if (set.tone.id != wanted.id)
                return { errorText (502), {} };
        }
        const auto& kinds = set.tone.kinds;
        const bool known = kinds[0] + kinds[1] + kinds[2] > 0;
        for (int kind = 0; kind < 3 && set.models.empty(); ++kind)
        {
            if (known && kinds[(size_t) kind] == 0)
                continue;
            const auto a = get (kSite + "/api/v1/models?tone_id=" + juce::String (wanted.id) + "&page_size=300&architecture=" + kKinds[kind]);
            if (a.status != 200)
                return { errorText (a.status), {} };
            const auto root = juce::JSON::parse (a.data.toString());
            const auto* all = root["data"].getArray();
            if (all == nullptr)
                return { errorText (502), {} };
            for (const auto& v : *all)
            {
                Model m { number (v["id"]), line (v["name"]), line (v["model_url"], 4000) };
                if (m.address.startsWithChar ('/'))
                    m.address = kSite + m.address;
                if (m.name.isEmpty())
                    m.name = set.tone.title;
                if (m.id > 0 && m.address.startsWith ("https://"))
                    set.models.push_back (std::move (m));
            }
        }
        if (set.models.empty())
            return { "This tone has no model Nyzyna can play.", {} };
        return { {}, std::move (set) };
    }, std::move (done));
}

void Tone3000::download (const Model& m, juce::int64 most, Done<juce::MemoryBlock> done)
{
    ask<juce::MemoryBlock> ([this, m, most]() -> Result<juce::MemoryBlock>
    {
        auto a = get (m.address, most);
        return { errorText (a.status), std::move (a.data) };
    }, std::move (done));
}

/** The small version that the site itself shows in its lists; it makes no other sizes. Without one the original. */
Tone3000::Answer Tone3000::photo (const Tone& t, juce::Image& image) const
{
    constexpr int side = 384;
    auto a = fetch ({ kPictures + "cdn-cgi/image/width=" + juce::String (side) + ",fit=scale-down,format=auto,quality=80,onerror=redirect/"
                       + t.picture.substring (kPictures.length()), {}, {} });
    if (a.status != 200 && a.status != 0)
        a = fetch ({ t.picture, {}, {} });
    if (a.status == 200)
        image = juce::ImageFileFormat::loadFrom (a.data.getData(), a.data.getSize());
    if (const int longest = juce::jmax (image.getWidth(), image.getHeight()); longest > side)
        image = image.rescaled (juce::jmax (1, image.getWidth() * side / longest), juce::jmax (1, image.getHeight() * side / longest));
    return a;
}

juce::Image Tone3000::picture (const Tone& t)
{
    if (const auto it = images.find (t.picture); it != images.end())
        return it->second;
    if (images.size() > 100)
        images.clear();
    images[t.picture] = {};
    if (t.picture.startsWith (kPictures))
        gallery.addJob ([this, t, ref = juce::WeakReference<Tone3000> (this)]
        {
            juce::Image image;
            const auto a = photo (t, image);
            juce::MessageManager::callAsync ([ref, address = t.picture, image, again = a.status == 0]
            {
                auto* self = ref.get();
                if (self == nullptr)
                    return;
                if (again)
                    self->images.erase (address); // asked for again when it is drawn the next time
                else
                    self->images[address] = image;
                if (image.isValid())
                    self->pictures.sendChangeMessage();
            });
        });
    return {};
}

void Tone3000::keepPicture (const Tone& t)
{
    const auto file = keptPicture (t.id);
    if (! t.picture.startsWith (kPictures) || file.existsAsFile())
        return;
    gallery.addJob ([this, t, file, before = epoch.load()]
    {
        juce::Image image;
        const auto a = photo (t, image);
        if (image.isValid() && before == epoch && file.getParentDirectory().createDirectory())
            file.replaceWithData (a.data.getData(), a.data.getSize());
    });
}

juce::String Tone3000::gearName (const juce::String& g)
{
    if (g == "amp")                            return "Amp Head";
    if (g == "amp-cab" || g == "full-rig")     return "Amp + Cab";
    if (g == "cab")                            return "Cabinet";
    return g.substring (0, 1).toUpperCase() + g.substring (1);
}

juce::String Tone3000::licenseName (const juce::String& l) { return l.toUpperCase().replaceCharacter ('-', ' '); }

juce::var Tone3000::toVar (const Tone& t)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("tone", t.id);
    o->setProperty ("title", t.title);
    o->setProperty ("gear", t.gear);
    o->setProperty ("creator", t.creator);
    o->setProperty ("license", t.license);
    o->setProperty ("page", t.page);
    o->setProperty ("picture", t.picture);
    return o;
}

Tone3000::Tone Tone3000::fromVar (const juce::var& v)
{
    Tone t;
    t.id = number (v["tone"]);
    if (t.id == 0)
        return {};
    t.title = line (v["title"]);
    t.gear = line (v["gear"], 20);
    t.creator = line (v["creator"], 80);
    t.license = line (v["license"], 40);
    t.page = line (v["page"], 1000);
    t.picture = line (v["picture"], 1000);
    return t;
}

} // namespace nyz
