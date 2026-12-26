#include "Site.h"
#include "../../src/app/AudioHost.h"

using namespace nyz;
using S = Tone3000::State;

namespace
{
    template <typename T> struct Heard
    {
        Tone3000::Done<T> ear() { return [this] (const Tone3000::Result<T>& r) { result = r; ++times; }; }
        bool wait (int n = 1) { return Site::wait ([&] { return times >= n; }); }
        Tone3000::Result<T> result;
        int times = 0;
    };

    /** An instance whose TONE3000 is the pretend one. */
    struct Player
    {
        explicit Player (Site& s) { app.session.setTones (s.client()); }
        Tone3000& tones() { return app.session.tones(); }
        Tone3000::Set set (juce::int64 id)
        {
            Heard<Tone3000::Set> h;
            Tone3000::Tone t;
            t.id = id;
            tones().open (t, h.ear());
            CHECK_MSG (h.wait() && h.result.error.isEmpty(), h.result.error);
            return h.result.value;
        }
        juce::String play (const Tone3000::Set& set, int index, bool missing = false)
        {
            juce::String error { "no answer" };
            app.session.playTone (set, index, missing, [&error] (const juce::String& e) { error = e; });
            Site::wait ([&] { return error != "no answer"; });
            return error;
        }
        App app;
        Session& session = app.session;
    };

    juce::File accountFile() { return Settings::folder().getChildFile ("TONE3000/account.dat"); }

    /** The same model with another text in it: another file for us, the same sound. */
    juce::MemoryBlock variant (const char* name, const char* note)
    {
        juce::MemoryBlock b;
        Site::example (name, b);
        auto v = juce::JSON::parse (b.toString());
        v.getDynamicObject()->setProperty ("note", note);
        const auto text = juce::JSON::toString (v, true);
        return { text.toRawUTF8(), text.getNumBytesAsUTF8() };
    }
}

TEST (tone_sign_in)
{
    Site site;
    auto t = site.client();
    CHECK (t->state() == S::noKey);
    t->signIn();
    CHECK (t->state() == S::noKey && site.opened.isEmpty());
    CHECK (t->setKey ("t3k_cs_very_secret").contains ("secret key") && t->setKey ("hello").isNotEmpty() && t->setKey ("t3k_pub_a b c d e").isNotEmpty());
    CHECK (t->state() == S::noKey && ! Settings::folder().getChildFile ("settings.xml").loadFileAsString().contains ("very_secret"));
    CHECK (t->setKey ("  t3k_pub_test\n").isEmpty() && t->state() == S::signedOut);
    CHECK (site.asked.isEmpty()); // so far nobody was asked for anything

    t->signIn();
    CHECK (t->state() == S::waiting);
    CHECK (site.opened.startsWith ("https://www.tone3000.com/api/v1/oauth/authorize?") && site.sent ("client_id") == "t3k_pub_test" && site.sent ("response_type") == "code"
           && site.sent ("code_challenge_method") == "S256" && site.sent ("code_challenge").length() == 43 && site.sent ("state").length() == 43);
    CHECK (site.sent ("redirect_uri").startsWith ("http://127.0.0.1:") && site.sent ("redirect_uri").endsWith ("/callback"));

    // Strangers do not get in and do not end it.
    CHECK (site.knock ("/favicon.ico").contains (" 404 "));
    CHECK (site.knock ("/callback?code=evil&state=guess").contains (" 400 "));
    CHECK (site.knock ("/callback?code=evil").contains (" 400 "));
    App::pump (100);
    CHECK (t->state() == S::waiting && site.asked.isEmpty());

    const auto state = site.sent ("state");
    CHECK (site.knock ("/callback?code=good&state=" + state).contains ("go back to Nyzyna"));
    CHECK (Site::wait ([&] { return t->state() == S::signedIn; }));
    CHECK (t->user() == "low_end" && t->problem().isEmpty());
    CHECK (site.knock ("/callback?code=good&state=" + state) == "nobody there"); // the door is shut

    // The token is on the disk, but not readable.
    const auto file = accountFile().loadFileAsString();
    CHECK (accountFile().getSize() > 50 && ! file.contains ("low_end") && ! file.contains ("access"));

    // A second program knows about it, and hears of the sign-out.
    auto other = site.client();
    CHECK (other->state() == S::signedIn && other->user() == "low_end");
    t->signOut();
    CHECK (t->state() == S::signedOut && ! accountFile().exists());
    other->look();
    CHECK (other->state() == S::signedOut);
}

