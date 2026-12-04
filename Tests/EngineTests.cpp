#include "../Source/Host.h"
#include "../Source/Tuner.h"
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
        strip.eqOn = true;
        strip.lowCut = 600.0f;
        strip.highDb = -18.0f;
        check (run (engine, 30) < dry * 1.5f, "equalizador processa sem estourar");
        strip.eqOn = false;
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

    // gravar e abrir
    strip.gainDb = -6.0f;
    strip.transpose = 5;
    a->knobs[0] = { "Brilho", 0, 0, 1 };
    strip.slots[0]->plugin->getParameters()[1]->setValueNotifyingHost (0.25f);
    engine.concert->mappings.push_back ({ 20, "next", 0.0f, 1.0f });
    a->program = 7;
    a->notes = "Introducao";
    strip.eqOn = true;
    strip.lowDb = 4.0f;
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
        check (all[0]->knobs[0].label == "Brilho" && all[0]->knobs[0].param == 1, "knob preservado");
        check (loaded->mappings.size() == 1 && loaded->mappings[0].cc == 20, "mapeamento MIDI preservado");
        check (all[0]->program == 7 && all[0]->notes == "Introducao", "ajustes do patch preservados");
        check (s.eqOn && s.lowDb == 4.0f && s.auxSend[0] == 0.5f, "EQ e send preservados");
        check (std::abs (s.slots[0]->plugin->getParameters()[1]->getValue() - 0.25f) < 0.001f, "estado do instrumento preservado");
        check (s.slots.size() == 2 && s.slots[1]->plugin == nullptr && s.slots[1]->missingState.getSize() == 3,
               "plug-in ausente mantem o estado");
        check (problems.size() == 1, "plug-in ausente e avisado");
    }

    std::cout << (failures == 0 ? "Tudo certo." : "Houve falhas.") << std::endl;
    return failures == 0 ? 0 : 1;
}
