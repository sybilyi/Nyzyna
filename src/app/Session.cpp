#include "Session.h"
#include "../dsp/WavIr.h"
#include <Assets.h>
#include <juce_cryptography/juce_cryptography.h>

namespace nyz
{

using names::u8;

namespace
{
    constexpr int kFormat = 1;
    constexpr int kMaxSteps = 200;
    constexpr int kFirstAction = 1000;

    /** Belong to the player's setup, not to a sound. */
    bool inPresets (int pid) noexcept { return pid != Pid::bypass && pid != Pid::inputStereo; }

    // Packed MIDI rule or message: used 1 | type 2 | channel 5 | number 7 | mode 1 | target 16
    std::uint32_t pack (int type, int channel, int number, int mode, int target) noexcept
    {
        return 0x80000000u | (std::uint32_t) type << 29 | (std::uint32_t) channel << 24 | (std::uint32_t) number << 17
             | (std::uint32_t) mode << 16 | (std::uint32_t) target;
    }

    juce::var parseObject (const juce::String& text)
    {
        juce::var v;
        return juce::JSON::parse (text, v).wasOk() && v.isObject() ? v : juce::var();
    }

    juce::String text (const juce::var& v, const char* key, int longest = 200) { return v[key].toString().substring (0, longest); }

    /** The same contents give the same name, so a file is kept only once. */
    juce::String storedName (int slot, const juce::MemoryBlock& data)
    {
        return juce::MD5 (data).toHexString() + (slot == Session::kCaptureFile ? ".nam" : ".wav");
    }

    /** The reference that stands for a model of TONE3000. */
    juce::var linkOf (const Session::UserFile& f)
    {
        auto v = Tone3000::toVar (f.tone);
        v.getDynamicObject()->setProperty ("model", f.model);
        return v;
    }