TEST (tone_sign_in_that_fails)
{
    Site site;
    auto t = site.client();
    CHECK (t->setKey ("t3k_pub_test").isEmpty());
    const auto again = [&] { t->signIn(); CHECK (t->state() == S::waiting); };
    const auto over = [&] { return Site::wait ([&] { return t->state() == S::signedOut; }); };
    again();
    site.knock ("/callback?error=access_denied&state=" + site.sent ("state"));
    CHECK (over() && t->problem().contains ("cancelled"));
    again();
    CHECK (t->problem().isEmpty());
    site.knock ("/callback?code=wrong&state=" + site.sent ("state"));
    CHECK (over() && t->problem().contains ("did not accept"));
    again();
    site.online = false;
    site.knock ("/callback?code=good&state=" + site.sent ("state"));
    CHECK (over() && t->problem().contains ("No connection"));
    site.online = true;
    again();
    const auto port = juce::URL (site.back).getPort();
    t->cancelSignIn();
    CHECK (t->state() == S::signedOut && t->problem().isEmpty());
    juce::StreamingSocket s;
    CHECK (! s.connect ("127.0.0.1", port, 500));
    again();
    t = nullptr; // the program is closed meanwhile
    CHECK (! accountFile().exists());

    // A damaged account file is as good as none.
    accountFile().getParentDirectory().createDirectory();
    accountFile().replaceWithText ("nonsense");
    t = site.client();
    CHECK (t->state() == S::signedOut);
}

TEST (tone_lists)
{
    Site site;
    auto t = site.client();
    site.signIn (*t);
    Heard<Tone3000::Page> h;
    t->find ({ Tone3000::Shelf::search, " old & valve ", "amp-cab", 1, -1 }, h.ear());
    CHECK (h.wait() && h.result.error.isEmpty() && h.result.value.tones.empty());
    CHECK (site.count ("query=old%20%26%20valve") + site.count ("query=old+%26+valve") == 3 && site.count ("gears=amp-cab") == 3); // A2, A1, custom: nothing anywhere
    t->find ({ Tone3000::Shelf::search, "valve", {}, 1, -1 }, h.ear());
    CHECK (h.wait (2) && h.result.value.tones.size() == 2 && h.result.value.kind == 0 && h.result.value.pages == 4);
    const auto& first = h.result.value.tones[0];
    CHECK (first.id == 101 && first.title == "Old Valve Classic with 6x10" && first.hasCabinet() && first.creator == "low_end" && first.license == "t3k" && first.models == 3 && first.downloads == 87512);
    CHECK (site.count ("architecture=2") == 2); // found at once
    t->find ({ Tone3000::Shelf::search, "rack", {}, 1, -1 }, h.ear());
    CHECK (h.wait (3) && h.result.value.tones.size() == 1 && h.result.value.kind == 1);
    t->find ({ Tone3000::Shelf::search, "rack", {}, 2, 1 }, h.ear()); // the next page asks for the same kind only
    const int before = site.count ("/search");
    CHECK (h.wait (4) && h.result.value.page == 2 && site.count ("/search") <= before + 1 && site.asked[site.asked.size() - 1].contains ("page=2") && site.asked[site.asked.size() - 1].contains ("architecture=1"));
    t->find ({ Tone3000::Shelf::favorites, {}, {}, 1, -1 }, h.ear());
    CHECK (h.wait (5) && h.result.value.tones.size() == 1 && h.result.value.tones[0].id == 102); // the room is no amp

    Heard<Tone3000::Set> s;
    Tone3000::Tone only;
    int n = 0;
    for (const auto& [id, models, kind] : std::initializer_list<std::tuple<int, size_t, const char*>> { { 101, 3, "2" }, { 103, 2, "1" }, { 104, 1, "custom" } })
    {
        only.id = id;
        t->open (only, s.ear());
        CHECK_MSG (s.wait (++n) && s.result.value.models.size() == models && s.result.value.tone.id == id, id);
        CHECK_MSG (site.count ("models?tone_id=" + juce::String (id)) == 1 && site.asked[site.asked.size() - 1].endsWith (juce::String ("architecture=") + kind), id);
    }
    only.id = 105;
    t->open (only, s.ear());
    CHECK (s.wait (++n) && s.result.error.contains ("no model Nyzyna can play"));
    only.id = 999;
    t->open (only, s.ear());
    CHECK (s.wait (++n) && s.result.error.contains ("not on TONE3000 any more"));

    for (const auto& [status, text] : std::initializer_list<std::pair<int, const char*>> { { 429, "busy" }, { 403, "does not share" }, { 500, "error 500" } })
    {
        site.status = status;
        const int asked = site.asked.size();
        t->find ({}, h.ear());
        CHECK_MSG (h.wait (h.times + 1) && h.result.error.contains (text) && site.asked.size() == asked + 1, status); // nothing is repeated
    }
    site.status = 0;
    site.online = false;
    t->find ({}, h.ear());
    CHECK (h.wait (h.times + 1) && h.result.error.contains ("No connection") && t->state() == S::signedIn);
}

TEST (tone_answers_that_make_no_sense)
{
    struct Fool final : Tone3000::Source
    {
        Tone3000::Answer send (const Tone3000::Request& r) override { return r.address.contains ("oauth") ? Site::text (R"({"access_token":"x","refresh_token":"y","expires_in":"soon"})") : Site::text (says); }
        void cancel() override {}
        juce::String says;
    };
    {
        Site site;
        site.signIn (*site.client());
    }
    auto* fool = new Fool;
    Tone3000 t { std::unique_ptr<Tone3000::Source> (fool), [] (const juce::String&) { return true; } };
    Heard<Tone3000::Page> h;
    Heard<Tone3000::Set> s;
    Tone3000::Tone wanted;
    wanted.id = 5;
    for (const char* says : { "", "{", "[]", "null", "17", "<html>", "{\"data\":7}", "{\"data\":[null,7,[],{},{\"id\":\"x\",\"format\":\"nam\"},{\"id\":-4,\"format\":\"nam\"}]}",
                              "{\"data\":[{\"id\":5,\"format\":\"nam\",\"title\":[],\"images\":{},\"user\":3,\"models_count\":\"many\"}],\"total_pages\":-3}",
                              "{\"id\":5,\"title\":\"x\",\"data\":[{\"id\":1,\"model_url\":\"http://plain.example/x\"},{\"id\":2,\"model_url\":7}]}" })
    {
        fool->says = says;
        t.find ({}, h.ear());
        CHECK_MSG (h.wait (h.times + 1) && h.result.value.pages >= 1, says);
        t.open (wanted, s.ear());
        CHECK_MSG (s.wait (s.times + 1) && s.result.error.isNotEmpty() && s.result.value.models.empty(), says);
    }
}

