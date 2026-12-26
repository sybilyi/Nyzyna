#pragma once
#include "App.h"
#include "../harness/Capture.h"
#include "../../src/app/Tone3000.h"

/** TONE3000 without a network: answers like the real site as far as its documentation and its open lists tell. */
struct Site
{
    struct Set { juce::int64 id; juce::String title, gear; std::array<int, 3> kinds; }; // models of A2, A1, custom

    juce::CriticalSection lock;
    juce::StringArray asked;                        // "GET https://…"
    juce::String access { "a0" }, refresh { "r0" }, code { "good" }, challenge, back;
    int tokens = 0, refreshes = 0, leaks = 0;       // leaks: the token went to somebody else
    int status = 0;                                 // not 0: every answer of the API
    int expires = 3600;
    bool online = true, redirect = false, photos = true;
    std::atomic<bool> hold { false };               // downloads of models wait
    std::atomic<int> waiting { 0 };
    juce::MemoryBlock model;                        // the file of every model without one of its own
    std::map<juce::int64, juce::MemoryBlock> files;
    std::vector<Set> sets { { 101, "Old Valve Classic with 6x10", "amp-cab", { 3, 0, 0 } }, { 102, "OLD VALVE BASS HEAD", "amp", { 2, 0, 0 } },
                            { 103, "Old rack preamp", "outboard", { 0, 2, 0 } }, { 104, "Only an odd one", "pedal", { 0, 0, 1 } }, { 105, "Empty", "amp", { 0, 0, 0 } } };

    Site() { example ("A2", model); }

    static void example (const char* name, juce::MemoryBlock& b)
    {
        const auto text = examples::fileText (examples::path (name));
        b.replaceAll (text.data(), text.size());
    }

    int count (const juce::String& part)
    {
        const juce::ScopedLock sl (lock);
        int n = 0;
        for (auto& a : asked)
            n += a.contains (part) ? 1 : 0;
        return n;
    }