    void readLink (const juce::var& v, Session::UserFile& f)
    {
        f.tone = Tone3000::fromVar (v);
        f.model = f.tone.id != 0 ? juce::jmax ((juce::int64) 0, (juce::int64) v["model"]) : 0;
    }
}

const std::array<Session::Action, 4> Session::kActions { {
    { "action.presetNext", "Next Preset" },
    { "action.presetPrevious", "Previous Preset" },
    { "action.tap", "Tap Tempo" },
    { "action.tuner", "Tuner Mute" },
} };

Session::Session (Chain& c, std::array<Parameter*, Pid::count> p) : chain (c), params (p)
{
    rescanPresets();
    steps.push_back ({ "Start", juce::Time::getCurrentTime(), values(), userFiles, {} });
    startTimerHz (30);
}

Session::~Session() { stopTimer(); }

Values Session::values() const noexcept
{
    Values v;
    for (int i = 0; i < Pid::count; ++i)
        v[i] = get (i);
    return v;
}

// --- Editing ---------------------------------------------------------------------------------------------------------

void Session::begin (std::vector<int> pids)
{
    end();
    gesture = std::move (pids);
    before = values();
    for (const int pid : gesture)
        params[(size_t) pid]->beginChangeGesture();
}

void Session::drag (int pid, float value)
{
    if (value != get (pid))
        params[(size_t) pid]->set (value);
}

void Session::end (int pid)
{
    if (std::find (gesture.begin(), gesture.end(), pid) != gesture.end())
        end();
}

void Session::end (const juce::String& wanted)
{
    juce::String what;
    for (const int pid : std::exchange (gesture, {}))
    {
        params[(size_t) pid]->endChangeGesture();
        if (get (pid) != before[pid])
            what << (what.isEmpty() ? names::full (pid) : ", " + names::shortName (pid)) << "  " << names::value (pid, get (pid));
    }
    if (what.isNotEmpty())
        push (wanted.isNotEmpty() ? wanted : what);
}

void Session::set (int pid, float value)
{
    begin (pid);
    drag (pid, value);
    end (pid);
}

void Session::set (const std::vector<std::pair<int, float>>& all, const juce::String& text)
{
    std::vector<int> pids;
    for (auto& [pid, value] : all)
        pids.push_back (pid);
    begin (std::move (pids));
    for (auto& [pid, value] : all)
        drag (pid, value);
    end (text);
}

void Session::setLocked (int pid, bool shouldLock)
{
    {
        const juce::ScopedLock sl (lock);
        locks[(size_t) pid] = shouldLock;
    }
    tellHost();
    changed();
}

// --- History ---------------------------------------------------------------------------------------------------------

void Session::push (const juce::String& what)
{
    steps.resize ((size_t) current + 1);
    steps.push_back ({ what, juce::Time::getCurrentTime(), values(), userFiles, presetId });
    if ((int) steps.size() > kMaxSteps)
        steps.erase (steps.begin());
    current = (int) steps.size() - 1;
    changed();
}

void Session::goTo (int step)
{
    if (step < 0 || step >= (int) steps.size() || step == current)
        return;
    current = step;
    ++wish;
    const auto& s = steps[(size_t) step];
    apply (s.values, s.files, false);
    if (s.presetId != presetId)
    {
        {
            const juce::ScopedLock sl (lock);
            presetId = s.presetId;
        }
        readCurrentPreset();
    }
    changed();
}

void Session::apply (const Values& v, const UserFiles& files, bool respectLocks)
{
    for (int i = 0; i < Pid::count; ++i)
    {
        if ((respectLocks && locks[(size_t) i]) || v[i] == get (i))
            continue;
        params[(size_t) i]->beginChangeGesture();
        params[(size_t) i]->set (v[i]);
        params[(size_t) i]->endChangeGesture();
    }
    constexpr int owner[] { Pid::micASource, Pid::micBSource, Pid::capOn };
    for (int s = 0; s < (int) files.size(); ++s)
        if (! (files[(size_t) s] == ir (s)) && ! (respectLocks && locks[(size_t) owner[s]]))
        {
            setFile (s, files[(size_t) s]);
            tellHost();
        }
}

// --- Saving ----------------------------------------------------------------------------------------------------------

juce::var Session::toVar (const Values& v)
{
    auto* o = new juce::DynamicObject();
    for (int i = 0; i < Pid::count; ++i)
        o->setProperty (kParams[(size_t) i].id, (double) v[i]);
    return o;
}

void Session::fromVar (const juce::var& from, Values& v)
{
    for (int i = 0; i < Pid::count; ++i)
        if (const auto x = from[juce::Identifier (kParams[(size_t) i].id)]; x.isDouble() || x.isInt() || x.isInt64() || x.isBool())
            if (const auto f = (float) (double) x; isFinite (f))
                v[i] = kParams[(size_t) i].legal (f);

    // Up to version 1.1.0 a pedal could be taken off the board. It made no sound then, so now it is switched off.
    for (const int i : { Pid::compOn, Pid::awahOn, Pid::dwahOn, Pid::octOn, Pid::odOn, Pid::fuzzOn, Pid::chorusOn, Pid::delayOn, Pid::reverbOn })
        if (const auto x = from[juce::Identifier (juce::String (kParams[(size_t) i].id).upToLastOccurrenceOf (".", false, false) + ".in")]; ! x.isVoid() && ! (bool) x)
            v[i] = 0.0f;
}

juce::String Session::saveState() const
{
    const juce::ScopedLock sl (lock);
    auto* o = new juce::DynamicObject();
    const juce::var root (o);
    o->setProperty ("format", kFormat);
    o->setProperty ("params", toVar (values()));

    juce::Array<juce::var> locked, files, midiList;
    for (int i = 0; i < Pid::count; ++i)
        if (locks[(size_t) i])
            locked.add (kParams[(size_t) i].id);
    o->setProperty ("locked", locked);

    for (auto& f : userFiles)
    {
        auto* e = new juce::DynamicObject();
        e->setProperty ("name", f.name);
        e->setProperty ("file", f.stored);
        if (f.origin.isNotEmpty())
            e->setProperty ("origin", f.origin);
        if (f.tone.id != 0)
            e->setProperty ("tone3000", linkOf (f));
        files.add (e);
    }
    o->setProperty ("nam", files.removeAndReturn (kCaptureFile));
    o->setProperty ("ir", files);
    o->setProperty ("preset", presetId);

    for (auto& r : rules)
    {
        auto* e = new juce::DynamicObject();
        e->setProperty ("channel", r.channel);
        e->setProperty ("type", r.type);
        e->setProperty ("number", r.number);
        e->setProperty ("target", r.target);
        e->setProperty ("mode", r.mode);
        midiList.add (e);
    }
    o->setProperty ("midi", midiList);

    o->setProperty ("tempo", tempo.load());
    o->setProperty ("signature", signature.load());
    o->setProperty ("clickSound", clickSound.load());
    o->setProperty ("clickVolume", (double) clickVolume.load());
    o->setProperty ("tunerReference", (double) tunerReference);
    const auto& strings = Tuner::kTunings[(size_t) tuning];
    o->setProperty ("tuning", juce::String (strings.count) + " " + u8 (strings.name));
    o->setProperty ("tunerInHertz", tunerInHertz);
    o->setProperty ("liveTuner", liveTuner);
    o->setProperty ("windowScale", (double) windowScale.load());
    return juce::JSON::toString (root);
}

bool Session::restoreState (const juce::String& json)
{
    const auto root = parseObject (json);
    if (! root["params"].isObject() || (int) root["format"] > kFormat)
        return false;

    Values v;
    fromVar (root["params"], v);
    for (int i = 0; i < Pid::count; ++i)
        params[(size_t) i]->store (v[i]);

    UserFiles files;
    ++wish;
    {
        const juce::ScopedLock sl (lock);
        locks.reset();
        if (auto* a = root["locked"].getArray())
            for (auto& id : *a)
                if (const int i = findParam (id.toString().toRawUTF8()); i >= 0)
                    locks[(size_t) i] = true;

        const auto read = [&] (int s, const juce::var& e)
        {
            files[(size_t) s] = { text (e, "name"), juce::File::createLegalFileName (text (e, "file")), {}, text (e, "origin", 2000), {}, 0 };
            readLink (e["tone3000"], files[(size_t) s]);
        };
        if (auto* a = root["ir"].getArray())
            for (int s = 0; s < juce::jmin (2, a->size()); ++s)
                read (s, (*a)[s]);
        read (kCaptureFile, root["nam"]);

        presetId = text (root, "preset");
        rules.clear();
        if (auto* a = root["midi"].getArray())
            for (auto& e : *a)
                if ((int) rules.size() < kMaxRules)
                    rules.push_back ({ juce::jlimit (0, 16, (int) e["channel"]), juce::jlimit (0, 2, (int) e["type"]),
                                       juce::jlimit (0, 127, (int) e["number"]), text (e, "target"), juce::jlimit (0, 1, (int) e["mode"]) });
        publishRules();

        const auto real = [&] (const char* key, double fallback, double lo, double hi)
        {
            const double x = root.hasProperty (key) ? (double) root[key] : fallback;
            return isFinite (x) ? juce::jlimit (lo, hi, x) : fallback;
        };
        tempo = real ("tempo", 120.0, 40.0, 240.0);
        signature = (int) real ("signature", 0, 0, (double) Metronome::kSignatures.size() - 1.0);
        clickSound = (int) real ("clickSound", 0, 0, (double) Metronome::kSounds.size() - 1.0);
        clickVolume = (float) real ("clickVolume", -12.0, -40.0, 0.0);
        tunerReference = (float) real ("tunerReference", 440.0, 420.0, 460.0);
        chain.tuner.setReference (tunerReference);
        tuning = 0;
        for (int i = 0; i < (int) Tuner::kTunings.size(); ++i)
            if (text (root, "tuning") == juce::String (Tuner::kTunings[(size_t) i].count) + " " + u8 (Tuner::kTunings[(size_t) i].name))
                tuning = i;
        chain.tuner.setTuning (tuning);
        tunerInHertz = root["tunerInHertz"];
        liveTuner = root["liveTuner"];
        const int listed = (int) real ("window", -1, -1, (double) kWindowSizes.size() - 1.0); // up to 1.4.1
        windowScale = (float) real ("windowScale", listed < 0 ? 0.0 : (double) kWindowSizes[(size_t) listed], 0.0, 10.0);
    }
    for (int s = 0; s < (int) files.size(); ++s)
        setFile (s, files[(size_t) s]);

    // The rest touches lists that only the message thread may use.
    auto finish = [ref = juce::WeakReference<Session> (this)]
    {
        if (auto* self = ref.get())
        {
            self->readCurrentPreset();
            self->steps.assign (1, { "Saved state opened", juce::Time::getCurrentTime(), self->values(), self->userFiles, self->presetId });
            self->current = 0;
            self->changed();
        }
    };
    if (juce::MessageManager::existsAndIsCurrentThread())
        finish();
    else
        juce::MessageManager::callAsync (finish);
    return true;
}

// --- Presets ---------------------------------------------------------------------------------------------------------

juce::File Session::presetFolder()
{
    const auto chosen = juce::SharedResourcePointer<Settings>()->file.getValue ("presetFolder");
    if (juce::File::isAbsolutePath (chosen) && juce::File (chosen).isDirectory())
        return juce::File (chosen);
    return standardPresetFolder();
}

bool Session::preparePresetFolder()
{
    const auto folder = presetFolder(), file = folder.getChildFile ("CLAUDE.md");
    if (! folder.createDirectory())
        return false;
    const juce::SharedResourcePointer<Settings> own;
    const auto text = juce::String::fromUTF8 (assets::CLAUDE_md, assets::CLAUDE_mdSize), there = file.loadFileAsString();
    // An older version is replaced, but never a file that somebody has edited.
    const bool ours = ! file.exists() || juce::String (there.hashCode64()) == own->file.getValue ("guide");
    if (there != text && ours && file.replaceWithData (assets::CLAUDE_md, (size_t) assets::CLAUDE_mdSize))
        own->file.setValue ("guide", juce::String (text.hashCode64()));
    return true;
}

juce::String Session::usePresetFolder (const juce::File& folder)
{
    const auto old = presetFolder();
    if (folder == old)
        return {};
    const auto trial = folder.getNonexistentChildFile ("nyzyna", ".tmp");
    if (! folder.createDirectory() || ! trial.create() || ! trial.deleteFile())
        return "Nyzyna cannot write to this folder. Choose another one.";
    for (const auto& f : old.findChildFiles (juce::File::findFiles, false, "*.nyzyna"))
        if (const auto target = folder.getChildFile (f.getFileName()); ! target.exists() && ! f.copyFileTo (target))
            return "Could not copy your presets into this folder.";
    settings->file.setValue ("presetFolder", folder == standardPresetFolder() ? juce::String() : folder.getFullPathName());
    preparePresetFolder();
    rescanIfChanged();
    return {};
}

juce::String Session::folderState()
{
    juce::StringArray all;
    for (const auto& f : presetFolder().findChildFiles (juce::File::findFiles, false, "*.nyzyna"))
        all.add (f.getFullPathName() + "|" + juce::String (f.getSize()) + "|" + juce::String (f.getLastModificationTime().toMilliseconds()));
    return all.joinIntoString ("\n");
}

bool Session::rescanIfChanged()
{
    if (folderState() == scanned)
        return false;
    rescanPresets();
    readCurrentPreset(); // the open one may be different now
    return true;
}

void Session::rescanPresets()
{
    scanned = folderState(); // before reading, so a file that is still being copied is read again
    presetList.clear();
    for (int i = 0; i < assets::namedResourceListSize; ++i)
    {
        const juce::String file = assets::originalFilenames[i];
        if (! file.endsWith (".nyzyna"))
            continue;
        int size = 0;
        const auto* data = assets::getNamedResource (assets::namedResourceList[i], size);
        const auto root = parseObject (juce::String::fromUTF8 (data, size));
        Preset p { "factory:" + file.upToLastOccurrenceOf (".", false, false), text (root, "name"), {}, true, {} };
        if (auto* a = root["tags"].getArray())
            for (auto& t : *a)
                p.tags.add (t.toString());
        presetList.push_back (std::move (p));
    }

    std::vector<Preset> own;
    for (const auto& f : presetFolder().findChildFiles (juce::File::findFiles, false, "*.nyzyna"))
    {
        const auto root = parseObject (f.loadFileAsString());
        if (! root["params"].isObject())
            continue;
        Preset p { f.getFileName(), text (root, "name"), {}, false, f };
        if (p.name.isEmpty())
            p.name = f.getFileNameWithoutExtension();
        if (auto* a = root["tags"].getArray())
            for (auto& t : *a)
                p.tags.add (t.toString().substring (0, 40));
        own.push_back (std::move (p));
    }
    std::sort (own.begin(), own.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
    presetList.insert (presetList.end(), own.begin(), own.end());
    changed();
}

const Session::Preset* Session::currentPreset() const
{
    const juce::ScopedLock sl (lock);
    for (auto& p : presetList)
        if (p.id == presetId)
            return &p;
    return nullptr;
}

bool Session::presetModified() const
{
    if (currentPreset() == nullptr)
        return false;
    for (int i = 0; i < Pid::count; ++i)
        if (inPresets (i) && ! locks[(size_t) i] && std::abs (get (i) - presetValues[i]) > 1.0e-4f * std::abs (presetValues[i]))
            return true;
    return ! (userFiles == presetFiles);
}

void Session::readCurrentPreset()
{
    presetValues = {};
    presetFiles = {};
    juce::String name;
    juce::StringArray tags;
    if (const auto* p = currentPreset())
        readPreset (textOf (*p), presetValues, presetFiles, name, tags);
}

void Session::setFavourite (const juce::String& id, bool yes)
{
    settings->file.change ([&]
    {
        auto all = favourites();
        all.removeEmptyStrings();
        all.removeString (id);
        if (yes)
            all.add (id);
        settings->file.setValue ("favourites", all.joinIntoString ("\n"));
    });
    changed();
}

juce::StringArray Session::allTags() const
{
    juce::StringArray all;
    for (auto& p : presetList)
        for (auto& t : p.tags)
            all.addIfNotAlreadyThere (t, true);
    all.sortNatural();
    return all;
}

juce::String Session::textOf (const Preset& p) const
{
    if (! p.factory)
        return p.file.loadFileAsString();
    for (int i = 0; i < assets::namedResourceListSize; ++i)
        if ("factory:" + juce::String (assets::originalFilenames[i]).upToLastOccurrenceOf (".", false, false) == p.id)
        {
            int size = 0;
            const auto* data = assets::getNamedResource (assets::namedResourceList[i], size);
            return juce::String::fromUTF8 (data, size);
        }
    return {};
}

juce::String Session::readPreset (const juce::String& json, Values& v, UserFiles& files, juce::String& name, juce::StringArray& tags) const
{
    const auto root = parseObject (json);
    if (! root["params"].isObject())
        return "The file is damaged or is not a Nyzyna preset.";
    if ((int) root["format"] > kFormat)
        return "This preset was saved by a newer version of the program.";
    fromVar (root["params"], v);
    name = text (root, "name", 80);
    if (auto* a = root["tags"].getArray())
        for (auto& t : *a)
            tags.add (t.toString().substring (0, 40));

    files = {};
    const auto unpack = [&] (int s, const juce::var& e)
    {
        juce::MemoryOutputStream data;
        if (text (e, "name").isEmpty() || ! juce::Base64::convertFromBase64 (data, e["data"].toString()) || data.getDataSize() == 0)
            return;
        const auto stored = storedName (s, data.getMemoryBlock());
        const auto file = folderOf (s).getChildFile (stored);
        if (! file.existsAsFile())
        {
            file.getParentDirectory().createDirectory();
            file.replaceWithData (data.getData(), data.getDataSize());
        }
        files[(size_t) s] = { text (e, "name"), stored, {}, {}, {}, 0 };
    };
    if (auto* a = root["ir"].getArray())
        for (int s = 0; s < juce::jmin (2, a->size()); ++s)
            unpack (s, (*a)[s]);
    unpack (kCaptureFile, root["nam"]);
    if (const auto link = root["tone3000"]; files[kCaptureFile].stored.isEmpty() && link.isObject())
    {
        UserFile f { text (link, "name"), text (link, "file"), {}, {}, {}, 0 };
        readLink (link, f);
        if (f.tone.id != 0 && f.stored.length() == 36 && f.stored.endsWith (".nam") && f.stored.substring (0, 32).containsOnly ("0123456789abcdef"))
            files[kCaptureFile] = f;
    }
    return {};
}

juce::String Session::presetJson (const juce::String& name, const juce::StringArray& tags) const
{
    auto* o = new juce::DynamicObject();
    const juce::var root (o);
    o->setProperty ("format", kFormat);
    o->setProperty ("name", name);
    juce::Array<juce::var> list;
    for (auto& t : tags)
        list.add (t);
    o->setProperty ("tags", list);

    auto sound = toVar (values());
    for (int i = 0; i < Pid::count; ++i)
        if (! inPresets (i))
            sound.getDynamicObject()->removeProperty (kParams[(size_t) i].id);
    o->setProperty ("params", sound);

    juce::Array<juce::var> files;
    for (int s = 0; s < (int) userFiles.size(); ++s)
    {
        const auto& f = userFiles[(size_t) s];
        auto* e = new juce::DynamicObject();
        juce::MemoryBlock data;
        if (f.tone.id != 0) // passing the model on is up to its author
        {
            const auto link = linkOf (f);
            link.getDynamicObject()->setProperty ("name", f.name);
            link.getDynamicObject()->setProperty ("file", f.stored);
            o->setProperty ("tone3000", link);
        }
        else if (f.stored.isNotEmpty() && folderOf (s).getChildFile (f.stored).loadFileAsData (data))
        {
            e->setProperty ("name", f.name);
            e->setProperty ("data", juce::Base64::toBase64 (data.getData(), data.getSize()));
        }
        files.add (e);
    }
    if (const auto model = files.removeAndReturn (kCaptureFile); model.hasProperty ("name"))
        o->setProperty ("nam", model);
    o->setProperty ("ir", files);
    return juce::JSON::toString (root);
}

juce::String Session::loadPreset (const juce::String& id)
{
    for (auto& p : presetList)
    {
        if (p.id != id)
            continue;
        Values v;
        UserFiles files;
        juce::String name;
        juce::StringArray tags;
        if (const auto error = readPreset (textOf (p), v, files, name, tags); error.isNotEmpty())
            return error;
        for (int i = 0; i < Pid::count; ++i)
            if (! inPresets (i))
                v[i] = get (i);
        ++wish;
        apply (v, files, true);
        presetValues = v;
        presetFiles = files;
        {
            const juce::ScopedLock sl (lock);
            presetId = id;
        }
        push ("Preset: " + p.name);
        return {};
    }
    return "This preset no longer exists.";
}

juce::File Session::presetFile (const juce::String& name)
{
    const auto fileName = juce::File::createLegalFileName (name.trim().substring (0, 80)).trimCharactersAtEnd (". ");
    return fileName.isEmpty() ? juce::File() : presetFolder().getChildFile (fileName + ".nyzyna");
}

juce::String Session::savePreset (const juce::String& wantedName, const juce::StringArray& tags)
{
    const auto name = wantedName.trim().substring (0, 80);
    if (name.isEmpty())
        return "Enter a name for the preset.";
    const auto file = presetFile (name);
    if (file == juce::File())
        return "This name cannot be used for a file.";
    return writePreset (file, name, tags);
}

juce::String Session::savePreset()
{
    const auto* p = currentPreset();
    if (p == nullptr || p->factory)
        return "Enter a name for the preset.";
    return writePreset (p->file, p->name, p->tags);
}

juce::String Session::writePreset (const juce::File& target, const juce::String& name, const juce::StringArray& tags)
{
    const auto file = target; // target may live in the list that is read again below
    if (! presetFolder().createDirectory())
        return "Could not create the preset folder.";
    if (! file.replaceWithText (presetJson (name, tags)))
        return "Could not write the file.";
    presetValues = values();
    presetFiles = userFiles;
    rescanPresets();
    {
        const juce::ScopedLock sl (lock);
        for (auto& p : presetList)
            if (p.file == file)
                presetId = p.id; // a file that was there before keeps its capitals
    }
    steps[(size_t) current].presetId = presetId; // undo comes back to this preset, not to the one before Save As
    return {};
}

juce::String Session::deletePreset (const juce::String& id)
{
    for (auto& p : presetList)
        if (p.id == id)
        {
            if (p.factory)
                return "Factory presets cannot be deleted.";
            if (! p.file.moveToTrash())
                return "Could not delete the file.";
            setFavourite (id, false);
            rescanPresets();
            return {};
        }
    return {};
}

juce::String Session::importPreset (const juce::File& file)
{
    Values v;
    UserFiles files;
    juce::String name;
    juce::StringArray tags;
    if (file.getSize() > 64 * 1024 * 1024)
        return "The file is too large for a preset.";
    const auto json = file.loadFileAsString();
    if (const auto error = readPreset (json, v, files, name, tags); error.isNotEmpty())
        return error;
    if (! presetFolder().createDirectory())
        return "Could not create the preset folder.";
    const auto target = presetFolder().getNonexistentChildFile (file.getFileNameWithoutExtension(), ".nyzyna", true);
    if (! target.replaceWithText (json))
        return "Could not write the file.";
    rescanPresets();
    return loadPreset (target.getFileName());
}

juce::String Session::exportPreset (const juce::File& file)
{
    const auto* p = currentPreset();
    return file.replaceWithText (presetJson (p != nullptr ? p->name : file.getFileNameWithoutExtension(), p != nullptr ? p->tags : juce::StringArray()))
               ? juce::String() : juce::String ("Could not write the file.");
}

void Session::stepPreset (int direction)
{
    rescanIfChanged();
    if (presetList.empty())
        return;
    const auto* p = currentPreset();
    const int size = (int) presetList.size();
    int at = p != nullptr ? (int) (p - presetList.data()) : (direction > 0 ? -1 : 0);
    for (int tries = 0; tries < size; ++tries) // one that cannot be read is passed over
    {
        at = (at + direction + size) % size;
        if (loadPreset (presetList[(size_t) at].id).isEmpty())
            return;
    }
}

// --- User IR ---------------------------------------------------------------------------------------------------------

void Session::setFile (int slot, const UserFile& wanted)
{
    UserFile f = wanted;
    f.error = {};
    if (slot == kCaptureFile)
    {
        AmpCapture::ModelPointer model;
        juce::MemoryBlock data;
        std::string error;
        if (f.stored.isEmpty())
            f = {};
        else if (! captureFolder().getChildFile (f.stored).loadFileAsData (data))
            f.error = f.tone.id != 0 ? "This model is not on this computer yet." : "NAM file not found. Please choose it again.";
        else if (model = AmpCapture::read (data.getData(), data.getSize(), error); model == nullptr)
            f.error = u8 (error.c_str());
        chain.capture.setModel (model);
        const juce::ScopedLock sl (lock);
        userFiles[kCaptureFile] = f;
        captureModel = model;
        return;
    }
    if (f.stored.isEmpty())
    {
        f = {};
        chain.cabinet.clearUserIr (slot);
    }
    else
    {
        juce::MemoryBlock wav;
        IrData data;
        std::string error;
        if (! irFolder().getChildFile (f.stored).loadFileAsData (wav))
            f.error = "IR file not found. Please choose it again.";
        else if (! parseWav (static_cast<const std::uint8_t*> (wav.getData()), wav.getSize(), data, error)
                 || ! chain.cabinet.setUserIr (slot, std::move (data.left), std::move (data.right), data.rate, error))
            f.error = juce::String::fromUTF8 (error.c_str());
    }
    const juce::ScopedLock sl (lock);
    userFiles[(size_t) slot] = f;
}

juce::String Session::loadIr (int slot, const juce::File& file)
{
    juce::MemoryBlock wav;
    if (file.getSize() > 200 * 1024 * 1024)
        return "The file is too large for an IR.";
    if (! file.loadFileAsData (wav))
        return "Could not read the file.";
    IrData data;
    std::string error;
    if (! parseWav (static_cast<const std::uint8_t*> (wav.getData()), wav.getSize(), data, error))
        return juce::String::fromUTF8 (error.c_str());

    // Our own copy, so the sound survives when the original is moved.
    const auto stored = storedName (slot, wav);
    if (! irFolder().createDirectory() || ! irFolder().getChildFile (stored).replaceWithData (wav.getData(), wav.getSize()))
        return "Could not copy the IR file.";

    const auto old = ir (slot);
    setFile (slot, { file.getFileNameWithoutExtension(), stored, {}, {}, {}, 0 });
    if (const auto problem = ir (slot).error; problem.isNotEmpty())
    {
        setFile (slot, old);
        return problem;
    }
    params[(size_t) (slot == 0 ? Pid::micASource : Pid::micBSource)]->set ((float) kIrSource);
    push (u8 (slot == 0 ? "IR A: " : "IR B: ") + file.getFileNameWithoutExtension());
    tellHost();
    return {};
}

void Session::clearIr (int slot)
{
    setFile (slot, {});
    push (u8 (slot == 0 ? "IR A removed" : "IR B removed"));
    tellHost();
}

// --- Nyzyna Capture --------------------------------------------------------------------------------------------------

std::optional<AmpCapture::Info> Session::captureInfo() const
{
    const juce::ScopedLock sl (lock);
    return captureModel != nullptr ? std::optional (AmpCapture::info (*captureModel)) : std::nullopt;
}

/** Our own copy, so the sound survives when the original goes. Returns what is wrong with the model. */
juce::String Session::storeCapture (const juce::MemoryBlock& data, juce::String& stored)
{
    std::string error;
    if (AmpCapture::read (data.getData(), data.getSize(), error) == nullptr)
        return u8 (error.c_str());
    stored = storedName (kCaptureFile, data);
    const auto own = captureFolder().getChildFile (stored);
    if (! captureFolder().createDirectory() || (! own.existsAsFile() && ! own.replaceWithData (data.getData(), data.getSize())))
        return "Could not copy the NAM file.";
    return {};
}

juce::String Session::loadCapture (const juce::File& file)
{
    juce::MemoryBlock data;
    if (file.getSize() > (juce::int64) AmpCapture::kMaxBytes) // before it is read into memory
        return "The file is larger than 10 MB. This is not a model of an amp.";
    if (! file.loadFileAsData (data))
        return "Could not read the file.";
    juce::String stored;
    if (const auto error = storeCapture (data, stored); error.isNotEmpty())
        return error;
    ++wish;
    end();
    setFile (kCaptureFile, { file.getFileNameWithoutExtension(), stored, {}, file.getFullPathName(), {}, 0 });
    params[Pid::capOn]->set (1.0f);
    push (u8 ("Capture: ") + file.getFileNameWithoutExtension());
    tellHost();
    return {};
}

void Session::clearCapture()
{
    ++wish;
    end();
    setFile (kCaptureFile, {});
    push ("Capture removed");
    tellHost();
}

juce::String Session::stepCapture (int direction)
{
    if (! canStepCapture())
        return {};
    const juce::File from (capture().origin);
    auto all = from.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.nam");
    all.addIfNotAlreadyThere (from); // it may have been moved since
    struct { static int compareElements (const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural (b.getFileName()); } } byName;
    all.sort (byName);
    const int size = all.size();
    juce::String problem;
    for (int k = 1, at = all.indexOf (from); k < size; ++k)
        if (problem = loadCapture (all[(at + direction * k % size + size) % size]); problem.isEmpty())
            return {};
    return problem;
}

void Session::setAmp (int wanted)
{
    if (wanted == amp())
        return;
    ++wish;
    const auto name = [] (int a) { return a == Chain::kCapture ? juce::String ("Nyzyna Capture") : names::value (Pid::ampSelect, (float) a); };
    const juce::String text = names::full (Pid::ampSelect) + "  " + name (wanted);
    if (wanted == Chain::kCapture)
        set ({ { Pid::capOn, 1.0f } }, text);
    else
        set ({ { Pid::capOn, 0.0f }, { Pid::ampSelect, (float) wanted } }, text);
}

// --- TONE3000 --------------------------------------------------------------------------------------------------------

Tone3000& Session::tones()
{
    if (online == nullptr)
        online = std::make_unique<Tone3000>();
    return *online;
}

void Session::playTone (const Tone3000::Set& set, int index, bool missing, Told told)
{
    if (! juce::isPositiveAndBelow (index, (int) set.models.size()))
        return;
    const auto model = set.models[(size_t) index];
    const int mine = ++wish;
    loading = { mine, model.id };
    toneSet = set;
    changed();

    const auto play = [this, set, model, mine, missing, told] (const juce::String& problem, const juce::MemoryBlock& data)
    {
        if (mine != wish)
            return; // too late
        loading = { -1, 0 };
        juce::String stored;
        const auto error = problem.isNotEmpty() ? problem : storeCapture (data, stored);
        if (error.isEmpty())
        {
            toneFiles[model.id] = stored;
            const auto old = capture();
            end();
            setFile (kCaptureFile, { model.name, stored, {}, {}, set.tone, model.id });
            if (missing && old.stored == stored && old.name == model.name)
                changed(); // the sound is the one that was open all the time
            else
            {
                params[Pid::capOn]->set (1.0f);
                if (! missing && old.tone.id != set.tone.id && ! locks[Pid::cabOn])
                    params[Pid::cabOn]->set (set.tone.hasCabinet() ? 0.0f : 1.0f);
                push ("TONE3000: " + model.name);
            }
            tellHost();
            tones().keepPicture (set.tone);
        }
        else
            changed();
        if (told)
            told (error);
    };

    juce::MemoryBlock had;
    if (const auto it = toneFiles.find (model.id); it != toneFiles.end() && captureFolder().getChildFile (it->second).loadFileAsData (had))
        play ({}, had);
    else
        tones().download (model, (juce::int64) AmpCapture::kMaxBytes, [play] (const Tone3000::Result<juce::MemoryBlock>& r) { play (r.error, r.value); });
}

void Session::stepTone (int direction, Told told)
{
    const auto now = capture();
    if (now.tone.id == 0)
        return;
    const auto step = [this, direction, told] (const Tone3000::Set& set)
    {
        const auto from = toneLoading() != 0 ? toneLoading() : capture().model;
        const int size = (int) set.models.size();
        int at = 0;
        for (int i = 0; i < size; ++i)
            if (set.models[(size_t) i].id == from)
                at = (i + direction + size) % size;
        if (size > 1)
            playTone (set, at, false, told);
    };
    if (toneSet.tone.id == now.tone.id)
        return step (Tone3000::Set (toneSet)); // playTone() writes the original
    if (tones().state() != Tone3000::State::signedIn)
    {
        if (told)
            told ("Sign in to TONE3000 first: Presets > TONE3000.");
        return;
    }
    const int mine = ++wish;
    tones().open (now.tone, [this, mine, step, told] (const Tone3000::Result<Tone3000::Set>& r)
    {
        if (mine != wish)
            return;
        if (r.error.isEmpty())
            step (r.value);
        else if (told)
            told (r.error);
    });
}

// --- Tempo and tuner -------------------------------------------------------------------------------------------------

void Session::setTempo (double x)
{
    x = juce::jlimit (40.0, 240.0, x);
    if (tempo.exchange (x) != x)
        tellHost();
    changed();
}

void Session::tapTempo()
{
    if (const auto t = tap.tap (juce::Time::getMillisecondCounterHiRes() * 0.001))
        setTempo (*t);
}

void Session::tapDelay()
{
    if (on (Pid::delaySync))
        tapTempo();
    else if (const auto t = tapForDelay.tap (juce::Time::getMillisecondCounterHiRes() * 0.001))
        set (Pid::delayTime, (float) (60000.0 / *t));
}

void Session::setTunerReference (float hz)
{
    hz = juce::jlimit (420.0f, 460.0f, hz);
    if (std::exchange (tunerReference, hz) != hz)
        tellHost();
    chain.tuner.setReference (tunerReference);
    changed();
}

void Session::setTuning (int index)
{
    index = juce::isPositiveAndBelow (index, (int) Tuner::kTunings.size()) ? index : 0;
    if (std::exchange (tuning, index) != index)
        tellHost();
    chain.tuner.setTuning (tuning);
    changed();
}

// --- MIDI ------------------------------------------------------------------------------------------------------------

juce::String Session::targetName (const juce::String& target)
{
    for (auto& a : kActions)
        if (target == a.id)
            return u8 (a.name);
    const int pid = findParam (target.toRawUTF8());
    return pid >= 0 ? names::full (pid) : target;
}

juce::String Session::messageName (int type, int number)
{
    return type == MidiRule::controller ? "CC " + juce::String (number) : type == MidiRule::note ? "Note " + juce::String (number) : "Program " + juce::String (number + 1);
}

void Session::setMidiRules (std::vector<MidiRule> r)
{
    {
        const juce::ScopedLock sl (lock);
        rules = std::move (r);
        if ((int) rules.size() > kMaxRules)
            rules.resize (kMaxRules);
        publishRules();
    }
    tellHost();
    changed();
}

void Session::publishRules()
{
    for (size_t i = 0; i < liveRules.size(); ++i)
    {
        std::uint32_t packed = 0;
        if (i < rules.size())
        {
            int target = findParam (rules[i].target.toRawUTF8());
            for (size_t a = 0; a < kActions.size(); ++a)
                if (rules[i].target == kActions[a].id)
                    target = kFirstAction + (int) a;
            if (target >= 0)
                packed = pack (rules[i].type, rules[i].channel, rules[i].number, rules[i].mode, target);
        }
        liveRules[i].store (packed, std::memory_order_relaxed);
    }
}

void Session::learn (const juce::String& target)
{
    learnTarget = target;
    seenMidi = midiCount.load();
    changed();
}

void Session::removeMidi (const juce::String& target)
{
    auto r = rules;
    std::erase_if (r, [&] (auto& x) { return x.target == target; });
    setMidiRules (std::move (r));
}

juce::String Session::lastMidiText() const
{
    const auto m = lastMidi.load();
    if (m == 0)
        return {};
    const int type = (int) (m >> 29) & 3, channel = (int) (m >> 24) & 31, number = (int) (m >> 17) & 127, value = (int) m & 127;
    return messageName (type, number) + (type == MidiRule::controller ? " = " + juce::String (value) : juce::String()) + ", channel " + juce::String (channel);
}

void Session::midi (const juce::MidiMessage& m) noexcept
{
    int type, number, value;
    if (m.isController())            { type = MidiRule::controller; number = m.getControllerNumber(); value = m.getControllerValue(); }
    else if (m.isNoteOn())           { type = MidiRule::note; number = m.getNoteNumber(); value = m.getVelocity(); }
    else if (m.isNoteOff())          { type = MidiRule::note; number = m.getNoteNumber(); value = 0; }
    else if (m.isProgramChange())    { type = MidiRule::program; number = m.getProgramChangeNumber(); value = 127; }
    else                             return;

    const int channel = m.getChannel();
    if (value > 0)
    {
        lastMidi.store (pack (type, channel, number, 0, value), std::memory_order_relaxed);
        midiCount.fetch_add (1, std::memory_order_release);
    }

    bool used = false;
    for (size_t i = 0; i < liveRules.size(); ++i)
    {
        const auto r = liveRules[i].load (std::memory_order_relaxed);
        if (r == 0 || (int) ((r >> 29) & 3) != type || (int) ((r >> 17) & 127) != number)
            continue;
        if (const int wanted = (int) (r >> 24) & 31; wanted != 0 && wanted != channel)
            continue;
        used = true;

        const bool press = (r >> 16) & 1;
        const int target = (int) (r & 0xffff);
        const bool down = value >= 64 || (type == MidiRule::note && value > 0);
        const bool edge = type == MidiRule::program || (down && ! pressed[i]);
        pressed[i] = down;

        if (target >= kFirstAction)
        {
            if (edge)
                actions[(size_t) (target - kFirstAction)].fetch_add (1, std::memory_order_relaxed);
            continue;
        }
        auto& p = *params[(size_t) target];
        if (press || type == MidiRule::program)
        {
            if (! edge)
                continue;
            const auto next = p.plain() + 1.0f;                // switches flip, choices step through
            p.store (next > p.info.max ? p.info.min : next);
        }
        else
            p.store (p.info.fromKnob (value / 127.0));
        touched[(size_t) target].store (true, std::memory_order_release);
    }
    if (type == MidiRule::program && ! used)
        programWanted.store (number, std::memory_order_relaxed);
}

void Session::timerCallback()
{
    for (int i = 0; i < Pid::count; ++i)
        if (touched[(size_t) i].exchange (false, std::memory_order_acquire))
        {
            auto& p = *params[(size_t) i];
            p.beginChangeGesture();
            p.set (p.plain());
            p.endChangeGesture();
        }

    if (learnTarget.isNotEmpty() && midiCount.load (std::memory_order_acquire) != seenMidi)
    {
        const auto m = lastMidi.load();
        const int pid = findParam (learnTarget.toRawUTF8());
        MidiRule r;
        r.type = (int) (m >> 29) & 3;
        r.channel = (int) (m >> 24) & 31;
        r.number = (int) (m >> 17) & 127;
        r.target = learnTarget;
        r.mode = pid < 0 || kParams[(size_t) pid].isStepped() ? MidiRule::press : MidiRule::follow;
        auto all = rules;
        std::erase_if (all, [&] (auto& x) { return x.target == r.target; });
        all.push_back (r);
        learnTarget = {};
        setMidiRules (std::move (all));
    }

    if (actions[0].exchange (0) > 0) stepPreset (1);
    if (actions[1].exchange (0) > 0) stepPreset (-1);
    if (actions[2].exchange (0) > 0) tapTempo();
    if (actions[3].exchange (0) % 2 != 0) { tunerMute = ! tunerMute.load(); changed(); }
    if (const int p = programWanted.exchange (-1); p >= 0 && p < (int) presetList.size())
        loadPreset (presetList[(size_t) p].id);
}

} // namespace nyz