TEST (tone_token_is_refreshed_once)
{
    Site site;
    site.expires = 30; // less than a minute: old at once
    auto a = site.client(), b = site.client();
    site.signIn (*a);
    site.expires = 3600;
    b->look();
    CHECK (b->state() == S::signedIn);
    Heard<Tone3000::Page> h;
    for (int i = 0; i < 4; ++i)
        for (auto* t : { a.get(), b.get() })
            t->find ({}, h.ear());
    CHECK (h.wait (8) && h.result.error.isEmpty() && site.refreshes == 1);

    // The site takes the token back before its time: one new one, one more try.
    {
        const juce::ScopedLock sl (site.lock);
        site.access = "changed";
    }
    a->find ({}, h.ear());
    CHECK (h.wait (9) && h.result.error.isEmpty() && site.refreshes == 2);

    // The whole sign-in is gone.
    {
        const juce::ScopedLock sl (site.lock);
        site.access = site.refresh = "gone";
    }
    a->find ({}, h.ear());
    CHECK (h.wait (10) && h.result.error.contains ("sign in again") && a->state() == S::signedOut && a->problem().contains ("sign in again") && site.refreshes == 2);
    b->look();
    CHECK (b->state() == S::signedOut);

    // Without a connection the player stays signed in.
    site.expires = 30;
    site.signIn (*a);
    site.online = false;
    a->find ({}, h.ear());
    CHECK (h.wait (11) && h.result.error.contains ("No connection") && a->state() == S::signedIn);
}

TEST (tone_token_stays_at_home)
{
    Site site;
    site.redirect = true;
    Player p (site);
    site.signIn (p.tones());
    const auto set = p.set (101);
    CHECK (p.play (set, 0).isEmpty());
    p.tones().picture (set.tone);
    CHECK (Site::wait ([&] { return p.tones().picture (set.tone).isValid(); }));
    CHECK (site.count ("files.example.net") == 1 && site.count ("assets.tone3000.com") >= 1 && site.leaks == 0);
    for (const auto& a : site.asked)
        CHECK_MSG (! a.contains (site.access + "&") && ! a.endsWith (site.access), a); // nor does it stand in an address
    Tone3000::Tone odd;
    odd.id = 1;
    odd.picture = "https://example.com/spy.png";
    p.tones().picture (odd);
    App::pump (50);
    CHECK (site.count ("example.com") == 0);
}

TEST (tone_plays_and_undo_takes_it_back)
{
    Site site;
    site.files[1011] = variant ("A2", "second");
    Player p (site);
    auto& s = p.session;
    CHECK (site.asked.isEmpty());
    site.signIn (p.tones());
    s.set (Pid::odOn, 1.0f);
    s.set (Pid::eq9b4, 4.0f);
    s.setAmp (1);
    const auto before = s.values();
    const auto steps = s.history().size();
    const auto set = p.set (101);
    CHECK_MSG (p.play (set, 0).isEmpty(), "first model");
    CHECK (s.amp() == Chain::kCapture && s.capture().name == "Channel 1" && s.capture().tone.id == 101 && s.capture().model == 1010 && s.captureInfo() && ! s.on (Pid::cabOn));
    CHECK (s.history().size() == steps + 1 && s.history().back().text == "TONE3000: Channel 1");
    for (int i = 0; i < Pid::count; ++i)
        CHECK_MSG (i == Pid::capOn || i == Pid::cabOn || s.get (i) == before[i], kParams[(size_t) i].id);
    CHECK (Tone3000::keptPicture (101).existsAsFile() || Site::wait ([&] { return Tone3000::keptPicture (101).existsAsFile(); }));

    s.set (Pid::cabOn, 1.0f); // the player knows better; other models of the set leave it
    CHECK (p.play (set, 1).isEmpty() && s.capture().name == "Channel 2" && s.on (Pid::cabOn));
    s.undo();
    s.undo();
    CHECK (s.capture().name == "Channel 1" && ! s.on (Pid::cabOn));
    s.undo();
    CHECK (s.amp() == 1 && s.capture().name.isEmpty() && s.on (Pid::cabOn));

    CHECK (p.play (set, 0).isEmpty() && site.count ("1010/file") == 1); // our copy is still here
    CHECK (p.play (p.set (102), 0).isEmpty() && s.on (Pid::cabOn)); // a head alone needs our cabinet
    s.setLocked (Pid::cabOn, true);
    CHECK (p.play (set, 0).isEmpty() && s.on (Pid::cabOn));

    // The arrows walk through the set.
    juce::String told;
    const auto step = [&] (int d) { const auto was = s.capture().model; s.stepTone (d, [&] (const juce::String& e) { told = e; }); return Site::wait ([&] { return s.capture().model != was || told.isNotEmpty(); }); };
    CHECK (step (-1) && s.capture().model == 1012 && step (1) && s.capture().model == 1010 && step (1) && s.capture().model == 1011 && told.isEmpty());

    // Another file, and it is an ordinary one again.
    const auto file = Settings::folder().getChildFile ("mine.nam");
    CHECK (file.replaceWithData (site.model.getData(), site.model.getSize()) && s.loadCapture (file).isEmpty() && s.capture().tone.id == 0);
}

