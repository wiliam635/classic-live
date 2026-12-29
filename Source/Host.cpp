#include "Host.h"
#include <thread>
#include <juce_audio_processors/format/juce_AudioPluginFormatManagerHelpers.h>

namespace cl
{
Host::Host()
{
    juce::addDefaultFormatsToManager (formats);
    if (auto xml = juce::parseXML (listFile()))
        known.recreateFromXml (*xml);
}

juce::File Host::dataFolder()
{
    auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
   #if JUCE_MAC
    base = base.getChildFile ("Application Support");
   #endif
    auto folder = base.getChildFile ("Classic Live");
    folder.createDirectory();
    return folder;
}

void Host::saveKnownList() const
{
    if (auto xml = known.createXml())
        xml->writeTo (listFile());
}

bool Host::runScanChild (const juce::StringArray& args)
{
    const int at = args.indexOf ("--scan");
    if (at < 0 || args.size() < at + 4) return false;

    juce::AudioPluginFormatManager manager;
    juce::addDefaultFormatsToManager (manager);
    for (auto* format : manager.getFormats())
    {
        if (format->getName() != args[at + 1]) continue;
        juce::OwnedArray<juce::PluginDescription> found;
        format->findAllTypesForFile (found, args[at + 2]);
        juce::XmlElement xml ("found");
        for (auto* d : found)
            xml.addChildElement (d->createXml().release());
        xml.writeTo (juce::File (args[at + 3]));
        return true;
    }
    return false;
}

void Host::createSlot (const juce::PluginDescription& desc, const juce::MemoryBlock& state,
                       double rate, int block, Created callback)
{
    auto finish = [desc, state, callback] (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& error)
    {
        auto slot = std::make_unique<Slot>();
        slot->desc = desc;
        if (plugin != nullptr)
        {
            plugin->disableNonMainBuses();
            if (state.getSize() > 0)
                plugin->setStateInformation (state.getData(), (int) state.getSize());
            slot->plugin = std::move (plugin);
        }
        else
            slot->missingState = state;
        callback (std::move (slot), error);
    };

    formats.createPluginInstanceAsync (desc, rate, block, finish);
}

//==============================================================================
PluginScanner::PluginScanner (Host& h, juce::String file) : juce::Thread ("scan"), host (h), singleFile (std::move (file)) {}
PluginScanner::~PluginScanner() { stopThread (-1); }   // os filhos são encerrados em até 30 ms

bool PluginScanner::scan (juce::AudioPluginFormat& format, const juce::String& id)
{
    const auto self = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    juce::TemporaryFile result (".xml");
    juce::ChildProcess child;
    if (! child.start (juce::StringArray { self.getFullPathName(), "--scan", format.getName(),
                                           id, result.getFile().getFullPathName() }, 0))
        return false;

    // um WaveShell contém centenas de plug-ins e demora muito mais
    const auto limit = id.containsIgnoreCase ("WaveShell") ? 1800000u : 120000u;
    const auto deadline = juce::Time::getMillisecondCounter() + limit;
    while (child.isRunning() && juce::Time::getMillisecondCounter() < deadline && ! threadShouldExit())
        juce::Thread::sleep (30);
    if (child.isRunning()) child.kill();

    auto xml = juce::parseXML (result.getFile());
    if (xml == nullptr) return false;
    for (auto* e : xml->getChildIterator())
    {
        juce::PluginDescription d;
        if (d.loadFromXml (*e))
        {
            host.known.addType (d);
            const juce::ScopedLock sl (resultLock);
            results.add (d);
        }
    }
    return true;
}

void PluginScanner::work (const std::vector<Item>& items, int threads)
{
    std::atomic<size_t> next { 0 };
    auto job = [this, &items, &next]
    {
        for (size_t i; (i = next++) < items.size() && ! threadShouldExit();)
        {
            const auto& item = items[i];
            const auto shortName = item.format->getNameOfPluginFromIdentifier (item.id);
            {
                const juce::ScopedLock sl (resultLock);
                if (onProgress)
                    onProgress (juce::String (++done) + "/" + juce::String (total) + "  "
                                + item.format->getName() + ": " + shortName);
            }
            const bool ok = scan (*item.format, item.id);
            const juce::ScopedLock sl (resultLock);
            if (! ok) failures.add (shortName);
            else host.saveKnownList();   // grava a cada plug-in: fechar o app não perde a busca
        }
    };

    std::vector<std::thread> pool;
    for (int t = 1; t < threads; ++t)
        pool.emplace_back (job);
    job();
    for (auto& t : pool)
        t.join();
}

void PluginScanner::run()
{
    // ordem: VST3, depois Audio Unit; os Waves (lentos) ficam por último
    std::vector<Item> quick, wavesUnits, wavesShells;
    juce::Array<juce::AudioPluginFormat*> formats;
    for (auto* format : host.formats.getFormats())
        if (format->getName() == "VST3") formats.insert (0, format);
        else formats.add (format);

    for (auto* format : formats)
    {
        if (singleFile.isNotEmpty() && format->getName() != "VST3") continue;
        const auto ids = singleFile.isNotEmpty()
                             ? juce::StringArray { singleFile }
                             : format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false);
        for (const auto& id : ids)
        {
            // já está na lista e o arquivo não mudou
            if (singleFile.isEmpty() && host.known.getTypeForFile (id) != nullptr
                && host.known.isListingUpToDate (id, *format))
                continue;
            if (id.containsIgnoreCase ("WaveShell")) wavesShells.push_back ({ format, id });
            else if (id.endsWith (",ksWV"))          wavesUnits.push_back ({ format, id });
            else                                     quick.push_back ({ format, id });
        }
    }