    juce::String json (const Set& s) const
    {
        const auto n = juce::String (s.id);
        return R"({"id":)" + n + R"(,"title":")" + s.title + R"(","gear":")" + s.gear + R"(","format":"nam","license":"t3k","url":"https://www.tone3000.com/tones/x-)" + n
             + R"(","images":["https://assets.tone3000.com/)" + n + R"(.jpg"],"user":{"id":7,"username":"low_end","display_name":null},"downloads_count":87512,"models_count":)"
             + juce::String (s.kinds[0]) + R"(,"a2_models_count":)" + juce::String (s.kinds[0]) + R"(,"a1_models_count":)" + juce::String (s.kinds[1]) + R"(,"custom_models_count":)" + juce::String (s.kinds[2]) + "}";
    }

    static nyz::Tone3000::Answer text (const juce::String& s, int status = 200) { return { status, { s.toRawUTF8(), s.getNumBytesAsUTF8() }, {} }; }

    nyz::Tone3000::Answer answer (const nyz::Tone3000::Request& r)
    {
        const juce::URL u (r.address);
        const auto value = [&] (const juce::String& n) { return u.getParameterValues()[u.getParameterNames().indexOf (n)]; };
        const auto address = r.address.upToFirstOccurrenceOf ("?", false, false);
        const juce::ScopedLock sl (lock);
        asked.add ((r.form.isNotEmpty() ? "POST " : "GET ") + r.address);
        if (! online)
            return {};
        if (! address.startsWith ("https://www.tone3000.com/"))
        {
            leaks += r.bearer.isNotEmpty() ? 1 : 0;
            if (address.startsWith ("https://assets.tone3000.com/") && photos)
            {
                juce::Image image (juce::Image::RGB, 384, 288, true, juce::SoftwareImageType());
                juce::Graphics g (image);
                const auto hue = (float) (address.getTrailingIntValue() + address.fromLastOccurrenceOf ("/", false, false).getIntValue() * 7 % 10) / 10.0f;
                g.setGradientFill (juce::ColourGradient (juce::Colour::fromHSV (hue, 0.5f, 0.8f, 1.0f), 0, 0, juce::Colour::fromHSV (hue, 0.7f, 0.2f, 1.0f), 384, 288, false));
                g.fillAll();
                juce::MemoryOutputStream out;
                juce::JPEGImageFormat().writeImageToStream (image, out);
                return { 200, out.getMemoryBlock(), {} };
            }
            if (address == "https://files.example.net/model.nam")
                return r.bearer.isEmpty() ? nyz::Tone3000::Answer { 200, model, {} } : text ({}, 400);
            return text ({}, 404);
        }
        if (address.endsWith ("/oauth/token"))
        {
            const juce::URL f ("http://x/?" + r.form);
            const auto field = [&] (const juce::String& n) { return f.getParameterValues()[f.getParameterNames().indexOf (n)]; };
            if (status != 0)
                return text ({}, status);
            const auto verifier = field ("code_verifier");
            const juce::SHA256 hash (verifier.toRawUTF8(), verifier.getNumBytesAsUTF8());
            const auto raw = hash.getRawData();
            const auto sum = juce::Base64::toBase64 (raw.getData(), raw.getSize()).replaceCharacters ("+/", "-_").removeCharacters ("=");
            const bool good = field ("client_id") == "t3k_pub_test" && (field ("grant_type") == "refresh_token" ? field ("refresh_token") == refresh
                : field ("grant_type") == "authorization_code" && field ("code") == code && field ("redirect_uri") == back && sum == challenge && verifier.length() >= 43);
            if (! good)
                return text (R"({"error":"invalid_grant"})", 400);
            refreshes += field ("grant_type") == "refresh_token" ? 1 : 0;
            ++tokens;
            access = "a" + juce::String (tokens);
            refresh = "r" + juce::String (tokens);
            return text (R"({"access_token":")" + access + R"(","refresh_token":")" + refresh + R"(","token_type":"bearer","expires_in":)" + juce::String (expires) + "}");
        }
        if (status != 0)
            return text ({}, status);
        if (r.bearer != access)
            return text (R"({"error":"unauthorized"})", 401);
        const auto path = address.fromFirstOccurrenceOf ("https://www.tone3000.com", false, false);
        if (path == "/api/v1/user")
            return text (R"({"id":7,"username":"low_end","display_name":null})");
        const auto kind = value ("architecture") == "2" ? 0 : value ("architecture") == "1" ? 1 : value ("architecture") == "custom" ? 2 : -1;
        if (path == "/api/v1/tones/search" || path == "/api/v1/tones/favorited" || path == "/api/v1/tones/downloaded" || path == "/api/v1/tones/created")
        {
            juce::StringArray found;
            for (auto& s : sets)
                if (path.endsWith ("search") ? kind >= 0 && s.kinds[(size_t) kind] > 0 && s.title.containsIgnoreCase (value ("query")) && (value ("gears").isEmpty() || value ("gears") == s.gear)
                                             : path.endsWith ("favorited") && s.id == 102)
                    found.add (json (s));
            if (path.endsWith ("favorited"))
                found.add (R"({"id":900,"title":"A room","format":"ir","gear":"space"})");
            return text (R"({"data":[)" + found.joinIntoString (",") + R"(],"page":)" + juce::String (juce::jmax (1, value ("page").getIntValue())) + R"(,"page_size":25,"total":)" + juce::String (found.size() * 40) + R"(,"total_pages":4})");
        }
        for (auto& s : sets)
        {
            if (path == "/api/v1/tones/" + juce::String (s.id))
                return text (json (s));
            if (path == "/api/v1/models" && value ("tone_id") == juce::String (s.id) && kind >= 0)
            {
                juce::StringArray all;
                for (int i = 0; i < s.kinds[(size_t) kind]; ++i)
                {
                    const auto id = juce::String (s.id * 10 + i);
                    all.add (R"({"id":)" + id + R"(,"tone_id":)" + juce::String (s.id) + R"(,"name":"Channel )" + juce::String (i + 1) + R"(","model_url":"https://www.tone3000.com/api/v1/models/)" + id + R"(/file"})");
                }
                return text (R"({"data":[)" + all.joinIntoString (",") + R"(],"page":1,"page_size":300,"total":1,"total_pages":1})");
            }
        }
        if (path.endsWith ("/file"))
        {
            if (redirect)
                return { 302, {}, "https://files.example.net/model.nam" };
            const auto it = files.find (path.fromFirstOccurrenceOf ("models/", false, false).getLargeIntValue());
            const auto& b = it != files.end() ? it->second : model;
            return (juce::int64) b.getSize() > r.most ? nyz::Tone3000::Answer { nyz::Tone3000::kTooLarge, {}, {} } : nyz::Tone3000::Answer { 200, b, {} };
        }
        return text ({}, 404);
    }

    struct Line final : nyz::Tone3000::Source
    {
        explicit Line (Site& s) : site (s) {}
        nyz::Tone3000::Answer send (const nyz::Tone3000::Request& r) override
        {
            if (r.address.contains ("/file"))
            {
                ++site.waiting;
                for (const int before = cancels; site.hold && cancels == before;)
                    juce::Thread::sleep (2);
                --site.waiting;
            }
            return site.answer (r);
        }
        void cancel() override { ++cancels; }
        std::atomic<int> cancels { 0 };
        Site& site;
    };

    /** The browser of the player: remembers what it was sent to. */
    juce::String opened;
    std::unique_ptr<nyz::Tone3000> client()
    {
        return std::make_unique<nyz::Tone3000> (std::make_unique<Line> (*this), [this] (const juce::String& a)
        {
            const juce::URL u (a);
            const auto value = [&] (const juce::String& n) { return u.getParameterValues()[u.getParameterNames().indexOf (n)]; };
            const juce::ScopedLock sl (lock);
            opened = a;
            challenge = value ("code_challenge");
            back = value ("redirect_uri");
            return true;
        });
    }
    juce::String sent (const juce::String& field) const { const juce::URL u (opened); return u.getParameterValues()[u.getParameterNames().indexOf (field)]; }

    /** What the browser gets for this address of the player's own computer. */
    juce::String knock (const juce::String& target) const
    {
        juce::StreamingSocket s;
        if (! s.connect ("127.0.0.1", juce::URL (back).getPort(), 2000))
            return "nobody there";
        const auto ask = "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        s.write (ask.toRawUTF8(), (int) ask.getNumBytesAsUTF8());
        juce::MemoryBlock all;
        char part[512];
        while (s.waitUntilReady (true, 3000) == 1)
        {
            const int n = s.read (part, sizeof (part), false);
            if (n <= 0)
                break;
            all.append (part, (size_t) n);
        }
        return all.toString();
    }

    static bool wait (const std::function<bool()>& ready, int ms = 5000)
    {
        for (int i = 0; i < ms / 5 && ! ready(); ++i)
            App::pump (5);
        return ready();
    }

    /** From nothing to signed in. */
    void signIn (nyz::Tone3000& t)
    {
        CHECK (t.setKey ("t3k_pub_test").isEmpty());
        t.signIn();
        CHECK (t.state() == nyz::Tone3000::State::waiting);
        knock ("/callback?code=good&state=" + sent ("state"));
        CHECK (wait ([&] { return t.state() == nyz::Tone3000::State::signedIn; }));
    }
};