TEST (tone_that_cannot_be_used)
{
    Site site;
    Player p (site);
    auto& s = p.session;
    site.signIn (p.tones());
    const auto set = p.set (101);
    CHECK (p.play (set, 0).isEmpty());
    const auto steps = s.history().size();
    const auto files = Session::captureFolder().getNumberOfChildFiles (juce::File::findFiles);
    site.files[1011].replaceAll ("this is no model", 16);
    CHECK (p.play (set, 1).isNotEmpty() && s.toneLoading() == 0);
    site.files[1011].setSize (AmpCapture::kMaxBytes + 1, true);
    CHECK (p.play (set, 1).contains ("10 MB"));
    site.online = false;
    CHECK (p.play (set, 1).contains ("No connection"));
    site.online = true;
    CHECK (s.capture().model == 1010 && s.captureInfo() && s.history().size() == steps && Session::captureFolder().getNumberOfChildFiles (juce::File::findFiles) == files);

    // What the player does meanwhile wins.
    site.files.clear();
    const auto file = Settings::folder().getChildFile ("mine.nam");
    CHECK (file.replaceWithData (site.model.getData(), site.model.getSize()));
    int told = 0;
    const std::pair<const char*, std::function<void()>> choices[] {
        { "preset", [&] { CHECK (s.loadPreset (s.presets().front().id).isEmpty()); } }, { "amp", [&] { s.setAmp (s.amp() == 2 ? 1 : 2); } },
        { "file", [&] { CHECK (s.loadCapture (file).isEmpty()); } }, { "remove", [&] { s.clearCapture(); } }, { "undo", [&] { s.undo(); } },
        { "project", [&] { CHECK (s.restoreState (s.saveState())); } } };
    auto fresh = p.set (102);
    for (const auto& [name, choose] : choices)
    {
        site.hold = true;
        s.playTone (fresh, 0, false, [&] (const juce::String&) { ++told; });
        CHECK_MSG (s.toneLoading() == 1020 && Site::wait ([&] { return site.waiting == 1; }), name);
        choose();
        CHECK_MSG (s.toneLoading() == 0, name);
        const auto want = s.capture().name;
        const auto amp = s.amp();
        site.hold = false;
        Site::wait ([&] { return site.waiting == 0; });
        App::pump (60);
        CHECK_MSG (told == 0 && s.capture().name == want && s.capture().tone.id != 102 && s.amp() == amp, name);
    }
    // Turning a knob is no other choice, and the last of several clicks counts.
    site.hold = true;
    s.playTone (fresh, 0, false, [&] (const juce::String&) { ++told; });
    s.playTone (fresh, 1, false, [&] (const juce::String&) { ++told; });
    s.set (Pid::outGain, -3.0f);
    site.hold = false;
    CHECK (Site::wait ([&] { return told == 1; }) && s.capture().model == 1021);
    App::pump (60);
    CHECK (told == 1 && s.capture().model == 1021);

    // Closed in the middle of it.
    site.files[1012] = variant ("A2", "third");
    site.hold = true;
    s.playTone (set, 2, false, {});
    CHECK (Site::wait ([&] { return site.waiting == 1; }));
    s.setTones (nullptr);
    CHECK (site.waiting == 0);
}