    total = (int) (quick.size() + wavesUnits.size() + wavesShells.size());
    work (quick, 4);
    work (wavesShells, 1);
    work (wavesUnits, 4);
    if (! threadShouldExit() && onFinished) onFinished (results.size(), failures);
}

//==============================================================================
std::unique_ptr<juce::XmlElement> stripToXml (const Strip& s)
{
    auto e = std::make_unique<juce::XmlElement> ("strip");
    e->setAttribute ("name", s.name);
    e->setAttribute ("audio", s.isAudio);
    e->setAttribute ("input", s.audioInput);
    e->setAttribute ("stereo", s.audioStereo);
    e->setAttribute ("gain", (double) s.gainDb.load());
    e->setAttribute ("pan", (double) s.pan.load());
    e->setAttribute ("output", s.output.load());
    e->setAttribute ("mute", s.mute.load());
    e->setAttribute ("solo", s.solo.load());
    e->setAttribute ("sustain", s.sustain.load());
    e->setAttribute ("channel", s.midiChannel.load());
    if (s.drumMapOn)
    {
        juce::StringArray changes;
        for (int i = 0; i < 128; ++i)
            if (s.drumMap[(size_t) i] != i) changes.add (juce::String (i) + ":" + juce::String ((int) s.drumMap[(size_t) i]));
        e->setAttribute ("drummap", changes.joinIntoString (","));
    }
    if (s.arpSettings.on || s.arpSettings.latch || s.arpSettings.mode != 0 || s.arpSettings.rate != 3)
    {
        auto* a = e->createNewChildElement ("arp");
        a->setAttribute ("on", s.arpSettings.on.load());
        a->setAttribute ("latch", s.arpSettings.latch.load());
        a->setAttribute ("mode", s.arpSettings.mode.load());
        a->setAttribute ("rate", s.arpSettings.rate.load());
        a->setAttribute ("octaves", s.arpSettings.octaves.load());
        a->setAttribute ("gate", s.arpSettings.gate.load());
        a->setAttribute ("swing", s.arpSettings.swing.load());
        a->setAttribute ("velocity", s.arpSettings.velocity.load());
    }
    for (int scene = 0; scene < maxScenes; ++scene)
    {
        const auto hits = s.seq.copy (scene);
        if (hits.empty()) continue;
        auto* q = e->createNewChildElement ("drumseq");
        q->setAttribute ("scene", scene);
        q->setAttribute ("bars", s.seq.barsOf (scene));
        q->setAttribute ("beats", s.seq.beatsPerBar.load());
        q->setAttribute ("notes", s.seq.noteMode.load());
        q->setAttribute ("mute", s.seq.muted.load());
        q->setAttribute ("quantize", s.seq.quantize.load());
        juce::StringArray list;
        for (auto& h : hits)
            list.add (juce::String (h.tick) + ":" + juce::String (h.note) + ":" + juce::String (h.velocity) + ":" + juce::String (h.length)
                      + (h.chance < 100 ? ":" + juce::String (h.chance) : juce::String()));
        q->setAttribute ("hits", list.joinIntoString (","));
    }
    eqSave (*e, s.eq);
    e->setAttribute ("keyLow", s.keyLow.load());
    e->setAttribute ("keyHigh", s.keyHigh.load());
    e->setAttribute ("velLow", s.velLow.load());
    e->setAttribute ("velHigh", s.velHigh.load());
    e->setAttribute ("transpose", s.transpose.load());
    e->setAttribute ("aux", s.isAux);
    for (int a = 0; a < numAux; ++a)
        e->setAttribute ("aux" + juce::String (a), (double) s.auxSend[(size_t) a].load());
    e->setAttribute ("curve", s.velCurve.load());
    e->setAttribute ("mod", s.useMod.load());
    e->setAttribute ("bend", s.useBend.load());
    e->setAttribute ("colour", juce::String::toHexString ((int) s.colour.load()));

    for (auto& slot : s.slots)
    {
        auto* x = e->createNewChildElement ("slot");
        x->setAttribute ("bypass", slot->bypass.load());
        x->addChildElement (slot->desc.createXml().release());
        juce::MemoryBlock state;
        if (slot->plugin != nullptr) slot->plugin->getStateInformation (state);
        else state = slot->missingState;
        x->createNewChildElement ("state")->addTextElement (state.toBase64Encoding());
    }
    return e;
}

