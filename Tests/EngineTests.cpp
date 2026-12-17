#include "../Source/Beats.h"
#include "../Source/Host.h"
#include "../Source/Tuner.h"
#include "TestPlugins.h"
#include <iostream>

using namespace cl;

static int failures = 0;
static void check (bool ok, const char* what)
{
    std::cout << (ok ? "ok    " : "FALHA ") << what << std::endl;
    if (! ok) ++failures;
}

static std::unique_ptr<Slot> internalSlot (const juce::String& id)
{
    auto slot = std::make_unique<Slot>();
    slot->desc = BuiltIn::describe (id);
    slot->plugin = createBuiltIn (id);
    return slot;
}

static std::unique_ptr<Patch> keysPatch (const juce::String& name)
{
    auto patch = std::make_unique<Patch>();
    patch->name = name;
    auto strip = std::make_unique<Strip>();
    strip->name = "Keys";
    strip->slots.push_back (internalSlot ("Classic Keys"));
    patch->strips.push_back (std::move (strip));
    return patch;
}

// processa `blocks` blocos e devolve o pico da saída
static float run (Engine& engine, int blocks, juce::MidiBuffer first = {}, const float* const* input = nullptr, int numIn = 0)
{
    juce::AudioBuffer<float> out (2, 256);
    float peak = 0;
    for (int b = 0; b < blocks; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0) midi = first;
        engine.process (input, numIn, out.getArrayOfWritePointers(), 2, 256, midi);
        peak = juce::jmax (peak, out.getMagnitude (0, 256));
    }
    return peak;
}

static juce::MidiBuffer one (juce::MidiMessage m)
{
    juce::MidiBuffer b;
    b.addEvent (m, 0);
    return b;
}