TEST (tone_belongs_to_presets_and_projects)
{
    Site site;
    juce::String id, project, text;
    std::vector<float> want;
    const auto level = [] (App& app) { return app.play (0.3, {}, 0.3f); };
    float loud = 0.0f;
    {
        Player p (site);
        site.signIn (p.tones());
        CHECK (p.play (p.set (101), 0).isEmpty());
        CHECK (p.session.savePreset ("From the site", {}).isEmpty() && ! p.session.presetModified());
        id = p.session.currentPreset()->id;
        text = p.session.currentPreset()->file.loadFileAsString();
        project = p.session.saveState();
        loud = level (p.app);
    }
    // The author's file is not passed on, but everybody can see whose it is.
    const auto v = juce::JSON::parse (text);
    CHECK (text.length() < 8000 && ! v.hasProperty ("nam") && (int) v["tone3000"]["tone"] == 101 && (int) v["tone3000"]["model"] == 1010
           && v["tone3000"]["creator"] == "low_end" && v["tone3000"]["license"] == "t3k" && ! text.contains ("a1"));

    const int asked = site.asked.size();
    {
        Player p (site); // the same computer: plays without the network
        CHECK (p.session.loadPreset (id).isEmpty() && ! p.session.presetModified() && p.session.captureInfo() && ! p.session.captureMissing());
        CHECK (p.session.capture().tone.title == "Old Valve Classic with 6x10");
        CHECK_NEAR (level (p.app), loud, 0.02 * loud);
        CHECK (p.session.restoreState (project));
        App::pump (50);
        CHECK (p.session.capture().model == 1010 && p.session.capture().tone.creator == "low_end" && ! p.session.captureMissing());
        CHECK (site.asked.size() == asked);
    }
    Session::captureFolder().deleteRecursively();
    {
        Player p (site); // another computer
        auto& s = p.session;
        CHECK (s.loadPreset (id).isEmpty() && s.captureMissing() && s.amp() == Chain::kCapture && ! s.on (Pid::cabOn));
        CHECK (s.savePreset ("Saved without it", {}).isEmpty() && s.currentPreset()->file.loadFileAsString().contains ("\"tone\": 101"));
        CHECK (s.loadPreset (id).isEmpty());
        s.set (Pid::cabOn, 1.0f);
        const auto steps = s.history().size();
        CHECK (p.play (p.set (101), 0, true).isEmpty() && ! s.captureMissing() && s.captureInfo() && s.on (Pid::cabOn) && s.history().size() == steps);
        s.set (Pid::cabOn, 0.0f);
        CHECK (! s.presetModified());
        CHECK_NEAR (level (p.app), loud, 0.02 * loud);
    }
    // Made by hand, and wrong.
    for (const char* bad : { R"("tone3000":7)", R"("tone3000":{})", R"("tone3000":{"tone":5,"file":"../../x.nam"})", R"("tone3000":{"tone":-5,"file":"00000000000000000000000000000000.nam"})" })
    {
        Player p (site);
        const auto file = Settings::folder().getChildFile ("hand.nyzyna");
        file.replaceWithText (juce::String (R"({"format":1,"name":"x","params":{"capture.on":1},)") + bad + "}");
        CHECK_MSG (p.session.importPreset (file).isEmpty() && p.session.capture().name.isEmpty() && ! p.session.captureMissing(), bad);
    }
}

TEST (tone_nothing_goes_online_by_itself)
{
    Site site;
    {
        auto t = site.client();
        site.signIn (*t);
    }
    site.asked.clear();
    Player p (site);
    std::unique_ptr<ui::Editor> e (static_cast<ui::Editor*> (p.app.processor.createEditorAndMakeActive()));
    for (const char* place : { "Pre Effects", "Amp", "Cabinet", "Equalizer", "Post Effects", "Settings", "Settings" })
        press (*e, place);
    p.session.setAmp (Chain::kCapture);
    frames (*e, 5);
    App::pump (200);
    CHECK (site.asked.isEmpty());
    p.app.processor.editorBeingDeleted (e.get());
}

/** The real network code against a little server on this computer. */
TEST (tone_network)
{
    struct Server final : juce::Thread
    {
        Server() : Thread ("server") { CHECK (listener.createListener (0, "127.0.0.1")); startThread(); }
        ~Server() override { stopThread (5000); }
        void run() override
        {
            while (! threadShouldExit())
            {
                if (listener.waitUntilReady (true, 50) != 1)
                    continue;
                std::unique_ptr<juce::StreamingSocket> s (listener.waitForNextConnection());
                juce::MemoryBlock all;
                char part[4096];
                for (int n; ! threadShouldExit() && s->waitUntilReady (true, 300) == 1 && (n = s->read (part, sizeof (part), false)) > 0;)
                {
                    all.append (part, (size_t) n);
                    const auto t = all.toString();
                    if (t.contains ("\r\n\r\n") && (t.startsWith ("GET") || t.endsWith ("b=2%26")))
                        break;
                }
                const auto t = all.toString();
                {
                    const juce::ScopedLock sl (lock);
                    got = t;
                }
                juce::String r = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
                if (t.contains ("/moved"))   r = "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:1/elsewhere\r\nContent-Length: 0\r\n\r\n";
                if (t.contains ("/refused")) r = "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Bearer\r\nContent-Length: 2\r\n\r\nno";
                if (t.contains ("/broken"))  r = "HTTP/1.1 200 OK\r\nContent-Length: 500\r\n\r\nhalf";
                if (t.contains ("/hangs"))   { while (! threadShouldExit() && ! release) sleep (5); }
                s->write (r.toRawUTF8(), (int) r.getNumBytesAsUTF8());
            }
        }
        juce::String seen() { const juce::ScopedLock sl (lock); return got; }
        juce::StreamingSocket listener;
        juce::CriticalSection lock;
        juce::String got;
        std::atomic<bool> release { false };
    } server;
    const auto at = [&] (const char* path) { return "http://127.0.0.1:" + juce::String (server.listener.getBoundPort()) + path; };
    const auto net = Tone3000::network();
    auto a = net->send ({ at ("/x?q=a%20%26b&n=1"), {}, "secret", 100 });
    CHECK (a.status == 200 && a.data.toString() == "hello");
    CHECK (server.seen().startsWith ("GET /x?q=a%20%26b&n=1 ") && server.seen().contains ("Authorization: Bearer secret"));
    a = net->send ({ at ("/form"), "a=1&b=2%26", {}, 100 });
    CHECK (a.status == 200 && server.seen().startsWith ("POST /form ") && server.seen().endsWith ("a=1&b=2%26") && server.seen().contains ("application/x-www-form-urlencoded") && ! server.seen().contains ("Authorization"));
    a = net->send ({ at ("/moved"), {}, "secret", 100 });
    CHECK (a.status == 302 && a.location == "http://127.0.0.1:1/elsewhere");
    CHECK (net->send ({ at ("/refused"), {}, "secret", 100 }).status == 401);
    CHECK (net->send ({ at ("/x"), {}, {}, 4 }).status == Tone3000::kTooLarge);
    CHECK (net->send ({ at ("/broken"), {}, {}, 1000 }).status == 0);
    CHECK (net->send ({ "http://127.0.0.1:1/", {}, {}, 1000 }).status == 0);
    std::atomic<bool> back { false };
    std::thread waits ([&] { CHECK (net->send ({ at ("/hangs"), {}, {}, 1000 }).status == 0); back = true; });
    juce::Thread::sleep (300);
    CHECK (! back);
    const auto started = juce::Time::getMillisecondCounter();
    net->cancel();
    waits.join();
    CHECK_MSG (juce::Time::getMillisecondCounter() - started < 3000, juce::Time::getMillisecondCounter() - started);
    server.release = true;
}