std::unique_ptr<juce::XmlElement> patchToXml (const Patch& p)
{
    auto e = std::make_unique<juce::XmlElement> ("patch");
    e->setAttribute ("name", p.name);
    e->setAttribute ("bpm", p.bpm);
    e->setAttribute ("program", p.program);
    e->setAttribute ("bank", p.bank);
    e->setAttribute ("transpose", p.transpose.load());
    e->setAttribute ("beats", p.beats);
    e->setAttribute ("colour", juce::String::toHexString ((int) p.colour));
    e->setAttribute ("notes", p.notes);
    e->setAttribute ("instant", p.instantSilence.load());
    e->setAttribute ("seqFollow", p.seqFollow.load());
    e->setAttribute ("scene", p.scene);
    for (auto& scene : p.scenes)
        e->createNewChildElement ("scene")->setAttribute ("name", scene);
    e->setAttribute ("track", p.track);
    e->setAttribute ("trackDb", (double) p.trackDb.load());
    e->setAttribute ("trackLoop", p.trackLoop);
    e->setAttribute ("trackAuto", p.trackAuto);
    e->setAttribute ("playIn", p.playIn.load());
    e->setAttribute ("hearIn", p.hearIn.load());
    for (auto& snap : p.snapshots)
    {
        auto* x = e->createNewChildElement ("snapshot");
        x->setAttribute ("name", snap.name);
        for (auto& c : snap.channels)
        {
            auto* y = x->createNewChildElement ("ch");
            y->setAttribute ("gain", (double) c.gainDb);
            y->setAttribute ("pan", (double) c.pan);
            y->setAttribute ("mute", c.mute);
            y->setAttribute ("solo", c.solo);
            juce::String bits;
            for (bool b : c.bypass) bits << (b ? '1' : '0');
            y->setAttribute ("bypass", bits);
        }
    }
    for (auto& s : p.strips)
        e->addChildElement (stripToXml (*s).release());
    return e;
}

