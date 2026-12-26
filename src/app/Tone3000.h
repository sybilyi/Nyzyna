#pragma once
#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>
#include <juce_graphics/juce_graphics.h>
#include "Settings.h"

namespace nyz
{

/** The player's account at TONE3000: signs in, searches, lists and downloads models of amps.

    Nothing goes online before one of the functions below is called. Threads of its own do the waiting; everything here belongs
    to the message thread, answers come there too. Programs and plug-ins on one computer share the account.
*/
class Tone3000 final
{
public:
    static inline const juce::String kSite { "https://www.tone3000.com" },         // the only place that ever sees the token
                                     kPictures { "https://assets.tone3000.com/" }; // photos from elsewhere are not loaded

    // --- Network -------------------------------------------------------------------------------------------------------
    struct Request
    {
        juce::String address, form, bearer; // a form makes it a POST
        juce::int64 most = 4 << 20;
    };
    static constexpr int kTooLarge = -1;
    struct Answer
    {
        int status = 0;                     // of HTTP; 0: no connection
        juce::MemoryBlock data;
        juce::String location;              // where a redirect leads; nobody follows it by himself
    };
    /** Where answers come from. The tests have their own. */
    struct Source
    {
        virtual ~Source() = default;
        virtual Answer send (const Request&) = 0; // any thread, waits
        virtual void cancel() = 0;                // any thread: every send() that waits returns soon
    };
    static std::unique_ptr<Source> network();

    using Browser = std::function<bool (const juce::String& address)>;
    explicit Tone3000 (std::unique_ptr<Source> = {}, Browser = {});
    ~Tone3000();

    // --- Account -------------------------------------------------------------------------------------------------------
    enum class State { noKey, signedOut, waiting, signedIn }; // waiting: for the player, who signs in in the browser
    State state() const noexcept { return now; }
    juce::String user() const { return name; }
    juce::String problem() const { return trouble; }          // why there is no account any more or not yet
    /** The publishable key of the player, "t3k_pub_...". Returns what is wrong with it. An empty one forgets the old one. */
    juce::String setKey (const juce::String&);
    void signIn();
    void openPageAgain();
    void cancelSignIn();
    void signOut();
    /** Another program may have signed in or out meanwhile. */
    void look();
    juce::ChangeBroadcaster changes;

    // --- Catalogue -----------------------------------------------------------------------------------------------------
    /** One set of models, "tone" in the language of the site. id 0: none. */
    struct Tone
    {
        juce::int64 id = 0;
        juce::String title, gear, creator, license, page, picture;
        int models = 0, downloads = 0;
        std::array<int, 3> kinds {};                          // models of architecture A2, A1 and custom
        bool hasCabinet() const { return gear == "amp-cab" || gear == "full-rig"; }
    };
    struct Model { juce::int64 id = 0; juce::String name, address; };
    struct Set { Tone tone; std::vector<Model> models; };

    static juce::String gearName (const juce::String& gear);
    static juce::String licenseName (const juce::String&);
    /** What a preset or project remembers of a set. */
    static juce::var toVar (const Tone&);
    static Tone fromVar (const juce::var&);

    enum class Shelf { search, favorites, downloaded, created };
    struct Query
    {
        Shelf shelf = Shelf::search;
        juce::String text, gear;                              // empty: everything
        int page = 1;
        int kind = -1;                                        // Page::kind of the first page, for the next ones
    };
    struct Page { std::vector<Tone> tones; int page = 1, pages = 1, total = 0, kind = 0; };

    template <typename T> struct Result { juce::String error; T value {}; };
    template <typename T> using Done = std::function<void (const Result<T>&)>;

    void find (const Query&, Done<Page>);
    void open (const Tone&, Done<Set>);                       // an id is enough
    void download (const Model&, juce::int64 most, Done<juce::MemoryBlock>);

    /** The photo when it is here already; otherwise it is fetched once and `pictures` fires. */
    juce::Image picture (const Tone&);
    /** The photo of the set that plays stays on the disk, so that it is there without a network. */
    void keepPicture (const Tone&);
    static juce::File keptPicture (juce::int64 tone) { return folder().getChildFile (juce::String (tone) + ".jpg"); }
    juce::ChangeBroadcaster pictures;

private:
    struct Account { juce::String access, refresh, name; juce::int64 expires = 0; };
    class Door;

    static juce::File folder() { return Settings::folder().getChildFile ("TONE3000"); }
    static juce::File accountFile() { return folder().getChildFile ("account.dat"); }
    static std::optional<Account> readAccount();
    static bool writeAccount (const Account&);

    template <typename T> void ask (std::function<Result<T>()>, Done<T>);
    void settle();
    juce::String key() const { const juce::ScopedLock sl (keyLock); return client; }

    // on the threads
    Answer fetch (Request) const;
    Answer get (const juce::String& address, juce::int64 most = 4 << 20);
    juce::String token (const juce::String& refused, int& problem);
    juce::String redeem (const juce::String& code, const juce::String& verifier, const juce::String& back);
    static juce::String errorText (int status);
    Answer photo (const Tone&, juce::Image&) const;

    juce::SharedResourcePointer<Settings> settings;
    std::unique_ptr<Source> source;
    Browser browser;
    juce::CriticalSection keyLock;
    juce::String client;
    State now = State::noKey;
    juce::String name, trouble;
    std::unique_ptr<Door> door;
    int doors = 0;
    std::atomic<int> epoch { 0 };                             // counts sign-outs: a token that arrives later is thrown away
    std::map<juce::String, juce::Image> images;
    juce::ThreadPool work { 2 }, gallery { 3 };

    JUCE_DECLARE_WEAK_REFERENCEABLE (Tone3000)
    JUCE_DECLARE_NON_COPYABLE (Tone3000)
};

} // namespace nyz