/** NYZ_ONLINE=1: the parts of the real site that need no account. */
TEST (tone_real_site)
{
    if (juce::SystemStats::getEnvironmentVariable ("NYZ_ONLINE", {}) != "1")
    {
        INFO ("skipped, NYZ_ONLINE is not 1");
        return;
    }
    const auto net = Tone3000::network();
    const auto a = net->send ({ "https://www.tone3000.com/api/v1/tones/trending?gear=amp", {}, {} });
    CHECK_MSG (a.status == 200, a.status);
    const auto v = juce::JSON::parse (a.data.toString());
    CHECK (v["data"].size() > 0 && v["data"][0]["format"] == "nam");
    CHECK (net->send ({ "https://www.tone3000.com/api/v1/tones/search?query=bass", {}, "nonsense" }).status == 401);
    CHECK (net->send ({ "https://www.tone3000.com/api/v1/oauth/token", "grant_type=refresh_token&refresh_token=x&client_id=t3k_pub_x", {} }).status == 400);
    Tone3000 t;
    Tone3000::Tone tone;
    tone.id = 1;
    tone.picture = v["data"][0]["images"][0].toString();
    t.picture (tone);
    CHECK (Site::wait ([&] { return t.picture (tone).isValid(); }, 15000));
    const auto photo = t.picture (tone);
    int light = 0;
    for (int y = 0; y < photo.getHeight(); y += 8)
        for (int x = 0; x < photo.getWidth(); x += 8)
            light = juce::jmax (light, (int) (100.0f * photo.getPixelAt (x, y).getBrightness()));
    CHECK_MSG (light > 20, light);
    INFO (photo.getWidth() << " x " << photo.getHeight() << ", brightest " << light << " %");
}

namespace
{
    struct Screen
    {
        explicit Screen (App& a) : editor (static_cast<ui::Editor*> (a.processor.createEditorAndMakeActive()))
        {
            editor->setWindowSize (2);
            CHECK (a.session.loadPreset (a.session.presets().front().id).isEmpty()); // Warm Clean
            show();
        }
        ~Screen()
        {
            App::pump (20);
            editor->getAudioProcessor()->editorBeingDeleted (editor.get());
        }
        void show() { frames (*editor, 3); }
        void save (const char* name) { show(); savePicture (*editor, name); }
        bool has (const char* name) { return find (*editor, name) != nullptr; }
        bool click (const char* name) { const bool ok = press (*editor, name); show(); return ok; }
        juce::Component* tab() { return find (*editor, "TONE3000 tab"); }
        ui::List* list (const char* name) { return dynamic_cast<ui::List*> (find (*editor, name)); }
        void write (const char* field, const char* text)
        {
            auto* e = dynamic_cast<juce::TextEditor*> (find (*editor, field));
            CHECK_MSG (e != nullptr, field);
            if (e == nullptr)
                return;
            e->setText (names::u8 (text), true);
            App::pump (10);
            if (e->onReturnKey)
                e->onReturnKey();
            show();
        }
        std::unique_ptr<ui::Editor> editor;
    };
}