// Uso opcional: ClassicLiveTests --plugin <AudioUnit|VST3> <identificador> [...]
static int testRealPlugins (int argc, char** argv)
{
    Host host;
    for (int a = 2; a + 1 < argc; a += 2)
    {
        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* format : host.formats.getFormats())
            if (format->getName() == juce::String (argv[a]))
                format->findAllTypesForFile (found, juce::String::fromUTF8 (argv[a + 1]));
        std::cout << argv[a + 1] << std::endl;
        check (! found.isEmpty(), "plug-in encontrado");
        if (found.isEmpty()) continue;

        std::unique_ptr<Slot> slot;
        bool done = false;
        host.createSlot (*found[0], {}, 48000.0, 256, [&] (std::unique_ptr<Slot> s, juce::String) { slot = std::move (s); done = true; });
        for (int i = 0; i < 1000 && ! done; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        check (slot != nullptr && slot->plugin != nullptr, "plug-in abre");
        if (slot == nullptr || slot->plugin == nullptr) continue;

        Engine engine;
        auto concert = std::make_unique<Concert>();
        auto set = std::make_unique<Set>();
        set->patches.push_back (std::make_unique<Patch>());
        auto* patch = set->patches[0].get();
        concert->sets.push_back (std::move (set));
        engine.setConcert (std::move (concert));
        engine.prepare (48000.0, 256);
        auto strip = std::make_unique<Strip>();
        strip->slots.push_back (std::move (slot));
        engine.addStrip (*patch, std::move (strip));
        engine.activate (patch);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (1500);
        const float peak = run (engine, 400, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100)));
        std::cout << "pico " << peak << std::endl;
        run (engine, 100, one (juce::MidiMessage::noteOff (1, 60)));
        check (concertToXml (*engine.concert, 0, 120.0)->toString().contains ("<state>"), "estado gravado");
    }
    return failures == 0 ? 0 : 1;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 1 && juce::String (argv[1]) == "--plugin")
        return testRealPlugins (argc, argv);
    Engine engine;

    auto concert = std::make_unique<Concert>();
    auto set = std::make_unique<Set>();
    set->patches.push_back (keysPatch ("A"));
    set->patches.push_back (keysPatch ("B"));
    auto* a = set->patches[0].get();
    auto* b = set->patches[1].get();
    concert->sets.push_back (std::move (set));
    engine.setConcert (std::move (concert));
    engine.prepare (48000.0, 256);
    engine.activate (a);

    const auto on = one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    const auto off = one (juce::MidiMessage::noteOff (1, 60));

    check (run (engine, 10) < 0.0001f, "silencio sem notas");
    check (run (engine, 20, on) > 0.02f, "instrumento interno soa");
    check (a->strips[0]->heldCount == 1, "nota registrada");

    engine.activate (b);
    check (run (engine, 40) > 0.01f, "nota continua ao trocar de patch");
    run (engine, 1, off);
    check (a->strips[0]->heldCount == 0, "note off chega ao patch anterior");
    run (engine, 3000);
    check (run (engine, 20) < 0.0001f, "cauda termina sem nota presa");

    // pedal: nota solta com sustain continua no patch anterior ate soltar o pedal
    run (engine, 4, one (juce::MidiMessage::controllerEvent (1, 64, 127)));
    run (engine, 4, on);
    run (engine, 4, off);
    engine.activate (a);
    check (run (engine, 100) > 0.001f, "sustain atravessa a troca de patch");
    run (engine, 1, one (juce::MidiMessage::controllerEvent (1, 64, 0)));
    run (engine, 3000);
    check (run (engine, 20) < 0.0001f, "soltar o pedal silencia");

    // faixa de teclado e transposicao
    auto& strip = *a->strips[0];
    strip.keyLow = 72;
    check (run (engine, 20, on) < 0.0001f, "nota fora da faixa e ignorada");
    run (engine, 1, off);
    strip.keyLow = 0;
    strip.transpose = 12;
    run (engine, 4, on);
    strip.transpose = -12;       // muda com a nota presa
    run (engine, 4, off);
    run (engine, 3000);
    check (run (engine, 20) < 0.0001f, "transposicao alterada nao prende nota");
    strip.transpose = 0;

    strip.mute = true;
    check (run (engine, 20, on) < 0.0001f, "mute silencia");
    strip.mute = false;
    check (run (engine, 20) > 0.01f, "desmutar volta o som");
    engine.panic();
    run (engine, 2);
    check (run (engine, 20) < 0.0001f && strip.heldCount == 0, "panico silencia tudo");

    // canal de audio com efeito
    {
        auto audio = std::make_unique<Strip>();
        audio->isAudio = true;
        audio->slots.push_back (internalSlot ("Classic Delay"));
        engine.addStrip (*a, std::move (audio));
        std::vector<float> in (256, 0.25f);
        const float* inputs[] { in.data() };
        check (run (engine, 4, {}, inputs, 1) > 0.2f, "entrada de audio passa pelos efeitos");
        engine.removeStrip (*a, 1);
    }

    // auxiliar, EQ, transposicao do patch, corte imediato, playback, gravacao e afinador
    {
        engine.activate (a);
        engine.panic();
        run (engine, 2);
        strip.gainDb = 0.0f;
        auto aux = std::make_unique<Strip>();
        aux->isAux = true;
        engine.addStrip (*engine.concert->aux, std::move (aux));
        const float dry = run (engine, 30, on);
        run (engine, 1, off);
        engine.panic();
        run (engine, 2);
        strip.auxSend[0] = 1.0f;
        check (run (engine, 30, on) > dry * 1.5f, "send soma o canal auxiliar");
        strip.auxSend[0] = 0.0f;
        strip.output = route::mono (2);       // saida que este teste de 2 canais nao tem
        check (run (engine, 30) < 0.0001f, "fader endereçado sai da mixagem principal");
        strip.output = route::main;
        run (engine, 1, off);
        engine.removeStrip (*engine.concert->aux, 0);

        engine.panic();
        run (engine, 2);
        b->instantSilence = true;
        run (engine, 20, on);
        engine.activate (b);
        run (engine, 2);
        check (run (engine, 20) < 0.0001f, "corte imediato do patch anterior");
        b->instantSilence = false;
        engine.activate (a);

        const auto wav = juce::File::createTempFile (".wav");
        check (engine.startRecording (wav), "gravacao inicia");
        run (engine, 100, on);
        engine.stopRecording();
        run (engine, 1, off);
        check (wav.getSize() > 48000, "gravacao escreve o arquivo");
        engine.panic();
        run (engine, 2);
        check (engine.loadTrack (wav, false), "base de playback abre");
        engine.transport.start();
        juce::Thread::sleep (300);
        float peak = 0;
        for (int i = 0; i < 20; ++i) { peak = juce::jmax (peak, run (engine, 4)); juce::Thread::sleep (10); }
        check (peak > 0.01f, "base de playback soa");
        engine.transport.stop();
        engine.loadTrack ({}, false);
        wav.deleteFile();

        std::vector<float> tone (4096);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = (float) (0.5 * std::sin (juce::MathConstants<double>::twoPi * 110.0 * (double) i / 24000.0));
        check (std::abs (detectPitch (tone, 24000.0) - 110.0) < 0.3, "afinador mede 110 Hz");
    }

    // VS: faixas em sincronia e saidas separadas; metronomo em saida propria
    {
        engine.panic();
        run (engine, 2);
        const auto wav = juce::File::createTempFile (".wav");
        {
            std::unique_ptr<juce::OutputStream> stream = wav.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                              .withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (16));
            juce::AudioBuffer<float> data (2, 44100);
            for (int i = 0; i < 44100; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    data.setSample (ch, i, 0.5f);
            writer->writeFromAudioSampleBuffer (data, 0, 44100);
        }
        auto song = std::make_unique<Song>();
        for (int t = 0; t < 2; ++t)
        {
            auto info = std::make_unique<TrackInfo>();
            info->name = "T" + juce::String (t);
            info->file = wav.getFullPathName();
            song->tracks.push_back (std::move (info));
        }
        song->tracks[1]->output = route::mono (2);
        auto* raw = song.get();
        engine.concert->songs.push_back (std::move (song));
        check (engine.multitrack.load (*raw).isEmpty() && std::abs (engine.multitrack.getLength() - 1.0) < 0.01, "multitrack abre");
        juce::Thread::sleep (300);
        engine.multitrack.play();

        juce::AudioBuffer<float> out (4, 256);
        auto block = [&]
        {
            juce::MidiBuffer none;
            engine.process (nullptr, 0, out.getArrayOfWritePointers(), 4, 256, none);
        };
        for (int i = 0; i < 10; ++i) block();
        check (std::abs (out.getSample (0, 100) - 0.5f) < 0.01f, "faixa sai na mixagem principal");
        check (std::abs (out.getSample (2, 100) - 0.5f) < 0.01f && out.getMagnitude (3, 0, 256) == 0.0f,
               "faixa sai na saida escolhida");
        check (engine.multitrack.getPosition() > 0.05, "transporte avanca");
        for (int i = 0; i < 200; ++i) block();
        check (! engine.multitrack.isPlaying(), "para no fim da musica");

        engine.clickOutput = route::mono (3);
        engine.metronome = true;
        float main = 0, click = 0;
        for (int i = 0; i < 200; ++i)
        {
            block();
            main = juce::jmax (main, out.getMagnitude (0, 0, 256));
            click = juce::jmax (click, out.getMagnitude (3, 0, 256));
        }
        check (click > 0.2f && main < 0.0001f, "metronomo so na saida escolhida");
        engine.clickOutput = route::mono (7);     // saida inexistente
        float any = 0;
        for (int i = 0; i < 200; ++i) { block(); any = juce::jmax (any, out.getMagnitude (0, 256)); }
        check (any < 0.0001f, "saida inexistente nao vaza para a principal");
        engine.metronome = false;
        engine.clickOutput = route::main;
        engine.multitrack.unload();
        wav.deleteFile();

        // batidas: andamento acelerando de 90 para 120
        std::vector<float> pulse (44100 * 40, 0.0f);
        std::vector<double> truth;
        for (double t = 0.3; t < 39.5; t += 60.0 / (90.0 + 30.0 * t / 40.0))
        {
            truth.push_back (t);
            for (int i = 0, s = (int) (t * 44100); i < 3000 && s + i < (int) pulse.size(); ++i)
                pulse[(size_t) (s + i)] += (float) (0.7 * std::exp (-i / 500.0) * std::sin (i * 0.012));
        }
        const auto found = beats::detect (pulse.data(), (int) pulse.size(), 44100.0);
        int hits = 0;
        for (double t : truth)
            for (double f : found)
                if (std::abs (f - t) < 0.06) { ++hits; break; }
        check (hits >= (int) truth.size() - 2, "batidas acompanham o andamento variavel");
        check (std::abs (beats::bpmAt (found, 2.0) - 92.0) < 4.0 && std::abs (beats::bpmAt (found, 38.0) - 118.0) < 4.0,
               "bpm muda ao longo da musica");

        // introducao sem bateria: so vazamento nela e notas esparsas, no tempo, nos outros instrumentos
        std::vector<float> drums (44100 * 48, 0.0f), rest (44100 * 48, 0.0f);
        juce::Random random (3);
        for (auto& v : drums) v = (random.nextFloat() - 0.5f) * 0.006f;
        auto hit = [] (std::vector<float>& x, double t, float level)
        {
            for (int i = 0, s = (int) (t * 44100); i < 3000 && s + i < (int) x.size(); ++i)
                x[(size_t) (s + i)] += (float) (level * std::exp (-i / 500.0) * std::sin (i * 0.012));
        };
        for (double t = 20.25; t < 47.5; t += 0.5) hit (drums, t, 0.7f);
        for (double t = 0.25; t < 20.0; t += 1.0) hit (rest, t, 0.4f);
        const auto grid = beats::detect (drums.data(), (int) drums.size(), 44100.0, rest.data());
        int onGrid = 0;
        for (double t = 2.25; t < 20.0; t += 0.5)
            for (double f : grid)
                if (std::abs (f - t) < 0.07) { ++onGrid; break; }
        check (onGrid >= 33 && std::abs (beats::bpmAt (grid, 5.0) - 120.0) < 4.0,
               "trecho sem bateria segue o andamento da bateria");
    }

    // Beat This!: a grade segura um pulso regular mesmo quando o modelo dobra ou falha por alguns segundos
    {
        std::vector<float> logits (50 * 60, -6.0f);
        for (int f = 30; f < (int) logits.size(); f += 46)
        {
            if (f > 1000 && f < 1300) continue;                      // trecho em que o modelo não viu nada
            logits[(size_t) f] = 3.0f;
            if (f > 1800 && f < 2100) logits[(size_t) f + 23] = 1.0f;   // trecho em que dobrou
        }
        const auto grid = beatthis::grid (logits);
        bool regular = grid.size() > 50;
        for (size_t i = 1; i < grid.size(); ++i) regular = regular && std::abs (grid[i] - grid[i - 1] - 0.92) < 0.05;
        check (regular, "grade do Beat This! fica regular");

        int frames = 0;
        std::vector<float> tone (22050 * 2), bank (513 * 128, 0.0f);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.3f * (float) std::sin (i * 0.1);
        for (int b = 0; b < 513; ++b) bank[(size_t) b * 128 + (size_t) (b / 5) % 128] = 1.0f;
        const auto spect = beatthis::spectrogram (tone, bank, frames);
        check (frames == 101 && spect.size() == (size_t) frames * 128, "espectrograma do Beat This! em 50 quadros por segundo");

       #if JUCE_MAC
        const auto runtime = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("libonnxruntime.1.23.2.dylib");
       #else
        const auto runtime = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("onnxruntime.dll");
       #endif
        check (beatthis::loadRuntime (runtime.getFullPathName().toStdString()), "ONNX Runtime carrega");
    }

    // gravar e abrir
    strip.gainDb = -6.0f;
    strip.transpose = 5;
    strip.slots[0]->plugin->getParameters()[1]->setValueNotifyingHost (0.25f);
    engine.concert->mappings.push_back ({ 20, "next", 0.0f, 1.0f });
    a->program = 7;
    a->notes = "Introducao";
    a->playIn = 9;
    a->hearIn = 2;
    strip.colour = 0xff3f74f5;
    strip.drumMap[38] = 60; strip.drumMap[36] = -1; strip.drumMapOn = true;
    strip.arpSettings.on = true; strip.arpSettings.mode = 2; strip.arpSettings.rate = 1; strip.arpSettings.octaves = 3; strip.arpSettings.swing = 40;
    strip.seq.bars = 4; strip.seq.beatsPerBar = 3;
    strip.seq.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 36, 100 }, { 240, 42, 70 } }; });
    {
        Snapshot snap;
        snap.name = "Chorus";
        snap.channels.push_back ({ -3.5f, 0.25f, true, false, { true, false } });
        a->snapshots.push_back (std::move (snap));
    }
    strip.output = route::mono (1);
    strip.auxSend[0] = 0.5f;
    Strip* missing = a->strips[0].get();
    {
        auto ghost = std::make_unique<Slot>();
        ghost->desc.name = "Ausente";
        ghost->desc.pluginFormatName = "VST3";
        ghost->desc.fileOrIdentifier = "/nao/existe.vst3";
        ghost->missingState.append ("abc", 3);
        engine.insertSlot (*missing, 1, std::move (ghost));
    }
    const auto xml = concertToXml (*engine.concert, 1, 97.0)->toString();

    Host host;
    std::unique_ptr<Concert> loaded;
    int index = -1;
    double bpm = 0;
    juce::StringArray problems;
    loadConcert (host, juce::parseXML (xml), 48000.0, 256, {},
                 [&] (std::unique_ptr<Concert> c, int i, double t, juce::StringArray p)
                 {
                     loaded = std::move (c); index = i; bpm = t; problems = p;
                 });
    for (int i = 0; i < 500 && loaded == nullptr; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

    check (loaded != nullptr, "concerto reabre");
    if (loaded != nullptr)
    {
        check (index == 1 && bpm == 97.0, "patch ativo e andamento preservados");
        auto all = loaded->allPatches();
        check (all.size() == 2 && all[0]->name == "A", "patches preservados");
        auto& s = *all[0]->strips[0];
        check (s.gainDb == -6.0f && s.transpose == 5, "ajustes do canal preservados");
        check (all[0]->playIn == 9 && all[0]->hearIn == 2 && all[0]->keyShift() == 5, "tom Play In / Hear In preservado");
        check (s.colour == 0xff3f74f5, "cor do canal preservada");
        check (s.drumMapOn && s.drumMap[38] == 60 && s.drumMap[36] == -1 && s.drumMap[42] == 42, "mapa da bateria preservado");
        check (s.arpSettings.on && s.arpSettings.mode == 2 && s.arpSettings.rate == 1 && s.arpSettings.octaves == 3 && s.arpSettings.swing == 40,
               "arpejador preservado");
        {
            const auto h = s.seq.copy();
            check (s.seq.bars == 4 && s.seq.beatsPerBar == 3 && h.size() == 2 && h[1].tick == 240 && h[1].note == 42 && h[1].velocity == 70,
                   "piano roll de bateria preservado");
        }
        check (all[0]->snapshots.size() == 1 && all[0]->snapshots[0].name == "Chorus"
                   && all[0]->snapshots[0].channels[0].gainDb == -3.5f && all[0]->snapshots[0].channels[0].mute
                   && all[0]->snapshots[0].channels[0].bypass == std::vector<bool> { true, false }, "snapshots preservados");
        {
            Patch shift;
            shift.playIn = 0; shift.hearIn = 7;
            const int down = shift.keyShift();
            shift.hearIn = 6;
            check (down == -5 && shift.keyShift() == 6, "diferença de tom escolhe o menor caminho");
        }
        check (loaded->songs.size() == 1 && loaded->songs[0]->tracks.size() == 2
                   && loaded->songs[0]->tracks[1]->output == route::mono (2), "musicas do VS preservadas");
        check (loaded->mappings.size() == 1 && loaded->mappings[0].cc == 20, "mapeamento MIDI preservado");
        check (all[0]->program == 7 && all[0]->notes == "Introducao", "ajustes do patch preservados");
        check (s.output == route::mono (1) && s.auxSend[0] == 0.5f, "saida do fader e send preservados");
        check (s.slots[0]->plugin == nullptr && s.slots[0]->missingState.getSize() > 0, "estado do instrumento preservado");
        check (s.slots.size() == 2 && s.slots[1]->plugin == nullptr && s.slots[1]->missingState.getSize() == 3,
               "plug-in ausente mantem o estado");
        check (problems.size() >= 1, "plug-in ausente e avisado");
    }

    // ---- arranjador de estilos
    {
        using namespace style;
        std::array<bool, 128> held {};
        auto chordOf = [&] (std::initializer_list<int> notes, Chord& c)
        {
            held.fill (false);
            for (int n : notes) held[(size_t) n] = true;
            return recognise (held, c);
        };
        Chord c;
        check (chordOf ({ 48, 52, 55 }, c) && c.root == 0 && c.type == ChordType::major, "acorde: Dó maior");
        check (chordOf ({ 45, 48, 52 }, c) && c.root == 9 && c.type == ChordType::minor, "acorde: Lá menor");
        check (chordOf ({ 43, 47, 50, 53 }, c) && c.root == 7 && c.type == ChordType::dom7, "acorde: Sol com sétima");
        check (chordOf ({ 41, 45, 48, 52 }, c) && c.root == 5 && c.type == ChordType::major7, "acorde: Fá com sétima maior");
        check (chordOf ({ 50 }, c) && c.root == 2 && c.type == ChordType::major, "uma nota vale acorde maior");
        check (chordOf ({ 36, 40, 43 }, c) && c.root == 0, "acorde: oitava grave");
        check (! chordOf ({}, c), "sem teclas, sem acorde");

        Rule chordRule; chordRule.rootFixed = true; chordRule.type = 2; chordRule.highKey = 7;
        check (transpose (64, { 9, ChordType::minor }, chordRule) == 60, "mi vira dó em Lá menor (3ª menor, raiz fixa -3)");
        Rule bassRule; bassRule.type = 3; bassRule.highKey = 5; bassRule.low = 28; bassRule.high = 60;
        check (transpose (36, { 7, ChordType::major }, bassRule) == 31, "baixo em Sol desce para a região grave");
        Rule drums; drums.rhythm = true;
        check (transpose (38, { 7, ChordType::minor }, drums) == 38, "bateria nunca transpõe");

        auto st = std::make_shared<Style>();
        st->ppq = 480;
        auto section = [&] (const char* name, int bars)
        {
            Section sec;
            sec.name = name;
            sec.length = bars * 4 * 480;
            for (int ch = 0; ch < 16; ++ch) sec.rules[(size_t) ch] = Rule {};
            sec.rules[9].track = 1; sec.rules[9].rhythm = true;       // bateria
            sec.rules[10].track = 2; sec.rules[10].type = 3; sec.rules[10].highKey = 11;   // baixo
            for (int beat = 0; beat < bars * 4; ++beat)
            {
                sec.notes.push_back ({ beat * 480, 240, 9, 36, 100 });
                if (beat % 4 == 0) sec.notes.push_back ({ beat * 480, 1920, 10, 36, 90 });   // baixo: uma nota por compasso
            }
            st->sections.push_back (std::move (sec));
        };
        section ("Main A", 2); section ("Main B", 2); section ("Fill In BB", 1); section ("Ending A", 1);

        Player player;
        player.setStyle (st);
        player.setChord ({ 7, ChordType::major });
        std::array<juce::MidiBuffer, numTracks> out;
        auto count = [&] (int track, bool on) { int n = 0; for (auto m : out[(size_t) track]) n += on ? m.getMessage().isNoteOn() : m.getMessage().isNoteOff(); return n; };
        auto lowestOn = [&] (int track) { int v = 999; for (auto m : out[(size_t) track]) if (m.getMessage().isNoteOn()) v = juce::jmin (v, m.getMessage().getNoteNumber()); return v; };
        auto block = [&] { for (auto& o : out) o.clear(); player.process (out, 44100, 44100.0, 120.0); };   // 1 s a 120 bpm = 2 tempos

        block();
        check (! player.running() && count (1, true) == 0, "parado não toca");
        player.start (false);
        block();                                   // 2 tempos
        check (player.running() && player.sectionName() == "Main A", "start entra na parte principal");
        check (count (1, true) == 2 && count (2, true) == 1, "duas batidas da bateria e uma nota de baixo em 1 s a 120 bpm");
        check (lowestOn (2) == 43 && lowestOn (1) == 36, "baixo segue o acorde (Sol) e a bateria não");
        player.setChord ({ 0, ChordType::major });
        block();
        check (count (2, false) >= 1 && count (2, true) >= 1, "troca de acorde refaz a nota do baixo");
        block(); block();                          // passa o fim da parte (2 compassos = 4 s) e volta ao começo
        check (player.sectionName() == "Main A", "a parte principal repete");
        player.requestMain (1);
        for (int i = 0; i < 4 && player.sectionName() != "Fill In BB"; ++i) block();
        check (player.sectionName() == "Fill In BB", "trocar de parte entra pelo fill");
        for (int i = 0; i < 4 && player.sectionName() != "Main B"; ++i) block();
        check (player.sectionName() == "Main B", "depois do fill entra na nova parte");
        player.requestEnding (0);
        for (int i = 0; i < 8 && player.running(); ++i) block();
        check (! player.running(), "o final para o estilo");
        player.start (true);
        block();
        check (player.state() == Player::State::waiting && count (1, true) == 0, "sync start espera o acorde");
        player.chordPressed();
        block();
        check (player.running() && count (1, true) > 0, "sync start começa ao tocar o acorde");
        player.stop();
        block();
        check (! player.running(), "stop para");
    }

    // ---- arranjador dentro do motor: faixa do estilo, divisão do teclado e acorde
    {
        Engine arr;
        auto concert2 = std::make_unique<Concert>();
        auto set2 = std::make_unique<Set>();
        set2->patches.push_back (keysPatch ("Solo"));      // canal que toca o que você toca
        auto* solo = set2->patches[0].get();
        concert2->sets.push_back (std::move (set2));
        auto strip = std::make_unique<Strip>();
        strip->name = "Baixo";
        strip->arrangerTrack = 3;                           // faixa Baixo
        strip->slots.push_back (internalSlot ("Classic Keys"));
        concert2->arrangerStrips->strips.push_back (std::move (strip));
        auto right = std::make_unique<Strip>();
        right->name = "Mao direita";
        right->slots.push_back (internalSlot ("Classic Keys"));
        auto* rightHand = right.get();
        concert2->arrangerStrips->strips.push_back (std::move (right));
        arr.setConcert (std::move (concert2));
        arr.prepare (48000.0, 256);
        arr.activate (solo);

        auto st = std::make_shared<style::Style>();
        st->ppq = 480;
        style::Section sec;
        sec.name = "Main A";
        sec.length = 4 * 4 * 480;
        for (int c = 0; c < 16; ++c) sec.rules[(size_t) c] = style::Rule {};
        sec.rules[10].track = 2; sec.rules[10].type = 3; sec.rules[10].highKey = 11;
        for (int beat = 0; beat < 16; ++beat) sec.notes.push_back ({ beat * 480, 400, 10, 48, 100 });
        st->sections.push_back (std::move (sec));
        arr.withArranger ([&] (style::Player& p) { p.setStyle (st); p.start (false); });

        check (run (arr, 20) < 0.0001f, "arranjo desligado não toca");
        check (run (arr, 4, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100))) > 0.01f, "modo Palco toca o patch");
        run (arr, 4, one (juce::MidiMessage::noteOff (1, 60)));
        arr.arrangerOn = true;
        check (run (arr, 40) > 0.01f, "faixa do estilo toca no canal marcado");

        // tecla grave vira acorde e não soa no canal comum; tecla aguda soa
        const float low = run (arr, 4, one (juce::MidiMessage::noteOn (1, 43, (juce::uint8) 100)));
        check (rightHand->heldCount == 0, "tecla abaixo da divisão não vai para o canal comum");
        juce::MidiBuffer chord;
        chord.addEvent (juce::MidiMessage::noteOn (1, 47, (juce::uint8) 100), 0);
        chord.addEvent (juce::MidiMessage::noteOn (1, 50, (juce::uint8) 100), 0);
        run (arr, 4, chord);
        check (arr.arranger.chord().root == 7 && arr.arranger.chord().type == style::ChordType::major, "acorde da mão esquerda chega ao arranjador");
        run (arr, 4, one (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100)));
        check (rightHand->heldCount == 1 && solo->strips[0]->heldCount == 0, "tecla acima da divisão toca só no modo Arranjo");
        (void) low;
        rightHand->drumMap[72] = 74; rightHand->drumMapOn = true;
        run (arr, 4, one (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100)));
        check (rightHand->held[0][72] == 75, "mapa da bateria troca a nota enviada ao VST");
        rightHand->drumMap[72] = -1;
        run (arr, 4, one (juce::MidiMessage::noteOff (1, 72)));
        run (arr, 4, one (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100)));
        check (rightHand->held[0][72] == 0, "peça sem nota no mapa não toca");
        rightHand->previewNote = 60;
        run (arr, 2);
        check (rightHand->previewHeld == 60, "testar uma nota chega ao canal");
        arr.panic();
        run (arr, 4);
        check (! arr.arranger.running(), "pânico para o estilo");
    }

    // ---- arpejador e piano roll de bateria (sem motor de áudio: só as regras de tempo)
    {
        auto notesOf = [] (const juce::MidiBuffer& b, std::vector<int>& on, std::vector<int>& off)
        {
            for (const auto meta : b)
            {
                auto m = meta.getMessage();
                if (m.isNoteOn()) on.push_back (m.getNoteNumber());
                else if (m.isNoteOff()) off.push_back (m.getNoteNumber());
            }
        };
        const double bps = 120.0 / 60.0 / 48000.0;       // 120 bpm: um tempo = 24000 amostras
        ArpSettings set;
        set.on = true; set.rate = 3; set.gate = 50;      // 1/16 = 6000 amostras
        ArpState arp;
        juce::MidiBuffer in, out;
        in.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 90), 10);
        in.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 90), 20);
        in.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 90), 30);
        std::vector<int> on, off;
        double beat = 0.0;
        for (int b = 0; b < 140; ++b)                    // 140 blocos de 256 = 35840 amostras, 1,49 tempo
        {
            arp.process (b == 0 ? in : juce::MidiBuffer(), out, 256, beat, bps, true, set, 0, 127, 1, 127, 0);
            notesOf (out, on, off);
            beat += 256 * bps;
        }
        check (on.size() >= 5 && on[0] == 60 && on[1] == 64 && on[2] == 67 && on[3] == 60 && on[4] == 64, "arpejador sobe pelas notas seguradas");
        check (off.size() + 1 >= on.size(), "cada nota do arpejador é solta");

        // acorde: todas as notas no mesmo passo; oitavas
        set.mode = 6; set.octaves = 2;
        ArpState chordArp;
        on.clear(); off.clear(); beat = 0.0;
        for (int b = 0; b < 30; ++b)
        {
            chordArp.process (b == 0 ? in : juce::MidiBuffer(), out, 256, beat, bps, true, set, 0, 127, 1, 127, 0);
            notesOf (out, on, off);
            beat += 256 * bps;
        }
        check (on.size() == 6, "modo acorde toca as notas e as oitavas juntas");

        // segurar: soltar as teclas não para o arpejo
        set.mode = 0; set.octaves = 1; set.latch = true;
        ArpState held;
        on.clear(); off.clear(); beat = 0.0;
        juce::MidiBuffer release;
        for (const int n : { 60, 64, 67 }) release.addEvent (juce::MidiMessage::noteOff (1, n), 40);
        for (int b = 0; b < 140; ++b)
        {
            juce::MidiBuffer feed;
            if (b == 0) feed = in;
            if (b == 1) feed = release;
            held.process (feed, out, 256, beat, bps, true, set, 0, 127, 1, 127, 0);
            notesOf (out, on, off);
            beat += 256 * bps;
        }
        check (on.size() >= 5, "segurar mantém o arpejo depois de soltar as teclas");

        // fora da faixa de teclas não entra no arpejo; desligar solta tudo
        set.latch = false;
        ArpState ranged;
        on.clear(); off.clear();
        juce::MidiBuffer wide;
        wide.addEvent (juce::MidiMessage::noteOn (1, 40, (juce::uint8) 90), 0);
        wide.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 90), 0);
        beat = 0.0;
        for (int b = 0; b < 40; ++b)
        {
            ranged.process (b == 0 ? wide : juce::MidiBuffer(), out, 256, beat, bps, true, set, 60, 127, 1, 127, 0);
            notesOf (out, on, off);
            beat += 256 * bps;
        }
        bool onlyInside = ! on.empty();
        for (int n : on) onlyInside = onlyInside && n == 72;
        check (onlyInside, "teclas fora da faixa do canal não entram no arpejo");
        ranged.process ({}, out, 256, beat, bps, false, set, 60, 127, 1, 127, 0);
        check (! ranged.busy(), "desligar o arpejador solta as notas");

        // piano roll: toca no próximo compasso e repete
        DrumSequencer seq;
        seq.bars = 1; seq.beatsPerBar = 4;
        seq.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 36, 100 }, { 480, 38, 90 }, { 960, 36, 100 } }; });
        seq.running = true;
        on.clear(); off.clear(); beat = 0.5;           // começa no meio do compasso: espera o próximo
        int firstOn = -1;
        for (int b = 0; b < 800; ++b)                  // ~4,3 tempos a partir de 0,5
        {
            juce::MidiBuffer gen;
            seq.process (gen, 256, beat, bps, 10);
            if (firstOn < 0 && ! gen.isEmpty()) firstOn = (int) std::floor (beat);
            notesOf (gen, on, off);
            beat += 256 * bps;
        }
        check (firstOn == 3 && on.size() >= 3 && on[0] == 36 && on[1] == 38 && on[2] == 36, "piano roll começa no próximo compasso e toca na ordem");
        check (seq.playBeat.load() >= 0.0f, "piano roll informa a posição");
        seq.running = false;
        juce::MidiBuffer stopped;
        seq.process (stopped, 256, beat, bps, 10);
        check (seq.playBeat.load() < 0.0f, "parar o piano roll zera a posição");

        // dentro do motor: o canal com arpejador solta as notas do teclado só nos passos
        Engine eng;
        auto concert3 = std::make_unique<Concert>();
        auto set3 = std::make_unique<Set>();
        set3->patches.push_back (keysPatch ("Arp"));
        auto* arpPatch = set3->patches[0].get();
        concert3->sets.push_back (std::move (set3));
        eng.setConcert (std::move (concert3));
        eng.prepare (48000.0, 256);
        eng.activate (arpPatch);
        auto& arpStrip = *arpPatch->strips[0];
        arpStrip.arpSettings.on = true;
        run (eng, 1, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100)));
        const float immediate = run (eng, 1);
        check (arpStrip.arp.busy(), "motor repassa as teclas ao arpejador do canal");
        (void) immediate;
        const float sound = run (eng, 80);
        check (sound > 0.01f, "arpejo soa no canal");
        arpStrip.arpSettings.on = false;
        run (eng, 4);
        check (! arpStrip.arp.busy(), "desligar no canal solta o arpejo");

        // piano roll no motor
        arpStrip.seq.bars = 1;
        arpStrip.seq.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 60, 110 }, { 480, 64, 110 }, { 960, 67, 110 }, { 1440, 72, 110 } }; });
        arpStrip.seq.running = true;
        const float rolled = run (eng, 200);
        check (rolled > 0.01f, "piano roll toca no canal");
        arpStrip.seq.running = false;
    }

    std::cout << (failures == 0 ? "Tudo certo." : "Houve falhas.") << std::endl;
    return failures == 0 ? 0 : 1;
}