std::unique_ptr<juce::XmlElement> concertToXml (const Concert& c, int activeIndex, double bpm)
{
    auto root = std::make_unique<juce::XmlElement> ("classiclive");
    root->setAttribute ("version", 1);
    root->setAttribute ("name", c.name);
    root->setAttribute ("active", activeIndex);
    root->setAttribute ("bpm", bpm);
    root->setAttribute ("master", (double) c.masterDb.load());
    eqSave (*root, c.masterEq);
    for (auto& entry : c.mappings)
    {
        auto* m = root->createNewChildElement ("cc");
        m->setAttribute ("target", entry.target);
        m->setAttribute ("number", entry.cc);
        m->setAttribute ("low", (double) entry.low);
        m->setAttribute ("high", (double) entry.high);
    }
    root->createNewChildElement ("aux")->addChildElement (patchToXml (*c.aux).release());
    for (auto& song : c.songs)
    {
        auto* x = root->createNewChildElement ("song");
        x->setAttribute ("name", song->name);
        if (song->accentShift != 0) x->setAttribute ("accent", song->accentShift);
        if (! song->beats.empty())
        {
            juce::StringArray times;
            for (double t : song->beats) times.add (juce::String (t, 3));
            x->setAttribute ("beats", times.joinIntoString (" "));
        }
        for (auto& m : song->markers)
        {
            auto* e = x->createNewChildElement ("mark");
            e->setAttribute ("time", m.time);
            e->setAttribute ("name", m.name);
        }
        for (auto& r : song->arrangement)
        {
            auto* e = x->createNewChildElement ("part");
            e->setAttribute ("start", r.start);
            e->setAttribute ("end", r.end);
        }
        for (auto& t : song->tracks)
        {
            auto* e = x->createNewChildElement ("track");
            e->setAttribute ("name", t->name);
            e->setAttribute ("file", t->file);
            e->setAttribute ("gain", (double) t->gainDb.load());
            e->setAttribute ("mute", t->mute.load());
            e->setAttribute ("solo", t->solo.load());
            e->setAttribute ("output", t->output.load());
            if (t->click) e->setAttribute ("click", true);
            eqSave (*e, t->eq);
            if (t->ownClips) e->setAttribute ("ownClips", true);
            for (auto& c : t->clips)
            {
                auto* b = e->createNewChildElement ("clip");
                b->setAttribute ("at", c.at);
                b->setAttribute ("start", c.start);
                b->setAttribute ("end", c.end);
            }
            for (auto& r : t->silences)
            {
                auto* s = e->createNewChildElement ("silence");
                s->setAttribute ("start", r.start);
                s->setAttribute ("end", r.end);
            }
        }
    }
    auto* global = root->createNewChildElement ("global");
    global->addChildElement (patchToXml (*c.global).release());
    for (auto& set : c.sets)
    {
        auto* s = root->createNewChildElement ("set");
        s->setAttribute ("name", set->name);
        for (auto& p : set->patches)
            s->addChildElement (patchToXml (*p).release());
    }
    return root;
}

//==============================================================================
namespace
{
struct Loader : std::enable_shared_from_this<Loader>
{
    struct Pending
    {
        Strip* strip;
        juce::PluginDescription desc;
        juce::MemoryBlock state;
        bool bypass;
    };

    Host* host = nullptr;
    std::unique_ptr<Concert> concert = std::make_unique<Concert>();
    std::vector<Pending> pending;
    size_t next = 0;
    int activeIndex = 0, block = 512;
    double rate = 44100, bpm = 120;
    juce::StringArray problems;
    std::function<void (juce::String)> progress;
    std::function<void (std::unique_ptr<Concert>, int, double, juce::StringArray)> done;