TEST (tone_tab)
{
    Site site;
    site.sets.insert (site.sets.begin(), { 106, "A very long name of a tone: Old Valve 1998 into 8x10 with three microphones and a DI, all channels, every knob", "amp-cab", { 40, 0, 0 } });
    for (int i = 0; i < 6; ++i)
        site.sets.push_back ({ 110 + i, "Valve Combo " + juce::String (1960 + i), i % 2 == 0 ? "pedal" : "amp", { 1 + i, 0, 0 } });
    Player p (site);
    auto& s = p.session;
    Screen w (p.app);
    CHECK (w.click ("Preset: Warm Clean") && w.has ("My presets") && w.has ("Search presets") && ! w.has ("TONE3000 tab"));
    w.save ("tone_my_presets");
    CHECK (w.click ("TONE3000") && w.tab() != nullptr && ! w.has ("Search presets") && w.has ("Key of TONE3000"));
    w.save ("tone_no_key");
    w.write ("Key of TONE3000", "t3k_cs_secret");
    w.save ("tone_secret_key");
    CHECK (w.has ("Key of TONE3000") && dynamic_cast<juce::TextEditor*> (find (*w.editor, "Key of TONE3000"))->isEmpty());
    w.write ("Key of TONE3000", "t3k_pub_test");
    w.save ("tone_signed_out");
    CHECK (w.has ("Sign in") && w.has ("Use another key") && site.asked.isEmpty());
    CHECK (w.click ("Sign in") && w.has ("Cancel") && w.has ("Open the page again"));
    w.save ("tone_waiting");
    CHECK (w.click ("Cancel") && w.has ("Sign in") && w.click ("Sign in"));
    s.set (Pid::odOn, 1.0f);
    site.knock ("/callback?code=good&state=" + site.sent ("state"));

    // the popular ones come by themselves
    const auto rows = [&] (const char* name) { auto* l = w.list (name); return l != nullptr && l->count ? l->count() : -1; };
    CHECK (Site::wait ([&] { return rows ("Sets on TONE3000") == 9; }) && w.has ("Sign out") && w.has ("Next page"));
    App::pump (300);
    for (int size = 0; size < 5; ++size)
    {
        w.editor->setWindowSize (size);
        w.save (("tone_search_" + std::to_string (size)).c_str());
    }
    w.editor->setWindowSize (2);
    CHECK (w.click ("Next page") && Site::wait ([&] { return rows ("Sets on TONE3000") > 0; }) && site.count ("page=2") == 1);
    CHECK (w.click ("Previous page") && Site::wait ([&] { return rows ("Sets on TONE3000") > 0; }));
    CHECK (w.click ("Pedal") && Site::wait ([&] { return rows ("Sets on TONE3000") == 3; }));
    CHECK (w.click ("All") && Site::wait ([&] { return rows ("Sets on TONE3000") == 9; }));

    // typing asks once, after the last letter
    auto* field = dynamic_cast<juce::TextEditor*> (find (*w.editor, "Search TONE3000"));
    CHECK (field != nullptr);
    if (field == nullptr)
        return;
    const int asked = site.count ("/search");
    for (const char* text : { "o", "ol", "old", "old v", "old valve" })
    {
        field->setText (text, true);
        App::pump (40);
    }
    CHECK (Site::wait ([&] { return site.count ("/search") > asked; }) && Site::wait ([&] { return rows ("Sets on TONE3000") == 3; }));
    App::pump (900);
    CHECK (site.count ("/search") == asked + 1);
    w.write ("Search TONE3000", "nobody has this");
    App::pump (100);
    w.save ("tone_nothing");
    CHECK (rows ("Sets on TONE3000") == 0);
    site.online = false;
    w.write ("Search TONE3000", "valve");
    CHECK (Site::wait ([&] { return w.has ("Try again"); }));
    w.save ("tone_offline");
    site.online = true;
    CHECK (w.click ("Try again") && Site::wait ([&] { return rows ("Sets on TONE3000") > 0; }) && ! w.has ("Try again"));

    // a set: the first model plays, the others with a click
    auto* sets = w.list ("Sets on TONE3000");
    CHECK (sets != nullptr);
    if (sets == nullptr)
        return;
    CHECK (sets->name (1) == "Old Valve Classic with 6x10");
    sets->click (1, {}, 100);
    CHECK (Site::wait ([&] { return s.capture().model == 1010; }) && rows ("Models of this set") == 3 && ! s.on (Pid::cabOn) && s.on (Pid::odOn));
    App::pump (200);
    w.save ("tone_models");
    site.hold = true;
    w.list ("Models of this set")->click (2, {}, 100);
    CHECK (Site::wait ([&] { return site.waiting == 1; }));
    CHECK (p.app.play (0.2, {}, 0.3f) > 0.0f && s.capture().model == 1010); // the sound does not wait for the network
    w.save ("tone_loading");
    site.hold = false;
    CHECK (Site::wait ([&] { return s.capture().model == 1012; }));
    CHECK (w.has ("Back to Search") || w.has ("‹ Back to Search"));
    const int before = site.count ("/search");
    CHECK (w.click ("‹ Back to Search") && rows ("Sets on TONE3000") > 1 && site.count ("/search") == before); // the same list
    w.save ("tone_playing_in_list");
    w.list ("Sets on TONE3000")->click (0, {}, 100);
    CHECK (Site::wait ([&] { return s.capture().tone.id == 106; }));
    App::pump (200);
    w.save ("tone_long_names");

    CHECK (w.click ("Save as preset"));
    App::pump (60);
    CHECK (w.has ("Save Preset"));
    w.save ("tone_save");
    CHECK (press (*find (*w.editor, "Save Preset"), "Save") && s.currentPreset() != nullptr && s.currentPreset()->name.startsWith ("A very long name") && s.currentPreset()->name.length() <= 80);
    w.editor->showSection (1);
    App::pump (1200);
    w.save ("tone_capture_display");
    CHECK (find (*w.editor, "Capture display")->getDescription().contains ("by low_end"));
    CHECK (w.click ("Next Capture") && Site::wait ([&] { return s.capture().model == 1061; }));

    // the favourites, and out
    CHECK (w.click (("Preset: " + s.currentPreset()->name).toRawUTF8()) && w.click ("TONE3000") && w.has ("Sign out"));
    CHECK (w.click ("Favorites") && Site::wait ([&] { return rows ("Sets on TONE3000") == 1; }) && ! w.has ("Search TONE3000"));
    w.save ("tone_favorites");
    CHECK (w.click ("Sign out") && w.has ("Sign in") && ! w.has ("Sets on TONE3000"));
    CHECK (w.click ("My presets") && w.has ("Search presets") && w.click ("TONE3000") && w.click ("Close"));
}

