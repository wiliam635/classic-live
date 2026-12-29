#include "../Source/Click.h"
#include "../Source/Beats.h"
#include "../Source/Host.h"
#include "../Source/Midi.h"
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
    strip.seq.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 36, 100, 0 }, { 240, 42, 70, 960 } }; });
    strip.seq.noteMode = true;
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
            check (s.seq.bars == 4 && s.seq.beatsPerBar == 3 && h.size() == 2 && h[1].tick == 240 && h[1].note == 42 && h[1].velocity == 70 && h[1].length == 960 && s.seq.noteMode,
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

        // notas com duração: o fim vem no tempo certo (2 tempos), e a música do VS reinicia a entrada no compasso
        DrumSequencer longNote;
        longNote.bars = 2; longNote.beatsPerBar = 4;
        longNote.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 60, 100, 960 } }; });
        longNote.running = true;
        std::vector<int> noteOns, noteOffs;
        std::vector<double> offTimes;
        beat = 0.0;
        for (int b = 0; b < 300; ++b)
        {
            juce::MidiBuffer gen;
            longNote.process (gen, 256, beat, bps, 1);
            for (const auto meta : gen)
                if (meta.getMessage().isNoteOff()) offTimes.push_back (beat + meta.samplePosition * bps);
            notesOf (gen, noteOns, noteOffs);
            beat += 256 * bps;
        }
        check (noteOns.size() == 1 && noteOffs.size() == 1 && offTimes.size() == 1 && std::abs (offTimes[0] - 2.0) < 0.02,
               "nota do piano roll termina depois da duração escrita");
        noteOns.clear(); offTimes.clear();
        DrumSequencer follow;
        follow.bars = 1; follow.beatsPerBar = 4;
        follow.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 60, 100, 0 } }; });
        follow.running = true;
        for (int b = 0; b < 100; ++b) { juce::MidiBuffer g; follow.process (g, 256, 40.0 + b * 256 * bps, bps, 1, true); notesOf (g, noteOns, noteOffs); }
        const size_t before = noteOns.size();
        juce::MidiBuffer g2;
        follow.process (g2, 256, 0.0, bps, 1, true);     // a música voltou ao começo
        notesOf (g2, noteOns, noteOffs);
        check (before >= 1 && noteOns.size() == before + 1, "voltar ao início da música reinicia o piano roll no compasso");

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

        // mapa da bateria troca a nota que chega ao VST
        arpStrip.drumMap[72] = 74; arpStrip.drumMapOn = true;
        run (eng, 4, one (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100)));
        check (arpStrip.held[0][72] == 75, "mapa da bateria troca a nota enviada ao VST");
        run (eng, 4, one (juce::MidiMessage::noteOff (1, 72)));
        arpStrip.drumMap[72] = -1;
        run (eng, 4, one (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100)));
        check (arpStrip.held[0][72] == 0, "peça sem nota no mapa não toca");
        arpStrip.drumMapOn = false;
        arpStrip.previewNote = 60;
        run (eng, 2);
        check (arpStrip.previewHeld == 60, "testar uma nota chega ao canal");

        // piano roll no motor
        arpStrip.seq.bars = 1;
        arpStrip.seq.edit ([] (std::vector<DrumHit>& h) { h = { { 0, 60, 110 }, { 480, 64, 110 }, { 960, 67, 110 }, { 1440, 72, 110 } }; });
        arpStrip.seq.running = true;
        const float rolled = run (eng, 200);
        check (rolled > 0.01f, "piano roll toca no canal");
        arpStrip.seq.running = false;
    }

    // ---- sequenciador: gravar do teclado, mute, ligação ao patch e parada
    {
        const double bps = 120.0 / 60.0 / 48000.0;
        DrumSequencer rec;
        rec.bars = 1; rec.beatsPerBar = 4; rec.noteMode = true; rec.quantize = 120;
        rec.countIn = true; rec.running = true; rec.recording = true;
        double beat = 0.0;
        int echoes = 0;
        for (int b = 0; b < 1000; ++b)          // 0 a 10,6 tempos: contagem (0-4) e o padrão (a partir de 4)
        {
            juce::MidiBuffer in, out;
            const double end = beat + 256 * bps;
            auto at = [&] (double when, const juce::MidiMessage& m)
            {
                if (when >= beat && when < end) in.addEvent (m, (int) ((when - beat) / bps));
            };
            at (4.98, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 90));      // um pouco antes do tempo 2
            at (5.04, juce::MidiMessage::noteOff (1, 60));
            rec.process (out, 256, beat, bps, 1);
            rec.capture (in, 256, beat, bps, 0, 0, 127, 1, 127, 0);
            for (const auto meta : out) if (meta.getMessage().isNoteOn() && beat < 8.0) ++echoes;
            beat = end;
            rec.drain();
        }
        const auto h = rec.copy();
        check (h.size() == 1 && h[0].tick == 480 && h[0].note == 60 && h[0].velocity == 90 && h[0].length == 120,
               "gravação guarda a nota ajustada à grade");
        check (echoes == 0, "nota recém-gravada não repete na mesma passada");
        juce::MidiBuffer again;
        bool replayed = false;
        for (int b = 0; b < 400; ++b)
        {
            again.clear();
            rec.process (again, 256, beat, bps, 1);
            for (const auto meta : again) replayed = replayed || meta.getMessage().isNoteOn();
            beat += 256 * bps;
        }
        check (replayed, "nota gravada toca nas passadas seguintes");

        Engine eng;
        auto concert4 = std::make_unique<Concert>();
        auto set4 = std::make_unique<Set>();
        set4->patches.push_back (keysPatch ("Um"));
        set4->patches.push_back (keysPatch ("Dois"));
        auto* one4 = set4->patches[0].get();
        auto* two = set4->patches[1].get();
        concert4->sets.push_back (std::move (set4));
        eng.setConcert (std::move (concert4));
        eng.prepare (48000.0, 256);
        eng.activate (one4);
        auto& seq = two->strips[0]->seq;
        seq.bars = 1;
        seq.edit ([] (std::vector<DrumHit>& hits) { hits = { { 0, 60, 100, 0 }, { 960, 64, 100, 0 } }; });
        two->seqFollow = true;
        eng.activate (two);
        check (seq.running.load(), "patch ligado começa a sequência ao entrar");
        check (run (eng, 400) > 0.01f, "sequência do patch soa");
        eng.activate (one4);
        check (! seq.running.load(), "patch ligado para a sequência ao sair");
        run (eng, 4);
        check (two->strips[0]->heldCount == 0, "nenhuma nota fica presa ao trocar de patch");
        two->seqFollow = false;
        eng.activate (two);
        seq.muted = true; seq.running = true;
        run (eng, 800);
        check (two->strips[0]->heldCount == 0, "trilha em mute não envia notas");
        seq.muted = false;
        run (eng, 400);
        eng.panic();
        run (eng, 4);
        check (! seq.running.load(), "pânico para o sequenciador");

        auto& keys = *two->strips[0];
        keys.seq.edit ([] (std::vector<DrumHit>& hits) { hits.clear(); });
        keys.seq.noteMode = true;
        keys.seq.running = true; keys.seq.recording = true;
        run (eng, 400);                                  // passa do começo do primeiro compasso
        run (eng, 20, one (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100)));
        run (eng, 4, one (juce::MidiMessage::noteOff (1, 67)));
        keys.seq.drain();
        const auto recorded = keys.seq.copy();
        check (recorded.size() == 1 && recorded[0].note == 67, "motor grava a nota tocada no teclado");
        check (targetName ("seqall").isNotEmpty() && targetName ("gseqclear1").contains ("2"), "alvos MIDI do sequenciador têm nome");
    }

    {
        // saídas Master / L / R
        juce::AudioBuffer<float> mix (2, 16), direct (2, 16), in (2, 16);
        mix.clear(); direct.clear();
        for (int i = 0; i < 16; ++i) in.setSample (0, i, 0.5f), in.setSample (1, i, 0.5f);
        route::add (route::left, in.getReadPointer (0), in.getReadPointer (1), 16, 1.0f, mix, direct);
        check (mix.getMagnitude (0, 0, 16) > 0.4f && mix.getMagnitude (1, 0, 16) == 0.0f, "saida L so toca na esquerda");
        mix.clear();
        route::add (route::right, in.getReadPointer (0), in.getReadPointer (1), 16, 1.0f, mix, direct);
        check (mix.getMagnitude (0, 0, 16) == 0.0f && mix.getMagnitude (1, 0, 16) > 0.4f, "saida R so toca na direita");

        // faixa de click: um bip por batida, primeiro tempo mais forte, e tudo salvo no concerto
        const auto file = juce::File::createTempFile (".wav");
        check (writeClickTrack (file, { 0.0, 0.5, 1.0, 1.5, 2.0 }, 4, 0, 3.0), "click gravado");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        check (reader != nullptr, "click abre como audio");
        if (reader != nullptr)
        {
            juce::AudioBuffer<float> audio (1, (int) reader->lengthInSamples);
            reader->read (&audio, 0, audio.getNumSamples(), 0, true, false);
            const float first = audio.getMagnitude (0, 0, 2000), second = audio.getMagnitude (0, 22050, 2000),
                        gap = audio.getMagnitude (0, 11000, 2000);
            check (first > second && second > 0.3f && gap == 0.0f, "click cai nas batidas com acento no tempo 1");
        }
        reader = nullptr;
        file.deleteFile();

        Concert concert;
        auto song = std::make_unique<Song>();
        song->accentShift = 2;
        auto track = std::make_unique<TrackInfo>();
        track->name = "Click";
        track->click = true;
        track->output = route::right;
        song->tracks.push_back (std::move (track));
        concert.songs.push_back (std::move (song));
        const auto xml = concertToXml (concert, 0, 120.0)->toString();
        check (xml.contains ("accent=\"2\"") && xml.contains ("click=") && xml.contains ("output=\"-3\""), "click e saida R salvos");
    }
    {
        // marcações: a parte atual, a próxima e quanto falta em compassos
        Song song;
        for (int i = 0; i < 64; ++i) song.beats.push_back (i * 0.5);
        song.markers = { { 8.0, "Verso" }, { 24.0, "Ponte" } };
        check (song.sectionAt (2.0) == -1 && song.sectionAt (8.0) == 0 && song.sectionAt (30.0) == 1, "parte que esta tocando");
        check (std::abs (song.nearestBar (8.8, 4) - 8.0) < 1.0e-9, "marcacao encaixa no compasso");
        check (song.sectionText (16.0, 4).contains ("Ponte em 4 compassos"), "quanto falta em compassos");
        check (song.sectionText (23.0, 4).contains ("Ponte em 2 tempos"), "quanto falta em tempos");
        Concert concert;
        auto saved = std::make_unique<Song>();
        saved->markers = song.markers;
        concert.songs.push_back (std::move (saved));
        const auto xml = concertToXml (concert, 0, 120.0)->toString();
        check (xml.contains ("<mark") && xml.contains ("name=\"Ponte\""), "marcacoes salvas");
    }
    {
        // edição: cortar, repetir e silenciar sem mexer nos arquivos
        Song song;
        song.sourceLength = 32.0;
        for (int i = 0; i < 64; ++i) song.beats.push_back (i * 0.5);
        song.markers = { { 0.0, "Intro" }, { 8.0, "Verso" }, { 16.0, "Ponte" } };
        song.tracks.push_back (std::make_unique<TrackInfo>());
        Song::silence (*song.tracks[0], 18.0, 20.0);
        check (song.cut (8.0, 16.0) && std::abs (song.length() - 24.0) < 1.0e-9, "corte encurta a musica");
        check (song.markers.size() == 2 && song.markers[1].name == "Ponte" && std::abs (song.markers[1].time - 8.0) < 1.0e-9,
               "marcacoes andam com o corte");
        check (std::abs (song.tracks[0]->silences[0].start - 10.0) < 1.0e-9, "silencio anda com o corte");
        check (song.timelineBeats().size() == 48 && std::abs (song.timelineBeats()[16] - 8.0) < 1.0e-9, "batidas seguem o corte");
        check (song.repeat (0.0, 8.0) && std::abs (song.length() - 32.0) < 1.0e-9, "repeticao alonga a musica");
        check (song.markers.size() == 3 && song.markers[1].name == "Intro", "marcacao repetida");
        Song::unsilence (*song.tracks[0], 0.0, 32.0);
        check (song.tracks[0]->silences.empty(), "voltar o som");
        Concert concert;
        auto saved = std::make_unique<Song>();
        saved->arrangement = song.arrangement;
        concert.songs.push_back (std::move (saved));
        check (concertToXml (concert, 0, 120.0)->toString().contains ("<part"), "edicao salva");
    }
    {
        // o player toca a versão editada: arquivo com 2 s em 0,5 e 2 s em 0,25
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("classic-edit.wav");
        file.deleteFile();
        juce::AudioBuffer<float> audio (1, 32000);
        for (int i = 0; i < 32000; ++i) audio.setSample (0, i, i < 16000 ? 0.5f : 0.25f);
        {
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                              .withSampleRate (8000.0).withNumChannels (1).withBitsPerSample (16));
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        }
        Song song;
        song.tracks.push_back (std::make_unique<TrackInfo>());
        song.tracks[0]->file = file.getFullPathName();
        MultitrackPlayer player;
        player.prepare (512);
        player.load (song);
        juce::AudioBuffer<float> mix (2, 512), direct (2, 512);
        auto level = [&] (double at)
        {
            player.seek (at);
            juce::Thread::sleep (150);
            mix.clear();
            player.play();
            player.process (mix, direct, 512, 8000.0);
            player.stop();
            return mix.getSample (0, 300);
        };
        check (std::abs (level (0.5) - 0.5f) < 0.01f, "player toca o arquivo inteiro");
        player.edit ([] (Song& s) { s.cut (0.0, 2.0); });
        check (std::abs (player.getLength() - 2.0) < 1.0e-6 && std::abs (level (0.5) - 0.25f) < 0.01f, "player pula o trecho cortado");
        player.edit ([] (Song& s) { s.repeat (0.0, 1.0); });
        check (std::abs (player.getLength() - 3.0) < 1.0e-6 && std::abs (level (2.5) - 0.25f) < 0.01f, "player toca o trecho repetido");
        player.edit ([] (Song& s) { Song::silence (*s.tracks[0], 0.0, 1.0); });
        check (std::abs (level (0.5)) < 1.0e-4f && level (1.5) > 0.2f, "player cala so o trecho");
        // blocos: tesoura, arrastar e excluir numa faixa só
        player.edit ([] (Song& s) { s.arrangement.clear(); s.tracks[0]->silences.clear(); });
        auto& track = *song.tracks[0];
        player.edit ([&track] (Song& s) { s.splitClip (track, 2.0); });
        check (song.clipsOf (track).size() == 2, "tesoura divide o bloco");
        player.edit ([&track] (Song& s) { s.moveClip (track, 1, 4.0); });
        check (std::abs (player.getLength() - 6.0) < 1.0e-6 && std::abs (level (4.5) - 0.25f) < 0.01f
                   && std::abs (level (2.5)) < 1.0e-4f, "bloco arrastado toca no novo lugar");
        player.edit ([&track] (Song& s) { s.moveClip (track, 1, 1.0); });
        check (std::abs (level (1.5) - 0.25f) < 0.01f && std::abs (level (0.5) - 0.5f) < 0.01f, "bloco por cima substitui");
        player.edit ([&track] (Song& s) { s.removeClip (track, 0); });
        check (std::abs (level (0.5)) < 1.0e-4f, "bloco excluido fica mudo");
        Concert concert;
        auto saved = std::make_unique<Song>();
        saved->tracks.push_back (std::make_unique<TrackInfo>());
        Song::setClips (*saved->tracks[0], { { 1.0, 0.0, 2.0 } });
        concert.songs.push_back (std::move (saved));
        const auto xml = concertToXml (concert, 0, 120.0)->toString();
        check (xml.contains ("ownClips") && xml.contains ("<clip"), "blocos salvos");
        player.unload();
        file.deleteFile();

        // tocando direto por cima de um corte longo, sem buraco no som
        juce::AudioBuffer<float> longAudio (1, 8000 * 40);
        for (int i = 0; i < longAudio.getNumSamples(); ++i) longAudio.setSample (0, i, i < 8000 * 30 ? 0.5f : 0.25f);
        {
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                              .withSampleRate (8000.0).withNumChannels (1).withBitsPerSample (16));
            writer->writeFromAudioSampleBuffer (longAudio, 0, longAudio.getNumSamples());
        }
        Song far;
        far.tracks.push_back (std::make_unique<TrackInfo>());
        far.tracks[0]->file = file.getFullPathName();
        player.load (far);
        player.edit ([] (Song& s) { s.cut (1.0, 30.0); });
        player.seek (0.5);
        juce::Thread::sleep (150);
        player.play();
        float quietest = 1.0f;
        for (int block = 0; block < 40; ++block)   // ~2,5 s, em tempo real
        {
            const double at = player.getPosition();
            mix.clear();
            player.process (mix, direct, 512, 8000.0);
            for (int i = 0; i < 512; ++i)
                if (std::abs (at + i / 8000.0 - 1.0) > 0.01) quietest = juce::jmin (quietest, mix.getSample (0, i));
            juce::Thread::sleep (64);
        }
        check (quietest > 0.2f, "sem falha ao pular um corte longo");
        player.unload();
        file.deleteFile();
    }
    {
        // cenas: a nova entra na linha do compasso, do começo do trecho
        const double bps = 120.0 / 60.0 / 48000.0;
        DrumSequencer seq;
        seq.setBars (0, 1); seq.setBars (1, 1);
        seq.editScene (0, [] (std::vector<DrumHit>& h) { h = { { 0, 36, 100 }, { 960, 36, 100 } }; });
        seq.editScene (1, [] (std::vector<DrumHit>& h) { h = { { 0, 50, 100 } }; });
        seq.running = true;
        double beat = 0.0;
        std::vector<std::pair<double, int>> ons;
        auto play = [&] (double until)
        {
            while (beat < until)
            {
                juce::MidiBuffer gen;
                seq.process (gen, 256, beat, bps, 1);
                for (const auto meta : gen)
                    if (meta.getMessage().isNoteOn())
                        ons.push_back ({ beat + meta.samplePosition * bps, meta.getMessage().getNoteNumber() });
                beat += 256 * bps;
            }
        };
        play (1.0);
        seq.launch (1);
        check (seq.queued.load() == 1 && seq.scene.load() == 0, "cena disparada espera o compasso");
        play (9.0);
        bool right = ons.size() == 4 && ons[0].second == 36 && ons[1].second == 36 && ons[2].second == 50 && ons[3].second == 50;
        right = right && std::abs (ons[2].first - 4.0) < 0.02 && std::abs (ons[3].first - 8.0) < 0.02;
        check (right && seq.scene.load() == 1 && seq.queued.load() < 0, "cena troca na linha do compasso");

        // chance 0 nunca toca, chance 50 toca só às vezes
        DrumSequencer luck;
        luck.bars = 1;
        luck.edit ([] (std::vector<DrumHit>& h)
        {
            DrumHit never { 0, 40, 100 }, half { 480, 41, 100 };
            never.chance = 0; half.chance = 50;
            h = { never, half };
        });
        luck.running = true;
        int zero = 0, some = 0;
        for (double b = 0.0; b < 400.0; b += 256 * bps)
        {
            juce::MidiBuffer gen;
            luck.process (gen, 256, b, bps, 1);
            for (const auto meta : gen)
                if (meta.getMessage().isNoteOn()) (meta.getMessage().getNoteNumber() == 40 ? zero : some)++;
        }
        check (zero == 0 && some > 30 && some < 70, "chance de cada nota");

        // resgatar o que se tocou sem gravar
        DrumSequencer back;
        back.noteMode = true;
        auto send = [&] (double when, const juce::MidiMessage& m)
        {
            juce::MidiBuffer in;
            in.addEvent (m, 0);
            back.capture (in, 256, when, bps, 0, 0, 127, 1, 127, 0);
        };
        send (1.0, juce::MidiMessage::noteOn (1, 48, (juce::uint8) 80));      // frase antiga, longe
        send (1.5, juce::MidiMessage::noteOff (1, 48));
        send (21.0, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 90));
        send (21.5, juce::MidiMessage::noteOff (1, 60));
        send (24.0, juce::MidiMessage::noteOn (1, 64, (juce::uint8) 90));
        send (25.0, juce::MidiMessage::noteOff (1, 64));
        check (back.rescue() == 2, "resgate pega a última frase");
        const auto got = back.copy();
        check (got.size() == 2 && got[0].tick == 480 && got[0].length == 240 && got[1].tick == 1920 && back.bars.load() == 2,
               "resgate mantém o tempo tocado");

        // cenas e chance vão e voltam no arquivo
        Concert concert;
        auto set = std::make_unique<Set>();
        set->patches.push_back (keysPatch ("Cenas"));
        auto& patch = *set->patches[0];
        patch.scenes = { "Intro", "Refrão" };
        patch.scene = 1;
        DrumHit lucky { 0, 60, 100, 0 };
        lucky.chance = 35;
        patch.strips[0]->seq.editScene (1, [lucky] (std::vector<DrumHit>& h) { h = { lucky }; });
        concert.sets.push_back (std::move (set));
        const auto xml = concertToXml (concert, 0, 120.0)->toString();
        check (xml.contains ("scene=\"1\"") && xml.contains ("0:60:100:0:35") && xml.contains ("name=\"Intro\""), "cenas salvas");
    }
    {
        // equalizador: ganho medido com senoide, cortes, Mid/Side e arquivo
        const double rate = 48000.0;
        auto level = [rate] (Eq& eq, double freq, float rightSign = 1.0f)
        {
            float l[256], r[256];
            double phase = 0.0, sum = 0.0;
            for (int b = 0; b < 200; ++b)
            {
                for (int i = 0; i < 256; ++i)
                {
                    l[i] = 0.25f * (float) std::sin (phase);
                    r[i] = l[i] * rightSign;
                    phase += 2.0 * juce::MathConstants<double>::pi * freq / rate;
                }
                eq.process (l, r, 256, rate);
                if (b >= 150) for (float v : l) sum += (double) v * v;
            }
            return juce::Decibels::gainToDecibels (std::sqrt (2.0 * sum / (50 * 256)) / 0.25, -120.0);
        };
        auto flat = std::make_unique<Eq>();
        check (std::abs (level (*flat, 1000.0)) < 0.01, "EQ vazio nao muda o som");

        auto bell = std::make_unique<Eq>();
        bell->addBand (eqType::bell, 1000.0f, 6.0f, 1.0f);
        check (std::abs (level (*bell, 1000.0) - 6.0) < 0.1 && std::abs (level (*bell, 60.0)) < 0.3, "sino de +6 dB em 1 kHz");
        auto high = std::make_unique<Eq>();
        high->addBand (eqType::bell, 15000.0f, 9.0f, 2.0f);
        check (std::abs (level (*high, 15000.0) - 9.0) < 0.15, "sino agudo sem perder ganho perto do limite");

        for (int type : { eqType::lowCut, eqType::highCut })
        {
            auto cut = std::make_unique<Eq>();
            cut->addBand (type, 1000.0f, 0.0f, 0.7071f);
            const bool low = type == eqType::lowCut;
            const double corner = level (*cut, 1000.0), deep = level (*cut, low ? 250.0 : 4000.0), pass = level (*cut, low ? 8000.0 : 120.0);
            check (std::abs (corner + 3.0) < 0.4 && deep < -22.0 && std::abs (pass) < 0.3, low ? "corte de graves 12 dB/oit" : "corte de agudos 12 dB/oit");
        }
        auto steep = std::make_unique<Eq>();
        steep->bands[(size_t) steep->addBand (eqType::lowCut, 1000.0f, 0.0f, 0.7071f)].slope = 48;
        check (level (*steep, 250.0) < -80.0, "corte de graves 48 dB/oit");

        auto notch = std::make_unique<Eq>();
        notch->addBand (eqType::notch, 500.0f, 0.0f, 4.0f);
        check (level (*notch, 500.0) < -40.0 && std::abs (level (*notch, 5000.0)) < 0.3, "rejeita-faixa");

        auto sides = std::make_unique<Eq>();
        sides->bands[(size_t) sides->addBand (eqType::bell, 1000.0f, 6.0f, 1.0f)].place = eqPlace::side;
        check (std::abs (level (*sides, 1000.0, 1.0f)) < 0.05 && std::abs (level (*sides, 1000.0, -1.0f) - 6.0) < 0.1, "banda so nos lados");

        Concert concert;
        concert.masterEq.addBand (eqType::highShelf, 8000.0f, 2.5f, 0.71f);
        auto set = std::make_unique<Set>();
        set->patches.push_back (keysPatch ("EQ"));
        set->patches[0]->strips[0]->eq.addBand (eqType::bell, 320.0f, -3.0f, 1.4f);
        concert.sets.push_back (std::move (set));
        const auto xml = concertToXml (concert, 0, 120.0)->toString();
        check (xml.contains ("freq=\"320") && xml.contains ("freq=\"8000"), "EQ salvo no canal e no geral");
        auto back = std::make_unique<Eq>();
        eqLoad (*juce::parseXML (xml), *back);
        check (back->bands[0].used.load() && back->bands[0].type.load() == eqType::highShelf && std::abs (back->bands[0].gainDb.load() - 2.5f) < 0.01f, "EQ reaberto");
    }
    std::cout << (failures == 0 ? "Tudo certo." : "Houve falhas.") << std::endl;
    return failures == 0 ? 0 : 1;
}