    std::unique_ptr<Patch> readPatch (const juce::XmlElement& e)
    {
        auto patch = std::make_unique<Patch>();
        patch->name = e.getStringAttribute ("name", "Patch");
        patch->bpm = e.getDoubleAttribute ("bpm", 0.0);
        patch->program = e.getIntAttribute ("program", -1);
        patch->bank = e.getIntAttribute ("bank", -1);
        patch->transpose = e.getIntAttribute ("transpose");
        patch->beats = e.getIntAttribute ("beats");
        patch->colour = (juce::uint32) e.getStringAttribute ("colour").getHexValue32();
        patch->notes = e.getStringAttribute ("notes");
        patch->instantSilence = e.getBoolAttribute ("instant");
        patch->seqFollow = e.getBoolAttribute ("seqFollow");
        if (e.getChildByName ("scene") != nullptr)
        {
            patch->scenes.clear();
            for (auto* x : e.getChildWithTagNameIterator ("scene"))
                if ((int) patch->scenes.size() < maxScenes) patch->scenes.push_back (x->getStringAttribute ("name"));
        }
        patch->scene = juce::jlimit (0, (int) patch->scenes.size() - 1, e.getIntAttribute ("scene"));
        patch->track = e.getStringAttribute ("track");
        patch->trackDb = (float) e.getDoubleAttribute ("trackDb");
        patch->trackLoop = e.getBoolAttribute ("trackLoop");
        patch->trackAuto = e.getBoolAttribute ("trackAuto");
        patch->playIn = juce::jlimit (0, 11, e.getIntAttribute ("playIn"));
        patch->hearIn = juce::jlimit (0, 11, e.getIntAttribute ("hearIn"));
        for (auto* x : e.getChildWithTagNameIterator ("snapshot"))
        {
            Snapshot snap;
            snap.name = x->getStringAttribute ("name", "Snapshot");
            for (auto* y : x->getChildWithTagNameIterator ("ch"))
            {
                Snapshot::Channel c;
                c.gainDb = (float) y->getDoubleAttribute ("gain");
                c.pan = (float) y->getDoubleAttribute ("pan");
                c.mute = y->getBoolAttribute ("mute");
                c.solo = y->getBoolAttribute ("solo");
                for (auto ch : y->getStringAttribute ("bypass")) c.bypass.push_back (ch == '1');
                snap.channels.push_back (std::move (c));
            }
            patch->snapshots.push_back (std::move (snap));
        }
        for (auto* x : e.getChildWithTagNameIterator ("strip"))
        {
            auto s = std::make_unique<Strip>();
            s->name = x->getStringAttribute ("name", "Canal");
            s->isAudio = x->getBoolAttribute ("audio");
            s->audioInput = x->getIntAttribute ("input");
            s->audioStereo = x->getBoolAttribute ("stereo");
            s->gainDb = (float) x->getDoubleAttribute ("gain");
            s->pan = (float) x->getDoubleAttribute ("pan");
            s->output = x->getIntAttribute ("output", route::main);
            s->mute = x->getBoolAttribute ("mute");
            s->solo = x->getBoolAttribute ("solo");
            s->sustain = x->getBoolAttribute ("sustain", true);
            s->midiChannel = x->getIntAttribute ("channel");
            if (x->hasAttribute ("drummap"))
            {
                for (auto& pair : juce::StringArray::fromTokens (x->getStringAttribute ("drummap"), ",", {}))
                {
                    const int from = pair.upToFirstOccurrenceOf (":", false, false).getIntValue();
                    if (juce::isPositiveAndBelow (from, 128))
                        s->drumMap[(size_t) from] = (signed char) juce::jlimit (-1, 127, pair.fromFirstOccurrenceOf (":", false, false).getIntValue());
                }
                s->drumMapOn = true;
            }
            if (auto* a = x->getChildByName ("arp"))
            {
                s->arpSettings.on = a->getBoolAttribute ("on");
                s->arpSettings.latch = a->getBoolAttribute ("latch");
                s->arpSettings.mode = juce::jlimit (0, 6, a->getIntAttribute ("mode"));
                s->arpSettings.rate = juce::jlimit (0, 5, a->getIntAttribute ("rate", 3));
                s->arpSettings.octaves = juce::jlimit (1, 4, a->getIntAttribute ("octaves", 1));
                s->arpSettings.gate = juce::jlimit (5, 100, a->getIntAttribute ("gate", 70));
                s->arpSettings.swing = juce::jlimit (0, 100, a->getIntAttribute ("swing"));
                s->arpSettings.velocity = juce::jlimit (0, 127, a->getIntAttribute ("velocity"));
            }
            for (auto* q : x->getChildWithTagNameIterator ("drumseq"))
            {
                const int scene = juce::jlimit (0, maxScenes - 1, q->getIntAttribute ("scene"));
                s->seq.setBars (scene, juce::jlimit (1, 16, q->getIntAttribute ("bars", 2)));
                s->seq.beatsPerBar = juce::jlimit (1, 12, q->getIntAttribute ("beats", 4));
                s->seq.noteMode = q->getBoolAttribute ("notes");
                s->seq.muted = q->getBoolAttribute ("mute");
                s->seq.quantize = juce::jlimit (0, seqPpq, q->getIntAttribute ("quantize", seqPpq / 4));
                std::vector<DrumHit> hits;
                for (auto& item : juce::StringArray::fromTokens (q->getStringAttribute ("hits"), ",", {}))
                {
                    auto f = juce::StringArray::fromTokens (item, ":", {});
                    if (f.size() < 3) continue;
                    DrumHit hit { juce::jmax (0, f[0].getIntValue()), juce::jlimit (0, 127, f[1].getIntValue()), juce::jlimit (1, 127, f[2].getIntValue()),
                                  f.size() > 3 ? juce::jmax (0, f[3].getIntValue()) : 0 };
                    if (f.size() > 4) hit.chance = juce::jlimit (0, 100, f[4].getIntValue());
                    hits.push_back (hit);
                }
                s->seq.editScene (scene, [&hits] (std::vector<DrumHit>& h) { h = std::move (hits); });
            }
            s->keyLow = x->getIntAttribute ("keyLow", 0);
            s->keyHigh = x->getIntAttribute ("keyHigh", 127);
            s->velLow = x->getIntAttribute ("velLow", 1);
            s->velHigh = x->getIntAttribute ("velHigh", 127);
            s->transpose = x->getIntAttribute ("transpose");
            s->isAux = x->getBoolAttribute ("aux");
            for (int a = 0; a < numAux; ++a)
                s->auxSend[(size_t) a] = (float) x->getDoubleAttribute ("aux" + juce::String (a));
            s->velCurve = x->getIntAttribute ("curve");
            s->useMod = x->getBoolAttribute ("mod", true);
            s->useBend = x->getBoolAttribute ("bend", true);
            s->colour = (juce::uint32) x->getStringAttribute ("colour").getHexValue32();
            for (auto* slot : x->getChildWithTagNameIterator ("slot"))
            {
                Pending p { s.get(), {}, {}, slot->getBoolAttribute ("bypass") };
                if (auto* d = slot->getChildByName ("PLUGIN")) p.desc.loadFromXml (*d);
                if (auto* st = slot->getChildByName ("state")) p.state.fromBase64Encoding (st->getAllSubText());
                pending.push_back (std::move (p));
            }
            eqLoad (*x, s->eq);
            s->seq.setScene (patch->scene);
            patch->strips.push_back (std::move (s));
        }
        return patch;
    }