TEST (tone_missing_model_comes_back)
{
    Site site;
    juce::String id;
    {
        Player p (site);
        site.signIn (p.tones());
        CHECK (p.play (p.set (101), 1).isEmpty() && p.session.savePreset ("Travels", {}).isEmpty());
        id = p.session.currentPreset()->id;
        p.tones().signOut();
    }
    CHECK (Session::captureFolder().deleteRecursively());
    Player p (site);
    auto& s = p.session;
    Screen w (p.app);
    CHECK (s.loadPreset (id).isEmpty());
    s.set (Pid::cabOn, 1.0f);
    w.editor->showSection (1);
    w.save ("tone_missing");
    CHECK (find (*w.editor, "Capture display")->getDescription().contains ("not on this computer") && ! w.has ("Load") && ! w.has ("Next Capture"));
    CHECK (w.click ("Get it from TONE3000") && w.has ("Sign in"));
    CHECK (w.click ("Sign in"));
    site.knock ("/callback?code=good&state=" + site.sent ("state"));
    CHECK (Site::wait ([&] { return ! s.captureMissing(); }) && s.capture().model == 1011 && s.on (Pid::cabOn)); // nothing but the model
    w.save ("tone_missing_done");
    CHECK (w.click ("Close"));

    // the model was taken out of the set: the player chooses, the sound stays
    CHECK (Session::captureFolder().deleteRecursively() && s.restoreState (s.saveState()) && s.captureMissing());
    site.sets[0].kinds[0] = 1;
    w.show();
    CHECK (w.click ("Get it from TONE3000"));
    CHECK (Site::wait ([&] { return w.has ("Models of this set"); }));
    App::pump (200);
    w.save ("tone_missing_gone");
    CHECK (s.captureMissing() && s.capture().model == 1011);
    CHECK (w.click ("Close"));
    site.sets.clear(); // and the whole set
    w.show();
    CHECK (w.click ("Get it from TONE3000") && Site::wait ([&] { return w.has ("Try again"); }));
    w.save ("tone_missing_set_gone");
    CHECK (s.captureMissing());
}

TEST (tone_closed_in_the_middle)
{
    Site site;
    for (int stage = 0; stage < 4; ++stage)
    {
        Player p (site);
        Screen w (p.app);
        CHECK (w.click ("Preset: Warm Clean") && w.click ("TONE3000"));
        if (stage == 0)
        {
            w.write ("Key of TONE3000", "t3k_pub_test");
            CHECK (w.click ("Sign in"));
            continue; // the window goes, and the program with it
        }
        if (stage == 1)
        {
            CHECK (w.click ("Sign in"));
            CHECK (w.click ("Close")); // only the panel: the sign-in goes on
            site.knock ("/callback?code=good&state=" + site.sent ("state"));
            CHECK (Site::wait ([&] { return p.tones().state() == S::signedIn; }));
            CHECK (w.click ("Preset: Warm Clean") && w.click ("TONE3000") && w.has ("Sign out"));
            CHECK (w.click ("Close")); // while it searches
            continue;
        }
        auto* sets = w.list ("Sets on TONE3000");
        CHECK (sets != nullptr && Site::wait ([&] { return sets->count() > 0; }));
        if (sets == nullptr)
            return;
        site.hold = true;
        sets->click (0, {}, 100);
        CHECK (Site::wait ([&] { return site.waiting == 1; }));
        if (stage == 2)
        {
            CHECK (w.click ("Close")); // the model still comes
            site.hold = false;
            CHECK (Site::wait ([&] { return p.session.capture().model == 1010; }));
        }
    }
    site.hold = false;
    CHECK (site.waiting == 0);
}

TEST (tone_in_the_settings)
{
    Site site;
    Player p (site);
    AudioHost host (p.app.processor);
    p.session.audio = &host;
    {
        Screen w (p.app);
        CHECK (w.click ("Settings") && w.has ("TONE3000 account"));
        w.save ("tone_settings_out");
        CHECK (site.asked.isEmpty());
        CHECK (w.click ("TONE3000 account"));
        App::pump (60);
        CHECK (w.tab() != nullptr);
        site.signIn (p.tones());
        CHECK (w.click ("Close") && w.click ("Settings"));
        w.save ("tone_settings_in");
        CHECK (w.click ("TONE3000 account") && p.tones().state() == S::signedOut && w.has ("TONE3000 account"));
    }
    p.session.audio = nullptr;
}