    void step()
    {
        if (next >= pending.size())
        {
            done (std::move (concert), activeIndex, bpm, problems);
            return;
        }
        if (progress)
            progress (pending[next].desc.name + "  (" + juce::String ((int) next + 1) + "/" + juce::String ((int) pending.size()) + ")");

        auto self = shared_from_this();
        // um plug-in por volta do laço de mensagens, para a tela continuar viva
        juce::MessageManager::callAsync ([self]
        {
            auto& p = self->pending[self->next];
            self->host->createSlot (p.desc, p.state, self->rate, self->block,
                                    [self] (std::unique_ptr<Slot> slot, juce::String error)
            {
                auto& item = self->pending[self->next];
                slot->bypass = item.bypass;
                if (slot->plugin == nullptr)
                    self->problems.addIfNotAlreadyThere (item.desc.name + (error.isNotEmpty() ? ": " + error : juce::String()));
                item.strip->slots.push_back (std::move (slot));
                ++self->next;
                self->step();
            });
        });
    }
};
} // namespace

void loadConcert (Host& host, std::unique_ptr<juce::XmlElement> xml, double rate, int block,
                  std::function<void (juce::String)> progress,
                  std::function<void (std::unique_ptr<Concert>, int, double, juce::StringArray)> done)
{
    auto loader = std::make_shared<Loader>();
    loader->host = &host;
    loader->rate = rate;
    loader->block = block;
    loader->progress = std::move (progress);
    loader->done = std::move (done);

    auto& c = *loader->concert;
    c.name = xml->getStringAttribute ("name", c.name);
    c.masterDb = (float) xml->getDoubleAttribute ("master");
    eqLoad (*xml, c.masterEq);
    loader->activeIndex = xml->getIntAttribute ("active");
    loader->bpm = xml->getDoubleAttribute ("bpm", 120.0);
    for (auto* m : xml->getChildWithTagNameIterator ("cc"))
        c.mappings.push_back ({ m->getIntAttribute ("number"), m->getStringAttribute ("target"),
                                (float) m->getDoubleAttribute ("low", 0.0), (float) m->getDoubleAttribute ("high", 1.0) });
    for (auto* x : xml->getChildWithTagNameIterator ("song"))
    {
        auto song = std::make_unique<Song>();
        song->name = x->getStringAttribute ("name");
        song->accentShift = juce::jlimit (0, 11, x->getIntAttribute ("accent"));
        for (auto& time : juce::StringArray::fromTokens (x->getStringAttribute ("beats"), false))
            song->beats.push_back (time.getDoubleValue());
        for (auto* e : x->getChildWithTagNameIterator ("mark"))
            song->markers.push_back ({ juce::jmax (0.0, e->getDoubleAttribute ("time")), e->getStringAttribute ("name") });
        song->sortMarkers();
        for (auto* e : x->getChildWithTagNameIterator ("part"))
        {
            const Region r { juce::jmax (0.0, e->getDoubleAttribute ("start")), e->getDoubleAttribute ("end") };
            if (r.end > r.start) song->arrangement.push_back (r);
        }
        for (auto* e : x->getChildWithTagNameIterator ("track"))
        {
            auto t = std::make_unique<TrackInfo>();
            t->name = e->getStringAttribute ("name");
            t->file = e->getStringAttribute ("file");
            t->gainDb = (float) e->getDoubleAttribute ("gain");
            t->mute = e->getBoolAttribute ("mute");
            t->solo = e->getBoolAttribute ("solo");
            t->output = e->getIntAttribute ("output", route::main);
            t->click = e->getBoolAttribute ("click");
            eqLoad (*e, t->eq);
            t->ownClips = e->getBoolAttribute ("ownClips");
            for (auto* b : e->getChildWithTagNameIterator ("clip"))
            {
                const Clip c { juce::jmax (0.0, b->getDoubleAttribute ("at")), juce::jmax (0.0, b->getDoubleAttribute ("start")),
                               b->getDoubleAttribute ("end") };
                if (c.end > c.start) t->clips.push_back (c);
            }
            for (auto* s : e->getChildWithTagNameIterator ("silence"))
                t->silences.push_back ({ s->getDoubleAttribute ("start"), s->getDoubleAttribute ("end") });
            song->tracks.push_back (std::move (t));
        }
        c.songs.push_back (std::move (song));
    }
    if (auto* a = xml->getChildByName ("aux"))
        if (auto* p = a->getChildByName ("patch"))
            c.aux = loader->readPatch (*p);
    if (auto* g = xml->getChildByName ("global"))
        if (auto* p = g->getChildByName ("patch"))
            c.global = loader->readPatch (*p);
    for (auto* s : xml->getChildWithTagNameIterator ("set"))
    {
        auto set = std::make_unique<Set>();
        set->name = s->getStringAttribute ("name", "Set");
        for (auto* p : s->getChildWithTagNameIterator ("patch"))
            set->patches.push_back (loader->readPatch (*p));
        c.sets.push_back (std::move (set));
    }
    loader->step();
}
} // namespace cl
